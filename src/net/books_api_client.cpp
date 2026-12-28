#include "net/books_api_client.hpp"

#include "net/json_lite.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace tome::net {
namespace {

constexpr int kMaxRedirects = 5;

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

int64_t steady_now_ms() {
    using namespace std::chrono;
    return static_cast<int64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

int64_t unix_now_sec() {
    using namespace std::chrono;
    return static_cast<int64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

bool is_redirect_code(int code) {
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

bool is_cookie_attribute(const std::string& lower_name) {
    static const std::array<const char*, 10> kAttrs = {
        "expires", "max-age", "domain", "path", "secure",
        "httponly", "samesite", "partitioned", "priority", "version"
    };
    for (const char* a : kAttrs) {
        if (lower_name == a) return true;
    }
    return false;
}

std::string format_session_cookie(const std::string& user_id, const std::string& user_key) {
    if (user_id.empty() || user_key.empty()) return "";
    return "remix_userid=" + user_id + "; remix_userkey=" + user_key;
}

std::string extract_error_from_json_body(const std::string& body) {
    if (body.empty()) return "";
    JsonValue doc;
    if (!JsonValue::parse(body, doc) || !doc.is_object()) return "";
    const auto& err = doc.get("error");
    if (err.is_object()) {
        std::string msg = err.get("message").as_string();
        if (!msg.empty()) return msg;
    } else if (!err.is_null()) {
        std::string msg = err.as_string();
        if (!msg.empty()) return msg;
    }
    std::string msg = doc.get("message").as_string();
    if (!msg.empty()) return msg;
    const auto& errors = doc.get("errors");
    if (errors.is_array() && errors.size() > 0) {
        const auto& first = errors.at(0);
        if (first.is_object()) return first.get("message").as_string();
        if (first.is_string()) return first.as_string();
    }
    return "";
}

ApiBook transform_book(const JsonValue& b) {
    ApiBook out;
    out.id = b.get("id").as_string();
    out.hash = b.get("hash").as_string();
    out.title = trim(b.get("title").as_string("Unknown Title"));
    if (out.title.empty()) out.title = "Unknown Title";
    out.author = BooksApiClient::clean_author_name(b.get("author").as_string("Unknown Author"));
    out.year = b.get("year").as_string();
    out.extension = b.get("extension").as_string();
    out.filesize = b.get("filesize").as_int64(0);
    out.filesize_str = b.get("filesizeString").as_string();
    if (out.filesize_str.empty() && out.filesize > 0) {
        double mb = static_cast<double>(out.filesize) / (1024.0 * 1024.0);
        std::ostringstream oss;
        if (mb >= 1.0) {
            oss << std::fixed << std::setprecision(1) << mb << " MB";
        } else {
            oss << (out.filesize / 1024) << " KB";
        }
        out.filesize_str = oss.str();
    }
    out.language = b.get("language").as_string();
    out.rating = b.get("interestScore").as_string();
    out.href = b.get("href").as_string();
    std::string dl = b.get("dl").as_string();
    if (dl == "exactEnd") {
        out.needs_detail_fetch = true;
    } else {
        out.download_path = dl;
    }
    out.cover_url = BooksApiClient::usable_cover_url(b.get("cover").as_string());
    out.description = b.get("description").as_string();
    out.publisher = b.get("publisher").as_string();
    out.series = b.get("series").as_string();
    out.pages = b.get("pages").as_string();
    out.identifier = b.get("identifier").as_string();
    out.content_type = b.get("content_type").as_string();
    out.date_download = b.get("date_download").as_string();
    out.date_saved = b.get("date_saved").as_string();
    return out;
}

std::vector<ApiBook> transform_book_list(const JsonValue& arr) {
    std::vector<ApiBook> out;
    if (!arr.is_array()) return out;
    out.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i) {
        const auto& item = arr.at(i);
        if (!item.is_object()) continue;
        ApiBook b = transform_book(item);
        if (!b.id.empty()) {
            out.push_back(std::move(b));
        }
    }
    return out;
}

std::string search_refused_text() {
    return "Books API refused the search. Please check your sign-in or server domain.";
}

std::string search_busy_text() {
    return "Books API is limiting searches right now (HTTP 429). Please try again later.";
}

std::string wrong_address_error(const std::string& url) {
    std::string host = BooksApiClient::extract_host(url);
    return std::string(BooksApiClient::kDnsErrorMarker) + " (" +
           (host.empty() ? url : host) + "). The server address may be wrong or unreachable.";
}

size_t curl_write_string_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

size_t curl_write_file_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ofs = static_cast<std::ofstream*>(userdata);
    ofs->write(ptr, static_cast<std::streamsize>(size * nmemb));
    return ofs->good() ? size * nmemb : 0;
}

size_t curl_header_cb(char* buffer, size_t size, size_t nitems, void* userdata) {
    std::size_t total = size * nitems;
    auto* headers = static_cast<std::vector<std::pair<std::string, std::string>>*>(userdata);
    std::string line(buffer, total);
    auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string key = to_lower(trim(line.substr(0, colon)));
        std::string val = trim(line.substr(colon + 1));
        if (!key.empty()) {
            headers->emplace_back(std::move(key), std::move(val));
        }
    }
    return total;
}

struct CurlProgressCtx {
    const ProgressCallback* cb = nullptr;
};

int curl_xfer_cb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<CurlProgressCtx*>(clientp);
    if (ctx && ctx->cb && *ctx->cb) {
        std::size_t now_b = dlnow > 0 ? static_cast<std::size_t>(dlnow) : 0;
        std::size_t tot_b = dltotal > 0 ? static_cast<std::size_t>(dltotal) : 0;
        (*ctx->cb)(now_b, tot_b);
    }
    return 0;
}

void remove_header(std::vector<std::pair<std::string, std::string>>& headers,
                   const std::string& lower_name) {
    headers.erase(std::remove_if(headers.begin(), headers.end(),
                                 [&](const auto& kv) { return to_lower(kv.first) == lower_name; }),
                  headers.end());
}

void set_header(std::vector<std::pair<std::string, std::string>>& headers,
                const std::string& name, const std::string& value) {
    std::string lname = to_lower(name);
    for (auto& kv : headers) {
        if (to_lower(kv.first) == lname) {
            kv.second = value;
            return;
        }
    }
    headers.emplace_back(name, value);
}

std::string find_header(const std::vector<std::pair<std::string, std::string>>& headers,
                        const std::string& lower_name) {
    for (const auto& kv : headers) {
        if (to_lower(kv.first) == lower_name) return kv.second;
    }
    return "";
}

bool host_matches_domain(const std::string& host, const std::string& own_host) {
    if (host.empty() || own_host.empty()) return false;
    std::string lh = "." + to_lower(host);
    std::string lo = "." + to_lower(own_host);
    if (lh.size() < lo.size()) return false;
    return lh.compare(lh.size() - lo.size(), lo.size(), lo) == 0;
}

}  // namespace

std::string HttpResponse::header(const std::string& lower_name) const {
    return find_header(headers, to_lower(lower_name));
}

CurlHttpTransport::CurlHttpTransport(hal::PowerWifiHAL* wifi) : wifi_(wifi) {}

CurlHttpTransport::~CurlHttpTransport() {
    std::lock_guard<std::mutex> lk(mu_);
    if (curl_) {
        curl_easy_cleanup(static_cast<CURL*>(curl_));
        curl_ = nullptr;
    }
}

void* CurlHttpTransport::ensure_handle() {
    if (!curl_) {
        curl_ = curl_easy_init();
    } else {
        curl_easy_reset(static_cast<CURL*>(curl_));
    }
    return curl_;
}

