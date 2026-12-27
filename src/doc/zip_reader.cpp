#include "doc/zip_reader.hpp"

#include <zlib.h>

#include <cstring>
#include <fstream>
#include <sstream>

namespace tome::doc {
namespace {

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool inflate_raw(const uint8_t* src, std::size_t src_len, std::size_t expected_len, std::string& out) {
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;

    zs.next_in = const_cast<Bytef*>(src);
    zs.avail_in = static_cast<uInt>(src_len);

    out.clear();
    if (expected_len > 0 && expected_len < (64u * 1024u * 1024u)) {
        out.reserve(expected_len);
    }

    char buf[16384];
    int ret = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&zs);
            return false;
        }
        std::size_t produced = sizeof(buf) - zs.avail_out;
        out.append(buf, produced);
    } while (ret != Z_STREAM_END);

    inflateEnd(&zs);
    return true;
}

}  // namespace

std::string ZipReader::normalize_path(const std::string& path) {
    std::vector<std::string> parts;
    std::string cur;
    for (std::size_t i = 0; i <= path.size(); ++i) {
        char c = (i < path.size()) ? path[i] : '/';
        if (c == '\\') c = '/';
        if (c == '/') {
            if (!cur.empty() && cur != ".") {
                if (cur == "..") {
                    if (!parts.empty()) parts.pop_back();
                } else {
                    parts.push_back(cur);
                }
            }
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    std::string result;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) result.push_back('/');
        result += parts[i];
    }
    return result;
}

bool ZipReader::open_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    auto size = in.tellg();
    if (size < 22) return false;
    archive_.resize(static_cast<std::size_t>(size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(archive_.data()), size);
    return parse();
}

bool ZipReader::open_memory(const uint8_t* data, std::size_t size) {
    if (!data || size < 22) return false;
    archive_.assign(data, data + size);
    return parse();
}

bool ZipReader::parse() {
    entries_.clear();
    const std::size_t n = archive_.size();
    const uint8_t* buf = archive_.data();

    // Locate End of Central Directory (EOCD) signature 0x06054b50
    std::size_t eocd_pos = n;
    std::size_t search_start = (n > 65557) ? (n - 65557) : 0;
    for (std::size_t i = n - 22 + 1; i-- > search_start;) {
        if (buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 0x05 && buf[i + 3] == 0x06) {
            eocd_pos = i;
            break;
        }
    }
    if (eocd_pos >= n) return false;

    uint16_t total_entries = rd16(buf + eocd_pos + 10);
    uint32_t cd_size = rd32(buf + eocd_pos + 12);
    uint32_t cd_offset = rd32(buf + eocd_pos + 16);

    if (static_cast<std::size_t>(cd_offset) + cd_size > n) return false;

    std::size_t pos = cd_offset;
    for (uint16_t i = 0; i < total_entries; ++i) {
        if (pos + 46 > n) return false;
        if (rd32(buf + pos) != 0x02014b50u) return false;

        Entry e;
        e.method = rd16(buf + pos + 10);
        e.comp_size = rd32(buf + pos + 20);
        e.uncomp_size = rd32(buf + pos + 24);
        uint16_t name_len = rd16(buf + pos + 28);
        uint16_t extra_len = rd16(buf + pos + 30);
        uint16_t comment_len = rd16(buf + pos + 32);
        e.local_header_offset = rd32(buf + pos + 42);

        if (pos + 46 + name_len > n) return false;
        std::string name(reinterpret_cast<const char*>(buf + pos + 46), name_len);
        std::string norm = normalize_path(name);
        if (!norm.empty()) {
            entries_[norm] = e;
        }

        pos += 46 + name_len + extra_len + comment_len;
    }

    return true;
}

bool ZipReader::has_entry(const std::string& path) const {
    return entries_.find(normalize_path(path)) != entries_.end();
}

std::vector<std::string> ZipReader::entries() const {
    std::vector<std::string> names;
    names.reserve(entries_.size());
    for (const auto& kv : entries_) names.push_back(kv.first);
    return names;
}

bool ZipReader::read_entry(const std::string& path, std::string& out) const {
    auto it = entries_.find(normalize_path(path));
    if (it == entries_.end()) return false;
    const Entry& e = it->second;

    const std::size_t n = archive_.size();
    const uint8_t* buf = archive_.data();
    std::size_t lo = e.local_header_offset;
    if (lo + 30 > n || rd32(buf + lo) != 0x04034b50u) return false;

    uint16_t name_len = rd16(buf + lo + 26);
    uint16_t extra_len = rd16(buf + lo + 28);
    std::size_t data_off = lo + 30 + name_len + extra_len;
    if (data_off + e.comp_size > n) return false;

    if (e.method == 0) {
        out.assign(reinterpret_cast<const char*>(buf + data_off), e.comp_size);
        return true;
    }
    if (e.method == 8) {
        return inflate_raw(buf + data_off, e.comp_size, e.uncomp_size, out);
    }
    return false;
}

}  // namespace tome::doc
