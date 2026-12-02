#include "btrfs.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <compare>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <zstd.h>
#ifdef ANYKYTY_ARCHIVE_ZLIB
#include <zlib.h>
#endif

namespace archive {
namespace {

using Byte = unsigned char;
using Bytes = std::span<const Byte>;
using Buffer = std::vector<Byte>;
using UInt = std::uint64_t;
using Pax = std::map<std::string, std::string, std::less<>>;

constexpr UInt tarBlock = 512;
constexpr std::size_t superblockOffset = 0x10000;
constexpr std::size_t systemArrayOffset = 0x32b;
constexpr std::size_t nodeHeader = 0x65;
constexpr std::size_t diskKeySize = 17;
constexpr unsigned inodeItem = 1;
constexpr unsigned directoryItem = 84;
constexpr unsigned directoryIndex = 96;
constexpr unsigned extentData = 108;
constexpr unsigned rootItem = 132;
constexpr unsigned chunkItem = 228;
constexpr unsigned regularType = 1;
constexpr unsigned directoryType = 2;

[[noreturn]] void malformed(std::string_view message) {
    throw std::runtime_error(std::string(message));
}

Bytes slice(Bytes data, std::size_t offset, std::size_t length) {
    if (offset > data.size() || length > data.size() - offset) malformed("Truncated archive structure");
    return data.subspan(offset, length);
}

UInt le(Bytes bytes, std::size_t offset, std::size_t length = 8) {
    UInt value = 0;
    const auto data = slice(bytes, offset, length);
    for (std::size_t index = 0; index < data.size(); ++index) value |= UInt{data[index]} << (index * 8);
    return value;
}

std::string_view stringOf(Bytes data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

std::string_view cString(Bytes data) {
    const auto text = stringOf(data);
    return text.substr(0, text.find('\0'));
}

UInt checkedAdd(UInt lhs, UInt rhs) {
    if (rhs > std::numeric_limits<UInt>::max() - lhs) malformed("Archive offset overflows");
    return lhs + rhs;
}

UInt parseNumber(std::string_view text, int base = 10) {
    UInt value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) malformed("Malformed TAR number");
    return value;
}

UInt tarNumber(Bytes bytes) {
    if (bytes[0] & 0x80) {
        if (bytes[0] & 0x40) malformed("Negative TAR number");
        UInt value = bytes[0] & 0x7f;
        for (const auto digit : bytes.subspan(1)) {
            if (value > (std::numeric_limits<UInt>::max() >> 8)) malformed("TAR number overflows");
            value = (value << 8) | digit;
        }
        return value;
    }
    auto digits = stringOf(bytes);
    while (!digits.empty() && (digits.front() == ' ' || digits.front() == '\0')) digits.remove_prefix(1);
    while (!digits.empty() && (digits.back() == ' ' || digits.back() == '\0')) digits.remove_suffix(1);
    return digits.empty() ? 0 : parseNumber(digits, 8);
}

UInt roundBlock(UInt value) {
    return checkedAdd(value, tarBlock - 1) & ~(tarBlock - 1);
}

void verifyTarHeader(Bytes header) {
    UInt checksum = 0;
    for (std::size_t index = 0; index < header.size(); ++index) {
        checksum += index >= 148 && index < 156 ? ' ' : header[index];
    }
    if (checksum != tarNumber(slice(header, 148, 8))) malformed("Invalid TAR header checksum");
}

Pax readPax(std::string_view records) {
    Pax result;
    while (!records.empty()) {
        const auto space = records.find(' ');
        if (space == std::string_view::npos) malformed("Malformed PAX header");
        const auto length = parseNumber(records.substr(0, space));
        if (length <= space + 2 || length > records.size() || records[length - 1] != '\n') {
            malformed("Malformed PAX record length");
        }
        const auto line = records.substr(space + 1, length - space - 2);
        const auto separator = line.find('=');
        if (separator == std::string_view::npos) malformed("Malformed PAX keyword");
        result.insert_or_assign(std::string(line.substr(0, separator)), std::string(line.substr(separator + 1)));
        records.remove_prefix(length);
    }
    return result;
}

class SparseTar {
public:
    SparseTar(const std::filesystem::path& path, std::string_view member)
        : file_(path, std::ios::binary | std::ios::ate) {
        if (!file_) malformed("Could not open the TAR archive");
        const auto size = file_.tellg();
        if (size < 0) malformed("Could not size the TAR archive");
        fileSize_ = static_cast<UInt>(size);
        findMember(member);
    }