HttpResponse CurlHttpTransport::send(const HttpRequest& req) {
    HttpResponse resp;
    std::unique_ptr<hal::WifiGuard> guard;
    if (wifi_) {
        guard = std::make_unique<hal::WifiGuard>(*wifi_);
        if (!guard->active) {
            resp.transport_error = "Unable to enable Wi-Fi";
            return resp;
        }
    }

    auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lk(mu_);
    CURL* curl = static_cast<CURL*>(ensure_handle());
    if (!curl) {
        resp.transport_error = "curl_easy_init failed";
        return resp;
    }

    struct curl_slist* slist = nullptr;
    for (const auto& kv : req.headers) {
        std::string line = kv.first + ": " + kv.second;
        slist = curl_slist_append(slist, line.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(req.timeout_sec));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, static_cast<long>(req.connect_timeout_sec));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, slist);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp.headers);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    if (req.method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(req.body.size()));
    } else if (req.method != "GET") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, req.method.c_str());
    }

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    resp.status_code = static_cast<int>(code);
    resp.bytes_received = resp.body.size();
    curl_slist_free_all(slist);

    auto t1 = std::chrono::steady_clock::now();
    resp.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    if (rc != CURLE_OK) {
        resp.transport_error = curl_easy_strerror(rc);
    }
    return resp;
}

HttpResponse CurlHttpTransport::download_to_file(const HttpRequest& req,
                                                 const std::string& temp_path,
                                                 const ProgressCallback& progress_cb) {
    HttpResponse resp;
    std::unique_ptr<hal::WifiGuard> guard;
    if (wifi_) {
        guard = std::make_unique<hal::WifiGuard>(*wifi_);
        if (!guard->active) {
            resp.transport_error = "Unable to enable Wi-Fi";
            return resp;
        }
    }

    std::ofstream ofs(temp_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        resp.transport_error = "Failed to open temp file: " + temp_path;
        return resp;
    }

    auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lk(mu_);
    CURL* curl = static_cast<CURL*>(ensure_handle());
    if (!curl) {
        ofs.close();
        std::remove(temp_path.c_str());
        resp.transport_error = "curl_easy_init failed";
        return resp;
    }

    struct curl_slist* slist = nullptr;
    for (const auto& kv : req.headers) {
        std::string line = kv.first + ": " + kv.second;
        slist = curl_slist_append(slist, line.c_str());
    }

    CurlProgressCtx pctx{&progress_cb};
    curl_easy_setopt(curl, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(req.timeout_sec));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, static_cast<long>(req.connect_timeout_sec));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, slist);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_file_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ofs);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp.headers);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (progress_cb) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_xfer_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &pctx);
    }

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    resp.status_code = static_cast<int>(code);
    curl_slist_free_all(slist);
    ofs.flush();
    std::streamoff pos = ofs.tellp();
    ofs.close();

    resp.bytes_received = pos > 0 ? static_cast<std::size_t>(pos) : 0;
    auto t1 = std::chrono::steady_clock::now();
    resp.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    if (rc != CURLE_OK) {
        resp.transport_error = curl_easy_strerror(rc);
    }
    return resp;
}

// ---------------------------------------------------------------------------
// BooksApiClient
// ---------------------------------------------------------------------------

BooksApiClient::BooksApiClient(hal::PowerWifiHAL* wifi)
    : transport_(std::make_shared<CurlHttpTransport>(wifi)) {}

BooksApiClient::BooksApiClient(std::shared_ptr<HttpTransport> transport)
    : transport_(std::move(transport)) {}

void BooksApiClient::set_transport(std::shared_ptr<HttpTransport> transport) {
    if (!transport) return;
    std::lock_guard<std::mutex> lk(state_mu_);
    transport_ = std::move(transport);
}

void BooksApiClient::set_session(const ApiSession& session) {
    std::lock_guard<std::mutex> lk(state_mu_);
    bool domain_changed = normalize_base_url(session.base_url) != session_.base_url;
    bool user_changed = session.user_id != session_.user_id || session.user_key != session_.user_key;
    session_ = session;
    session_.base_url = normalize_base_url(session.base_url);
    if (domain_changed || user_changed) {
        cache_.clear();
    }
}

ApiSession BooksApiClient::session() const {
    std::lock_guard<std::mutex> lk(state_mu_);
    return session_;
}

void BooksApiClient::set_base_url(const std::string& domain_or_url) {
    std::lock_guard<std::mutex> lk(state_mu_);
    std::string norm = normalize_base_url(domain_or_url);
    if (norm != session_.base_url) {
        session_.base_url = norm;
        cache_.clear();
    }
}

std::string BooksApiClient::base_url() const {
    std::lock_guard<std::mutex> lk(state_mu_);
    return session_.base_url;
}

void BooksApiClient::set_credentials(const std::string& email, const std::string& password) {
    std::lock_guard<std::mutex> lk(state_mu_);
    session_.email = trim(email);
    session_.password = password;  // Preserve whitespace verbatim.
}

void BooksApiClient::set_auth_tokens(const std::string& user_id, const std::string& user_key) {
    std::lock_guard<std::mutex> lk(state_mu_);
    session_.user_id = user_id;
    session_.user_key = user_key;
    cache_.clear();
}

void BooksApiClient::clear_auth() {
    std::lock_guard<std::mutex> lk(state_mu_);
    session_.user_id.clear();
    session_.user_key.clear();
    cache_.clear();
}

void BooksApiClient::clear_cache() {
    std::lock_guard<std::mutex> lk(state_mu_);
    cache_.clear();
}

void BooksApiClient::set_cache_ttl_sec(int ttl_sec) {
    std::lock_guard<std::mutex> lk(state_mu_);
    cache_ttl_sec_ = std::max(0, ttl_sec);
}

// ---------------------------------------------------------------------------
// Static pure helpers
// ---------------------------------------------------------------------------

std::string BooksApiClient::normalize_base_url(const std::string& domain_or_url) {
    std::string s = trim(domain_or_url);
    if (s.empty()) return "";
    if (s.find("://") == std::string::npos) {
        s = "https://" + s;
    }
    while (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    return s;
}

std::string BooksApiClient::extract_scheme(const std::string& url) {
    auto pos = url.find("://");
    if (pos == std::string::npos) return "";
    return to_lower(url.substr(0, pos));
}

std::string BooksApiClient::extract_host(const std::string& url) {
    auto pos = url.find("://");
    std::size_t start = (pos == std::string::npos) ? 0 : pos + 3;
    std::size_t end = url.find_first_of("/?#", start);
    std::string auth = (end == std::string::npos) ? url.substr(start) : url.substr(start, end - start);
    auto at = auth.rfind('@');
    if (at != std::string::npos) auth = auth.substr(at + 1);
    if (!auth.empty() && auth.front() == '[') {
        auto rb = auth.find(']');
        return rb == std::string::npos ? auth : auth.substr(0, rb + 1);
    }
    auto colon = auth.find(':');
    return colon == std::string::npos ? auth : auth.substr(0, colon);
}

std::string BooksApiClient::extract_path(const std::string& url) {
    auto pos = url.find("://");
    std::size_t start = (pos == std::string::npos) ? 0 : pos + 3;
    std::size_t slash = url.find('/', start);
    if (slash == std::string::npos) return "/";
    std::size_t end = url.find_first_of("?#", slash);
    return end == std::string::npos ? url.substr(slash) : url.substr(slash, end - slash);
}

std::string BooksApiClient::build_origin_base(const std::string& url) {
    auto pos = url.find("://");
    if (pos == std::string::npos) return "";
    std::size_t slash = url.find_first_of("/?#", pos + 3);
    std::string origin = slash == std::string::npos ? url : url.substr(0, slash);
    while (!origin.empty() && origin.back() == '/') origin.pop_back();
    return origin;
}

std::string BooksApiClient::resolve_url(const std::string& base_url, const std::string& location) {
    if (location.empty()) return "";
    if (location.find("://") != std::string::npos) return location;
    if (base_url.empty()) return "";
    std::string origin = build_origin_base(base_url);
    if (origin.empty()) return "";
    if (location.size() >= 2 && location[0] == '/' && location[1] == '/') {
        return extract_scheme(base_url) + ":" + location;
    }
    if (location.front() == '/') {
        return origin + location;
    }
    std::string path = extract_path(base_url);
    auto last_slash = path.rfind('/');
    std::string dir = (last_slash == std::string::npos) ? "/" : path.substr(0, last_slash + 1);
    return origin + dir + location;
}

std::string BooksApiClient::url_encode(const std::string& s) {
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

std::string BooksApiClient::loggable_url(const std::string& url) {
    auto q = url.find_first_of("?#");
    return q == std::string::npos ? url : url.substr(0, q);
}

std::string BooksApiClient::sanitize_filename(const std::string& title, const std::string& ext) {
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
    std::string e = to_lower(trim(ext));
    if (e.empty()) e = "epub";
    return clean + "." + e;
}

std::string BooksApiClient::usable_cover_url(const std::string& cover) {
    if (cover.empty()) return "";
    if (cover.find("://") == std::string::npos) return "";
    if (extract_host(cover).empty()) return "";
    std::string path = extract_path(cover);
    if (path.find("//") != std::string::npos) return "";
    return cover;
}

std::string BooksApiClient::clean_author_name(const std::string& author) {
    std::string s = trim(author);
    if (s.empty()) return "Unknown Author";
    // Collapse repeated spaces and trim stray trailing commas.
    std::string out;
    out.reserve(s.size());
    bool prev_space = false;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!prev_space) out.push_back(' ');
            prev_space = true;
        } else {
            out.push_back(c);
            prev_space = false;
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == ',')) out.pop_back();
    return out.empty() ? "Unknown Author" : out;
}

