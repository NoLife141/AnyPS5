#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#include <cfapi.h>

#include "archive/btrfs.h"
#include "archive_windows.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using UInt = std::uint64_t;
using Byte = unsigned char;
constexpr UInt alignment = 128 * 1024;
constexpr UInt transferSize = 2 * 1024 * 1024;
constexpr NTSTATUS cloudFailure = static_cast<NTSTATUS>(0xc000cf12);
constexpr HRESULT canceled = HRESULT_FROM_WIN32(ERROR_CLOUD_FILE_REQUEST_CANCELED);
constexpr std::string_view defaultMember = "title-assets.btrfs";
constexpr std::string_view defaultContent = "dump";

std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    if (text.size() > std::numeric_limits<int>::max()) throw std::runtime_error("Archive name is too long");
    const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!length) throw std::runtime_error("Archive names must be valid UTF-8");
    std::wstring result(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    if (text.size() > std::numeric_limits<int>::max()) throw std::runtime_error("Windows path is too long");
    const auto length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (!length) throw std::runtime_error("Windows path is not valid Unicode");
    std::string result(length, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
    return result;
}

class CloudError : public std::runtime_error {
public:
    CloudError(HRESULT result, const char* operation)
        : std::runtime_error(message(result, operation)), code(result) {}
    HRESULT code;

private:
    static std::string message(HRESULT result, const char* operation) {
        wchar_t* buffer = nullptr;
        const auto count = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            nullptr, static_cast<DWORD>(result), 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
        std::string description = count ? utf8(std::wstring_view(buffer, count)) : "Cloud Files error " + std::to_string(result);
        if (buffer) LocalFree(buffer);
        while (!description.empty() && (description.back() == '\r' || description.back() == '\n')) description.pop_back();
        return std::string(operation) + ": " + description;
    }
};

void check(HRESULT result, const char* operation) {
    if (FAILED(result)) throw CloudError(result, operation);
}

bool equalWindows(std::wstring_view first, std::wstring_view second) {
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(), static_cast<int>(second.size()), TRUE) == CSTR_EQUAL;
}

struct WindowsNameLess {
    bool operator()(const std::wstring& first, const std::wstring& second) const {
        return CompareStringOrdinal(first.c_str(), static_cast<int>(first.size()), second.c_str(), static_cast<int>(second.size()), TRUE) == CSTR_LESS_THAN;
    }
};