    void read(UInt offset, std::span<Byte> output) {
        if (offset > imageSize_ || output.size() > imageSize_ - offset) malformed("Btrfs read exceeds its TAR member");
        while (!output.empty()) {
            const auto upper = std::upper_bound(extents_.begin(), extents_.end(), offset,
                [](UInt value, const Extent& extent) { return value < extent.begin; });
            if (upper != extents_.begin()) {
                const auto& entry = *std::prev(upper);
                if (offset < entry.end) {
                    const auto count = static_cast<std::size_t>(std::min<UInt>(entry.end - offset, output.size()));
                    physical(entry.storage + offset - entry.begin, output.first(count));
                    offset += count;
                    output = output.subspan(count);
                    continue;
                }
            }
            const auto next = upper == extents_.end() ? imageSize_ : upper->begin;
            const auto count = static_cast<std::size_t>(std::min<UInt>(next - offset, output.size()));
            std::ranges::fill(output.first(count), Byte{});
            offset += count;
            output = output.subspan(count);
        }
    }

    UInt size() const { return imageSize_; }

private:
    struct Extent { UInt begin, end, storage; };

    void physical(UInt offset, std::span<Byte> output) {
        if (offset > fileSize_ || output.size() > fileSize_ - offset) malformed("Truncated TAR archive");
        file_.seekg(static_cast<std::streamoff>(offset));
        if (!file_.read(reinterpret_cast<char*>(output.data()), static_cast<std::streamsize>(output.size()))) {
            malformed("Could not read the TAR archive");
        }
    }

    Buffer metadata(UInt offset, UInt length) {
        if (length > 8 * 1024 * 1024) malformed("TAR metadata is too large");
        Buffer data(static_cast<std::size_t>(length));
        physical(offset, data);
        return data;
    }

    bool match(std::string_view name, std::string_view member) const {
        if (name.starts_with("./")) name.remove_prefix(2);
        if (member.starts_with("./")) member.remove_prefix(2);
        return name == member;
    }

    void findMember(std::string_view member) {
        Pax pax;
        std::string longName;
        std::array<Byte, tarBlock> header{};
        for (UInt offset = 0; offset < fileSize_;) {
            physical(offset, header);
            if (std::ranges::all_of(header, [](Byte byte) { return byte == 0; })) break;
            verifyTarHeader(header);
            const auto stored = tarNumber(slice(header, 124, 12));
            const auto type = header[156];
            const auto payload = checkedAdd(offset, tarBlock);
            if (type == 'x' || type == 'g') {
                const auto bytes = metadata(payload, stored);
                if (type == 'x') pax = readPax(stringOf(bytes));
                offset = checkedAdd(payload, roundBlock(stored));
                continue;
            }
            if (type == 'L' || type == 'K') {
                const auto bytes = metadata(payload, stored);
                if (type == 'L') longName = cString(bytes);
                offset = checkedAdd(payload, roundBlock(stored));
                continue;
            }

            std::string name(cString(slice(header, 0, 100)));
            if (stringOf(slice(header, 257, 6)) == std::string_view("ustar\0", 6)) {
                const auto prefix = cString(slice(header, 345, 155));
                if (!prefix.empty()) name = std::string(prefix) + '/' + name;
            }
            if (!longName.empty()) name = longName;
            if (const auto entry = pax.find("path"); entry != pax.end()) name = entry->second;
            if (const auto entry = pax.find("GNU.sparse.name"); entry != pax.end()) name = entry->second;
            const auto diskSize = pax.contains("size") ? parseNumber(pax.at("size")) : stored;
            if (match(name, member)) {
                if (type != '\0' && type != '0') malformed("The TAR member is not a supported regular Btrfs image");
                openMember(payload, diskSize, pax);
                return;
            }
            pax.clear();
            longName.clear();
            offset = checkedAdd(payload, roundBlock(diskSize));
        }
        malformed("The Btrfs image member was not found in the TAR archive");
    }