bool BooksApiClient::is_credential_rejection(const std::string& err) {
    if (err.empty()) return false;
    return err.find("Incorrect email or password") != std::string::npos ||
           err.find("Please login") != std::string::npos ||
           err.find(kCredentialsRejectedMarker) != std::string::npos;
}

bool BooksApiClient::is_rate_limited(const std::string& err) {
    return err.find("Too many logins") != std::string::npos;
}

bool BooksApiClient::is_blocked_error(const std::string& err) {
    return err.find(kBotBlockedMarker) != std::string::npos;
}

bool BooksApiClient::is_auth_error(const std::string& err) {
    return err.find("Please login") != std::string::npos ||
           err.find("Incorrect email or password") != std::string::npos;
}

bool BooksApiClient::looks_like_bot_challenge(const std::string& body) {
    if (body.empty()) return false;
    std::size_t scan_len = std::min<std::size_t>(body.size(), 4096);
    std::string head = body.substr(0, scan_len);
    std::size_t first_non_ws = head.find_first_not_of(" \t\r\n");
    if (first_non_ws != std::string::npos) {
        char c = head[first_non_ws];
        if (c == '{' || c == '[') return false;
    }
    if (head.find('<') == std::string::npos) return false;
    static const std::array<const char*, 6> kMarkers = {
        "Verifying your browser",
        "DiamWall",
        "/cdn-cgi/mitigation/",
        "__cf_chl",
        "Just a moment",
        "Checking your browser",
    };
    for (const char* m : kMarkers) {
        if (head.find(m) != std::string::npos) return true;
    }
    return false;
}

std::vector<NamedOption> BooksApiClient::supported_extensions() {
    return {
        {"All", ""},
        {"EPUB", "EPUB"},
        {"PDF", "PDF"},
        {"MOBI", "MOBI"},
        {"AZW3", "AZW3"},
        {"FB2", "FB2"},
        {"TXT", "TXT"},
        {"DJVU", "DJVU"},
    };
}

std::vector<NamedOption> BooksApiClient::supported_orders() {
    return {
        {"Popular", "popular"},
        {"Best Match", "bestmatch"},
        {"Newest", "date"},
        {"Title A-Z", "titleA"},
        {"Year", "year"},
        {"Size ↓", "filesize"},
    };
}

std::vector<NamedOption> BooksApiClient::common_languages() {
    return {
        {"All", ""},
        {"English", "english"},
        {"Dutch", "dutch"},
        {"German", "german"},
        {"French", "french"},
        {"Spanish", "spanish"},
        {"Italian", "italian"},
        {"Portuguese", "portuguese"},
        {"Russian", "russian"},
        {"Chinese", "chinese"},
        {"Japanese", "japanese"},
    };
}

std::string BooksApiClient::session_cookie_for(const std::string& url) const {
    std::lock_guard<std::mutex> lk(state_mu_);
    if (!session_.has_session() || session_.base_url.empty()) return "";
    std::string target_host = extract_host(url);
    std::string own_host = extract_host(session_.base_url);
    if (host_matches_domain(target_host, own_host)) {
        return format_session_cookie(session_.user_id, session_.user_key);
    }
    return "";
}

// ---------------------------------------------------------------------------
// Internal transport & redirect helpers
// ---------------------------------------------------------------------------

std::vector<std::pair<std::string, std::string>> BooksApiClient::authed_headers(
    const std::string& user_id, const std::string& user_key) {
    std::vector<std::pair<std::string, std::string>> h;
    h.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    h.emplace_back("User-Agent", kUserAgent);
    h.emplace_back("Accept", "application/json, text/javascript, */*; q=0.01");
    std::string cookie = format_session_cookie(user_id, user_key);
    if (!cookie.empty()) {
        h.emplace_back("Cookie", cookie);
    }
    return h;
}

void BooksApiClient::apply_eapi_source_header(HttpRequest& req) {
    std::string path = extract_path(req.url);
    if (path.rfind("/eapi/", 0) != 0) return;
    if (!find_header(req.headers, "source").empty()) return;
    req.headers.emplace_back("source", kSourceHeader);
}

bool BooksApiClient::remember_cookies(
    CookieJar& jar, const std::string& from_url,
    const std::vector<std::pair<std::string, std::string>>& headers) {
    std::string host = to_lower(extract_host(from_url));
    if (host.empty()) return false;
    bool learned = false;
    for (const auto& kv : headers) {
        if (to_lower(kv.first) != "set-cookie") continue;
        // Scan name=value segments separated by ';' or ','
        const std::string& raw = kv.second;
        std::size_t pos = 0;
        while (pos < raw.size()) {
            std::size_t sep = raw.find_first_of(";,", pos);
            std::string part = trim(sep == std::string::npos ? raw.substr(pos) : raw.substr(pos, sep - pos));
            pos = (sep == std::string::npos) ? raw.size() : sep + 1;
            auto eq = part.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            std::string cname = trim(part.substr(0, eq));
            std::string cval = trim(part.substr(eq + 1));
            if (cname.empty() || is_cookie_attribute(to_lower(cname))) continue;
            auto& hjar = jar[host];
            auto it = hjar.find(cname);
            if (it == hjar.end() || it->second != cval) {
                hjar[cname] = cval;
                learned = true;
            }
        }
    }
    return learned;
}

void BooksApiClient::apply_jar_cookies(HttpRequest& req, const CookieJar& jar,
                                       const std::string& base_cookie) {
    std::string host = to_lower(extract_host(req.url));
    auto it = jar.find(host);
    if ((it == jar.end() || it->second.empty()) && base_cookie.empty()) {
        remove_header(req.headers, "cookie");
        return;
    }
    std::string combined = base_cookie;
    if (it != jar.end()) {
        for (const auto& kv : it->second) {
            if (!combined.empty()) combined += "; ";
            combined += kv.first + "=" + kv.second;
        }
    }
    if (!combined.empty()) {
        set_header(req.headers, "Cookie", combined);
    } else {
        remove_header(req.headers, "cookie");
    }
}

