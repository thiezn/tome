#include "library/database.hpp"
#include "library/koreader_sync.hpp"

#include "doc/document.hpp"
#include "embedded_domains.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <sstream>

namespace tome::library {
namespace {

int64_t now_epoch() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string make_quick_hash(const std::string& path, int64_t size, int64_t mtime) {
    std::ostringstream oss;
    oss << path << ':' << size << ':' << mtime;
    std::size_t h = std::hash<std::string>{}(oss.str());
    std::ostringstream hex;
    hex << std::hex << h;
    return hex.str();
}

std::string col_text(sqlite3_stmt* st, int col) {
    const unsigned char* p = sqlite3_column_text(st, col);
    return p ? reinterpret_cast<const char*>(p) : "";
}

bool is_supported_book_ext(const std::string& ext) {
    return ext == "epub" || ext == "pdf" || ext == "html" || ext == "htm" ||
           ext == "xhtml" || ext == "md" || ext == "markdown" || ext == "txt";
}

std::string derive_category(const std::filesystem::path& root_dir,
                            const std::filesystem::path& file_path) {
    std::error_code ec;
    auto rel = std::filesystem::relative(file_path.parent_path(), root_dir, ec);
    if (ec || rel.empty() || rel == ".") return "Uncategorized";

    std::vector<std::string> parts;
    for (const auto& p : rel) {
        std::string s = p.string();
        if (s.empty() || s == ".") continue;
        parts.push_back(s);
    }
    if (!parts.empty()) {
        std::string first_low = parts[0];
        std::transform(first_low.begin(), first_low.end(), first_low.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (first_low == ".books" || first_low == "books") {
            parts.erase(parts.begin());
        }
    }
    if (parts.empty()) return "Uncategorized";

    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += "/";
        out += parts[i];
    }
    return out;
}

}  // namespace

Database::~Database() { close(); }

bool Database::open(const std::string& db_path) {
    close();
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return false;
    }
    db_ = db;
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    exec("PRAGMA foreign_keys=ON;");
    if (!init_schema()) {
        close();
        return false;
    }
    seed_default_catalogs();
    seed_default_api_domains();
    return true;
}

void Database::close() {
    if (db_) {
        sqlite3_close(static_cast<sqlite3*>(db_));
        db_ = nullptr;
    }
}

