#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tome::library {

struct BookRecord {
    int64_t id = 0;
    std::string path;
    std::string content_hash;
    std::string title;
    std::string author;
    std::string format;
    std::string category;
    int64_t file_size = 0;
    int64_t mtime = 0;
    int64_t added_at = 0;
    float percent_finished = 0.0f;
    bool finished = false;
};

struct CategorySummary {
    std::string name;
    std::size_t book_count = 0;
};

struct ReadingState {
    int64_t book_id = 0;
    std::size_t chapter_idx = 0;
    std::size_t page_idx = 0;
    int font_family = 0;  // 0=Serif, 1=Sans, 2=Mono
    std::string font_name;  // Custom font family name (e.g. "KF Libron")
    float font_size_pt = 12.0f;
    float line_height = 1.42f;
    int margin_x = 80;
    bool justify = true;
    bool dark_mode = false;
    int64_t last_read_at = 0;
    float percent_finished = 0.0f;
    bool finished = false;
    int koreader_synced = 0;  // 0=native Tome, 1=imported pending first-open resolve, 2=resolved
};

struct OpdsCatalogRecord {
    int64_t id = 0;
    std::string name;
    std::string url;
    std::string username;
    std::string password;
};

struct ApiDomainRecord {
    std::string domain;
    bool content_available = true;
    bool is_redirector = false;
    bool is_custom = false;
    int64_t blocked_until = 0;
};

struct SavedWifiNetwork {
    std::string ssid;
    std::string psk;
    int64_t last_connected_at = 0;
};

struct BookmarkRecord {
    int64_t id = 0;
    int64_t book_id = 0;
    std::size_t chapter_idx = 0;
    std::size_t page_idx = 0;
    std::string label;
    int64_t created_at = 0;
};

class Database {
public:
    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::string& db_path);
    void close();
    bool is_open() const { return db_ != nullptr; }

    // Books
    int64_t upsert_book(const BookRecord& book);
    bool get_book_by_path(const std::string& path, BookRecord& out) const;
    std::vector<BookRecord> list_books() const;
    std::vector<CategorySummary> list_categories() const;
    std::vector<BookRecord> list_books_in_category(const std::string& category) const;

    // Scans root_dir recursively for .epub, .pdf, .html, .htm, .xhtml, .md, .txt
    // while skipping hidden directories (.kobo, .adds, .git, .Trash, etc.).
    int scan_library_dir(const std::string& root_dir);

    // Per-book reading state & layout settings
    bool save_reading_state(const ReadingState& state);
    bool load_reading_state(int64_t book_id, ReadingState& out) const;
    // One-off read-only import from KOReader .sdr/metadata.*.lua if book has no reading_state yet.
    bool import_koreader_if_unopened(int64_t book_id, const std::string& book_path);

    // Pagination cache
    bool save_pagination_cache(int64_t book_id, std::size_t chapter_idx,
                               const std::string& layout_hash,
                               std::size_t page_count,
                               const std::vector<uint8_t>& payload);
    bool load_pagination_cache(int64_t book_id, std::size_t chapter_idx,
                               const std::string& layout_hash,
                               std::size_t& out_page_count,
                               std::vector<uint8_t>& out_payload) const;

    // Global device settings (brightness, warmth, corner hotspots, refresh cadence, etc.)
    bool set_setting(const std::string& key, const std::string& value);
    std::string get_setting(const std::string& key, const std::string& default_value = "") const;

    // OPDS 1.2 online catalog entries (stored strictly locally on device)
    int64_t upsert_opds_catalog(const OpdsCatalogRecord& catalog);
    std::vector<OpdsCatalogRecord> list_opds_catalogs() const;
    bool delete_opds_catalog(int64_t id);

    // Custom Books REST API domains (seeded from embedded assets/domains.json)
    bool upsert_api_domain(const ApiDomainRecord& domain);
    std::vector<ApiDomainRecord> list_api_domains() const;
    bool delete_api_domain(const std::string& domain);
    bool set_api_domain_blocked_until(const std::string& domain, int64_t blocked_until);
    bool reset_api_domains_to_defaults();

    // Remembered Wi-Fi networks
    bool save_wifi_network(const std::string& ssid, const std::string& psk);
    std::vector<SavedWifiNetwork> list_saved_wifi() const;
    bool get_wifi_psk(const std::string& ssid, std::string& out_psk) const;
    bool forget_wifi_network(const std::string& ssid);

    // Bookmarks
    bool add_bookmark(int64_t book_id, std::size_t chapter_idx, std::size_t page_idx,
                      const std::string& label);
    bool remove_bookmark(int64_t book_id, std::size_t chapter_idx, std::size_t page_idx);
    bool has_bookmark(int64_t book_id, std::size_t chapter_idx, std::size_t page_idx) const;
    std::vector<BookmarkRecord> list_bookmarks(int64_t book_id) const;

private:
    bool exec(const char* sql);
    bool init_schema();
    void seed_default_catalogs();
    void seed_default_api_domains();

    void* db_ = nullptr;  // sqlite3*
};

}  // namespace tome::library
