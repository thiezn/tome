#include "net/opds_client.hpp"

#include <curl/curl.h>
#include <expat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace tome::net {
namespace {

std::string local_name(const XML_Char* name) {
    const char* colon = std::strrchr(name, ':');
    return colon ? std::string(colon + 1) : std::string(name);
}

std::string url_encode(const std::string& s) {
    std::ostringstream out;
    out << std::uppercase << std::hex;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out << static_cast<char>(c);
        } else {
            out << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
    }
    return out.str();
}

size_t write_string_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

size_t write_stream_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::ofstream*>(userdata);
    out->write(ptr, static_cast<std::streamsize>(size * nmemb));
    return out->good() ? size * nmemb : 0;
}

struct FeedCtx {
    OpdsFeed feed;
    std::string base_url;
    bool in_entry = false;
    bool in_author = false;
    std::string current_tag;
    std::string text_buf;
    OpdsEntry cur_entry;
};

void XMLCALL feed_start(void* user, const XML_Char* name, const XML_Char** attrs) {
    auto* ctx = static_cast<FeedCtx*>(user);
    std::string ln = local_name(name);
    ctx->current_tag = ln;
    ctx->text_buf.clear();

    if (ln == "entry") {
        ctx->in_entry = true;
        ctx->cur_entry = {};
    } else if (ln == "author") {
        ctx->in_author = true;
    } else if (ln == "link") {
        OpdsLink lk;
        for (int i = 0; attrs[i]; i += 2) {
            if (std::strcmp(attrs[i], "rel") == 0) lk.rel = attrs[i + 1];
            else if (std::strcmp(attrs[i], "href") == 0) lk.href = attrs[i + 1];
            else if (std::strcmp(attrs[i], "type") == 0) lk.type = attrs[i + 1];
        }
        lk.href = OpdsClient::resolve_url(ctx->base_url, lk.href);
        if (ctx->in_entry) {
            ctx->cur_entry.links.push_back(std::move(lk));
        } else {
            if (lk.rel == "search" && ctx->feed.search_url.empty()) {
                ctx->feed.search_url = lk.href;
            } else if (lk.rel == "next" && ctx->feed.next_page_url.empty()) {
                ctx->feed.next_page_url = lk.href;
            }
        }
    }
}

void XMLCALL feed_char(void* user, const XML_Char* s, int len) {
    auto* ctx = static_cast<FeedCtx*>(user);
    ctx->text_buf.append(s, static_cast<std::size_t>(len));
}

void XMLCALL feed_end(void* user, const XML_Char* name) {
    auto* ctx = static_cast<FeedCtx*>(user);
    std::string ln = local_name(name);
    if (ln == "entry") {
        if (!ctx->cur_entry.title.empty()) {
            ctx->feed.entries.push_back(std::move(ctx->cur_entry));
        }
        ctx->in_entry = false;
    } else if (ln == "author") {
        ctx->in_author = false;
    } else if (ln == "title") {
        if (ctx->in_entry) {
            ctx->cur_entry.title = ctx->text_buf;
        } else if (ctx->feed.title.empty()) {
            ctx->feed.title = ctx->text_buf;
        }
    } else if (ln == "id" && ctx->in_entry) {
        ctx->cur_entry.id = ctx->text_buf;
    } else if (ln == "name" && ctx->in_entry && ctx->in_author && ctx->cur_entry.author.empty()) {
        ctx->cur_entry.author = ctx->text_buf;
    } else if ((ln == "summary" || ln == "content") && ctx->in_entry &&
               ctx->cur_entry.summary.empty()) {
        ctx->cur_entry.summary = ctx->text_buf;
    }
    ctx->text_buf.clear();
    ctx->current_tag.clear();
}

struct OpenSearchCtx {
    std::string tmpl;
};

void XMLCALL os_start(void* user, const XML_Char* name, const XML_Char** attrs) {
    auto* ctx = static_cast<OpenSearchCtx*>(user);
    if (local_name(name) == "Url" && ctx->tmpl.empty()) {
        std::string type;
        std::string tmpl;
        for (int i = 0; attrs[i]; i += 2) {
            if (std::strcmp(attrs[i], "type") == 0) type = attrs[i + 1];
            else if (std::strcmp(attrs[i], "template") == 0) tmpl = attrs[i + 1];
        }
        if (!tmpl.empty() &&
            (type.find("atom+xml") != std::string::npos || type.empty())) {
            ctx->tmpl = tmpl;
        }
    }
}

}  // namespace

