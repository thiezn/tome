#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace tome::library {

struct KoreaderMetadata {
    bool found = false;
    float percent_finished = 0.0f;
    bool has_percent = false;
    int last_page = 0;      // 1-indexed page number (PDF / fixed layout)
    int doc_pages = 0;
    int doc_fragment = 0;   // 1-indexed from last_xpointer DocFragment[N]
    bool finished = false;
    int64_t mtime = 0;
};

inline std::string find_koreader_metadata_path(const std::string& book_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p(book_path);
    fs::path sdr_dir = p.parent_path() / (p.stem().string() + ".sdr");
    if (!fs::exists(sdr_dir, ec) || !fs::is_directory(sdr_dir, ec)) {
        return "";
    }

    std::string ext = p.extension().string();
    if (!ext.empty() && ext[0] == '.') {
        ext.erase(0, 1);
    }

    if (!ext.empty()) {
        fs::path exact = sdr_dir / ("metadata." + ext + ".lua");
        if (fs::exists(exact, ec) && fs::is_regular_file(exact, ec)) {
            return exact.string();
        }
        std::string ext_low = ext;
        std::transform(ext_low.begin(), ext_low.end(), ext_low.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext_low != ext) {
            fs::path lower = sdr_dir / ("metadata." + ext_low + ".lua");
            if (fs::exists(lower, ec) && fs::is_regular_file(lower, ec)) {
                return lower.string();
            }
        }
    }

    // Fallback: any regular metadata.*.lua file (excluding *.old)
    for (const auto& entry : fs::directory_iterator(sdr_dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        std::string name = entry.path().filename().string();
        if (name.rfind("metadata.", 0) == 0 && name.size() > 13 &&
            name.compare(name.size() - 4, 4, ".lua") == 0) {
            return entry.path().string();
        }
    }
    return "";
}

inline KoreaderMetadata parse_koreader_metadata_text(const std::string& text) {
    KoreaderMetadata out;
    if (text.empty()) return out;

    auto extract_number = [](const std::string& line, const std::string& key,
                             double& val) -> bool {
        auto pos = line.find(key);
        if (pos == std::string::npos) return false;
        pos = line.find('=', pos + key.size());
        if (pos == std::string::npos) return false;
        ++pos;
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
        char* end = nullptr;
        val = std::strtod(line.c_str() + pos, &end);
        return end != line.c_str() + pos;
    };

    auto extract_quoted = [](const std::string& line, const std::string& key,
                             std::string& val) -> bool {
        auto pos = line.find(key);
        if (pos == std::string::npos) return false;
        pos = line.find('=', pos + key.size());
        if (pos == std::string::npos) return false;
        auto q1 = line.find('"', pos + 1);
        if (q1 == std::string::npos) return false;
        auto q2 = line.find('"', q1 + 1);
        if (q2 == std::string::npos) return false;
        val = line.substr(q1 + 1, q2 - q1 - 1);
        return true;
    };

    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        double num = 0.0;
        if (extract_number(line, "[\"percent_finished\"]", num)) {
            out.percent_finished = std::clamp(static_cast<float>(num), 0.0f, 1.0f);
            out.has_percent = true;
            continue;
        }
        if (extract_number(line, "[\"last_page\"]", num)) {
            int pg = static_cast<int>(num);
            if (pg > 0) out.last_page = pg;
            continue;
        }
        if (extract_number(line, "[\"doc_pages\"]", num)) {
            int dp = static_cast<int>(num);
            if (dp > 0) out.doc_pages = dp;
            continue;
        }

        std::string str_val;
        if (extract_quoted(line, "[\"last_xpointer\"]", str_val)) {
            auto fpos = str_val.find("DocFragment[");
            if (fpos != std::string::npos) {
                fpos += 12;
                char* end = nullptr;
                long frag = std::strtol(str_val.c_str() + fpos, &end, 10);
                if (end != str_val.c_str() + fpos && frag > 0) {
                    out.doc_fragment = static_cast<int>(frag);
                }
            }
            continue;
        }
        if (extract_quoted(line, "[\"status\"]", str_val)) {
            if (str_val == "complete") {
                out.finished = true;
            }
            continue;
        }
    }

    if (out.has_percent && out.percent_finished >= 0.995f) {
        out.finished = true;
    }
    out.found = (out.has_percent || out.last_page > 0 || out.doc_fragment > 0 || out.finished);
    return out;
}

inline KoreaderMetadata load_koreader_metadata(const std::string& book_path) {
    KoreaderMetadata out;
    std::string meta_path = find_koreader_metadata_path(book_path);
    if (meta_path.empty()) return out;

    std::ifstream in(meta_path);
    if (!in) return out;
    std::ostringstream buf;
    buf << in.rdbuf();
    out = parse_koreader_metadata_text(buf.str());
    if (out.found) {
        std::error_code ec;
        auto wt = std::filesystem::last_write_time(meta_path, ec);
        if (!ec) {
            out.mtime = std::chrono::duration_cast<std::chrono::seconds>(
                            wt.time_since_epoch())
                            .count();
        }
    }
    return out;
}

}  // namespace tome::library
