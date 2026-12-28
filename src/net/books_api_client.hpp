#pragma once

#include "hal/power_wifi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace tome::net {

constexpr int64_t kBlockedMirrorTtlSec = 14LL * 24LL * 3600LL;  // 14 days
constexpr int kDefaultSearchLimit = 30;
constexpr int kDefaultBooklistPageSize = 20;

struct ApiDomain {
    std::string domain;
    bool content_available = true;
    bool is_redirector = false;
    bool is_custom = false;
    int64_t blocked_until = 0;
};

struct ApiSession {
    std::string base_url;
    std::string email;
    std::string password;
    std::string user_id;
    std::string user_key;

    bool has_session() const { return !user_id.empty() && !user_key.empty(); }
    bool has_credentials() const { return !email.empty() && !password.empty(); }
};

struct ApiBook {
    std::string id;
    std::string hash;
    std::string title;
    std::string author;
    std::string year;
    std::string extension;
    std::string filesize_str;
    int64_t filesize = 0;
    std::string language;
    std::string rating;
    std::string href;
    std::string download_path;
    std::string cover_url;
    std::string description;
    std::string publisher;
    std::string series;
    std::string pages;
    std::string identifier;
    std::string content_type;  // "article" or "" / "book"
    std::string date_download;
    std::string date_saved;
    bool needs_detail_fetch = false;
};

struct ApiBooklist {
    int64_t id = 0;
    std::string name;
    int count = 0;
};

struct ApiComment {
    std::string author;
    std::string text;
    std::string date;
};

struct ApiQuota {
    int downloads_today = 0;
    int downloads_limit = 0;
};

struct ApiDownloadLink {
    std::string url;
    std::string extension;
    std::string description;
    std::string author;
    bool allow_download = true;
};

struct SearchParams {
    std::string query;
    std::vector<std::string> languages;
    std::vector<std::string> extensions;
    std::string order;
    int page = 1;
    int limit = kDefaultSearchLimit;
    std::string content_type;  // "" for books, "article" for articles
};

struct ApiBaseResult {
    bool ok = false;
    std::string error;
    int status_code = 0;
    std::string api_error;
    std::string redirected_base_url;
    bool unanswered = false;
};

struct LoginResult : ApiBaseResult {
    std::string user_id;
    std::string user_key;
    std::string endpoint_used;
};

struct HealthCheckResult : ApiBaseResult {
    std::string url;
    double elapsed_sec = 0.0;
};

struct DiscoverResult : ApiBaseResult {
    std::string working_base_url;
    double elapsed_sec = 0.0;
    std::vector<std::string> newly_blocked_domains;
};

struct BookListResult : ApiBaseResult {
    std::vector<ApiBook> books;
    int total_count = -1;
    bool has_more = false;
    bool filtered = false;
    bool filters_ignored = false;
    bool search_refused = false;
};

struct BookDetailsResult : ApiBaseResult {
    ApiBook book;
};

struct BooklistsResult : ApiBaseResult {
    std::vector<ApiBooklist> booklists;
};

struct CommentsResult : ApiBaseResult {
    std::vector<ApiComment> comments;
};

struct QuotaResult : ApiBaseResult {
    ApiQuota quota;
};

struct DownloadLinkResult : ApiBaseResult {
    ApiDownloadLink link;
};

struct DownloadResult : ApiBaseResult {
    std::string saved_path;
    bool limit_reached = false;
    std::size_t bytes_written = 0;
};

struct DomainsResult : ApiBaseResult {
    std::vector<ApiDomain> domains;
};

struct NamedOption {
    std::string name;
    std::string value;
};

// Transport abstraction for unit testing and high-performance libcurl reuse.
using ProgressCallback = std::function<void(std::size_t downloaded_bytes, std::size_t total_bytes)>;

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int timeout_sec = 20;
    int connect_timeout_sec = 10;
    bool retry_on_stall = false;
};

struct HttpResponse {
    int status_code = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::string transport_error;
    std::size_t bytes_received = 0;
    double elapsed_sec = 0.0;

    std::string header(const std::string& lower_name) const;
};

class HttpTransport {
public:
    virtual ~HttpTransport() = default;
    virtual HttpResponse send(const HttpRequest& req) = 0;
    virtual HttpResponse download_to_file(const HttpRequest& req,
                                          const std::string& temp_path,
                                          const ProgressCallback& progress_cb) = 0;
};

class CurlHttpTransport : public HttpTransport {
public:
    explicit CurlHttpTransport(hal::PowerWifiHAL* wifi = nullptr);
    ~CurlHttpTransport() override;

    CurlHttpTransport(const CurlHttpTransport&) = delete;
    CurlHttpTransport& operator=(const CurlHttpTransport&) = delete;

    HttpResponse send(const HttpRequest& req) override;
    HttpResponse download_to_file(const HttpRequest& req,
                                  const std::string& temp_path,
                                  const ProgressCallback& progress_cb) override;

private:
    void* ensure_handle();

    hal::PowerWifiHAL* wifi_ = nullptr;
    std::mutex mu_;
    void* curl_ = nullptr;  // CURL*
};

class BooksApiClient {
public:
    static constexpr const char* kSourceHeader = "Tome-EInk-Reader";
    static constexpr const char* kUserAgent = "Tome-EInk-Reader/0.1 (Kobo Libra Colour)";
    static constexpr const char* kBotBlockedMarker = "This Books API server is refusing automated access";
    static constexpr const char* kDnsErrorMarker = "Could not find the server address";
    static constexpr const char* kCredentialsRejectedMarker = "Credentials rejected or invalid response";
    static constexpr const char* kDownloadLimitHtmlMarker = "Download limit reached or file is an HTML page";