bool Database::exec(const char* sql) {
    if (!db_) return false;
    char* err = nullptr;
    int rc = sqlite3_exec(static_cast<sqlite3*>(db_), sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

bool Database::init_schema() {
    const char* schema = R"SQL(
        CREATE TABLE IF NOT EXISTS books (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            path TEXT NOT NULL UNIQUE,
            content_hash TEXT NOT NULL,
            title TEXT NOT NULL,
            author TEXT NOT NULL DEFAULT '',
            format TEXT NOT NULL,
            category TEXT NOT NULL DEFAULT '',
            file_size INTEGER NOT NULL DEFAULT 0,
            mtime INTEGER NOT NULL DEFAULT 0,
            added_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS reading_state (
            book_id INTEGER PRIMARY KEY,
            chapter_idx INTEGER NOT NULL DEFAULT 0,
            page_idx INTEGER NOT NULL DEFAULT 0,
            font_family INTEGER NOT NULL DEFAULT 0,
            font_name TEXT NOT NULL DEFAULT '',
            font_size_pt REAL NOT NULL DEFAULT 12.0,
            line_height REAL NOT NULL DEFAULT 1.42,
            margin_x INTEGER NOT NULL DEFAULT 80,
            justify INTEGER NOT NULL DEFAULT 1,
            dark_mode INTEGER NOT NULL DEFAULT 0,
            last_read_at INTEGER NOT NULL,
            percent_finished REAL NOT NULL DEFAULT 0.0,
            finished INTEGER NOT NULL DEFAULT 0,
            koreader_synced INTEGER NOT NULL DEFAULT 0,
            FOREIGN KEY(book_id) REFERENCES books(id) ON DELETE CASCADE
        );

        CREATE TABLE IF NOT EXISTS pagination_cache (
            book_id INTEGER NOT NULL,
            chapter_idx INTEGER NOT NULL,
            layout_hash TEXT NOT NULL,
            page_count INTEGER NOT NULL,
            payload BLOB NOT NULL,
            PRIMARY KEY(book_id, chapter_idx, layout_hash),
            FOREIGN KEY(book_id) REFERENCES books(id) ON DELETE CASCADE
        );

        CREATE TABLE IF NOT EXISTS settings (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS opds_catalogs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            url TEXT NOT NULL UNIQUE,
            username TEXT NOT NULL DEFAULT '',
            password TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS books_api_domains (
            domain TEXT PRIMARY KEY,
            content_available INTEGER NOT NULL DEFAULT 1,
            is_redirector INTEGER NOT NULL DEFAULT 0,
            is_custom INTEGER NOT NULL DEFAULT 0,
            blocked_until INTEGER NOT NULL DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS saved_wifi (
            ssid TEXT PRIMARY KEY,
            psk TEXT NOT NULL DEFAULT '',
            last_connected_at INTEGER NOT NULL DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS bookmarks (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            book_id INTEGER NOT NULL,
            chapter_idx INTEGER NOT NULL,
            page_idx INTEGER NOT NULL,
            label TEXT NOT NULL DEFAULT '',
            created_at INTEGER NOT NULL,
            UNIQUE(book_id, chapter_idx, page_idx),
            FOREIGN KEY(book_id) REFERENCES books(id) ON DELETE CASCADE
        );
    )SQL";
    bool ok = exec(schema);
    // Safe migrations for existing databases.
    exec("ALTER TABLE books ADD COLUMN category TEXT NOT NULL DEFAULT '';");
    exec("ALTER TABLE reading_state ADD COLUMN font_name TEXT NOT NULL DEFAULT '';");
    exec("ALTER TABLE reading_state ADD COLUMN percent_finished REAL NOT NULL DEFAULT 0.0;");
    exec("ALTER TABLE reading_state ADD COLUMN finished INTEGER NOT NULL DEFAULT 0;");
    exec("ALTER TABLE reading_state ADD COLUMN koreader_synced INTEGER NOT NULL DEFAULT 0;");
    return ok;
}

void Database::seed_default_catalogs() {
    if (!list_opds_catalogs().empty()) return;
    upsert_opds_catalog({0, "Standard Ebooks", "https://standardebooks.org/feeds/opds", "", ""});
    upsert_opds_catalog({0, "Project Gutenberg", "https://m.gutenberg.org/ebooks.opds/", "", ""});
}

void Database::seed_default_api_domains() {
    if (!db_) return;
    auto* db = static_cast<sqlite3*>(db_);
    std::size_t count = 0;
    const net::EmbeddedDomain* defaults = net::embedded_domains(count);
    const char* sql = R"SQL(
        INSERT OR IGNORE INTO books_api_domains(domain, content_available, is_redirector, is_custom, blocked_until)
        VALUES(?, ?, ?, 0, 0);
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return;
    for (std::size_t i = 0; i < count; ++i) {
        sqlite3_reset(st);
        sqlite3_clear_bindings(st);
        sqlite3_bind_text(st, 1, defaults[i].domain, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 2, defaults[i].content_available ? 1 : 0);
        sqlite3_bind_int(st, 3, defaults[i].is_redirector ? 1 : 0);
        sqlite3_step(st);
    }
    sqlite3_finalize(st);
}

int64_t Database::upsert_book(const BookRecord& book) {
    if (!db_) return 0;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO books(path, content_hash, title, author, format, category, file_size, mtime, added_at)
        VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(path) DO UPDATE SET
            content_hash=excluded.content_hash,
            title=excluded.title,
            author=excluded.author,
            format=excluded.format,
            category=excluded.category,
            file_size=excluded.file_size,
            mtime=excluded.mtime;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return 0;

    int64_t added = book.added_at > 0 ? book.added_at : now_epoch();
    std::string cat = book.category.empty() ? "Uncategorized" : book.category;
    sqlite3_bind_text(st, 1, book.path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, book.content_hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, book.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, book.author.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, book.format.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, cat.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 7, book.file_size);
    sqlite3_bind_int64(st, 8, book.mtime);
    sqlite3_bind_int64(st, 9, added);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return 0;

    BookRecord rec;
    if (get_book_by_path(book.path, rec)) return rec.id;
    return 0;
}

bool Database::get_book_by_path(const std::string& path, BookRecord& out) const {
    if (!db_) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT id, path, content_hash, title, author, format, category, file_size, mtime, added_at "
        "FROM books WHERE path = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, path.c_str(), -1, SQLITE_TRANSIENT);

    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out.id = sqlite3_column_int64(st, 0);
        out.path = col_text(st, 1);
        out.content_hash = col_text(st, 2);
        out.title = col_text(st, 3);
        out.author = col_text(st, 4);
        out.format = col_text(st, 5);
        out.category = col_text(st, 6);
        out.file_size = sqlite3_column_int64(st, 7);
        out.mtime = sqlite3_column_int64(st, 8);
        out.added_at = sqlite3_column_int64(st, 9);
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

std::vector<BookRecord> Database::list_books() const {
    std::vector<BookRecord> out;
    if (!db_) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT b.id, b.path, b.content_hash, b.title, b.author, b.format, b.category, "
        "b.file_size, b.mtime, b.added_at, "
        "COALESCE(r.percent_finished, 0.0), COALESCE(r.finished, 0) "
        "FROM books b LEFT JOIN reading_state r ON b.id = r.book_id "
        "ORDER BY COALESCE(r.last_read_at, 0) DESC, b.title ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        BookRecord rec;
        rec.id = sqlite3_column_int64(st, 0);
        rec.path = col_text(st, 1);
        rec.content_hash = col_text(st, 2);
        rec.title = col_text(st, 3);
        rec.author = col_text(st, 4);
        rec.format = col_text(st, 5);
        rec.category = col_text(st, 6);
        rec.file_size = sqlite3_column_int64(st, 7);
        rec.mtime = sqlite3_column_int64(st, 8);
        rec.added_at = sqlite3_column_int64(st, 9);
        rec.percent_finished = static_cast<float>(sqlite3_column_double(st, 10));
        rec.finished = sqlite3_column_int(st, 11) != 0;
        out.push_back(std::move(rec));
    }
    sqlite3_finalize(st);
    return out;
}

std::vector<CategorySummary> Database::list_categories() const {
    std::vector<CategorySummary> out;
    if (!db_) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT CASE WHEN category = '' THEN 'Uncategorized' ELSE category END AS cat, COUNT(*) "
        "FROM books GROUP BY cat ORDER BY LOWER(cat) ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        CategorySummary cs;
        cs.name = col_text(st, 0);
        cs.book_count = static_cast<std::size_t>(sqlite3_column_int64(st, 1));
        out.push_back(std::move(cs));
    }
    sqlite3_finalize(st);
    return out;
}

std::vector<BookRecord> Database::list_books_in_category(const std::string& category) const {
    std::vector<BookRecord> out;
    if (!db_) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT b.id, b.path, b.content_hash, b.title, b.author, b.format, b.category, "
        "b.file_size, b.mtime, b.added_at, "
        "COALESCE(r.percent_finished, 0.0), COALESCE(r.finished, 0) "
        "FROM books b LEFT JOIN reading_state r ON b.id = r.book_id "
        "WHERE (CASE WHEN b.category = '' THEN 'Uncategorized' ELSE b.category END) = ? "
        "ORDER BY COALESCE(r.last_read_at, 0) DESC, LOWER(b.title) ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(st, 1, category.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) {
        BookRecord rec;
        rec.id = sqlite3_column_int64(st, 0);
        rec.path = col_text(st, 1);
        rec.content_hash = col_text(st, 2);
        rec.title = col_text(st, 3);
        rec.author = col_text(st, 4);
        rec.format = col_text(st, 5);
        rec.category = col_text(st, 6);
        rec.file_size = sqlite3_column_int64(st, 7);
        rec.mtime = sqlite3_column_int64(st, 8);
        rec.added_at = sqlite3_column_int64(st, 9);
        rec.percent_finished = static_cast<float>(sqlite3_column_double(st, 10));
        rec.finished = sqlite3_column_int(st, 11) != 0;
        out.push_back(std::move(rec));
    }
    sqlite3_finalize(st);
    return out;
}

int Database::scan_library_dir(const std::string& root_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(root_dir, ec) || !fs::is_directory(root_dir, ec)) return 0;

    int discovered = 0;
    fs::recursive_directory_iterator it(
        root_dir, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;

    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const auto& entry = *it;
        std::string name = entry.path().filename().string();
        if (entry.is_directory(ec)) {
            // Never scan hidden Kobo/KOReader system directories (.kobo, .adds, .git, etc.),
            // while allowing Kobo's user books directory (.books).
            if (!name.empty() && name[0] == '.' && name != ".books") {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!entry.is_regular_file(ec)) continue;
        if (!name.empty() && name[0] == '.') continue;

        std::string path = entry.path().string();
        std::string ext = doc::format_from_extension(path);
        if (!is_supported_book_ext(ext)) continue;

        int64_t fsize = static_cast<int64_t>(entry.file_size(ec));
        int64_t mtime = std::chrono::duration_cast<std::chrono::seconds>(
                            entry.last_write_time(ec).time_since_epoch())
                            .count();

        BookRecord rec;
        rec.path = path;
        rec.content_hash = make_quick_hash(path, fsize, mtime);
        rec.title = doc::stem_from_path(path);
        rec.format = ext;
        rec.category = derive_category(root_dir, entry.path());
        rec.file_size = fsize;
        rec.mtime = mtime;

        // Avoid re-parsing metadata if already indexed with same size, mtime, and category.
        BookRecord existing;
        if (get_book_by_path(path, existing) && existing.file_size == fsize &&
            existing.mtime == mtime && existing.category == rec.category) {
            import_koreader_if_unopened(existing.id, path);
            ++discovered;
            continue;
        }

        int64_t bid = upsert_book(rec);
        if (bid > 0) {
            import_koreader_if_unopened(bid, path);
            ++discovered;
        }
    }

    return discovered;
}

bool Database::save_reading_state(const ReadingState& s) {
    if (!db_ || s.book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO reading_state(
            book_id, chapter_idx, page_idx, font_family, font_name, font_size_pt,
            line_height, margin_x, justify, dark_mode, last_read_at,
            percent_finished, finished, koreader_synced
        ) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(book_id) DO UPDATE SET
            chapter_idx=excluded.chapter_idx,
            page_idx=excluded.page_idx,
            font_family=excluded.font_family,
            font_name=excluded.font_name,
            font_size_pt=excluded.font_size_pt,
            line_height=excluded.line_height,
            margin_x=excluded.margin_x,
            justify=excluded.justify,
            dark_mode=excluded.dark_mode,
            last_read_at=excluded.last_read_at,
            percent_finished=excluded.percent_finished,
            finished=excluded.finished,
            koreader_synced=excluded.koreader_synced;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;

    int64_t ts = s.last_read_at > 0 ? s.last_read_at : now_epoch();
    sqlite3_bind_int64(st, 1, s.book_id);
    sqlite3_bind_int64(st, 2, static_cast<int64_t>(s.chapter_idx));
    sqlite3_bind_int64(st, 3, static_cast<int64_t>(s.page_idx));
    sqlite3_bind_int(st, 4, s.font_family);
    sqlite3_bind_text(st, 5, s.font_name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(st, 6, s.font_size_pt);
    sqlite3_bind_double(st, 7, s.line_height);
    sqlite3_bind_int(st, 8, s.margin_x);
    sqlite3_bind_int(st, 9, s.justify ? 1 : 0);
    sqlite3_bind_int(st, 10, s.dark_mode ? 1 : 0);
    sqlite3_bind_int64(st, 11, ts);
    sqlite3_bind_double(st, 12, std::clamp(s.percent_finished, 0.0f, 1.0f));
    sqlite3_bind_int(st, 13, s.finished ? 1 : 0);
    sqlite3_bind_int(st, 14, s.koreader_synced);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::load_reading_state(int64_t book_id, ReadingState& out) const {
    if (!db_ || book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT book_id, chapter_idx, page_idx, font_family, font_name, font_size_pt, "
        "line_height, margin_x, justify, dark_mode, last_read_at, "
        "COALESCE(percent_finished, 0.0), COALESCE(finished, 0), COALESCE(koreader_synced, 0) "
        "FROM reading_state WHERE book_id = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, book_id);

    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out.book_id = sqlite3_column_int64(st, 0);
        out.chapter_idx = static_cast<std::size_t>(sqlite3_column_int64(st, 1));
        out.page_idx = static_cast<std::size_t>(sqlite3_column_int64(st, 2));
        out.font_family = sqlite3_column_int(st, 3);
        out.font_name = col_text(st, 4);
        out.font_size_pt = static_cast<float>(sqlite3_column_double(st, 5));
        out.line_height = static_cast<float>(sqlite3_column_double(st, 6));
        out.margin_x = sqlite3_column_int(st, 7);
        out.justify = sqlite3_column_int(st, 8) != 0;
        out.dark_mode = sqlite3_column_int(st, 9) != 0;
        out.last_read_at = sqlite3_column_int64(st, 10);
        out.percent_finished = static_cast<float>(sqlite3_column_double(st, 11));
        out.finished = sqlite3_column_int(st, 12) != 0;
        out.koreader_synced = sqlite3_column_int(st, 13);
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

bool Database::import_koreader_if_unopened(int64_t book_id, const std::string& book_path) {
    if (!db_ || book_id <= 0) return false;
    ReadingState existing;
    if (load_reading_state(book_id, existing)) return false;

    KoreaderMetadata km = load_koreader_metadata(book_path);
    if (!km.found) return false;

    ReadingState st;
    st.book_id = book_id;
    st.chapter_idx = 0;
    st.page_idx = (km.last_page > 0) ? static_cast<std::size_t>(km.last_page - 1) : 0;
    st.percent_finished = km.finished ? 1.0f : km.percent_finished;
    st.finished = km.finished;
    st.koreader_synced = 1;
    st.last_read_at = km.mtime > 0 ? km.mtime : now_epoch();
    return save_reading_state(st);
}

bool Database::save_pagination_cache(int64_t book_id, std::size_t chapter_idx,
                                     const std::string& layout_hash,
                                     std::size_t page_count,
                                     const std::vector<uint8_t>& payload) {
    if (!db_ || book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO pagination_cache(book_id, chapter_idx, layout_hash, page_count, payload)
        VALUES(?, ?, ?, ?, ?)
        ON CONFLICT(book_id, chapter_idx, layout_hash) DO UPDATE SET
            page_count=excluded.page_count,
            payload=excluded.payload;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, book_id);
    sqlite3_bind_int64(st, 2, static_cast<int64_t>(chapter_idx));
    sqlite3_bind_text(st, 3, layout_hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, static_cast<int64_t>(page_count));
    sqlite3_bind_blob(st, 5, payload.data(), static_cast<int>(payload.size()), SQLITE_TRANSIENT);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::load_pagination_cache(int64_t book_id, std::size_t chapter_idx,
                                     const std::string& layout_hash,
                                     std::size_t& out_page_count,
                                     std::vector<uint8_t>& out_payload) const {
    if (!db_ || book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT page_count, payload FROM pagination_cache "
        "WHERE book_id = ? AND chapter_idx = ? AND layout_hash = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, book_id);
    sqlite3_bind_int64(st, 2, static_cast<int64_t>(chapter_idx));
    sqlite3_bind_text(st, 3, layout_hash.c_str(), -1, SQLITE_TRANSIENT);

    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out_page_count = static_cast<std::size_t>(sqlite3_column_int64(st, 0));
        const uint8_t* blob = static_cast<const uint8_t*>(sqlite3_column_blob(st, 1));
        int len = sqlite3_column_bytes(st, 1);
        out_payload.assign(blob, blob + std::max(0, len));
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

bool Database::set_setting(const std::string& key, const std::string& value) {
    if (!db_) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "INSERT INTO settings(key, value) VALUES(?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::string Database::get_setting(const std::string& key, const std::string& default_value) const {
    if (!db_) return default_value;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "SELECT value FROM settings WHERE key = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return default_value;
    sqlite3_bind_text(st, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    std::string val = default_value;
    if (sqlite3_step(st) == SQLITE_ROW) {
        val = col_text(st, 0);
    }
    sqlite3_finalize(st);
    return val;
}

int64_t Database::upsert_opds_catalog(const OpdsCatalogRecord& c) {
    if (!db_) return 0;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO opds_catalogs(name, url, username, password) VALUES(?, ?, ?, ?)
        ON CONFLICT(url) DO UPDATE SET
            name=excluded.name,
            username=excluded.username,
            password=excluded.password;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, c.name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, c.url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, c.username.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, c.password.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return 0;
    return sqlite3_last_insert_rowid(db);
}

std::vector<OpdsCatalogRecord> Database::list_opds_catalogs() const {
    std::vector<OpdsCatalogRecord> out;
    if (!db_) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "SELECT id, name, url, username, password FROM opds_catalogs ORDER BY id ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        OpdsCatalogRecord r;
        r.id = sqlite3_column_int64(st, 0);
        r.name = col_text(st, 1);
        r.url = col_text(st, 2);
        r.username = col_text(st, 3);
        r.password = col_text(st, 4);
        out.push_back(std::move(r));
    }
    sqlite3_finalize(st);
    return out;
}

bool Database::delete_opds_catalog(int64_t id) {
    if (!db_ || id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "DELETE FROM opds_catalogs WHERE id = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, id);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::upsert_api_domain(const ApiDomainRecord& d) {
    if (!db_ || d.domain.empty()) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO books_api_domains(domain, content_available, is_redirector, is_custom, blocked_until)
        VALUES(?, ?, ?, ?, ?)
        ON CONFLICT(domain) DO UPDATE SET
            content_available=excluded.content_available,
            is_redirector=excluded.is_redirector,
            is_custom=excluded.is_custom,
            blocked_until=excluded.blocked_until;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, d.domain.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, d.content_available ? 1 : 0);
    sqlite3_bind_int(st, 3, d.is_redirector ? 1 : 0);
    sqlite3_bind_int(st, 4, d.is_custom ? 1 : 0);
    sqlite3_bind_int64(st, 5, d.blocked_until);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::vector<ApiDomainRecord> Database::list_api_domains() const {
    std::vector<ApiDomainRecord> out;
    if (!db_) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        SELECT domain, content_available, is_redirector, is_custom, blocked_until
        FROM books_api_domains
        ORDER BY is_custom ASC, domain ASC;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        ApiDomainRecord r;
        r.domain = col_text(st, 0);
        r.content_available = sqlite3_column_int(st, 1) != 0;
        r.is_redirector = sqlite3_column_int(st, 2) != 0;
        r.is_custom = sqlite3_column_int(st, 3) != 0;
        r.blocked_until = sqlite3_column_int64(st, 4);
        out.push_back(std::move(r));
    }
    sqlite3_finalize(st);
    return out;
}

bool Database::delete_api_domain(const std::string& domain) {
    if (!db_ || domain.empty()) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "DELETE FROM books_api_domains WHERE domain = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, domain.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::set_api_domain_blocked_until(const std::string& domain, int64_t blocked_until) {
    if (!db_ || domain.empty()) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "UPDATE books_api_domains SET blocked_until = ? WHERE domain = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, blocked_until);
    sqlite3_bind_text(st, 2, domain.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::reset_api_domains_to_defaults() {
    if (!db_) return false;
    if (!exec("DELETE FROM books_api_domains;")) return false;
    seed_default_api_domains();
    return true;
}

bool Database::save_wifi_network(const std::string& ssid, const std::string& psk) {
    if (!db_ || ssid.empty()) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO saved_wifi(ssid, psk, last_connected_at) VALUES(?, ?, ?)
        ON CONFLICT(ssid) DO UPDATE SET
            psk=excluded.psk,
            last_connected_at=excluded.last_connected_at;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, ssid.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, psk.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, now_epoch());
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::vector<SavedWifiNetwork> Database::list_saved_wifi() const {
    std::vector<SavedWifiNetwork> out;
    if (!db_) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT ssid, psk, last_connected_at FROM saved_wifi ORDER BY last_connected_at DESC, ssid ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        SavedWifiNetwork n;
        n.ssid = col_text(st, 0);
        n.psk = col_text(st, 1);
        n.last_connected_at = sqlite3_column_int64(st, 2);
        out.push_back(std::move(n));
    }
    sqlite3_finalize(st);
    return out;
}

bool Database::get_wifi_psk(const std::string& ssid, std::string& out_psk) const {
    if (!db_ || ssid.empty()) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "SELECT psk FROM saved_wifi WHERE ssid = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, ssid.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out_psk = col_text(st, 0);
        found = true;
    }
    sqlite3_finalize(st);
    return found;
}

bool Database::forget_wifi_network(const std::string& ssid) {
    if (!db_ || ssid.empty()) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = "DELETE FROM saved_wifi WHERE ssid = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, ssid.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::add_bookmark(int64_t book_id, std::size_t chapter_idx, std::size_t page_idx,
                            const std::string& label) {
    if (!db_ || book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql = R"SQL(
        INSERT INTO bookmarks(book_id, chapter_idx, page_idx, label, created_at)
        VALUES(?, ?, ?, ?, ?)
        ON CONFLICT(book_id, chapter_idx, page_idx) DO UPDATE SET
            label=excluded.label,
            created_at=excluded.created_at;
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, book_id);
    sqlite3_bind_int64(st, 2, static_cast<int64_t>(chapter_idx));
    sqlite3_bind_int64(st, 3, static_cast<int64_t>(page_idx));
    sqlite3_bind_text(st, 4, label.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 5, now_epoch());
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::remove_bookmark(int64_t book_id, std::size_t chapter_idx, std::size_t page_idx) {
    if (!db_ || book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "DELETE FROM bookmarks WHERE book_id = ? AND chapter_idx = ? AND page_idx = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, book_id);
    sqlite3_bind_int64(st, 2, static_cast<int64_t>(chapter_idx));
    sqlite3_bind_int64(st, 3, static_cast<int64_t>(page_idx));
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool Database::has_bookmark(int64_t book_id, std::size_t chapter_idx, std::size_t page_idx) const {
    if (!db_ || book_id <= 0) return false;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT 1 FROM bookmarks WHERE book_id = ? AND chapter_idx = ? AND page_idx = ? LIMIT 1;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(st, 1, book_id);
    sqlite3_bind_int64(st, 2, static_cast<int64_t>(chapter_idx));
    sqlite3_bind_int64(st, 3, static_cast<int64_t>(page_idx));
    bool found = (sqlite3_step(st) == SQLITE_ROW);
    sqlite3_finalize(st);
    return found;
}

std::vector<BookmarkRecord> Database::list_bookmarks(int64_t book_id) const {
    std::vector<BookmarkRecord> out;
    if (!db_ || book_id <= 0) return out;
    auto* db = static_cast<sqlite3*>(db_);
    const char* sql =
        "SELECT id, book_id, chapter_idx, page_idx, label, created_at "
        "FROM bookmarks WHERE book_id = ? ORDER BY chapter_idx ASC, page_idx ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(st, 1, book_id);
    while (sqlite3_step(st) == SQLITE_ROW) {
        BookmarkRecord b;
        b.id = sqlite3_column_int64(st, 0);
        b.book_id = sqlite3_column_int64(st, 1);
        b.chapter_idx = static_cast<std::size_t>(sqlite3_column_int64(st, 2));
        b.page_idx = static_cast<std::size_t>(sqlite3_column_int64(st, 3));
        b.label = col_text(st, 4);
        b.created_at = sqlite3_column_int64(st, 5);
        out.push_back(std::move(b));
    }
    sqlite3_finalize(st);
    return out;
}

}  // namespace tome::library