BooksApiClient::RedirectOutcome BooksApiClient::execute_with_redirects(
    HttpRequest req, bool attach_session_cookie, bool allow_method_rewrite) const {
    RedirectOutcome out;
    CookieJar jar;
    std::string original_host = to_lower(extract_host(req.url));
    std::string base_cookie = attach_session_cookie ? find_header(req.headers, "cookie") : "";

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        std::string cur_host = to_lower(extract_host(req.url));
        std::string scoped_base_cookie;
        if (attach_session_cookie && !base_cookie.empty() &&
            host_matches_domain(cur_host, original_host)) {
            scoped_base_cookie = base_cookie;
        }
        apply_jar_cookies(req, jar, scoped_base_cookie);
        apply_eapi_source_header(req);

        HttpResponse resp = transport_->send(req);
        // Retry once on transient transport stall if requested.
        if (req.retry_on_stall && !resp.transport_error.empty() && resp.status_code == 0 && hop == 0) {
            resp = transport_->send(req);
        }

        if (!resp.transport_error.empty() && resp.status_code == 0) {
            out.error = resp.transport_error;
            out.response = std::move(resp);
            return out;
        }

        if (is_redirect_code(resp.status_code) && hop < kMaxRedirects) {
            std::string location = resp.header("location");
            if (location.empty()) {
                out.error = "Redirect from " + loggable_url(req.url) + " carried no Location header";
                out.response = std::move(resp);
                return out;
            }
            std::string next_url = resolve_url(req.url, location);
            if (next_url.empty()) {
                out.error = "Invalid redirect target: " + loggable_url(location);
                out.response = std::move(resp);
                return out;
            }
            if (extract_scheme(req.url) == "https" && extract_scheme(next_url) != "https") {
                out.error = "Refusing to follow redirect from https to " + extract_scheme(next_url);
                out.response = std::move(resp);
                return out;
            }
            remember_cookies(jar, req.url, resp.headers);
            std::string next_host = to_lower(extract_host(next_url));
            if (next_host != cur_host) {
                out.redirected_base_url = build_origin_base(next_url);
            }
            if (allow_method_rewrite &&
                (resp.status_code == 301 || resp.status_code == 302 || resp.status_code == 303)) {
                if (req.method != "GET") {
                    req.method = "GET";
                    req.body.clear();
                    remove_header(req.headers, "content-length");
                    remove_header(req.headers, "content-type");
                }
            }
            req.url = std::move(next_url);
            continue;
        }

        if (is_redirect_code(resp.status_code)) {
            out.error = "Too many redirects";
            out.response = std::move(resp);
            return out;
        }

        if (looks_like_bot_challenge(resp.body)) {
            out.error = std::string(kBotBlockedMarker) + " (" + extract_host(req.url) + ").";
            out.response = std::move(resp);
            out.final_url = req.url;
            return out;
        }

        out.ok = true;
        out.final_url = req.url;
        out.response = std::move(resp);
        return out;
    }

    out.error = "Too many redirects";
    return out;
}

BooksApiClient::RedirectOutcome BooksApiClient::execute_download_with_redirects(
    const std::string& url, const std::string& temp_path,
    const std::string& referer, const ProgressCallback& progress_cb) const {
    RedirectOutcome out;
    std::string cur_url = url;
    CookieJar jar;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        HttpRequest req;
        req.method = "GET";
        req.url = cur_url;
        req.timeout_sec = 90;
        req.connect_timeout_sec = 10;
        req.headers.emplace_back("User-Agent", kUserAgent);
        if (!referer.empty()) {
            req.headers.emplace_back("Referer", referer);
        }
        std::string scoped_cookie = session_cookie_for(cur_url);
        apply_jar_cookies(req, jar, scoped_cookie);

        HttpResponse resp = transport_->download_to_file(req, temp_path, progress_cb);
        if (!resp.transport_error.empty() && resp.status_code == 0) {
            out.error = resp.transport_error;
            out.response = std::move(resp);
            return out;
        }

        if (is_redirect_code(resp.status_code)) {
            if (hop == kMaxRedirects) {
                out.error = "Too many redirects";
                out.response = std::move(resp);
                return out;
            }
            std::string location = resp.header("location");
            if (location.empty()) {
                out.error = "Redirect carried no Location header";
                out.response = std::move(resp);
                return out;
            }
            std::string next_url = resolve_url(cur_url, location);
            if (next_url.empty()) {
                out.error = "Invalid redirect target";
                out.response = std::move(resp);
                return out;
            }
            if (extract_scheme(cur_url) == "https" && extract_scheme(next_url) != "https") {
                out.error = "Refusing to follow redirect from https to " + extract_scheme(next_url);
                out.response = std::move(resp);
                return out;
            }
            remember_cookies(jar, cur_url, resp.headers);
            cur_url = std::move(next_url);
            continue;
        }

        out.ok = true;
        out.final_url = cur_url;
        out.response = std::move(resp);
        return out;
    }

    out.error = "Too many redirects";
    return out;
}

bool BooksApiClient::cache_get(const std::string& key, std::string& out_body) const {
    std::lock_guard<std::mutex> lk(state_mu_);
    if (cache_ttl_sec_ <= 0) return false;
    auto it = cache_.find(key);
    if (it == cache_.end()) return false;
    if (steady_now_ms() > it->second.expires_at_ms) {
        cache_.erase(it);
        return false;
    }
    out_body = it->second.body;
    return true;
}

void BooksApiClient::cache_put(const std::string& key, const std::string& body) const {
    std::lock_guard<std::mutex> lk(state_mu_);
    if (cache_ttl_sec_ <= 0) return;
    if (cache_.size() > 64) {
        cache_.clear();
    }
    cache_[key] = {body, steady_now_ms() + static_cast<int64_t>(cache_ttl_sec_) * 1000LL};
}

void BooksApiClient::update_base_if_redirected(const std::string& new_base) {
    if (new_base.empty()) return;
    std::lock_guard<std::mutex> lk(state_mu_);
    session_.base_url = normalize_base_url(new_base);
}

// ---------------------------------------------------------------------------
// Health Check, Domain Discovery & Dynamic Domains
// ---------------------------------------------------------------------------

HealthCheckResult BooksApiClient::health_check(const std::string& domain_or_url) const {
    HealthCheckResult res;
    std::string base = normalize_base_url(domain_or_url);
    if (base.empty()) {
        res.error = "Server address is empty";
        return res;
    }
    res.url = base;

    HttpRequest req;
    req.method = "GET";
    req.url = base + "/eapi/info/ok";
    req.timeout_sec = 10;
    req.connect_timeout_sec = 5;
    req.headers.emplace_back("User-Agent", kUserAgent);

    auto ro = execute_with_redirects(req, false);
    res.status_code = ro.response.status_code;
    res.elapsed_sec = ro.response.elapsed_sec;
    res.redirected_base_url = ro.redirected_base_url;

    if (!ro.ok) {
        res.error = ro.error;
        res.unanswered = (res.status_code == 0);
        return res;
    }
    if (res.status_code < 200 || res.status_code >= 300) {
        res.error = "Invalid status code: " + std::to_string(res.status_code);
        return res;
    }
    if (ro.response.body.empty()) {
        res.error = "No response body";
        return res;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        res.error = "Invalid JSON response";
        return res;
    }
    if (doc.get("success").as_int64(0) == 1) {
        res.ok = true;
        return res;
    }
    res.error = "Invalid API response";
    return res;
}