std::wstring safeName(std::string_view raw) {
    auto text = wide(raw);
    bool invalid = text.empty() || text.size() > 255 || text.back() == L' ' || text.back() == L'.' ||
        std::ranges::any_of(text, [](wchar_t character) {
            return character < 32 || std::wstring_view(L"<>:\"/\\|?*").find(character) != std::wstring_view::npos;
        });
    auto stem = std::wstring_view(text).substr(0, text.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    invalid |= equalWindows(stem, L"CON") || equalWindows(stem, L"PRN") || equalWindows(stem, L"AUX") ||
        equalWindows(stem, L"NUL") || equalWindows(stem, L"CONIN$") || equalWindows(stem, L"CONOUT$");
    if (stem.size() == 4 && (equalWindows(stem.substr(0, 3), L"COM") || equalWindows(stem.substr(0, 3), L"LPT"))) {
        invalid |= std::wstring_view(L"123456789\u00b9\u00b2\u00b3").find(stem[3]) != std::wstring_view::npos;
    }
    if (invalid) throw std::runtime_error("Cannot project this archive name on Windows: " + std::string(raw));
    return text;
}

BY_HANDLE_FILE_INFORMATION directoryIdentity(const fs::path& path) {
    const auto handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) check(HRESULT_FROM_WIN32(GetLastError()), "Open projection directory");
    BY_HANDLE_FILE_INFORMATION identity{};
    const auto success = GetFileInformationByHandle(handle, &identity);
    const auto error = success ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    check(HRESULT_FROM_WIN32(error), "Identify projection directory");
    if (!(identity.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) throw std::runtime_error("Projection path is not a directory");
    return identity;
}

bool sameFile(const BY_HANDLE_FILE_INFORMATION& first, const BY_HANDLE_FILE_INFORMATION& second) {
    return first.dwVolumeSerialNumber == second.dwVolumeSerialNumber && first.nFileIndexHigh == second.nFileIndexHigh &&
        first.nFileIndexLow == second.nFileIndexLow;
}

class Projection {
public:
    Projection(const fs::path& tar, std::string_view member, const fs::path& target)
        : image_(tar, member), root_(fs::canonical(fs::absolute(target).parent_path()) / target.filename()) {}

    ~Projection() {
        try { close(); }
        catch (const std::exception& error) { std::cerr << "Archive cleanup failed: " << error.what() << '\n'; }
    }

    void start(std::string_view content, const fs::path& overlay, bool restoreMetadata) {
        const auto entry = image_.find(content);
        if (!entry || !entry->directory) throw std::runtime_error("App0 directory was not found inside the Btrfs image");
        if (root_.filename().empty() || root_.filename() == L"." || root_.filename() == L".." || !fs::create_directory(root_)) {
            throw std::runtime_error("Choose a new directory for the App0 projection");
        }
        owned_ = true;
        identity_ = directoryIdentity(root_);

        CF_SYNC_REGISTRATION registration{};
        registration.StructSize = sizeof(registration);
        registration.ProviderName = L"AnyKyty App0";
        registration.ProviderVersion = L"1";
        CF_SYNC_POLICIES policies{};
        policies.StructSize = sizeof(policies);
        policies.Hydration.Primary = CF_HYDRATION_POLICY_PARTIAL;
        policies.Hydration.Modifier = CF_HYDRATION_POLICY_MODIFIER_STREAMING_ALLOWED;
        policies.Population.Primary = CF_POPULATION_POLICY_ALWAYS_FULL;
        check(CfRegisterSyncRoot(root_.c_str(), &registration, &policies, CF_REGISTER_FLAG_DISABLE_ON_DEMAND_POPULATION_ON_ROOT), "Register App0");
        registered_ = true;
        const CF_CALLBACK_REGISTRATION callbacks[] = {
            {CF_CALLBACK_TYPE_FETCH_DATA, fetch}, CF_CALLBACK_REGISTRATION_END,
        };
        check(CfConnectSyncRoot(root_.c_str(), callbacks, this, CF_CONNECT_FLAG_BLOCK_SELF_IMPLICIT_HYDRATION, &connection_), "Connect App0");
        connected_ = true;
        populate(root_, *entry, 0);
        if (!overlay.empty()) copyOverlay(overlay);
        if (restoreMetadata) copyMetadata();
    }

    const fs::path& root() const { return root_; }

    void close() {
        closing_ = true;
        if (connected_) {
            check(CfDisconnectSyncRoot(connection_), "Disconnect App0");
            connected_ = false;
        }
        if (registered_) {
            check(CfUnregisterSyncRoot(root_.c_str()), "Unregister App0");
            registered_ = false;
        }
        if (owned_) {
            for (unsigned attempt = 0; ; ++attempt) {
                if (!sameFile(identity_, directoryIdentity(root_))) throw std::runtime_error("The App0 projection directory was replaced");
                std::error_code error;
                fs::remove_all(root_, error);
                if (!error) {
                    owned_ = false;
                    break;
                }
                if (attempt == 10 || (error.value() != ERROR_SHARING_VIOLATION && error.value() != ERROR_ACCESS_DENIED)) {
                    throw fs::filesystem_error("Remove App0 projection", root_, error);
                }
                Sleep(100);
            }
        }
    }

private:
    void populate(const fs::path& path, const archive::Entry& root, unsigned depth) {
        if (depth >= 256) throw std::runtime_error("The App0 directory tree is too deep");
        std::vector<archive::Entry> children;
        {
            std::lock_guard lock(mutex_);
            children = image_.list(root);
        }
        std::vector<std::pair<fs::path, archive::Entry>> directories;
        std::set<std::wstring, WindowsNameLess> seen;
        std::vector<std::wstring> names;
        std::vector<UInt> identities;
        std::vector<CF_PLACEHOLDER_CREATE_INFO> placeholders;
        for (const auto& entry : children) {
            auto name = safeName(entry.name);
            if (!seen.insert(name).second) throw std::runtime_error("Two archive names match on Windows: " + entry.name);
            if (entry.directory) {
                const auto directory = path / name;
                if (!fs::create_directory(directory)) throw std::runtime_error("The App0 projection directory already exists");
                directories.emplace_back(directory, entry);
            } else {
                std::lock_guard lock(mutex_);
                identities.push_back(entries_.size());
                entries_.push_back(entry);
                names.push_back(std::move(name));
                if (entry.size > static_cast<UInt>(std::numeric_limits<LONGLONG>::max())) throw std::runtime_error("App0 file is too large");
                CF_PLACEHOLDER_CREATE_INFO placeholder{};
                placeholder.FsMetadata.BasicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
                placeholder.FsMetadata.FileSize.QuadPart = static_cast<LONGLONG>(entry.size);
                placeholder.FileIdentityLength = sizeof(UInt);
                placeholder.Flags = CF_PLACEHOLDER_CREATE_FLAG_MARK_IN_SYNC;
                placeholders.push_back(placeholder);
            }
        }
        for (std::size_t next = 0; next < placeholders.size(); ++next) {
            placeholders[next].RelativeFileName = names[next].c_str();
            placeholders[next].FileIdentity = &identities[next];
        }
        if (!placeholders.empty()) {
            if (placeholders.size() > std::numeric_limits<DWORD>::max()) throw std::runtime_error("Too many App0 files in one directory");
            DWORD processed = 0;
            check(CfCreatePlaceholders(path.c_str(), placeholders.data(), static_cast<DWORD>(placeholders.size()),
                                      CF_CREATE_FLAG_STOP_ON_ERROR, &processed), "Create App0 placeholders");
            if (processed != placeholders.size()) throw std::runtime_error("App0 placeholder creation stopped early");
            for (const auto& item : placeholders) check(item.Result, "Create App0 placeholder");
        }
        for (const auto& [directory, entry] : directories) populate(directory, entry, depth + 1);
    }

    static void CALLBACK fetch(const CF_CALLBACK_INFO* info, const CF_CALLBACK_PARAMETERS* parameters) noexcept {
        auto* projection = static_cast<Projection*>(info->CallbackContext);
        projection->hydrate(*info, *parameters);
    }

    void hydrate(const CF_CALLBACK_INFO& info, const CF_CALLBACK_PARAMETERS& parameters) noexcept {
        CF_OPERATION_INFO operation{};
        operation.StructSize = sizeof(operation);
        operation.Type = CF_OPERATION_TYPE_TRANSFER_DATA;
        operation.ConnectionKey = info.ConnectionKey;
        operation.TransferKey = info.TransferKey;
        operation.RequestKey = info.RequestKey;
        operation.CorrelationVector = info.CorrelationVector;
        const auto& wanted = parameters.FetchData;
        const auto length = wanted.RequiredLength.QuadPart;
        const auto offset = wanted.RequiredFileOffset.QuadPart;
        if (length <= 0 || offset < 0 || offset >= info.FileSize.QuadPart) return;
        const auto eof = static_cast<UInt>(info.FileSize.QuadPart);
        const auto requestedEnd = static_cast<UInt>(offset) + std::min<UInt>(length, eof - offset);
        const auto end = std::min(eof, (requestedEnd + alignment - 1) & ~(alignment - 1));
        auto current = static_cast<UInt>(offset) & ~(alignment - 1);
        try {
            if (!info.FileIdentity || info.FileIdentityLength != sizeof(UInt)) throw std::runtime_error("Invalid App0 file identity");
            UInt number = 0;
            std::memcpy(&number, info.FileIdentity, sizeof(number));
            archive::Entry entry;
            {
                std::lock_guard lock(mutex_);
                if (number >= entries_.size()) throw std::runtime_error("Unknown App0 file identity");
                entry = entries_[static_cast<std::size_t>(number)];
            }
            std::vector<Byte> buffer(static_cast<std::size_t>(std::min(end - current, transferSize)));
            while (current < end) {
                const auto count = static_cast<std::size_t>(std::min(end - current, transferSize));
                {
                    std::lock_guard lock(mutex_);
                    image_.read(entry, current, std::span(buffer).first(count));
                }
                check(transfer(operation, current, count, buffer.data(), 0), "Transfer archive bytes");
                current += count;
            }
        } catch (const CloudError& error) {
            if (!closing_ && error.code != canceled) reportFailure(operation, current, end, error);
        } catch (const std::exception& error) {
            reportFailure(operation, current, end, error);
        }
    }

    static HRESULT transfer(const CF_OPERATION_INFO& operation, UInt offset, UInt length, const void* data, NTSTATUS status) {
        CF_OPERATION_PARAMETERS parameter{};
        parameter.ParamSize = offsetof(CF_OPERATION_PARAMETERS, TransferData) + sizeof(parameter.TransferData);
        parameter.TransferData.CompletionStatus = status;
        parameter.TransferData.Buffer = data;
        parameter.TransferData.Offset.QuadPart = static_cast<LONGLONG>(offset);
        parameter.TransferData.Length.QuadPart = static_cast<LONGLONG>(length);
        return CfExecute(&operation, &parameter);
    }

    static void reportFailure(const CF_OPERATION_INFO& operation, UInt offset, UInt end, const std::exception& error) {
        std::cerr << "App0 read failed at byte " << offset << ": " << error.what() << '\n';
        transfer(operation, offset, end - offset, nullptr, cloudFailure);
    }

    void copyOverlay(const fs::path& overlay) {
        const auto source = fs::canonical(overlay);
        if (!fs::is_directory(source)) throw std::runtime_error("Runtime overlay is not a directory");
        std::vector<fs::path> files = {source / L"sce_sys/param.json"};
        for (const auto* moduleDirectory : {L"sce_module", L"sce_modules", L"prx"}) {
            if (!fs::is_directory(source / moduleDirectory)) continue;
            for (const auto& item : fs::directory_iterator(source / moduleDirectory)) {
                auto name = item.path().filename().native();
                if (name.size() >= 10 && equalWindows(std::wstring_view(name).substr(name.size() - 10), L".guest.prx")) {
                    files.push_back(item.path());
                }
            }
        }
        for (const auto& file : files) {
            if (!fs::is_regular_file(file)) continue;
            const auto checked = fs::canonical(file).lexically_relative(source);
            if (checked.empty() || *checked.begin() == L"..") throw std::runtime_error("A runtime overlay file points outside its source");
            const auto destination = root_ / file.lexically_relative(source);
            if (fs::exists(destination)) continue;
            fs::create_directories(destination.parent_path());
            fs::copy_file(file, destination);
        }
    }

    void copyMetadata() {
        const auto destination = root_ / L"sce_sys/param.json";
        if (fs::exists(destination)) return;
        std::lock_guard lock(mutex_);
        const auto original = image_.find("dump/sce_sys/pfs-version.dat");
        const auto prepared = image_.find("runtime/app0/sce_sys/pfs-version.dat");
        const auto metadata = image_.find("runtime/app0/sce_sys/param.json");
        if (!original || !prepared || !metadata || original->directory || prepared->directory || metadata->directory ||
            !original->size || original->size != prepared->size || original->size > 256 || !metadata->size || metadata->size > 1024 * 1024) return;
        std::vector<Byte> originalBytes(static_cast<std::size_t>(original->size));
        std::vector<Byte> preparedBytes(originalBytes.size());
        image_.read(*original, 0, originalBytes);
        image_.read(*prepared, 0, preparedBytes);
        if (originalBytes != preparedBytes) return;
        std::vector<Byte> payload(static_cast<std::size_t>(metadata->size));
        image_.read(*metadata, 0, payload);
        const std::string_view text(reinterpret_cast<const char*>(payload.data()), payload.size());
        if (text.find("\"titleId\"") == std::string_view::npos || text.find("\"contentVersion\"") == std::string_view::npos) return;
        std::ofstream output(destination, std::ios::binary);
        if (!output.write(text.data(), static_cast<std::streamsize>(text.size()))) throw std::runtime_error("Could not stage App0 metadata");
    }

    archive::Btrfs image_;
    fs::path root_;
    BY_HANDLE_FILE_INFORMATION identity_{};
    std::vector<archive::Entry> entries_;
    std::mutex mutex_;
    CF_CONNECTION_KEY connection_{};
    bool owned_ = false;
    bool registered_ = false;
    bool connected_ = false;
    std::atomic<bool> closing_ = false;
};

}

int launcher::runArchive(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::cerr << "Usage: anykyty-agent archive ARCHIVE TARGET [--overlay PATH] [--member NAME] [--content PATH]\n";
        return 2;
    }
    try {
        std::string member(defaultMember);
        std::string content(defaultContent);
        fs::path overlay;
        for (int index = 3; index < argc; ++index) {
            const auto option = std::wstring_view(argv[index]);
            if (++index >= argc) throw std::runtime_error("Archive option requires a value");
            if (option == L"--member") member = utf8(argv[index]);
            else if (option == L"--content") content = utf8(argv[index]);
            else if (option == L"--overlay") overlay = argv[index];
            else throw std::runtime_error("Unknown archive option: " + utf8(option));
        }
        Projection projection(argv[1], member, argv[2]);
        projection.start(content, overlay, member == defaultMember && content == defaultContent);
        std::cout << "READY " << utf8(projection.root().native()) << '\n' << std::flush;
        for (std::string line; std::getline(std::cin, line);) {
            if (line == "stop" || line == "stop\r") break;
        }
        projection.close();
    } catch (const std::exception& error) {
        std::cerr << "Archive projection failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
