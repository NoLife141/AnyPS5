#pragma once

// SELF layout handling adapted from AnyPS5's tools/unwrap_self.py (GPL-2.0).

#include <QByteArray>
#include <QFile>
#include <QSaveFile>
#include <QString>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

namespace launcher::self {
namespace detail {

using namespace Qt::StringLiterals;

constexpr quint64 headerArea = 0x400;
constexpr quint64 maxPadding = 64 * 1024 * 1024;
constexpr quint64 minOutput = 256 * 1024 * 1024;
constexpr int elfHeaderSize = 64;
constexpr int programHeaderSize = 56;
constexpr quint32 load = 1;
constexpr quint32 dynamic = 2;
constexpr quint32 interp = 3;
constexpr quint32 note = 4;
constexpr quint32 phdr = 6;
constexpr quint32 tls = 7;

struct Segment
{
    quint32 type = 0;
    quint32 flags = 0;
    quint64 original = 0;
    quint64 address = 0;
    quint64 length = 0;
    quint64 memory = 0;
    quint64 alignment = 0;
    quint64 source = 0;
    quint64 destination = 0;
    int host = -1;
    bool placed = false;
    bool recorded = false;
    bool nested = false;
};

struct Container
{
    QByteArray header;
    quint64 programOffset = 0;
    quint64 innerOffset = 0;
    std::vector<Segment> segments;
};

struct Record
{
    quint64 flags;
    quint64 source;
    quint64 length;
    bool assigned = false;
};

struct Region
{
    quint64 source;
    quint64 address;
    quint64 length;
    quint64 alignment;
    quint64 destination = 0;
};

[[noreturn]] inline void error(const QString& message)
{
    throw std::runtime_error(message.toUtf8().constData());
}

inline bool within(quint64 start, quint64 length, quint64 containerStart, quint64 contents)
{
    return start >= containerStart && start - containerStart <= contents && length <= contents - (start - containerStart);
}

inline quint64 boundedAdd(quint64 left, quint64 right)
{
    if (right > std::numeric_limits<quint64>::max() - left)
        error(u"SELF layout contains an overflowing range."_s);
    return left + right;
}

inline quint64 aligned(quint64 value)
{
    return value == 0 ? 1 : value;
}

inline bool powerOfTwo(quint64 value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

inline Container decodeAt(const QByteArray& data, quint64 inner)
{
    const auto size = quint64(data.size());
    if (!within(inner, elfHeaderSize, 0, size))
        error(u"The inner SELF executable header is truncated."_s);
    const auto* header = data.constData() + inner;
    if (header[4] != 2 || header[5] != 1 || header[6] != 1 || qFromLittleEndian<quint32>(header + 0x14) != 1
        || qFromLittleEndian<quint16>(header + 0x12) != 62)
        error(u"The inner SELF executable is not a supported x86-64 ELF."_s);
    const auto programOffset = qFromLittleEndian<quint64>(header + 0x20);
    const auto count = qFromLittleEndian<quint16>(header + 0x38);
    if (programOffset < elfHeaderSize || count == 0 || qFromLittleEndian<quint16>(header + 0x34) != elfHeaderSize
        || qFromLittleEndian<quint16>(header + 0x36) != programHeaderSize
        || !within(programOffset, quint64(count) * programHeaderSize, 0, size - inner))
        error(u"The inner SELF program header table is invalid."_s);
    Container parsed{data.mid(qsizetype(inner), elfHeaderSize), programOffset, inner, {}};
    parsed.segments.reserve(count);
    for (quint16 index = 0; index < count; ++index) {
        const auto* entry = header + programOffset + quint64(index) * programHeaderSize;
        Segment part;
        part.type = qFromLittleEndian<quint32>(entry);
        part.flags = qFromLittleEndian<quint32>(entry + 4);
        part.original = part.source = qFromLittleEndian<quint64>(entry + 8);
        part.address = qFromLittleEndian<quint64>(entry + 16);
        part.length = qFromLittleEndian<quint64>(entry + 32);
        part.memory = qFromLittleEndian<quint64>(entry + 40);
        part.alignment = qFromLittleEndian<quint64>(entry + 48);
        if (part.type == 0) {
            part = {};
        } else if ((part.alignment && !powerOfTwo(part.alignment))
                   || ((part.type == load || part.type == tls)
                       && (part.length > part.memory
                           || (part.address && part.memory > (std::numeric_limits<quint64>::max() - part.address) + 1)))
                   || (part.type == tls && (part.alignment > 8192 || part.memory > 0x7fff0000))) {
            error(u"SELF segment %1 has invalid size or alignment."_s.arg(index));
        }
        parsed.segments.push_back(part);
    }
    return parsed;
}

inline Container decodeElf(const QByteArray& data)
{
    const char magic[] = "\x7f" "ELF";
    QString firstFailure;
    for (auto offset = data.indexOf(magic); offset >= 0; offset = data.indexOf(magic, offset + 1)) {
        try {
            return decodeAt(data, quint64(offset));
        } catch (const std::runtime_error& failure) {
            if (firstFailure.isEmpty())
                firstFailure = QString::fromUtf8(failure.what());
        }
    }
    error(firstFailure.isEmpty() ? u"No inner ELF executable was found."_s : firstFailure);
}

inline std::vector<Record> readRecords(const QByteArray& data)
{
    std::vector<Record> records;
    for (quint64 offset = 0x40; offset + 0x20 <= headerArea; offset += 0x20) {
        const auto* entry = data.constData() + offset;
        const auto flags = qFromLittleEndian<quint64>(entry);
        const auto source = qFromLittleEndian<quint64>(entry + 8);
        const auto length = qFromLittleEndian<quint64>(entry + 16);
        const auto duplicate = qFromLittleEndian<quint64>(entry + 24);
        if (length == 0 || length != duplicate || source < 0x350 || source % 0x10 != 0
            || source >= quint64(data.size()) || length > quint64(data.size()))
            break;
        records.push_back({flags, source, length});
    }
    return records;
}

inline void placeRecorded(std::vector<Segment>& segments, std::vector<Record>& records, quint64 fileSize)
{
    for (const auto& record : records) {
        const auto index = record.flags >> 20;
        if ((record.flags & 0x800) && index < segments.size()) {
            auto& part = segments[size_t(index)];
            if (part.length == record.length && !part.placed) {
                part.placed = true;
                part.recorded = true;
                part.source = record.source;
            }
        }
    }
    int lastRecorded = -1;
    for (int i = 0; i < int(segments.size()); ++i) {
        const auto& part = segments[size_t(i)];
        if (part.recorded && part.address == 0 && part.type != load
            && (lastRecorded < 0 || part.original > segments[size_t(lastRecorded)].original))
            lastRecorded = i;
    }
    for (auto& part : segments) {
        if (part.placed || part.address || !part.length || (part.type != interp && part.type != dynamic))
            continue;
        int selected = -1;
        for (int i = 0; i < int(segments.size()); ++i) {
            const auto& candidate = segments[size_t(i)];
            const bool eligible = part.type == interp ? candidate.type == load
                : candidate.recorded && candidate.address == 0 && candidate.type != load;
            if (eligible && within(part.original, part.length, candidate.original, candidate.length)
                && (selected < 0 || candidate.length < segments[size_t(selected)].length))
                selected = i;
        }
        if (selected < 0)
            continue;
        part.placed = true;
        if (part.type == interp)
            part.host = selected;
        else {
            const auto& container = segments[size_t(selected)];
            part.source = boundedAdd(container.source, part.original - container.original);
            part.nested = true;
        }
    }
    if (lastRecorded >= 0) {
        const auto& last = segments[size_t(lastRecorded)];
        std::vector<Segment*> trailing;
        for (auto& part : segments)
            if (!part.placed && part.address == 0 && part.type != load && part.length && part.original > last.original)
                trailing.push_back(&part);
        std::stable_sort(trailing.begin(), trailing.end(), [](const auto* a, const auto* b) { return a->original < b->original; });
        auto cursor = boundedAdd(last.source, last.length);
        for (auto* part : trailing) {
            part->placed = true;
            if (part->type != note && within(cursor, part->length, 0, fileSize)) {
                part->source = cursor;
            } else {
                part->source = 0;
            }
            if (part->type != note)
                cursor = boundedAdd(cursor, part->length);
            if (!part->source)
                part->length = 0;
        }
    }
    for (auto& part : segments) {
        if (part.type != load || !part.length)
            continue;
        if (!part.placed)
            for (auto& record : records)
                if (!(record.flags & 0x800) && !record.assigned && record.length == part.length) {
                    part.source = record.source;
                    record.assigned = true;
                    break;
                }
        if (!within(part.source, part.length, 0, fileSize))
            error(u"A SELF load range lies outside its input."_s);
    }
}

inline QByteArray placeMapped(const QByteArray& data, std::vector<Segment>& segments, quint64 outputLimit)
{
    const auto fileSize = quint64(data.size());
    auto loadFor = [&](quint64 address, quint64 length) {
        int found = -1;
        for (int i = 0; i < int(segments.size()); ++i) {
            const auto& part = segments[size_t(i)];
            if (part.type == load && part.memory && address >= part.address) {
                const auto offset = address - part.address;
                if (offset < part.memory || (length == 0 && offset == part.memory))
                    found = i;
            }
        }
        return found;
    };
    QByteArray extra;
    std::optional<std::pair<quint64, quint64>> tail;
    for (auto& part : segments) {
        if (part.type == load)
            continue;
        if (part.host >= 0) {
            const auto& container = segments[size_t(part.host)];
            part.source = boundedAdd(container.source, part.original - container.original);
        }
        if (part.placed) {
            const auto host = loadFor(part.address, part.length);
            if (host >= 0) {
                const auto& range = segments[size_t(host)];
                const auto offset = part.address - range.address;
                if (range.length && within(offset, part.length, 0, range.length)
                    && part.source == boundedAdd(range.source, offset))
                    part.host = host;
            }
            if (part.length && (!tail || part.original > tail->first))
                tail = {part.original, part.source};
            continue;
        }
        if (part.address || part.type == phdr || part.type == dynamic || part.type == tls) {
            const auto host = loadFor(part.address, part.length);
            if (host < 0) {
                if (part.length)
                    error(u"A SELF segment has no mapped load range."_s);
                part.source = 0;
                continue;
            }
            const auto& range = segments[size_t(host)];
            const auto offset = part.address - range.address;
            if (part.length && !within(offset, part.length, 0, range.length)) {
                if (part.type != tls || !within(offset, part.length, 0, range.memory)
                    || !within(quint64(extra.size()), part.length, 0, outputLimit))
                    error(u"A SELF segment cannot be read from its mapped load range."_s);
                part.source = boundedAdd(fileSize, quint64(extra.size()));
                const auto backed = offset < range.length ? range.length - offset : 0;
                if (backed)
                    extra.append(data.constData() + range.source + offset, qsizetype(backed));
                extra.append(qsizetype(part.length - backed), '\0');
                continue;
            }
            if (!range.length || offset > range.length) {
                part.source = 0;
                continue;
            }
            part.host = host;
            part.source = boundedAdd(range.source, offset);
            if (!tail || part.original > tail->first)
                tail = {part.original, part.source};
        } else if (part.length) {
            part.source = part.original;
            if (tail) {
                if (part.original >= tail->first)
                    part.source = boundedAdd(tail->second, part.original - tail->first);
                else {
                    const auto difference = tail->first - part.original;
                    if (tail->second < difference)
                        error(u"A SELF segment maps before the input."_s);
                    part.source = tail->second - difference;
                }
            }
            part.source = std::min(part.source, fileSize);
            part.length = std::min(part.length, fileSize - part.source);
            part.memory = std::min(part.memory, fileSize - part.source);
        }
    }
    const auto available = boundedAdd(fileSize, quint64(extra.size()));
    for (const auto& part : segments)
        if (!(part.type == load && !part.length) && !within(part.source, part.length, 0, available))
            error(u"A SELF segment lies outside its input."_s);
    return extra;
}

inline double entropy(const char* bytes, quint64 size)
{
    std::array<unsigned, 256> counts{};
    for (quint64 i = 0; i < size; ++i)
        ++counts[static_cast<unsigned char>(bytes[i])];
    double bits = 0.0;
    for (auto count : counts)
        if (count) {
            const auto fraction = double(count) / double(size);
            bits -= fraction * std::log2(fraction);
        }
    return bits;
}

inline void verifyDecrypted(const QByteArray& data, const std::vector<Segment>& segments)
{
    quint64 total = 0;
    quint64 likelyEncrypted = 0;
    int candidateLoads = 0;
    int highEntropyLoads = 0;
    for (const auto& part : segments) {
        if (part.type != load || !part.length)
            continue;
        ++candidateLoads;
        total = boundedAdd(total, part.length);
        const auto sample = std::min<quint64>(part.length, 0x10000);
        const auto* bytes = data.constData() + part.source;
        const auto sampleTail = part.length - sample;
        const auto threshold = std::min({entropy(bytes, sample), entropy(bytes + sampleTail / 2, sample),
                                         entropy(bytes + sampleTail, sample)});
        if (threshold >= 7.5) {
            ++highEntropyLoads;
            if (part.length >= 0x1000)
                likelyEncrypted = boundedAdd(likelyEncrypted, part.length);
        }
    }
    if (highEntropyLoads && (highEntropyLoads == candidateLoads || likelyEncrypted > total / 2))
        error(u"The SELF load segments appear encrypted. Select a decrypted dump."_s);
}

inline QByteArray makeElf(const QByteArray& data, Container container)
{
    auto& segments = container.segments;
    const auto tableSize = quint64(segments.size()) * programHeaderSize;
    Segment* phdrSegment = nullptr;
    bool loadSeen = false;
    for (auto& part : segments) {
        loadSeen |= part.type == load;
        if (part.type == phdr) {
            if (phdrSegment || loadSeen || part.length < tableSize || part.memory < tableSize)
                error(u"The SELF PT_PHDR does not describe the program header table."_s);
            phdrSegment = &part;
        }
    }
    const auto size = quint64(data.size());
    const auto outputLimit = std::max(minOutput, std::min(size, quint64(std::numeric_limits<qsizetype>::max()) / 4) * 4);
    auto records = readRecords(data);
    placeRecorded(segments, records, size);
    const auto extra = placeMapped(data, segments, outputLimit);
    if (phdrSegment) {
        const auto source = phdrSegment->source;
        if (phdrSegment->host < 0 || !within(source, tableSize, 0, size)
            || std::memcmp(data.constData() + source, data.constData() + container.innerOffset + container.programOffset,
                           size_t(tableSize)) != 0)
            error(u"The SELF PT_PHDR maps different bytes from the program header table."_s);
    }
    verifyDecrypted(data, segments);

    std::vector<Region> regions;
    std::vector<int> loadRegion(segments.size(), -1);
    for (size_t i = 0; i < segments.size(); ++i) {
        const auto& part = segments[i];
        if (part.type == load && part.length) {
            loadRegion[i] = int(regions.size());
            regions.push_back({part.source, part.address, part.length, part.alignment});
        }
    }
    auto regionFor = [&](const Segment& part) -> Region* {
        for (auto& region : regions)
            if (within(part.source, part.length, region.source, region.length))
                return &region;
        return nullptr;
    };
    for (const auto& part : segments)
        if (part.type != load && part.length && !part.nested && !regionFor(part))
            regions.push_back({part.source, part.address, part.length, part.alignment});
    std::vector<Region*> ordered;
    for (auto& region : regions)
        ordered.push_back(&region);
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) { return a->source < b->source; });
    auto outputRegion = [&](const Segment& part) -> Region* {
        const auto host = part.type == load ? int(&part - segments.data()) : part.host;
        if (host >= 0 && loadRegion[size_t(host)] >= 0)
            return &regions[size_t(loadRegion[size_t(host)])];
        for (auto* region : ordered)
            if (within(part.source, part.length, region->source, region->length))
                return region;
        return nullptr;
    };
    for (const auto& part : segments) {
        if ((!part.length && (part.type == load || !part.source)) || part.alignment <= 1)
            continue;
        if (auto* region = outputRegion(part)) {
            const auto adjustedAddress = part.address - (part.source - region->source);
            const auto alignment = aligned(region->alignment);
            if ((adjustedAddress - region->address) % std::min(alignment, part.alignment) != 0)
                error(u"Two SELF segments have incompatible alignment."_s);
            if (part.alignment > alignment) {
                region->alignment = part.alignment;
                region->address = adjustedAddress;
            }
        }
    }

