#pragma once

#include "hal/power_wifi.hpp"

#include <string>
#include <vector>

namespace tome::net {

struct OpdsLink {
    std::string rel;
    std::string href;
    std::string type;
};

struct OpdsEntry {
    std::string id;
    std::string title;
    std::string author;
    std::string summary;
    std::vector<OpdsLink> links;

    std::string preferred_download_url(std::string* out_ext = nullptr) const;
    std::string navigation_url() const;
};

struct OpdsFeed {
    std::string title;
    std::string search_url;
    std::string next_page_url;
    std::vector<OpdsEntry> entries;
};

struct OpdsCredentials {
    std::string username;
    std::string password;
};

class OpdsClient {
public:
    explicit OpdsClient(hal::PowerWifiHAL& wifi);

    bool fetch_feed(const std::string& url, OpdsFeed& out,
                    const OpdsCredentials& creds = {}, std::string* error_out = nullptr) const;

    bool search_feed(const std::string& search_template_url, const std::string& query,
                     OpdsFeed& out, const OpdsCredentials& creds = {},
                     std::string* error_out = nullptr) const;

    bool download_entry(const OpdsEntry& entry, const std::string& dest_dir,
                        std::string& out_saved_path, const OpdsCredentials& creds = {},
                        std::string* error_out = nullptr) const;

    // Pure helpers (easily unit-tested offline).
    static bool parse_feed(const std::string& xml, const std::string& base_url, OpdsFeed& out);
    static std::string parse_opensearch_template(const std::string& xml);
    static std::string expand_search_url(const std::string& tmpl, const std::string& query);
    static std::string resolve_url(const std::string& base_url, const std::string& href);
    static std::string sanitize_filename(const std::string& title, const std::string& ext);

private:
    bool http_get_to_string(const std::string& url, const OpdsCredentials& creds,
                            std::string& out, std::string* error_out) const;
    bool http_download_file(const std::string& url, const OpdsCredentials& creds,
                            const std::string& dest_path, std::string* error_out) const;

    hal::PowerWifiHAL& wifi_;
};

}  // namespace tome::net
