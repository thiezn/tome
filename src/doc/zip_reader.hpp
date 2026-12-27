#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace tome::doc {

class ZipReader {
public:
    bool open_file(const std::string& path);
    bool open_memory(const uint8_t* data, std::size_t size);

    bool has_entry(const std::string& path) const;
    bool read_entry(const std::string& path, std::string& out) const;
    std::vector<std::string> entries() const;

    static std::string normalize_path(const std::string& path);

private:
    struct Entry {
        uint16_t method = 0;
        uint32_t comp_size = 0;
        uint32_t uncomp_size = 0;
        uint32_t local_header_offset = 0;
    };

    bool parse();

    std::vector<uint8_t> archive_;
    std::unordered_map<std::string, Entry> entries_;
};

}  // namespace tome::doc