DiscoverResult BooksApiClient::discover_domain(const std::vector<ApiDomain>& domains,
                                               int64_t now_epoch_sec) const {
    DiscoverResult out;
    int64_t now = now_epoch_sec > 0 ? now_epoch_sec : unix_now_sec();
    double best_elapsed = 1e9;
    std::string last_error = "No working API domains found";

    for (const auto& d : domains) {
        if (d.blocked_until > now) continue;
        std::string candidate = normalize_base_url(d.domain);
        if (candidate.empty()) continue;

        HealthCheckResult hc = health_check(candidate);
        if (hc.ok) {
            std::string chosen = hc.redirected_base_url.empty() ? candidate : hc.redirected_base_url;
            if (!out.ok || hc.elapsed_sec < best_elapsed) {
                out.ok = true;
                out.working_base_url = chosen;
                out.elapsed_sec = hc.elapsed_sec;
                best_elapsed = hc.elapsed_sec;
            }
        } else {
            last_error = hc.error;
            if (is_blocked_error(hc.error)) {
                out.newly_blocked_domains.push_back(d.domain);
            }
        }
    }
    if (!out.ok) {
        out.error = last_error;
    }
    return out;
}

DomainsResult BooksApiClient::fetch_dynamic_domains() const {
    DomainsResult out;
    std::string base = base_url();
    if (base.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = base + "/eapi/info/domains/singlelogin";
    req.timeout_sec = 10;
    req.connect_timeout_sec = 5;
    req.headers.emplace_back("User-Agent", kUserAgent);
    req.headers.emplace_back("Accept", "application/json");

    auto ro = execute_with_redirects(req, false);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse domains JSON";
        return out;
    }
    const auto& arr = doc.get("domains");
    if (!arr.is_array()) {
        out.error = "Domains response missing 'domains' array";
        return out;
    }
    for (std::size_t i = 0; i < arr.size(); ++i) {
        const auto& item = arr.at(i);
        if (!item.is_object()) continue;
        std::string dom = trim(item.get("domain").as_string());
        if (dom.empty()) continue;
        ApiDomain d;
        d.domain = dom;
        d.content_available = item.contains("contentAvailable")
                                  ? item.get("contentAvailable").as_bool(true)
                                  : true;
        d.is_redirector = item.get("isRedirector").as_bool(false);
        d.is_custom = false;
        out.domains.push_back(std::move(d));
    }
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// Login (rpc.php primary + /eapi/user/login fallback)
// ---------------------------------------------------------------------------

LoginResult BooksApiClient::attempt_rpc_login(const std::string& base,
                                              const std::string& email,
                                              const std::string& password) const {
    LoginResult out;
    out.endpoint_used = "rpc.php";

    std::string body = "isModal=true"
                       "&email=" + url_encode(email) +
                       "&password=" + url_encode(password) +
                       "&site_mode=books"
                       "&action=login"
                       "&gg_json_mode=1"
                       "&redirectUrl=" + url_encode(base + "/");

    HttpRequest req;
    req.method = "POST";
    req.url = base + "/rpc.php";
    req.body = std::move(body);
    req.timeout_sec = 20;
    req.connect_timeout_sec = 10;
    req.headers = {
        {"Content-Type", "application/x-www-form-urlencoded; charset=UTF-8"},
        {"Accept", "application/json, text/javascript, */*; q=0.01"},
        {"User-Agent", kUserAgent},
        {"X-Requested-With", "XMLHttpRequest"},
        {"Origin", base},
        {"Referer", base + "/"},
    };

    auto ro = execute_with_redirects(req, false, false);
    out.status_code = ro.response.status_code;
    out.redirected_base_url = ro.redirected_base_url;

    if (!ro.ok) {
        out.error = ro.error;
        out.unanswered = (out.status_code == 0);
        return out;
    }
    if (ro.response.body.empty()) {
        out.error = "Login failed: Empty response from server";
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Login failed: Invalid response format";
        return out;
    }

    const auto& resp_obj = doc.get("response");
    const auto& user_obj = doc.get("user");
    const JsonValue& sess = resp_obj.is_object() ? resp_obj : user_obj;
    std::string uid = sess.get("id").as_string();
    if (uid.empty()) uid = sess.get("user_id").as_string();
    std::string ukey = sess.get("remix_userkey").as_string();
    if (ukey.empty()) ukey = sess.get("user_key").as_string();

    if (!uid.empty() && !ukey.empty()) {
        out.ok = true;
        out.user_id = std::move(uid);
        out.user_key = std::move(ukey);
        return out;
    }

    std::string msg = sess.get("message").as_string();
    if (msg.empty()) msg = extract_error_from_json_body(ro.response.body);
    out.error = msg.empty() ? (std::string("Login failed: ") + kCredentialsRejectedMarker) : msg;
    out.api_error = msg;
    return out;
}

LoginResult BooksApiClient::attempt_eapi_login(const std::string& base,
                                               const std::string& email,
                                               const std::string& password) const {
    LoginResult out;
    out.endpoint_used = "/eapi/user/login";

    std::string body = "email=" + url_encode(email) + "&password=" + url_encode(password);

    HttpRequest req;
    req.method = "POST";
    req.url = base + "/eapi/user/login";
    req.body = std::move(body);
    req.timeout_sec = 20;
    req.connect_timeout_sec = 10;
    req.headers = {
        {"Content-Type", "application/x-www-form-urlencoded; charset=UTF-8"},
        {"Accept", "application/json, text/javascript, */*; q=0.01"},
        {"User-Agent", kUserAgent},
        {"X-Requested-With", "XMLHttpRequest"},
        {"Origin", base},
        {"Referer", base + "/"},
    };

    auto ro = execute_with_redirects(req, false, false);
    out.status_code = ro.response.status_code;
    out.redirected_base_url = ro.redirected_base_url;

    if (!ro.ok) {
        out.error = ro.error;
        out.unanswered = (out.status_code == 0);
        return out;
    }
    if (ro.response.body.empty()) {
        out.error = "Login failed: Empty response from server";
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Login failed: Invalid response format";
        return out;
    }

    const auto& resp_obj = doc.get("response");
    const auto& user_obj = doc.get("user");
    const JsonValue& sess = resp_obj.is_object() ? resp_obj : user_obj;
    std::string uid = sess.get("id").as_string();
    if (uid.empty()) uid = sess.get("user_id").as_string();
    std::string ukey = sess.get("remix_userkey").as_string();
    if (ukey.empty()) ukey = sess.get("user_key").as_string();

    if (!uid.empty() && !ukey.empty()) {
        out.ok = true;
        out.user_id = std::move(uid);
        out.user_key = std::move(ukey);
        return out;
    }

    std::string msg = sess.get("message").as_string();
    if (msg.empty()) msg = extract_error_from_json_body(ro.response.body);
    out.error = msg.empty() ? (std::string("Login failed: ") + kCredentialsRejectedMarker) : msg;
    out.api_error = msg;
    return out;
}

LoginResult BooksApiClient::login(const std::string& email, const std::string& password) {
    std::string base = base_url();
    if (base.empty()) {
        LoginResult res;
        res.error = "Books API server address (URL) is not set.";
        return res;
    }

    // Health-check before sending credentials so a hijacked/broken host never gets the password.
    HealthCheckResult hc = health_check(base);
    if (!hc.ok) {
        LoginResult res;
        res.status_code = hc.status_code;
        bool as_is = hc.unanswered || hc.status_code >= 500 || hc.status_code == 429 ||
                     is_blocked_error(hc.error);
        res.error = as_is ? hc.error : wrong_address_error(base);
        res.unanswered = hc.unanswered;
        return res;
    }
    if (!hc.redirected_base_url.empty()) {
        base = hc.redirected_base_url;
        update_base_if_redirected(base);
    }

    LoginResult primary = attempt_rpc_login(base, email, password);
    if (primary.ok) {
        set_credentials(email, password);
        set_auth_tokens(primary.user_id, primary.user_key);
        return primary;
    }
    if (primary.unanswered || is_blocked_error(primary.error)) {
        return primary;
    }
    // Never fall back on rate limit: a second attempt extends the lockout.
    if (is_rate_limited(primary.error)) {
        return primary;
    }

    LoginResult fallback = attempt_eapi_login(base, email, password);
    if (fallback.ok) {
        set_credentials(email, password);
        set_auth_tokens(fallback.user_id, fallback.user_key);
        return fallback;
    }
    if (is_credential_rejection(fallback.error) && !is_credential_rejection(primary.error)) {
        return fallback;
    }
    return primary;
}

bool BooksApiClient::try_relogin() {
    ApiSession s = session();
    if (!s.has_credentials()) return false;
    LoginResult res = login(s.email, s.password);
    return res.ok;
}

// ---------------------------------------------------------------------------
// Search & Discovery Endpoints
// ---------------------------------------------------------------------------

BookListResult BooksApiClient::search(const SearchParams& params) {
    std::function<BookListResult(bool)> do_search = [&](bool allow_relogin) -> BookListResult {
        BookListResult out;
        ApiSession s = session();
        if (s.base_url.empty()) {
            out.error = "Books API server URL not configured.";
            return out;
        }
        int page = std::max(1, params.page);
        int limit = params.limit > 0 ? params.limit : kDefaultSearchLimit;

        std::string body = "message=" + url_encode(params.query) +
                           "&page=" + url_encode(std::to_string(page)) +
                           "&limit=" + url_encode(std::to_string(limit));
        for (std::size_t i = 0; i < params.languages.size(); ++i) {
            if (!params.languages[i].empty()) {
                body += "&languages[" + std::to_string(i) + "]=" + url_encode(params.languages[i]);
            }
        }
        // Articles are predominantly PDF, so omit format filter when searching articles.
        if (params.content_type != "article") {
            for (std::size_t i = 0; i < params.extensions.size(); ++i) {
                if (!params.extensions[i].empty()) {
                    body += "&extensions[" + std::to_string(i) + "]=" + url_encode(params.extensions[i]);
                }
            }
        }
        if (!params.order.empty()) {
            body += "&order=" + url_encode(params.order);
        }
        if (params.content_type == "article") {
            body += "&content_type=article";
        }

        std::string cache_key = "search:" + s.base_url + ":" + body;
        std::string raw_body;
        bool from_cache = cache_get(cache_key, raw_body);

        if (!from_cache) {
            HttpRequest req;
            req.method = "POST";
            req.url = s.base_url + "/eapi/book/search";
            req.body = body;
            req.timeout_sec = 25;
            req.connect_timeout_sec = 10;
            req.retry_on_stall = true;
            req.headers = authed_headers(s.user_id, s.user_key);
            set_header(req.headers, "Content-Type", "application/x-www-form-urlencoded; charset=UTF-8");

            auto ro = execute_with_redirects(req, true);
            out.status_code = ro.response.status_code;
            out.redirected_base_url = ro.redirected_base_url;
            if (!ro.redirected_base_url.empty()) update_base_if_redirected(ro.redirected_base_url);

            if (!ro.ok) {
                out.error = ro.error;
                return out;
            }
            if (ro.response.status_code >= 400) {
                out.api_error = extract_error_from_json_body(ro.response.body);
                if (out.api_error == "Access denied") {
                    if (allow_relogin && try_relogin()) {
                        return do_search(false);
                    }
                    out.error = s.has_credentials()
                                    ? search_refused_text()
                                    : "Books API refused the search because your sign-in no longer works.";
                } else if (ro.response.status_code == 429) {
                    out.error = search_busy_text();
                } else {
                    out.error = out.api_error.empty()
                                    ? ("HTTP Error: " + std::to_string(ro.response.status_code))
                                    : out.api_error;
                }
                return out;
            }
            raw_body = std::move(ro.response.body);
            cache_put(cache_key, raw_body);
        }

        if (raw_body.empty()) {
            out.error = "No response received from server.";
            return out;
        }
        JsonValue doc;
        if (!JsonValue::parse(raw_body, doc) || !doc.is_object()) {
            out.error = "Invalid response format from server.";
            return out;
        }
        if (doc.contains("error") && !doc.get("error").is_null()) {
            std::string api_err = extract_error_from_json_body(raw_body);
            out.api_error = api_err;
            if (api_err == "Access denied") {
                if (allow_relogin && try_relogin()) {
                    return do_search(false);
                }
                out.error = search_refused_text();
            } else {
                out.error = "Search API error: " + api_err;
            }
            return out;
        }

        const JsonValue& books_arr = doc.get("books").is_array()
                                         ? doc.get("books")
                                         : doc.get("exactMatch").get("books");
        out.books = transform_book_list(books_arr);

        const auto& pag = doc.get("pagination");
        if (pag.is_object() && pag.contains("total_items")) {
            out.total_count = static_cast<int>(pag.get("total_items").as_int64(-1));
        } else if (doc.contains("exactBooksCount")) {
            out.total_count = static_cast<int>(doc.get("exactBooksCount").as_int64(-1));
        }
        if (out.total_count >= 0) {
            out.has_more = (page * limit) < out.total_count;
        } else {
            out.has_more = static_cast<int>(out.books.size()) >= limit;
        }
        out.ok = true;
        return out;
    };

    return do_search(true);
}

BookListResult BooksApiClient::get_most_popular(const std::vector<std::string>& languages,
                                                const std::vector<std::string>& extensions,
                                                int page) {
    BookListResult out;
    ApiSession s = session();
    if (s.base_url.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }

    auto fetch_unfiltered = [&]() -> BookListResult {
        BookListResult u;
        std::string url = s.base_url + "/eapi/book/most-popular";
        std::string raw_body;
        if (!cache_get("popular:" + url, raw_body)) {
            HttpRequest req;
            req.method = "GET";
            req.url = url;
            req.timeout_sec = 20;
            req.retry_on_stall = true;
            req.headers = authed_headers(s.user_id, s.user_key);
            auto ro = execute_with_redirects(req, true);
            u.status_code = ro.response.status_code;
            if (!ro.ok) {
                u.error = ro.error;
                return u;
            }
            if (ro.response.status_code >= 400) {
                u.error = extract_error_from_json_body(ro.response.body);
                if (u.error.empty()) u.error = "HTTP Error: " + std::to_string(ro.response.status_code);
                return u;
            }
            raw_body = std::move(ro.response.body);
            cache_put("popular:" + url, raw_body);
        }
        JsonValue doc;
        if (!JsonValue::parse(raw_body, doc) || !doc.is_object()) {
            u.error = "Failed to parse most popular books response.";
            return u;
        }
        if (doc.get("success").as_int64(0) != 1 || !doc.get("books").is_array()) {
            u.error = doc.get("message").as_string("API returned an error for most popular books.");
            return u;
        }
        u.books = transform_book_list(doc.get("books"));
        u.ok = true;
        return u;
    };

    bool has_lang = std::any_of(languages.begin(), languages.end(), [](const std::string& l) { return !l.empty(); });
    bool has_ext = std::any_of(extensions.begin(), extensions.end(), [](const std::string& e) { return !e.empty(); });

    if (has_lang || has_ext) {
        SearchParams sp;
        sp.query = "";
        sp.languages = languages;
        sp.extensions = extensions;
        sp.order = "popular";
        sp.page = std::max(1, page);
        BookListResult sr = search(sp);
        if (!sr.ok) {
            bool refused = (sr.api_error == "Access denied");
            bool limited = (!refused && sr.status_code == 429);
            if ((refused || limited) && sp.page == 1) {
                BookListResult fb = fetch_unfiltered();
                if (fb.ok) {
                    fb.filters_ignored = true;
                    fb.search_refused = refused;
                }
                return fb;
            }
            return sr;
        }
        sr.filtered = true;
        return sr;
    }

    return fetch_unfiltered();
}

BookListResult BooksApiClient::get_recommended() {
    BookListResult out;
    ApiSession s = session();
    if (s.base_url.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }
    std::string url = s.base_url + "/eapi/user/book/recommended";
    std::string raw_body;
    if (!cache_get("rec:" + url, raw_body)) {
        HttpRequest req;
        req.method = "GET";
        req.url = url;
        req.timeout_sec = 20;
        req.retry_on_stall = true;
        req.headers = authed_headers(s.user_id, s.user_key);
        auto ro = execute_with_redirects(req, true);
        out.status_code = ro.response.status_code;
        if (!ro.ok) {
            out.error = ro.error;
            return out;
        }
        if (ro.response.status_code >= 400) {
            out.error = extract_error_from_json_body(ro.response.body);
            if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
            return out;
        }
        raw_body = std::move(ro.response.body);
        cache_put("rec:" + url, raw_body);
    }
    JsonValue doc;
    if (!JsonValue::parse(raw_body, doc) || !doc.is_object()) {
        out.error = "Failed to parse recommended books response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("books").is_array()) {
        out.error = doc.get("message").as_string("API returned an error for recommended books.");
        return out;
    }
    out.books = transform_book_list(doc.get("books"));
    out.ok = true;
    return out;
}

BookDetailsResult BooksApiClient::get_book_details(const std::string& book_id,
                                                   const std::string& book_hash) {
    BookDetailsResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty() || book_hash.empty()) {
        out.error = "Books API URL not configured or book identifiers missing.";
        return out;
    }
    std::string url = s.base_url + "/eapi/book/" + url_encode(book_id) + "/" + url_encode(book_hash);
    std::string raw_body;
    if (!cache_get("detail:" + url, raw_body)) {
        HttpRequest req;
        req.method = "GET";
        req.url = url;
        req.timeout_sec = 20;
        req.retry_on_stall = true;
        req.headers = authed_headers(s.user_id, s.user_key);
        auto ro = execute_with_redirects(req, true);
        out.status_code = ro.response.status_code;
        if (!ro.ok) {
            out.error = ro.error;
            return out;
        }
        if (ro.response.status_code >= 400) {
            out.error = extract_error_from_json_body(ro.response.body);
            if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
            return out;
        }
        raw_body = std::move(ro.response.body);
        cache_put("detail:" + url, raw_body);
    }
    JsonValue doc;
    if (!JsonValue::parse(raw_body, doc) || !doc.is_object()) {
        out.error = "Failed to parse book details response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("book").is_object()) {
        out.error = doc.get("message").as_string("API returned an error for book details.");
        return out;
    }
    out.book = transform_book(doc.get("book"));
    out.ok = true;
    return out;
}