    std::vector<std::pair<UInt, UInt>> sparseMap(UInt& storage, UInt diskEnd, const Pax& pax) {
        std::vector<std::pair<UInt, UInt>> map;
        if (const auto packed = pax.find("GNU.sparse.map"); packed != pax.end()) {
            auto text = std::string_view(packed->second);
            while (!text.empty()) {
                const auto separator = text.find(',');
                if (separator == std::string_view::npos) malformed("Invalid PAX sparse extent map");
                const auto begin = parseNumber(text.substr(0, separator));
                text.remove_prefix(separator + 1);
                const auto end = text.find(',');
                map.emplace_back(begin, parseNumber(text.substr(0, end)));
                text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
            }
            return map;
        }
        if (!pax.contains("GNU.sparse.major") || pax.at("GNU.sparse.major") != "1" ||
            !pax.contains("GNU.sparse.minor") || pax.at("GNU.sparse.minor") != "0") {
            malformed("Use GNU sparse PAX 1.0 or a regular TAR image member");
        }
        const auto initial = storage;
        std::array<Byte, tarBlock> block{};
        std::size_t position = block.size();
        const auto readLine = [&]() {
            std::string line;
            for (;;) {
                if (position == block.size()) {
                    if (storage > diskEnd || diskEnd - storage < block.size() || (storage - initial) >= 8 * 1024 * 1024) {
                        malformed("Invalid TAR sparse map payload");
                    }
                    physical(storage, block);
                    storage += block.size();
                    position = 0;
                }
                const auto digit = static_cast<char>(block[position++]);
                if (digit == '\n') return parseNumber(line);
                if (line.size() == 20) malformed("TAR sparse number is too large");
                line.push_back(digit);
            }
        };
        const auto count = readLine();
        if (count > 200000) malformed("TAR sparse extent map is too large");
        map.reserve(static_cast<std::size_t>(count));
        for (UInt index = 0; index < count; ++index) {
            const auto begin = readLine();
            map.emplace_back(begin, readLine());
        }
        return map;
    }

    void openMember(UInt payload, UInt diskSize, const Pax& pax) {
        const auto diskEnd = checkedAdd(payload, diskSize);
        if (diskEnd > fileSize_) malformed("TAR image extends outside the archive");
        const auto real = pax.find("GNU.sparse.realsize");
        const auto old = pax.find("GNU.sparse.size");
        if (real == pax.end() && old == pax.end()) {
            if (pax.contains("GNU.sparse.major") || pax.contains("GNU.sparse.map")) malformed("TAR sparse image size is missing");
            imageSize_ = diskSize;
            extents_.push_back({0, diskSize, payload});
            return;
        }
        imageSize_ = parseNumber(real == pax.end() ? old->second : real->second);
        UInt storage = payload;
        const auto map = sparseMap(storage, diskEnd, pax);
        UInt previousEnd = 0;
        for (const auto& [begin, length] : map) {
            const auto end = checkedAdd(begin, length);
            if (begin < previousEnd || end > imageSize_ || length > diskEnd - storage) malformed("Invalid TAR sparse extent");
            if (length) extents_.push_back({begin, end, storage});
            storage += length;
            previousEnd = end;
        }
        if (extents_.empty() || storage != diskEnd) malformed("TAR sparse lengths do not match its stored image");
    }

