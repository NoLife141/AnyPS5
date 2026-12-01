#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace archive {

struct Entry {
    std::uint64_t tree = 0;
    std::uint64_t inode = 0;
    std::uint64_t size = 0;
    std::string name;
    bool directory = false;
};

class Btrfs {
public:
    Btrfs(const std::filesystem::path& tar, std::string_view member);
    ~Btrfs();
    Btrfs(const Btrfs&) = delete;
    Btrfs& operator=(const Btrfs&) = delete;

    std::optional<Entry> find(std::string_view path);
    std::vector<Entry> list(const Entry& directory);
    void read(const Entry& file, std::uint64_t offset, std::span<unsigned char> data);

private:
    class Reader;
    std::unique_ptr<Reader> reader_;
};

}