BookListResult BooksApiClient::get_similar_books(const std::string& book_id,
                                                 const std::string& book_hash) {
    BookListResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty() || book_hash.empty()) {
        out.error = "Books API URL not configured or book identifiers missing.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/eapi/book/" + url_encode(book_id) + "/" + url_encode(book_hash) + "/similar";
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse similar books response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("books").is_array()) {
        out.error = doc.get("message").as_string("API returned an error for similar books.");
        return out;
    }
    out.books = transform_book_list(doc.get("books"));
    out.ok = true;
    return out;
}

CommentsResult BooksApiClient::get_book_comments(const std::string& book_id) {
    CommentsResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty()) {
        out.error = "Books API URL not configured or book ID missing.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/papi/comments/book/" + url_encode(book_id) + "/0";
    req.timeout_sec = 20;
    req.retry_on_stall = true;
    req.headers.emplace_back("User-Agent", kUserAgent);
    auto ro = execute_with_redirects(req, false);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse book comments response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1) {
        out.error = doc.get("message").as_string("API returned an error for book comments.");
        return out;
    }
    const auto& arr = doc.get("comments");
    if (arr.is_array()) {
        for (std::size_t i = 0; i < arr.size(); ++i) {
            const auto& c = arr.at(i);
            if (!c.is_object()) continue;
            ApiComment item;
            item.author = c.get("user_name").as_string(c.get("author").as_string("Reader"));
            item.text = c.get("text").as_string(c.get("comment").as_string());
            item.date = c.get("date").as_string(c.get("date_create").as_string());
            out.comments.push_back(std::move(item));
        }
    }
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// Account Lists & Actions
// ---------------------------------------------------------------------------