    std::ifstream file_;
    UInt fileSize_ = 0;
    UInt imageSize_ = 0;
    std::vector<Extent> extents_;
};

struct Key {
    UInt object;
    unsigned type;
    UInt offset;
    auto operator<=>(const Key&) const = default;
};

Key readKey(Bytes bytes, std::size_t offset = 0) {
    const auto area = slice(bytes, offset, diskKeySize);
    return {le(area, 0), area[8], le(area, 9)};
}

struct Node {
    explicit Node(std::size_t size) : bytes(size) {}
    bool leaf() const { return bytes[0x64] == 0; }
    std::size_t count() const { return static_cast<std::size_t>(le(bytes, 0x60, 4)); }
    std::size_t entry(std::size_t index) const { return nodeHeader + index * (leaf() ? 25 : 33); }
    Key key(std::size_t index) const { return readKey(bytes, entry(index)); }
    UInt child(std::size_t index) const { return le(bytes, entry(index) + diskKeySize); }
    Bytes data(std::size_t index) const {
        return slice(bytes, nodeHeader + static_cast<std::size_t>(le(bytes, entry(index) + diskKeySize, 4)),
                     static_cast<std::size_t>(le(bytes, entry(index) + diskKeySize + 4, 4)));
    }
    Buffer bytes;
};

Buffer decode(Bytes packed, unsigned compression, UInt unpackedLength, UInt sectorSize) {
    if (!compression) {
        const auto content = slice(packed, 0, static_cast<std::size_t>(unpackedLength));
        return {content.begin(), content.end()};
    }
    if (unpackedLength > 16 * 1024 * 1024) malformed("Btrfs compressed extent is too large");
    // Compressed inline extents can store a padded sector with fewer logical bytes.
    const auto capacity = (unpackedLength + sectorSize - 1) & ~(sectorSize - 1);
    Buffer result(static_cast<std::size_t>(capacity));
    if (compression == 3) {
        const auto frame = ZSTD_findFrameCompressedSize(packed.data(), packed.size());
        if (ZSTD_isError(frame)) malformed("Invalid Btrfs Zstandard frame");
        const auto size = ZSTD_decompress(result.data(), result.size(), packed.data(), frame);
        if (ZSTD_isError(size) || size < unpackedLength) malformed("Invalid Btrfs Zstandard extent size");
        result.resize(static_cast<std::size_t>(unpackedLength));
        return result;
    }
#ifdef ANYKYTY_ARCHIVE_ZLIB
    if (compression == 1) {
        uLongf size = static_cast<uLongf>(result.size());
        if (uncompress(result.data(), &size, packed.data(), static_cast<uLong>(packed.size())) != Z_OK || size < unpackedLength) {
            malformed("Invalid Btrfs zlib extent");
        }
        result.resize(static_cast<std::size_t>(unpackedLength));
        return result;
    }
#endif
    malformed("This Btrfs compression format is unsupported by the archive provider");
}

}

class Btrfs::Reader {
public:
    Reader(const std::filesystem::path& tar, std::string_view member) : image_(tar, member) {
        std::array<Byte, 4096> super{};
        image_.read(superblockOffset, super);
        if (stringOf(slice(super, 0x40, 8)) != "_BHRfS_M" || le(super, 0x30) != superblockOffset) {
            malformed("The selected member does not contain a Btrfs filesystem");
        }
        if (le(super, 0x88) != 1) malformed("The archive provider requires a single-device Btrfs image");
        sectorSize_ = le(super, 0x90, 4);
        nodeSize_ = static_cast<std::size_t>(le(super, 0x94, 4));
        if (!std::has_single_bit(sectorSize_) || sectorSize_ < 4096 || sectorSize_ > 65536 ||
            !std::has_single_bit(nodeSize_) || nodeSize_ < sectorSize_ || nodeSize_ > 65536) {
            malformed("Invalid Btrfs sector or node size");
        }
        device_ = le(super, 0xc9);
        rootTree_ = le(super, 0x50);
        const auto chunkTree = le(super, 0x58);
        const auto arraySize = le(super, 0xa0, 4);
        if (arraySize > 2048) malformed("Invalid Btrfs system chunk array size");
        auto system = slice(super, systemArrayOffset, static_cast<std::size_t>(arraySize));
        while (!system.empty()) {
            const auto key = readKey(system);
            if (key.type != chunkItem) malformed("Invalid Btrfs system chunk key");
            system = system.subspan(diskKeySize);
            const auto entrySize = 48 + 32 * static_cast<std::size_t>(le(system, 44, 2));
            addChunk(key.offset, slice(system, 0, entrySize));
            system = system.subspan(entrySize);
        }
        walk(chunkTree, {0, 0, 0}, [&](const Key& key, Bytes data) {
            if (key.type == chunkItem) addChunk(key.offset, data);
            return true;
        });

        UInt rootObject = 5;
        const auto rootDirectory = le(super, 0x80);
        walk(rootTree_, {rootDirectory, directoryItem, 0}, [&](const Key& key, Bytes data) {
            if (key.object != rootDirectory || key.type != directoryItem) return false;
            for (const auto& entry : names(data)) {
                if (entry.name == "default" && entry.key.type == rootItem) rootObject = entry.key.object;
            }
            return true;
        });
        defaultRoot_ = subvolume(rootObject, "");
    }