    explicit BooksApiClient(hal::PowerWifiHAL* wifi = nullptr);
    explicit BooksApiClient(std::shared_ptr<HttpTransport> transport);

    void set_transport(std::shared_ptr<HttpTransport> transport);
    void set_session(const ApiSession& session);
    ApiSession session() const;
    void set_base_url(const std::string& domain_or_url);
    std::string base_url() const;
    void set_credentials(const std::string& email, const std::string& password);
    void set_auth_tokens(const std::string& user_id, const std::string& user_key);
    void clear_auth();
    void clear_cache();
    void set_cache_ttl_sec(int ttl_sec);

    // Core endpoints
    HealthCheckResult health_check(const std::string& domain_or_url) const;
    DiscoverResult discover_domain(const std::vector<ApiDomain>& domains,
                                   int64_t now_epoch_sec = 0) const;
    DomainsResult fetch_dynamic_domains() const;

    LoginResult login(const std::string& email, const std::string& password);

    BookListResult search(const SearchParams& params);
    BookListResult get_most_popular(const std::vector<std::string>& languages = {},
                                    const std::vector<std::string>& extensions = {},
                                    int page = 1);
    BookListResult get_recommended();
    BookDetailsResult get_book_details(const std::string& book_id, const std::string& book_hash);
    BookListResult get_similar_books(const std::string& book_id, const std::string& book_hash);
    CommentsResult get_book_comments(const std::string& book_id);

    BookListResult get_downloaded_books(int page = 1, const std::string& order = "date");
    BookListResult get_favorite_books(int page = 1, const std::string& order = "saved_date");
    ApiBaseResult favorite_book(const std::string& book_id);
    ApiBaseResult unfavorite_book(const std::string& book_id);
    ApiBaseResult delete_downloaded_book(const std::string& book_id);

    BooklistsResult get_booklists();
    BookListResult get_booklist_books(int64_t booklist_id, int page = 1);
    QuotaResult get_download_quota();

    DownloadLinkResult get_download_link(const std::string& book_id, const std::string& book_hash);
    DownloadResult download_book(const ApiBook& book, const std::string& dest_dir,
                                 const ProgressCallback& progress_cb = {});
    ApiBaseResult download_cover(const std::string& cover_url, const std::string& dest_path) const;

    // Pure helpers (unit-testable offline)
    static std::string normalize_base_url(const std::string& domain_or_url);
    static std::string extract_host(const std::string& url);
    static std::string extract_scheme(const std::string& url);
    static std::string extract_path(const std::string& url);
    static std::string resolve_url(const std::string& base_url, const std::string& location);
    static std::string build_origin_base(const std::string& url);
    static std::string url_encode(const std::string& s);
    static std::string loggable_url(const std::string& url);
    static std::string sanitize_filename(const std::string& title, const std::string& ext);
    static std::string usable_cover_url(const std::string& cover);
    static std::string clean_author_name(const std::string& author);

    static bool is_credential_rejection(const std::string& err);
    static bool is_rate_limited(const std::string& err);
    static bool is_blocked_error(const std::string& err);
    static bool is_auth_error(const std::string& err);
    static bool looks_like_bot_challenge(const std::string& body);

    static std::vector<NamedOption> supported_extensions();
    static std::vector<NamedOption> supported_orders();
    static std::vector<NamedOption> common_languages();

    std::string session_cookie_for(const std::string& url) const;

private:
    struct RedirectOutcome {
        bool ok = false;
        HttpResponse response;
        std::string final_url;
        std::string redirected_base_url;
        std::string error;
    };

    using CookieJar = std::map<std::string, std::map<std::string, std::string>>;

    RedirectOutcome execute_with_redirects(HttpRequest req,
                                           bool attach_session_cookie,
                                           bool allow_method_rewrite = true) const;
    RedirectOutcome execute_download_with_redirects(const std::string& url,
                                                    const std::string& temp_path,
                                                    const std::string& referer,
                                                    const ProgressCallback& progress_cb) const;

    LoginResult attempt_rpc_login(const std::string& base, const std::string& email,
                                  const std::string& password) const;
    LoginResult attempt_eapi_login(const std::string& base, const std::string& email,
                                   const std::string& password) const;

    bool try_relogin();
    bool cache_get(const std::string& key, std::string& out_body) const;
    void cache_put(const std::string& key, const std::string& body) const;
    void update_base_if_redirected(const std::string& new_base);

    static std::vector<std::pair<std::string, std::string>> authed_headers(
        const std::string& user_id, const std::string& user_key);
    static void apply_eapi_source_header(HttpRequest& req);
    static bool remember_cookies(CookieJar& jar, const std::string& from_url,
                                 const std::vector<std::pair<std::string, std::string>>& headers);
    static void apply_jar_cookies(HttpRequest& req, const CookieJar& jar,
                                  const std::string& base_cookie);

    struct CacheEntry {
        std::string body;
        int64_t expires_at_ms = 0;
    };

    std::shared_ptr<HttpTransport> transport_;
    mutable std::mutex state_mu_;
    ApiSession session_;
    int cache_ttl_sec_ = 300;
    mutable std::map<std::string, CacheEntry> cache_;
};

}  // namespace tome::net