BookListResult BooksApiClient::get_downloaded_books(int page, const std::string& order) {
    BookListResult out;
    ApiSession s = session();
    if (s.base_url.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }
    int p = std::max(1, page);
    std::string url = s.base_url + "/eapi/user/book/downloaded?page=" + std::to_string(p) +
                      "&limit=" + std::to_string(kDefaultSearchLimit) +
                      "&order=" + url_encode(order.empty() ? "date" : order);

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse downloaded books response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("books").is_array()) {
        out.error = doc.get("message").as_string("API returned an error for downloaded books.");
        return out;
    }
    out.books = transform_book_list(doc.get("books"));
    const auto& pag = doc.get("pagination");
    if (pag.is_object()) {
        int cur = static_cast<int>(pag.get("current").as_int64(p));
        int total_pages = static_cast<int>(pag.get("total_pages").as_int64(0));
        out.has_more = !out.books.empty() && cur == p && cur < total_pages;
    }
    out.ok = true;
    return out;
}

BookListResult BooksApiClient::get_favorite_books(int page, const std::string& order) {
    BookListResult out;
    ApiSession s = session();
    if (s.base_url.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }
    int p = std::max(1, page);
    std::string url = s.base_url + "/eapi/user/book/saved?page=" + std::to_string(p) +
                      "&limit=" + std::to_string(kDefaultSearchLimit) +
                      "&order=" + url_encode(order.empty() ? "saved_date" : order);

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse favorite books response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("books").is_array()) {
        out.error = doc.get("message").as_string("API returned an error for favorite books.");
        return out;
    }
    out.books = transform_book_list(doc.get("books"));
    const auto& pag = doc.get("pagination");
    if (pag.is_object()) {
        int cur = static_cast<int>(pag.get("current").as_int64(p));
        int total_pages = static_cast<int>(pag.get("total_pages").as_int64(0));
        out.has_more = !out.books.empty() && cur == p && cur < total_pages;
    }
    out.ok = true;
    return out;
}

ApiBaseResult BooksApiClient::favorite_book(const std::string& book_id) {
    ApiBaseResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty()) {
        out.error = "Books API URL not configured or book ID missing.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/eapi/user/book/" + url_encode(book_id) + "/save";
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || doc.get("success").as_int64(0) != 1) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "Failed to add book to favorites.";
        return out;
    }
    clear_cache();
    out.ok = true;
    return out;
}

ApiBaseResult BooksApiClient::unfavorite_book(const std::string& book_id) {
    ApiBaseResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty()) {
        out.error = "Books API URL not configured or book ID missing.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/eapi/user/book/" + url_encode(book_id) + "/unsave";
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || doc.get("success").as_int64(0) != 1) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "Failed to remove book from favorites.";
        return out;
    }
    clear_cache();
    out.ok = true;
    return out;
}

ApiBaseResult BooksApiClient::delete_downloaded_book(const std::string& book_id) {
    ApiBaseResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty()) {
        out.error = "Books API URL not configured or book ID missing.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/eapi/user/book/" + url_encode(book_id) + "/delete";
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || doc.get("success").as_int64(0) != 1) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "Failed to remove book from download history.";
        return out;
    }
    clear_cache();
    out.ok = true;
    return out;
}