    std::optional<Entry> find(std::string_view path) {
        Entry current = defaultRoot_;
        while (!path.empty()) {
            const auto slash = path.find('/');
            const auto name = path.substr(0, slash);
            if (name.empty() || name == ".." || name.find('\\') != std::string_view::npos || !current.directory) {
                malformed("Choose an App0 path within the Btrfs image");
            }
            if (name != ".") {
                auto items = list(current, name);
                if (items.empty()) return std::nullopt;
                current = std::move(items.front());
            }
            if (slash == std::string_view::npos) break;
            path.remove_prefix(slash + 1);
        }
        return current;
    }

    std::vector<Entry> list(const Entry& directory, std::string_view selectedName = {}) {
        if (!directory.directory) malformed("The chosen Btrfs entry is not a directory");
        std::vector<Entry> result;
        walk(directory.tree, {directory.inode, directoryIndex, 0}, [&](const Key& key, Bytes data) {
            if (key.object != directory.inode || key.type != directoryIndex) return false;
            for (auto child : names(data)) {
                if (!selectedName.empty() && child.name != selectedName) continue;
                if (child.key.type == rootItem) {
                    result.push_back(subvolume(child.key.object, std::move(child.name)));
                } else if (child.key.type == inodeItem && (child.type == regularType || child.type == directoryType)) {
                    const auto size = child.type == directoryType ? 0 : inodeSize(directory.tree, child.key.object);
                    result.push_back({directory.tree, child.key.object, size, std::move(child.name), child.type == directoryType});
                } else {
                    malformed("Unsupported Btrfs entry: " + child.name);
                }
                if (!selectedName.empty()) return false;
            }
            return true;
        });
        return result;
    }

    void read(const Entry& file, UInt offset, std::span<Byte> output) {
        if (file.directory || offset > file.size || output.size() > file.size - offset) malformed("Read exceeds a Btrfs file");
        if (output.empty()) return;
        std::ranges::fill(output, Byte{});
        const UInt end = offset + output.size();
        const Key target{file.inode, extentData, offset};
        auto cursor = seek(file.tree, target);
        if (!cursor.valid() || cursor.key() != target) {
            auto preceding = cursor;
            if (preceding.previous() && preceding.key().object == file.inode && preceding.key().type == extentData) {
                cursor = std::move(preceding);
            } else {
                cursor.normalize();
            }
        }
        for (; cursor.valid(); cursor.next()) {
            const auto key = cursor.key();
            if (key.object != file.inode || key.type != extentData || key.offset >= end) break;
            readExtent(key.offset, cursor.data(), offset, output);
        }
    }

private:
    struct Chunk { UInt size, physical; };
    struct DirectoryEntry { Key key; unsigned type; std::string name; };

    class Cursor {
    public:
        explicit Cursor(Reader& reader) : reader_(&reader) {}

        void push(UInt address, std::size_t index = 0) {
            if (frames_.size() >= 8) malformed("Invalid Btrfs tree depth");
            frames_.push_back({reader_->node(address), index});
        }
        const Node& node() const { return *frames_.back().node; }
        std::size_t& index() { return frames_.back().index; }
        bool valid() const { return !frames_.empty() && frames_.back().index < node().count(); }
        Key key() const { return node().key(frames_.back().index); }
        Bytes data() const { return node().data(frames_.back().index); }