    auto cursor = std::max(headerArea, boundedAdd(container.programOffset, tableSize));
    quint64 padding = 0;
    for (auto* region : ordered) {
        const auto adjustment = (region->address - cursor) % aligned(region->alignment);
        padding = boundedAdd(padding, adjustment);
        region->destination = boundedAdd(cursor, adjustment);
        cursor = boundedAdd(region->destination, region->length);
    }
    auto emptyEnd = cursor;
    for (const auto& part : segments)
        if (part.type == load && !part.length)
            emptyEnd = std::max(emptyEnd, part.address % aligned(part.alignment));
    if (boundedAdd(padding, emptyEnd - cursor) > maxPadding || emptyEnd > outputLimit)
        error(u"The SELF alignment or output size exceeds the converter bounds."_s);
    QByteArray output(qsizetype(emptyEnd), '\0');
    for (const auto& region : regions) {
        const auto inFile = region.source < size ? std::min(region.length, size - region.source) : 0;
        if (inFile)
            std::memcpy(output.data() + region.destination, data.constData() + region.source, size_t(inFile));
        if (inFile < region.length)
            std::memcpy(output.data() + region.destination + inFile, extra.constData() + (region.source + inFile - size),
                        size_t(region.length - inFile));
    }
    for (auto& part : segments) {
        if (!part.length && (part.type == load || !part.source)) {
            part.destination = part.type == load ? part.address % aligned(part.alignment) : 0;
            continue;
        }
        const auto* region = outputRegion(part);
        part.destination = region ? boundedAdd(region->destination, part.source - region->source) : part.source;
        if (!within(part.destination, part.length, 0, emptyEnd))
            error(u"A SELF segment escapes the rewritten executable."_s);
    }
    const auto programOffset = phdrSegment ? phdrSegment->destination : container.programOffset;
    if (!within(programOffset, tableSize, 0, emptyEnd))
        error(u"The rewritten ELF program header table does not fit its output."_s);
    std::memcpy(output.data(), container.header.constData(), elfHeaderSize);
    qToLittleEndian<quint64>(programOffset, output.data() + 0x20);
    qToLittleEndian<quint64>(0, output.data() + 0x28);
    qToLittleEndian<quint16>(0, output.data() + 0x3c);
    qToLittleEndian<quint16>(0, output.data() + 0x3e);
    auto* entry = output.data() + programOffset;
    for (const auto& part : segments) {
        qToLittleEndian<quint32>(part.type, entry);
        qToLittleEndian<quint32>(part.flags, entry + 4);
        qToLittleEndian<quint64>(part.destination, entry + 8);
        qToLittleEndian<quint64>(part.address, entry + 16);
        qToLittleEndian<quint64>(part.address, entry + 24);
        qToLittleEndian<quint64>(part.length, entry + 32);
        qToLittleEndian<quint64>(part.memory, entry + 40);
        qToLittleEndian<quint64>(part.alignment, entry + 48);
        entry += programHeaderSize;
    }
    return output;
}

} // namespace detail

inline void unwrap(const QString& source, const QString& destination)
{
    using namespace detail;
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly))
        error(u"Cannot open the SELF container. %1"_s.arg(input.errorString()));
    const auto data = input.readAll();
    if (quint64(data.size()) < headerArea || data.size() != input.size())
        error(u"The SELF container was truncated or could not be read completely."_s);
    const auto magic = qFromLittleEndian<quint32>(data.constData());
    if (magic != 0x1d3d154f && magic != 0xeef51454)
        error(u"Select a decrypted ELF or SELF game executable."_s);
    const auto elf = makeElf(data, decodeElf(data));
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly) || output.write(elf) != elf.size() || !output.commit())
        error(u"Cannot save the unwrapped ELF. %1"_s.arg(output.errorString()));
}

} // namespace launcher::self