BooklistsResult BooksApiClient::get_booklists() {
    BooklistsResult out;
    ApiSession s = session();
    if (s.base_url.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/papi/booklist/current-user/0";
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse booklists response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("list").is_array()) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "API returned an error for booklists.";
        return out;
    }
    const auto& list = doc.get("list");
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& e = list.at(i);
        if (!e.is_object()) continue;
        int64_t id = e.get("id").as_int64(0);
        if (id <= 0) continue;
        ApiBooklist bl;
        bl.id = id;
        bl.name = trim(e.get("title").as_string("Untitled"));
        if (bl.name.empty()) bl.name = "Untitled";
        bl.count = static_cast<int>(e.get("books_count").as_int64(0));
        out.booklists.push_back(std::move(bl));
    }
    out.ok = true;
    return out;
}

BookListResult BooksApiClient::get_booklist_books(int64_t booklist_id, int page) {
    BookListResult out;
    ApiSession s = session();
    if (s.base_url.empty() || booklist_id <= 0) {
        out.error = "Books API URL not configured or booklist ID missing.";
        return out;
    }
    int p = std::max(1, page);
    HttpRequest req;
    req.method = "POST";
    req.url = s.base_url + "/papi/booklist/" + std::to_string(booklist_id) +
              "/get-books/" + std::to_string(p);
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    req.headers.emplace_back("Content-Length", "0");
    auto ro = execute_with_redirects(req, true, false);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse booklist books response.";
        return out;
    }
    if (doc.get("success").as_int64(0) != 1 || !doc.get("books").is_array()) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "API returned an error for booklist books.";
        return out;
    }
    const auto& arr = doc.get("books");
    for (std::size_t i = 0; i < arr.size(); ++i) {
        const auto& entry = arr.at(i);
        const auto& bobj = entry.get("book");
        if (bobj.is_object()) {
            ApiBook b = transform_book(bobj);
            if (!b.id.empty()) out.books.push_back(std::move(b));
        }
    }
    const auto& pag = doc.get("pagination");
    if (pag.is_object() && pag.contains("total_pages")) {
        int cur = static_cast<int>(pag.get("current").as_int64(p));
        int total_pages = static_cast<int>(pag.get("total_pages").as_int64(0));
        out.has_more = cur < total_pages;
    } else {
        out.has_more = static_cast<int>(arr.size()) >= kDefaultBooklistPageSize;
    }
    out.ok = true;
    return out;
}

QuotaResult BooksApiClient::get_download_quota() {
    QuotaResult out;
    ApiSession s = session();
    if (s.base_url.empty()) {
        out.error = "Books API server URL not configured.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/eapi/user/profile";
    req.timeout_sec = 20;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse download quota response.";
        return out;
    }
    const auto& user = doc.get("user");
    if (doc.get("success").as_int64(0) != 1 || !user.is_object() ||
        !user.contains("downloads_today")) {
        out.error = doc.get("message").as_string("API returned an error for download quota.");
        return out;
    }
    out.quota.downloads_today = static_cast<int>(user.get("downloads_today").as_int64(0));
    out.quota.downloads_limit = static_cast<int>(user.get("downloads_limit").as_int64(0));
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// Downloads & Covers
// ---------------------------------------------------------------------------

DownloadLinkResult BooksApiClient::get_download_link(const std::string& book_id,
                                                     const std::string& book_hash) {
    DownloadLinkResult out;
    ApiSession s = session();
    if (s.base_url.empty() || book_id.empty() || book_hash.empty()) {
        out.error = "Books API URL not configured or book identifiers missing.";
        return out;
    }
    HttpRequest req;
    req.method = "GET";
    req.url = s.base_url + "/eapi/book/" + url_encode(book_id) + "/" + url_encode(book_hash) + "/file";
    req.timeout_sec = 20;
    req.retry_on_stall = true;
    req.headers = authed_headers(s.user_id, s.user_key);
    auto ro = execute_with_redirects(req, true);
    out.status_code = ro.response.status_code;
    if (!ro.ok) {
        out.error = ro.error;
        return out;
    }
    if (ro.response.status_code >= 400) {
        out.error = extract_error_from_json_body(ro.response.body);
        if (out.error.empty()) out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }
    JsonValue doc;
    if (!JsonValue::parse(ro.response.body, doc) || !doc.is_object()) {
        out.error = "Failed to parse download link response.";
        return out;
    }
    const auto& file = doc.get("file");
    if (doc.get("success").as_int64(0) != 1 || !file.is_object()) {
        out.error = doc.get("message").as_string("API returned an error for download link.");
        return out;
    }
    out.link.url = file.get("downloadLink").as_string();
    out.link.extension = file.get("extension").as_string();
    out.link.description = file.get("description").as_string();
    out.link.author = file.get("author").as_string();
    out.link.allow_download = file.contains("allowDownload")
                                  ? file.get("allowDownload").as_bool(true)
                                  : true;
    if (out.link.url.empty()) {
        out.error = out.link.allow_download
                        ? "No download link provided in API response."
                        : "Download limit reached. Please try again later.";
        return out;
    }
    out.ok = true;
    return out;
}

DownloadResult BooksApiClient::download_book(const ApiBook& book, const std::string& dest_dir,
                                             const ProgressCallback& progress_cb) {
    DownloadResult out;
    DownloadLinkResult lr = get_download_link(book.id, book.hash);
    if (!lr.ok) {
        out.error = lr.error;
        out.status_code = lr.status_code;
        out.limit_reached = !lr.link.allow_download;
        return out;
    }

    std::string ext = lr.link.extension.empty() ? book.extension : lr.link.extension;
    std::string fname = sanitize_filename(book.title, ext);
    std::error_code ec;
    std::filesystem::create_directories(dest_dir, ec);
    std::string target = (std::filesystem::path(dest_dir) / fname).string();
    std::string temp_path = target + ".downloading";

    std::string referer = base_url();
    if (!book.href.empty() && !referer.empty()) {
        referer = resolve_url(referer, book.href);
    }

    auto ro = execute_download_with_redirects(lr.link.url, temp_path, referer, progress_cb);
    out.status_code = ro.response.status_code;

    if (!ro.ok) {
        std::remove(temp_path.c_str());
        out.error = ro.error;
        return out;
    }

    std::string ctype = to_lower(ro.response.header("content-type"));
    if (ctype.find("text/html") != std::string::npos) {
        std::remove(temp_path.c_str());
        out.error = kDownloadLimitHtmlMarker;
        out.limit_reached = true;
        return out;
    }

    if (ro.response.status_code != 200) {
        std::remove(temp_path.c_str());
        out.error = "HTTP Error: " + std::to_string(ro.response.status_code);
        return out;
    }

    if (ro.response.bytes_received == 0) {
        std::remove(temp_path.c_str());
        out.error = "Download failed: the server sent an empty file.";
        return out;
    }

    std::filesystem::rename(temp_path, target, ec);
    if (ec) {
        std::remove(temp_path.c_str());
        out.error = "Failed to save downloaded file: " + ec.message();
        return out;
    }

    out.ok = true;
    out.saved_path = std::move(target);
    out.bytes_written = ro.response.bytes_received;
    return out;
}

ApiBaseResult BooksApiClient::download_cover(const std::string& cover_url,
                                             const std::string& dest_path) const {
    ApiBaseResult out;
    std::string clean_url = usable_cover_url(cover_url);
    if (clean_url.empty()) {
        out.error = "Invalid cover URL";
        return out;
    }
    std::string temp_path = dest_path + ".downloading";
    auto ro = execute_download_with_redirects(clean_url, temp_path, "", {});
    out.status_code = ro.response.status_code;
    if (!ro.ok || ro.response.status_code != 200 || ro.response.bytes_received == 0) {
        std::remove(temp_path.c_str());
        out.error = !ro.ok ? ro.error : ("Cover HTTP Error: " + std::to_string(ro.response.status_code));
        return out;
    }
    std::error_code ec;
    std::filesystem::rename(temp_path, dest_path, ec);
    if (ec) {
        std::remove(temp_path.c_str());
        out.error = "Failed to save cover: " + ec.message();
        return out;
    }
    out.ok = true;
    return out;
}

}  // namespace tome::net