        void normalize() {
            while (!frames_.empty() && !valid()) {
                frames_.pop_back();
                if (!frames_.empty()) ++index();
            }
            while (valid() && !node().leaf()) push(node().child(index()));
        }

        void next() {
            if (frames_.empty()) return;
            ++index();
            normalize();
        }

        bool previous() {
            while (!frames_.empty() && index() == 0) frames_.pop_back();
            if (frames_.empty()) return false;
            --index();
            while (!node().leaf()) {
                push(node().child(index()));
                if (!node().count()) malformed("Empty child in Btrfs tree");
                index() = node().count() - 1;
            }
            return true;
        }

    private:
        struct Frame { std::shared_ptr<const Node> node; std::size_t index; };
        Reader* reader_;
        std::vector<Frame> frames_;
    };

    void addChunk(UInt offset, Bytes bytes) {
        const auto length = le(bytes, 0);
        const auto type = le(bytes, 24);
        const auto stripeCount = le(bytes, 44, 2);
        const auto profile = type & ~UInt{7};
        if (!length || (profile != 0 && profile != 0x20) || stripeCount != (profile == 0x20 ? 2 : 1)) {
            malformed("This Btrfs allocation profile is unsupported by the archive provider");
        }
        if (le(bytes, 48) != device_) malformed("Btrfs chunk refers to another device");
        const auto physical = le(bytes, 56);
        if (physical > image_.size() || length > image_.size() - physical) malformed("Btrfs chunk exceeds the image");
        chunks_.insert_or_assign(offset, Chunk{length, physical});
    }

    void logical(UInt offset, std::span<Byte> data) {
        while (!data.empty()) {
            auto chunk = chunks_.upper_bound(offset);
            if (chunk == chunks_.begin()) malformed("Btrfs logical address has no device mapping");
            --chunk;
            const auto delta = offset - chunk->first;
            if (delta >= chunk->second.size) malformed("Btrfs logical address is outside its chunk");
            const auto count = static_cast<std::size_t>(std::min<UInt>(chunk->second.size - delta, data.size()));
            image_.read(chunk->second.physical + delta, data.first(count));
            offset = checkedAdd(offset, count);
            data = data.subspan(count);
        }
    }

    std::shared_ptr<const Node> node(UInt address) {
        if (const auto found = cache_.find(address); found != cache_.end()) return found->second;
        auto loaded = std::make_shared<Node>(nodeSize_);
        logical(address, loaded->bytes);
        const bool leaf = loaded->leaf();
        const auto count = loaded->count();
        if (le(loaded->bytes, 0x30) != address || loaded->bytes[0x64] > 7 || (!leaf && !count) ||
            count > (nodeSize_ - nodeHeader) / (leaf ? 25 : 33)) {
            malformed("Invalid Btrfs tree node");
        }
        if (cache_.size() >= 2048) cache_.clear();
        cache_.emplace(address, loaded);
        return loaded;
    }

    Cursor seek(UInt tree, const Key& target) {
        Cursor cursor(*this);
        cursor.push(tree);
        while (true) {
            const auto& node = cursor.node();
            std::size_t first = 0;
            std::size_t last = node.count();
            const bool leaf = node.leaf();
            while (first < last) {
                const auto middle = first + (last - first) / 2;
                const auto key = node.key(middle);
                if (leaf ? key < target : key <= target) first = middle + 1;
                else last = middle;
            }
            cursor.index() = leaf || first == 0 ? first : first - 1;
            if (leaf) return cursor;
            cursor.push(node.child(cursor.index()));
        }
    }

    template <class Visitor>
    void walk(UInt tree, const Key& start, Visitor visitor) {
        auto cursor = seek(tree, start);
        cursor.normalize();
        for (; cursor.valid() && visitor(cursor.key(), cursor.data()); cursor.next()) {}
    }