std::string OpdsEntry::preferred_download_url(std::string* out_ext) const {
    auto is_acq = [](const OpdsLink& l) {
        return l.rel.find("http://opds-spec.org/acquisition") == 0;
    };
    for (const auto& l : links) {
        if (is_acq(l) && l.type.find("epub") != std::string::npos) {
            if (out_ext) *out_ext = "epub";
            return l.href;
        }
    }
    for (const auto& l : links) {
        if (is_acq(l) && l.type.find("pdf") != std::string::npos) {
            if (out_ext) *out_ext = "pdf";
            return l.href;
        }
    }
    for (const auto& l : links) {
        if (is_acq(l) && l.type.find("text/plain") != std::string::npos) {
            if (out_ext) *out_ext = "txt";
            return l.href;
        }
    }
    for (const auto& l : links) {
        if (is_acq(l)) {
            if (out_ext) *out_ext = "epub";
            return l.href;
        }
    }
    return "";
}

std::string OpdsEntry::navigation_url() const {
    for (const auto& l : links) {
        if (l.rel == "subsection" || l.type.find("kind=navigation") != std::string::npos ||
            l.type.find("kind=acquisition") != std::string::npos) {
            return l.href;
        }
    }
    return "";
}

OpdsClient::OpdsClient(hal::PowerWifiHAL& wifi) : wifi_(wifi) {}

std::string OpdsClient::resolve_url(const std::string& base_url, const std::string& href) {
    if (href.empty()) return "";
    if (href.find("://") != std::string::npos) return href;
    if (base_url.empty()) return href;

    auto scheme_end = base_url.find("://");
    if (scheme_end == std::string::npos) return href;
    auto path_start = base_url.find('/', scheme_end + 3);
    std::string origin = (path_start == std::string::npos) ? base_url : base_url.substr(0, path_start);

    if (href.front() == '/') {
        return origin + href;
    }
    auto last_slash = base_url.find_last_of('/');
    if (last_slash == std::string::npos || last_slash < scheme_end + 3) {
        return origin + "/" + href;
    }
    return base_url.substr(0, last_slash + 1) + href;
}

std::string OpdsClient::expand_search_url(const std::string& tmpl, const std::string& query) {
    std::string encoded = url_encode(query);
    std::string result = tmpl;
    const std::string token = "{searchTerms}";
    auto pos = result.find(token);
    if (pos != std::string::npos) {
        result.replace(pos, token.size(), encoded);
        return result;
    }
    result += (result.find('?') == std::string::npos) ? "?q=" : "&q=";
    result += encoded;
    return result;
}

std::string OpdsClient::sanitize_filename(const std::string& title, const std::string& ext) {
    std::string clean;
    clean.reserve(title.size() + 8);
    for (unsigned char c : title) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            clean.push_back(static_cast<char>(c));
        } else if (c == ' ' && (clean.empty() || clean.back() != '_')) {
            clean.push_back('_');
        }
        if (clean.size() >= 80) break;
    }
    while (!clean.empty() && clean.back() == '_') clean.pop_back();
    if (clean.empty()) clean = "book";
    std::string e = ext.empty() ? "epub" : ext;
    return clean + "." + e;
}

bool OpdsClient::parse_feed(const std::string& xml, const std::string& base_url, OpdsFeed& out) {
    out = {};
    FeedCtx ctx;
    ctx.base_url = base_url;

    XML_Parser p = XML_ParserCreate(nullptr);
    if (!p) return false;
    XML_SetUserData(p, &ctx);
    XML_SetElementHandler(p, feed_start, feed_end);
    XML_SetCharacterDataHandler(p, feed_char);

    XML_Status st = XML_Parse(p, xml.data(), static_cast<int>(xml.size()), XML_TRUE);
    XML_ParserFree(p);
    if (st != XML_STATUS_OK) return false;

    out = std::move(ctx.feed);
    return true;
}

std::string OpdsClient::parse_opensearch_template(const std::string& xml) {
    OpenSearchCtx ctx;
    XML_Parser p = XML_ParserCreate(nullptr);
    if (!p) return "";
    XML_SetUserData(p, &ctx);
    XML_SetElementHandler(p, os_start, nullptr);
    XML_Parse(p, xml.data(), static_cast<int>(xml.size()), XML_TRUE);
    XML_ParserFree(p);
    return ctx.tmpl;
}