    Entry subvolume(UInt object, std::string name) {
        auto cursor = seek(rootTree_, {object, rootItem + 1, 0});
        if (!cursor.previous() || cursor.key().object != object || cursor.key().type != rootItem) {
            malformed("Btrfs subvolume was not found");
        }
        const auto data = cursor.data();
        return {le(data, 176), le(data, 168), 0, std::move(name), true};
    }

    UInt inodeSize(UInt tree, UInt inode) {
        const Key key{inode, inodeItem, 0};
        auto cursor = seek(tree, key);
        cursor.normalize();
        if (!cursor.valid() || cursor.key() != key) malformed("Btrfs inode was not found");
        return le(cursor.data(), 16);
    }

    std::vector<DirectoryEntry> names(Bytes body) {
        std::vector<DirectoryEntry> result;
        while (!body.empty()) {
            const auto dataSize = le(body, 25, 2);
            const auto nameSize = le(body, 27, 2);
            const auto raw = stringOf(slice(body, 30, static_cast<std::size_t>(nameSize)));
            if (raw.empty() || raw.find('\0') != std::string_view::npos) malformed("Invalid Btrfs directory entry name");
            result.push_back({readKey(body), body[29], std::string(raw)});
            const auto used = 30 + static_cast<std::size_t>(nameSize + dataSize);
            if (used > body.size()) malformed("Truncated Btrfs directory entry");
            body = body.subspan(used);
        }
        return result;
    }

    void readExtent(UInt start, Bytes extent, UInt offset, std::span<Byte> output) {
        const auto decoded = le(extent, 8);
        const auto compression = static_cast<unsigned>(le(extent, 16, 1));
        if (le(extent, 17, 3)) malformed("Encoded Btrfs extents are unsupported");
        const auto type = le(extent, 20, 1);
        if (type > 2) malformed("Unrecognized Btrfs extent type");
        const auto size = type == 0 ? decoded : le(extent, 45);
        const auto upper = std::min(checkedAdd(start, size), offset + output.size());
        const auto lower = std::max(start, offset);
        if (lower >= upper || type == 2) return;
        const auto target = output.subspan(static_cast<std::size_t>(lower - offset), static_cast<std::size_t>(upper - lower));
        if (type == 0) {
            const auto bytes = decode(extent.subspan(21), compression, decoded, sectorSize_);
            const auto source = slice(bytes, static_cast<std::size_t>(lower - start), target.size());
            std::ranges::copy(source, target.begin());
            return;
        }
        const auto address = le(extent, 21);
        if (!address) return;
        const auto position = checkedAdd(le(extent, 37), lower - start);
        if (position > decoded || target.size() > decoded - position) malformed("Btrfs extent offset exceeds decoded size");
        const auto packed = le(extent, 29);
        if (!compression) {
            if (position > packed || target.size() > packed - position) malformed("Btrfs extent offset exceeds stored size");
            logical(checkedAdd(address, position), target);
            return;
        }
        if (packed > 16 * 1024 * 1024) malformed("Btrfs compressed extent is too large");
        Buffer encoded(static_cast<std::size_t>(packed));
        logical(address, encoded);
        const auto bytes = decode(encoded, compression, decoded, sectorSize_);
        const auto source = slice(bytes, static_cast<std::size_t>(position), target.size());
        std::ranges::copy(source, target.begin());
    }

    SparseTar image_;
    UInt sectorSize_ = 0;
    std::size_t nodeSize_ = 0;
    UInt device_ = 0;
    UInt rootTree_ = 0;
    Entry defaultRoot_;
    std::map<UInt, Chunk> chunks_;
    std::unordered_map<UInt, std::shared_ptr<const Node>> cache_;
};

Btrfs::Btrfs(const std::filesystem::path& tar, std::string_view member) : reader_(std::make_unique<Reader>(tar, member)) {}
Btrfs::~Btrfs() = default;
std::optional<Entry> Btrfs::find(std::string_view path) { return reader_->find(path); }
std::vector<Entry> Btrfs::list(const Entry& directory) { return reader_->list(directory); }
void Btrfs::read(const Entry& file, UInt offset, std::span<Byte> data) { reader_->read(file, offset, data); }

}