bool OpdsClient::http_get_to_string(const std::string& url, const OpdsCredentials& creds,
                                    std::string& out, std::string* error_out) const {
    CURL* curl = curl_easy_init();
    if (!curl) {
        if (error_out) *error_out = "curl_easy_init failed";
        return false;
    }

    out.clear();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "Tome-EInk-Reader/0.1 (OPDS 1.2)");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);

    if (!creds.username.empty()) {
        curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
        curl_easy_setopt(curl, CURLOPT_USERNAME, creds.username.c_str());
        curl_easy_setopt(curl, CURLOPT_PASSWORD, creds.password.c_str());
    }

    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        if (error_out) *error_out = curl_easy_strerror(rc);
        return false;
    }
    if (url.rfind("http", 0) == 0 && http_code >= 400) {
        if (error_out) *error_out = "HTTP error " + std::to_string(http_code);
        return false;
    }
    return true;
}

bool OpdsClient::http_download_file(const std::string& url, const OpdsCredentials& creds,
                                    const std::string& dest_path, std::string* error_out) const {
    std::string part_path = dest_path + ".part";
    std::ofstream ofs(part_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (error_out) *error_out = "Cannot create temp file: " + part_path;
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        ofs.close();
        std::remove(part_path.c_str());
        if (error_out) *error_out = "curl_easy_init failed";
        return false;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "Tome-EInk-Reader/0.1 (OPDS 1.2)");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_stream_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ofs);

    if (!creds.username.empty()) {
        curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
        curl_easy_setopt(curl, CURLOPT_USERNAME, creds.username.c_str());
        curl_easy_setopt(curl, CURLOPT_PASSWORD, creds.password.c_str());
    }

    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);
    ofs.close();

    if (rc != CURLE_OK || (url.rfind("http", 0) == 0 && http_code >= 400)) {
        std::remove(part_path.c_str());
        if (error_out) {
            *error_out = (rc != CURLE_OK) ? curl_easy_strerror(rc)
                                          : ("HTTP error " + std::to_string(http_code));
        }
        return false;
    }

    std::error_code ec;
    std::filesystem::rename(part_path, dest_path, ec);
    if (ec) {
        std::remove(part_path.c_str());
        if (error_out) *error_out = "Atomic rename failed: " + ec.message();
        return false;
    }
    return true;
}

bool OpdsClient::fetch_feed(const std::string& url, OpdsFeed& out,
                            const OpdsCredentials& creds, std::string* error_out) const {
    hal::WifiGuard guard(wifi_);
    if (!guard.active) {
        if (error_out) *error_out = "Unable to enable Wi-Fi";
        return false;
    }

    std::string xml;
    if (!http_get_to_string(url, creds, xml, error_out)) return false;
    if (!parse_feed(xml, url, out)) {
        if (error_out) *error_out = "Invalid OPDS Atom XML feed";
        return false;
    }
    return true;
}

bool OpdsClient::search_feed(const std::string& search_template_url, const std::string& query,
                             OpdsFeed& out, const OpdsCredentials& creds,
                             std::string* error_out) const {
    hal::WifiGuard guard(wifi_);
    if (!guard.active) {
        if (error_out) *error_out = "Unable to enable Wi-Fi";
        return false;
    }

    std::string tmpl = search_template_url;
    if (tmpl.find("{searchTerms}") == std::string::npos) {
        std::string os_xml;
        if (http_get_to_string(tmpl, creds, os_xml, error_out)) {
            std::string extracted = parse_opensearch_template(os_xml);
            if (!extracted.empty()) tmpl = resolve_url(tmpl, extracted);
        }
    }

    std::string url = expand_search_url(tmpl, query);
    std::string xml;
    if (!http_get_to_string(url, creds, xml, error_out)) return false;
    if (!parse_feed(xml, url, out)) {
        if (error_out) *error_out = "Invalid OPDS search response";
        return false;
    }
    return true;
}

bool OpdsClient::download_entry(const OpdsEntry& entry, const std::string& dest_dir,
                                std::string& out_saved_path, const OpdsCredentials& creds,
                                std::string* error_out) const {
    std::string ext;
    std::string dl_url = entry.preferred_download_url(&ext);
    if (dl_url.empty()) {
        if (error_out) *error_out = "No acquisition link in OPDS entry";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(dest_dir, ec);
    std::string fname = sanitize_filename(entry.title, ext);
    std::string target = (std::filesystem::path(dest_dir) / fname).string();

    hal::WifiGuard guard(wifi_);
    if (!guard.active) {
        if (error_out) *error_out = "Unable to enable Wi-Fi";
        return false;
    }

    if (!http_download_file(dl_url, creds, target, error_out)) return false;
    out_saved_path = target;
    return true;
}

}  // namespace tome::net
