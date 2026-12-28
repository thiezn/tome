#include "doc/document.hpp"
#include "doc/html_document.hpp"
#include "doc/markdown_document.hpp"
#include "hal/bluetooth.hpp"
#include "hal/gesture.hpp"
#include "hal/mock/mock_hal.hpp"
#include "layout/hyphenator.hpp"
#include "layout/paginator.hpp"
#include "embedded_domains.hpp"
#include "library/database.hpp"
#include "library/koreader_sync.hpp"
#include "net/books_api_client.hpp"
#include "net/json_lite.hpp"
#include "net/opds_client.hpp"
#include "render/canvas.hpp"
#include "render/font_manager.hpp"
#include "render/kaleido_color.hpp"
#include "ui/app.hpp"

#include <zlib.h>

#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failed;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void run_test(const char* name, void (*fn)()) {
    int before = g_failed;
    fn();
    if (g_failed == before) {
        ++g_passed;
        std::cout << "[PASS] " << name << "\n";
    } else {
        std::cout << "[FAIL] " << name << "\n";
    }
}

void write_le16(std::string& s, uint16_t v) {
    s.push_back(static_cast<char>(v & 0xFFu));
    s.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void write_le32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>(v & 0xFFu));
    s.push_back(static_cast<char>((v >> 8) & 0xFFu));
    s.push_back(static_cast<char>((v >> 16) & 0xFFu));
    s.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

// Build a valid minimal ZIP archive (Stored method) for synthetic EPUB testing.
std::string build_zip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out;
    std::string cd;

    for (const auto& [name, content] : files) {
        uint32_t local_off = static_cast<uint32_t>(out.size());
        uint32_t sz = static_cast<uint32_t>(content.size());

        // Local file header
        write_le32(out, 0x04034b50u);
        write_le16(out, 20);
        write_le16(out, 0);
        write_le16(out, 0);  // Stored
        write_le16(out, 0);
        write_le16(out, 0);
        write_le32(out, 0);  // crc32 omitted (not checked by ZipReader)
        write_le32(out, sz);
        write_le32(out, sz);
        write_le16(out, static_cast<uint16_t>(name.size()));
        write_le16(out, 0);
        out += name;
        out += content;

        // Central directory header
        write_le32(cd, 0x02014b50u);
        write_le16(cd, 20);
        write_le16(cd, 20);
        write_le16(cd, 0);
        write_le16(cd, 0);
        write_le16(cd, 0);
        write_le16(cd, 0);
        write_le32(cd, 0);
        write_le32(cd, sz);
        write_le32(cd, sz);
        write_le16(cd, static_cast<uint16_t>(name.size()));
        write_le16(cd, 0);
        write_le16(cd, 0);
        write_le16(cd, 0);
        write_le16(cd, 0);
        write_le32(cd, 0);
        write_le32(cd, local_off);
        cd += name;
    }

    uint32_t cd_off = static_cast<uint32_t>(out.size());
    uint32_t cd_sz = static_cast<uint32_t>(cd.size());
    out += cd;

    // EOCD
    write_le32(out, 0x06054b50u);
    write_le16(out, 0);
    write_le16(out, 0);
    write_le16(out, static_cast<uint16_t>(files.size()));
    write_le16(out, static_cast<uint16_t>(files.size()));
    write_le32(out, cd_sz);
    write_le32(out, cd_off);
    write_le16(out, 0);
    return out;
}

std::string build_sample_pdf() {
    std::string stream_body =
        "BT /F1 12 Tf 72 720 Td (Hello Tome PDF reader test line one.) Tj T* "
        "(Second line of compressed FlateDecode content.) Tj ET";

    uLongf comp_len = compressBound(static_cast<uLong>(stream_body.size()));
    std::string comp(comp_len, '\0');
    int zrc = compress(reinterpret_cast<Bytef*>(comp.data()), &comp_len,
                       reinterpret_cast<const Bytef*>(stream_body.data()),
                       static_cast<uLong>(stream_body.size()));
    CHECK(zrc == Z_OK);
    comp.resize(comp_len);

    std::ostringstream oss;
    oss << "%PDF-1.4\n"
        << "1 0 obj << /Title (Sample PDF Book) /Author (Test Author) >> endobj\n"
        << "2 0 obj << /Length " << comp.size() << " /Filter /FlateDecode >>\n"
        << "stream\n" << comp << "\nendstream\nendobj\n"
        << "%%EOF\n";
    return oss.str();
}

fs::path make_temp_dir(const std::string& suffix) {
    fs::path p = fs::temp_directory_path() / ("tome_test_" + suffix);
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

void test_document_formats() {
    fs::path dir = make_temp_dir("docs");

    // 1. EPUB
    std::string container = R"(<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>)";
    std::string opf = R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:title>Test EPUB Novel</dc:title>
    <dc:creator>Ada Lovelace</dc:creator>
    <dc:language>en</dc:language>
  </metadata>
  <manifest>
    <item id="ch1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
  </manifest>
  <spine><itemref idref="ch1"/></spine>
</package>)";
    std::string ch1 = R"(<html><head><title>Chapter One</title></head><body>
<h1>Chapter One</h1>
<p>It was a <strong>bright</strong> and <em>crisp</em> morning on the E Ink panel.</p>
<pre>int main() { return 0; }</pre>
</body></html>)";
    std::string epub_bytes = build_zip({
        {"mimetype", "application/epub+zip"},
        {"META-INF/container.xml", container},
        {"OEBPS/content.opf", opf},
        {"OEBPS/ch1.xhtml", ch1},
    });
    fs::path epub_path = dir / "novel.epub";
    {
        std::ofstream out(epub_path, std::ios::binary);
        out.write(epub_bytes.data(), static_cast<std::streamsize>(epub_bytes.size()));
    }
    auto epub = tome::doc::open_document(epub_path.string());
    CHECK(epub != nullptr);
    CHECK(epub->metadata().title == "Test EPUB Novel");
    CHECK(epub->metadata().author == "Ada Lovelace");
    CHECK(epub->chapter_count() == 1);
    CHECK(epub->chapter(0).blocks.size() >= 3);

    // 2. HTML
    fs::path html_path = dir / "article.html";
    {
        std::ofstream out(html_path);
        out << "<html><head><title>HTML Guide</title><style>body{color:red}</style></head>"
            << "<body><h2>Intro</h2><p>Paragraph text with <code>inline()</code>.</p></body></html>";
    }
    auto html = tome::doc::open_document(html_path.string());
    CHECK(html != nullptr);
    CHECK(html->metadata().title == "HTML Guide");
    CHECK(html->chapter(0).blocks.size() == 2);

    // 3. Markdown
    fs::path md_path = dir / "notes.md";
    {
        std::ofstream out(md_path);
        out << "# Markdown Spec\n\nSome **bold** and *italic* text.\n\n```cpp\nint x = 42;\n```\n";
    }
    auto md = tome::doc::open_document(md_path.string());
    CHECK(md != nullptr);
    CHECK(md->metadata().title == "Markdown Spec");
    bool saw_code = false;
    for (const auto& b : md->chapter(0).blocks) {
        if (b.type == tome::doc::BlockType::CodeBlock) saw_code = true;
    }
    CHECK(saw_code);

    // 4. Plain Text
    fs::path txt_path = dir / "essay.txt";
    {
        std::ofstream out(txt_path);
        out << "First paragraph line one.\nFirst paragraph line two.\n\nSecond paragraph.\n";
    }
    auto txt = tome::doc::open_document(txt_path.string());
    CHECK(txt != nullptr);
    CHECK(txt->chapter(0).blocks.size() == 2);

    // 5. PDF (FlateDecode stream)
    fs::path pdf_path = dir / "sample.pdf";
    {
        std::string pdf = build_sample_pdf();
        std::ofstream out(pdf_path, std::ios::binary);
        out.write(pdf.data(), static_cast<std::streamsize>(pdf.size()));
    }
    auto pdf = tome::doc::open_document(pdf_path.string());
    CHECK(pdf != nullptr);
    CHECK(pdf->metadata().title == "Sample PDF Book");
    CHECK(pdf->chapter_count() >= 1);
    CHECK(!pdf->chapter(0).blocks.empty());

    fs::remove_all(dir);
}

void test_typography_hyphenation_and_pagination() {
    tome::render::FontManager fonts;
    CHECK(fonts.init());

    // Dynamic font sizing & shaping (Serif + Sans + Mono embedded fonts).
    float w_small = fonts.measure_text("Typography", tome::render::FontFamily::Serif,
                                       tome::render::FontStyle::Regular, 24);
    float w_large = fonts.measure_text("Typography", tome::render::FontFamily::Serif,
                                       tome::render::FontStyle::Regular, 48);
    float w_mono = fonts.measure_text("iiii", tome::render::FontFamily::Mono,
                                      tome::render::FontStyle::Regular, 24);
    float w_mono_m = fonts.measure_text("mmmm", tome::render::FontFamily::Mono,
                                        tome::render::FontStyle::Regular, 24);
    CHECK(w_large > w_small * 1.8f);
    CHECK(std::fabs(w_mono - w_mono_m) < 0.5f);  // Monospace invariant!

    // Liang hyphenation
    tome::layout::Hyphenator hyph;
    auto pts = hyph.break_points("internationalization");
    CHECK(!pts.empty());
    CHECK(hyph.break_points("book").empty());

    // Knuth-Plass line wrapping & dynamic page count scaling.
    tome::doc::Chapter ch;
    ch.title = "Typography Test";
    std::string long_para;
    for (int i = 0; i < 45; ++i) {
        long_para += "Extraordinary internationalization and typography algorithms produce balanced paragraphs on crisp electronic paper displays. ";
    }
    tome::doc::Block blk;
    blk.type = tome::doc::BlockType::Paragraph;
    blk.spans.push_back({long_para, {}});
    ch.blocks.push_back(blk);

    tome::layout::Paginator pag(fonts);
    tome::layout::LayoutConfig cfg12;
    cfg12.viewport_w = 800;
    cfg12.viewport_h = 1000;
    cfg12.margin_x = 60;
    cfg12.font_size_pt = 10.0f;
    cfg12.dpi = 200;

    tome::layout::LayoutConfig cfg20 = cfg12;
    cfg20.font_size_pt = 20.0f;

    auto lay12 = pag.layout_chapter(ch, cfg12);
    auto lay20 = pag.layout_chapter(ch, cfg20);
    CHECK(!lay12.pages.empty());
    CHECK(lay20.pages.size() > lay12.pages.size());

    // All placed spans must stay within the viewport right margin (+ small hyphen slack).
    for (const auto& line : lay12.pages[0].lines) {
        for (const auto& sp : line.spans) {
            CHECK(sp.x + sp.width <= cfg12.viewport_w - cfg12.margin_x + 12.0f);
        }
    }

    // Serialization round-trip for SQLite pagination cache.
    auto blob = lay12.serialize_index();
    std::vector<uint32_t> out_starts;
    std::size_t out_total = 0;
    CHECK(tome::layout::ChapterLayout::deserialize_index(blob, out_starts, out_total));
    CHECK(out_starts == lay12.page_line_starts);
    CHECK(out_total == lay12.total_lines);

    // Glyph cache hits when rendering a page.
    tome::hal::mock::MockDisplay disp(cfg12.viewport_w, cfg12.viewport_h, cfg12.dpi);
    tome::render::Canvas canvas(disp.framebuffer(), disp.width(), disp.height());
    pag.render_page(lay12.pages[0], canvas, fonts, cfg12, ch.title, 0, lay12.pages.size());
    CHECK(fonts.cache_hits() > 0);
    CHECK(fonts.cache_bytes_used() <= 4u * 1024u * 1024u);
}

void test_hotspots_touch_lock_display_and_frontlight() {
    fs::path dir = make_temp_dir("hal");
    fs::path book_path = dir / "story.txt";
    {
        std::ofstream out(book_path);
        for (int i = 0; i < 40; ++i) {
            out << "Page " << i
                << ": The quick brown fox jumps over the lazy dog across the Kaleido E Ink screen repeatedly.\n\n";
        }
    }

    tome::hal::mock::MockDisplay disp(600, 800, 200);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi(30);
    tome::hal::mock::MockBluetooth bt;

    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book_path.string();
    cfg.full_refresh_interval = 4;

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    CHECK(app.current_view() == tome::ui::AppView::Reader);
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Off);  // Off by default!

    app.set_font_size(18.0f);
    CHECK(app.chapter_page_count() >= 3);
    app.render();

    // Right tap turns forward; swipe right turns back.
    input.push_tap(520, 400, 100);
    tome::hal::InputEvent ev;
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == 1);

    input.push_swipe(120, 400, 420, 400, 300);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == 0);

    // Top-Left corner: toggle Dark Mode & verify presented pixel inversion.
    uint32_t before_px = disp.presented_pixel(1, 1);
    input.push_tap(30, 30, 500);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(disp.dark_mode() == true);
    uint32_t after_px = disp.presented_pixel(1, 1);
    CHECK(after_px != before_px);

    // Bottom-Right: Brightness +, Bottom-Left: Brightness -.
    int b0 = light.brightness();
    input.push_tap(570, 770, 700);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(light.brightness() == std::min(100, b0 + 10));

    input.push_tap(30, 770, 900);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(light.brightness() == b0);

    // Frontlight warmth + perceptual PWM curve monotonicity.
    light.set_warmth(0);
    int pwm0 = light.warmth_pwm(255);
    light.set_warmth(50);
    int pwm50 = light.warmth_pwm(255);
    light.set_warmth(100);
    int pwm100 = light.warmth_pwm(255);
    CHECK(pwm0 == 0 && pwm50 > 0 && pwm50 < pwm100 && pwm100 == 255);

    // Top-Right corner: Touch Lock ON.
    input.push_tap(570, 30, 1100);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.is_touch_locked() == true);

    // Standard touch tap MUST be ignored while locked.
    input.push_tap(520, 400, 1300);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == 0);

    // Physical page-turn button MUST still work while locked!
    input.push_key(tome::hal::KeyCode::PageNext, false);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == 1);

    // Bluetooth 8BitDo Micro HID key MUST still work while locked!
    input.push_key(tome::hal::BluetoothHAL::map_8bitdo_keycode(106), true, 106);  // KEY_RIGHT
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == 2);

    input.push_key(tome::hal::BluetoothHAL::map_8bitdo_keycode(105), true, 105);  // KEY_LEFT
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == 1);

    // Long-press (>= 600ms) on Top-Right corner unlocks touch.
    input.push_tap(570, 30, 2000, 700);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.is_touch_locked() == false);

    // Verify automatic full ghosting-cleanup refresh cadence.
    CHECK(disp.refresh_stats().full_refreshes >= 1);
    CHECK(disp.refresh_stats().partial_refreshes >= 1);

    // Power button short press toggles STANDBY (NOT touch lock!).
    int bright_before_sleep = light.brightness();
    tome::hal::InputEvent pdown{tome::hal::InputEventType::KeyPress, 0, 0, 0,
                                tome::hal::KeyCode::Power, 116, 3000};
    tome::hal::InputEvent pup{tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                              tome::hal::KeyCode::Power, 116, 3150};
    app.handle_event(pdown);
    app.handle_event(pup);
    CHECK(app.is_sleeping() == true);
    CHECK(app.is_touch_locked() == false);
    CHECK(light.brightness() == 0);

    // Touch tap while sleeping must be ignored.
    std::size_t pg_sleeping = app.current_page();
    input.push_tap(520, 400, 3300);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_page() == pg_sleeping);

    // Second short press wakes and restores frontlight brightness.
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 4000});
    app.handle_event({tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 4120});
    CHECK(app.is_sleeping() == false);
    CHECK(light.brightness() == bright_before_sleep);

    // Power button long hold (>= 2000ms) triggers Power Off.
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 5000});
    app.tick(7200);
    CHECK(wifi.should_power_off() == true);
    CHECK(app.is_touch_locked() == false);

    fs::remove_all(dir);
}

void test_sqlite_wifi_usbms_bluetooth() {
    fs::path dir = make_temp_dir("sys");
    fs::create_directories(dir / ".adds" / "koreader");
    fs::create_directories(dir / ".books" / "Fantasy");
    fs::create_directories(dir / ".books" / "Electronics");
    fs::create_directories(dir / "Books");
    {
        std::ofstream(dir / ".adds" / "koreader" / "hidden.epub") << "skip";
        std::ofstream(dir / ".books" / "Fantasy" / "kobo_book.epub") << "kobo";
        std::ofstream(dir / ".books" / "Electronics" / "circuits.pdf") << "elec";
        std::ofstream(dir / "Books" / "visible.epub") << "book";
    }

    std::string db_path = (dir / "tome.db").string();
    {
        tome::library::Database db;
        CHECK(db.open(db_path));
        int found = db.scan_library_dir(dir.string());
        CHECK(found == 3);  // Skipped .adds/koreader!

        auto cats = db.list_categories();
        CHECK(cats.size() == 3);  // Electronics, Fantasy, Uncategorized
        CHECK(db.list_books_in_category("Fantasy").size() == 1);
        CHECK(db.list_books_in_category("Electronics").size() == 1);
        CHECK(db.list_books_in_category("Uncategorized").size() == 1);

        auto books = db.list_books();
        CHECK(books.size() == 3);
        tome::library::ReadingState st;
        st.book_id = books[0].id;
        st.chapter_idx = 2;
        st.page_idx = 14;
        st.font_size_pt = 16.5f;
        st.dark_mode = true;
        CHECK(db.save_reading_state(st));
        CHECK(db.set_setting("frontlight_brightness", "70"));
        CHECK(!db.list_opds_catalogs().empty());
    }

    // Reopen DB and verify persistence.
    {
        tome::library::Database db;
        CHECK(db.open(db_path));
        auto books = db.list_books();
        CHECK(books.size() == 3);
        tome::library::ReadingState loaded;
        CHECK(db.load_reading_state(books[0].id, loaded));
        CHECK(loaded.chapter_idx == 2);
        CHECK(loaded.page_idx == 14);
        CHECK(std::fabs(loaded.font_size_pt - 16.5f) < 0.01f);
        CHECK(loaded.dark_mode == true);
        CHECK(db.get_setting("frontlight_brightness") == "70");
    }

    // Wi-Fi aggressive power saving state machine.
    tome::hal::mock::MockPowerWifi wifi(10);
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Off);
    wifi.tick(1000);
    {
        tome::hal::WifiGuard g(wifi);
        CHECK(wifi.wifi_state() == tome::hal::WifiState::Connected);
        CHECK(wifi.wifi_refcount() == 1);
    }
    CHECK(wifi.wifi_refcount() == 0);
    wifi.tick(5000);
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Connected);  // Still within 10s idle window
    wifi.tick(12000);
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Off);  // Auto-disabled!
    CHECK(wifi.wifi_enable_count() == 1);
    CHECK(wifi.wifi_disable_count() == 1);

    // USBMS toggle.
    CHECK(!wifi.is_usbms_active());
    CHECK(wifi.enter_usbms("/dev/mmcblk0p3", "/mnt/onboard"));
    CHECK(wifi.is_usbms_active());
    CHECK(wifi.exit_usbms());
    CHECK(!wifi.is_usbms_active());

    // Bluetooth 8BitDo Micro pairing & key mapping.
    tome::hal::mock::MockBluetooth bt;
    CHECK(bt.set_powered(true));
    auto devs = bt.scan(1);
    CHECK(!devs.empty() && devs[0].is_8bitdo);
    CHECK(bt.pair_and_connect(devs[0].mac));
    CHECK(bt.disconnect(devs[0].mac));
    CHECK(tome::hal::BluetoothHAL::map_8bitdo_keycode(106) == tome::hal::KeyCode::BtNext);
    CHECK(tome::hal::BluetoothHAL::map_8bitdo_keycode(105) == tome::hal::KeyCode::BtPrev);
    CHECK(tome::hal::BluetoothHAL::map_8bitdo_keycode(304) == tome::hal::KeyCode::BtNext);
    CHECK(tome::hal::BluetoothHAL::map_8bitdo_keycode(305) == tome::hal::KeyCode::BtPrev);

    fs::remove_all(dir);
}

void test_opds_client_offline() {
    fs::path dir = make_temp_dir("opds");
    fs::path src_book = dir / "source.epub";
    {
        std::ofstream out(src_book, std::ios::binary);
        out << "PK_SYNTHETIC_OPDS_EPUB_PAYLOAD";
    }

    const std::string xml =
        R"(<?xml version="1.0" encoding="utf-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title>Test OPDS Catalog</title>
  <link rel="search" href="/search.xml" type="application/opensearchdescription+xml"/>
  <link rel="next" href="?page=2"/>
  <entry>
    <id>urn:book:1</id>
    <title>Frankenstein</title>
    <author><name>Mary Shelley</name></author>
    <summary>A classic public-domain novel.</summary>
    <link rel="http://opds-spec.org/acquisition" type="application/epub+zip" href="file://)" +
        src_book.string() + R"("/>
  </entry>
</feed>)";

    tome::net::OpdsFeed feed;
    CHECK(tome::net::OpdsClient::parse_feed(xml, "https://example.org/opds/root.xml", feed));
    CHECK(feed.title == "Test OPDS Catalog");
    CHECK(feed.search_url == "https://example.org/search.xml");
    CHECK(feed.entries.size() == 1);
    CHECK(feed.entries[0].title == "Frankenstein");
    CHECK(feed.entries[0].author == "Mary Shelley");

    const std::string os_xml =
        R"(<OpenSearchDescription><Url type="application/atom+xml" template="https://example.org/search?q={searchTerms}"/></OpenSearchDescription>)";
    std::string tmpl = tome::net::OpdsClient::parse_opensearch_template(os_xml);
    CHECK(tome::net::OpdsClient::expand_search_url(tmpl, "mary shelley") ==
          "https://example.org/search?q=mary%20shelley");

    // End-to-end atomic download via libcurl file:// URL inside sandbox + automatic Wi-Fi guard.
    tome::hal::mock::MockPowerWifi wifi(5);
    tome::net::OpdsClient client(wifi);
    std::string saved;
    std::string err;
    CHECK(client.download_entry(feed.entries[0], (dir / "downloads").string(), saved, {}, &err));
    CHECK(fs::exists(saved));
    CHECK(!fs::exists(saved + ".part"));
    CHECK(wifi.wifi_enable_count() == 1);
    wifi.tick(10000);
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Off);

    fs::remove_all(dir);
}

void test_kobo_monza_touch_replay() {
    // Exact raw Elan Touchscreen coordinates captured from real Kobo Libra Colour tome.log
    // (non-mirrored X, matching KOReader KoboMonza adjustABS_SwitchAxesAndMirrorY).
    int x = 0, y = 0;

    // Top-right [Settings] button tap (real 21:21:56 fb_rotate=1 tome.log)
    tome::hal::transform_kobo_monza_touch(1570, 1083, 0, 1680, 0, 1264, 1264, 1680, 0, x, y);
    CHECK(x >= 994 && x <= 1184);
    CHECK(y >= 48 && y <= 122);

    // Bottom-left [Prev] button tap
    tome::hal::transform_kobo_monza_touch(91, 160, 0, 1680, 0, 1264, 1264, 1680, 0, x, y);
    CHECK(x >= 80 && x <= 280);
    CHECK(y >= 1570 && y <= 1644);

    // Bottom-right [Next] button tap
    tome::hal::transform_kobo_monza_touch(75, 1098, 0, 1680, 0, 1264, 1264, 1680, 0, x, y);
    CHECK(x >= 984 && x <= 1184);
    CHECK(y >= 1570 && y <= 1644);

    // Book/folder row 2 tap (y in [426..554])
    tome::hal::transform_kobo_monza_touch(1206, 299, 0, 1680, 0, 1264, 1264, 1680, 0, x, y);
    CHECK(y >= 426 && y <= 554);

    // Full end-to-end UI journey at real 1264x1680 resolution using transformed coordinates.
    fs::path dir = make_temp_dir("replay");
    fs::create_directories(dir / ".books" / "SciFi");
    {
        std::ofstream(dir / ".books" / "SciFi" / "dune_notes.txt")
            << "Arrakis\n\nDesert planet typography test line repeated for pagination.\n\nSecond paragraph.";
    }
    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());

    // Tap [Settings] via real raw coordinates
    tome::hal::transform_kobo_monza_touch(1570, 1083, 0, 1680, 0, 1264, 1264, 1680, 0, x, y);
    input.push_tap(x, y, 100);
    tome::hal::InputEvent ev;
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_view() == tome::ui::AppView::Settings);

    // Tap [ <- Library ] -> returns to Library
    app.render();
    const auto* lib_btn = app.settings_view().find_hit_tag("topbar_library");
    CHECK(lib_btn != nullptr);
    if (lib_btn) {
        input.push_tap(lib_btn->x + lib_btn->w / 2, lib_btn->y + lib_btn->h / 2, 300);
        while (input.poll_event(ev, 0)) app.handle_event(ev);
    }
    CHECK(app.current_view() == tome::ui::AppView::Library);

    // Tap folder row 0 ("SciFi") -> tap book row 0 -> opens Reader
    input.push_tap(300, 220, 500);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_category() == "SciFi");
    input.push_tap(300, 220, 700);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_view() == tome::ui::AppView::Reader);

    fs::remove_all(dir);
}

static bool tap_settings_tag(tome::ui::App& app, tome::hal::mock::MockInput& input,
                             const std::string& tag, uint64_t ts) {
    app.render();
    const auto* r = app.settings_view().find_hit_tag(tag);
    if (!r) return false;
    input.push_tap(r->x + r->w / 2, r->y + r->h / 2, ts);
    tome::hal::InputEvent ev;
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    return true;
}

void test_settings_overlay_and_navigation() {
    fs::path dir = make_temp_dir("set_nav");
    fs::path book = dir / "novel.txt";
    {
        std::ofstream(book) << "Chapter One\n\nSome text to read on Kobo Libra Colour.\n\nMore text.";
    }
    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    CHECK(app.current_view() == tome::ui::AppView::Reader);

    // Top 15% activation zone opens Settings overlay
    input.push_tap(632, 120, 100);
    tome::hal::InputEvent ev;
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_view() == tome::ui::AppView::Settings);
    CHECK(app.settings_view().overlay_mode() == true);

    // Tap exposed reading area below overlay (y >= 82% of 1680 = 1377) dismisses to Reader
    app.render();
    input.push_tap(632, 1520, 300);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_view() == tome::ui::AppView::Reader);

    // Reopen Settings via top 15%
    input.push_tap(632, 100, 500);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.current_view() == tome::ui::AppView::Settings);

    // Top bar quick toggles for Wi-Fi and Bluetooth
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Off);
    CHECK(tap_settings_tag(app, input, "topbar_wifi", 700));
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Connected);
    CHECK(tap_settings_tag(app, input, "topbar_bt", 800));
    CHECK(bt.is_powered() == true);

    // Stateful breadcrumb page memory: go to Interface page 2, push a sub-menu, then pop back
    CHECK(tap_settings_tag(app, input, "tab_interface", 900));
    CHECK(app.settings_view().current_page() == 0);
    CHECK(tap_settings_tag(app, input, "iface_page_next", 1000));
    CHECK(app.settings_view().current_page() == 1);
    // Simulate entering a sub-menu from page 1 and returning via breadcrumb
    app.settings_view().push_route(tome::ui::SettingsRoute::CornerConfig, "Top-Left Corner", 0, 0);
    CHECK(app.settings_view().current_page() == 0);
    CHECK(tap_settings_tag(app, input, "crumb_1", 1100));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::Interface);
    CHECK(app.settings_view().current_page() == 1);

    // Also test Display -> Connectivity -> Wi-Fi -> crumb_0 restores Connectivity
    CHECK(tap_settings_tag(app, input, "tab_connectivity", 1200));
    CHECK(tap_settings_tag(app, input, "conn_wifi", 1300));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::Wifi);
    CHECK(tap_settings_tag(app, input, "crumb_1", 1400));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::Connectivity);

    // Leading [ <- Library ] exits reader to Library
    CHECK(tap_settings_tag(app, input, "topbar_library", 1500));
    CHECK(app.current_view() == tome::ui::AppView::Library);

    fs::remove_all(dir);
}

void test_settings_display_controls() {
    fs::path dir = make_temp_dir("set_disp");
    fs::path book = dir / "book.txt";
    { std::ofstream(book) << "Typography sample text repeated across pages."; }
    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.set_view(tome::ui::AppView::Settings);
    app.settings_view().open(tome::ui::SettingsTab::Display);

    int b0 = light.brightness();
    CHECK(tap_settings_tag(app, input, "disp_bright_plus", 100));
    CHECK(light.brightness() == std::min(100, b0 + 10));
    CHECK(tap_settings_tag(app, input, "disp_bright_minus", 200));
    CHECK(light.brightness() == b0);

    int w0 = light.warmth();
    CHECK(tap_settings_tag(app, input, "disp_warmth_plus", 300));
    CHECK(light.warmth() == std::min(100, w0 + 10));

    std::string font_before = app.layout_config().font_name;
    CHECK(tap_settings_tag(app, input, "disp_font_fam_plus", 400));
    CHECK(app.layout_config().font_name != font_before);
    CHECK(tap_settings_tag(app, input, "disp_font_fam_minus", 450));
    CHECK(app.layout_config().font_name == font_before);

    float fs0 = app.layout_config().font_size_pt;
    CHECK(tap_settings_tag(app, input, "disp_font_size_plus", 500));
    CHECK(std::fabs(app.layout_config().font_size_pt - (fs0 + 2.0f)) < 0.01f);

    // Go to Display page 2 for Screen Mode, Orientation Lock, Rotation
    CHECK(tap_settings_tag(app, input, "disp_page_next", 600));
    CHECK(tap_settings_tag(app, input, "disp_mode_1", 700));
    CHECK(disp.dark_mode() == true);
    CHECK(tap_settings_tag(app, input, "disp_orient_1", 800));
    CHECK(app.orientation_lock() == tome::hal::OrientationLock::Landscape);
    CHECK(tap_settings_tag(app, input, "disp_rot_2", 900));
    CHECK(app.screen_rotation() == 180);
    CHECK(disp.rotation() == 180);
    CHECK(app.auto_rotation() == false);
    CHECK(tap_settings_tag(app, input, "disp_rot_4", 1000));
    CHECK(app.auto_rotation() == true);

    fs::remove_all(dir);
}

void test_settings_connectivity_and_ssh() {
    fs::path dir = make_temp_dir("set_conn");
    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.set_view(tome::ui::AppView::Settings);
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);

    // Wi-Fi submenu: toggle on, scan, paginate, save & forget network, idle timer
    CHECK(tap_settings_tag(app, input, "conn_wifi", 100));
    CHECK(tap_settings_tag(app, input, "wifi_power", 200));
    CHECK(tap_settings_tag(app, input, "wifi_scan", 300));
    CHECK(tap_settings_tag(app, input, "wifi_timer_plus", 400));
    CHECK(app.settings_view().state().wifi_idle_timeout_sec == 120);
    CHECK(app.database().save_wifi_network("TestSavedNet", "secret123"));
    std::string psk;
    CHECK(app.database().get_wifi_psk("TestSavedNet", psk) && psk == "secret123");
    CHECK(app.database().forget_wifi_network("TestSavedNet"));
    CHECK(!app.database().get_wifi_psk("TestSavedNet", psk));

    // Bluetooth + 8BitDo Micro configurator & Test Mode
    CHECK(tap_settings_tag(app, input, "crumb_1", 500));
    CHECK(tap_settings_tag(app, input, "conn_bt", 600));
    CHECK(tap_settings_tag(app, input, "bt_power", 700));
    CHECK(bt.is_powered() == true);
    CHECK(tap_settings_tag(app, input, "bt_8bitdo_open", 800));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::BluetoothController);
    CHECK(tap_settings_tag(app, input, "bt8_test_mode", 900));
    CHECK(app.settings_view().bt_test_mode() == true);

    // Simulate 8BitDo Micro 'A' button press (raw code 304) in Test Mode
    app.handle_event({tome::hal::InputEventType::BluetoothHidKey, 0, 0, 0,
                      tome::hal::KeyCode::BtNext, 304, 1000});
    CHECK(app.settings_view().last_pressed_bt_button() == tome::hal::Bt8BitDoButton::A);
    CHECK(app.settings_view().selected_bt_button() == tome::hal::Bt8BitDoButton::A);

    // Reassign A button to BookmarkPage (index 5 in selectable_actions -> page 1)
    CHECK(tap_settings_tag(app, input, "bt8_page_next", 1100));
    CHECK(tap_settings_tag(app, input, "bt8_act_5", 1200));
    CHECK(app.settings_view().state().bt8bitdo_map[static_cast<std::size_t>(tome::hal::Bt8BitDoButton::A)] ==
          tome::hal::CornerAction::BookmarkPage);

    // SSH Daemon submenu: toggle ON keeps Wi-Fi alive, auth mode & port toggles
    CHECK(tap_settings_tag(app, input, "crumb_1", 1300));
    CHECK(tap_settings_tag(app, input, "conn_ssh", 1400));
    CHECK(tap_settings_tag(app, input, "ssh_toggle", 1500));
    CHECK(app.ssh_service().is_running() == true);
    CHECK(wifi.wifi_state() == tome::hal::WifiState::Connected);
    CHECK(tap_settings_tag(app, input, "ssh_auth_1", 1600));
    CHECK(app.ssh_service().auth_mode() == tome::hal::SshAuthMode::PasswordAndKey);
    CHECK(tap_settings_tag(app, input, "ssh_port_1", 1700));
    CHECK(app.ssh_service().port() == 22);
    CHECK(tap_settings_tag(app, input, "ssh_toggle", 1800));
    CHECK(app.ssh_service().is_running() == false);

    // Network Advanced pagination & toggle
    CHECK(tap_settings_tag(app, input, "crumb_1", 1900));
    CHECK(tap_settings_tag(app, input, "conn_net", 2000));
    CHECK(tap_settings_tag(app, input, "net_ip_mode", 2100));
    CHECK(app.settings_view().state().net_static_ip_enabled == true);

    fs::remove_all(dir);
}

void test_settings_interface_hotspots() {
    fs::path dir = make_temp_dir("set_iface");
    fs::path book = dir / "story.txt";
    {
        std::ofstream(book) << "Line one of a test book.\n\nLine two of the test book.\n\nLine three.";
    }
    std::string data_dir = (dir / "data").string();
    {
        tome::hal::mock::MockDisplay disp(1264, 1680, 300);
        tome::hal::mock::MockInput input;
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;
        tome::ui::AppConfig cfg;
        cfg.library_dir = dir.string();
        cfg.data_dir = data_dir;
        cfg.initial_book = book.string();

        tome::ui::App app(disp, input, light, wifi, bt, cfg);
        CHECK(app.init());
        app.set_view(tome::ui::AppView::Settings);
        app.settings_view().open(tome::ui::SettingsTab::Interface);

        // Configure Top-Left corner Tap -> BookmarkPage (index 5)
        CHECK(tap_settings_tag(app, input, "corner_card_0", 100));
        CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::CornerConfig);
        CHECK(tap_settings_tag(app, input, "corner_tap_cfg", 200));
        CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::CornerActionPicker);
        CHECK(tap_settings_tag(app, input, "pick_act_5", 300));
        CHECK(app.gestures().corner_action(tome::hal::CornerSlot::TopLeft) ==
              tome::hal::CornerAction::BookmarkPage);

        // Return to CornerConfig and assign Top-Left Hold -> ToggleWifi (index 7)
        CHECK(tap_settings_tag(app, input, "crumb_2", 400));
        CHECK(tap_settings_tag(app, input, "corner_hold_cfg", 500));
        // At 1264x1680, index 7 may be on page 0 or page 1 depending on rows per page
        app.render();
        if (!app.settings_view().find_hit_tag("pick_act_7")) {
            CHECK(tap_settings_tag(app, input, "pick_page_next", 550));
        }
        CHECK(tap_settings_tag(app, input, "pick_act_7", 600));
        CHECK(app.gestures().corner_hold_action(tome::hal::CornerSlot::TopLeft) ==
              tome::hal::CornerAction::ToggleWifi);

        // Verify runtime execution of new corner actions in Reader
        app.set_view(tome::ui::AppView::Reader);
        input.push_tap(30, 30, 800, 50);  // Single tap -> BookmarkPage
        tome::hal::InputEvent ev;
        while (input.poll_event(ev, 0)) app.handle_event(ev);
        CHECK(app.last_toast() == "Bookmarked");

        input.push_tap(30, 30, 1000, 600);  // Hold >= 500ms -> ToggleWifi
        while (input.poll_event(ev, 0)) app.handle_event(ev);
        CHECK(wifi.wifi_state() == tome::hal::WifiState::Connected);

        // Test Toggle Frontlight & Open TOC runtime helpers
        int b_before = light.brightness();
        app.execute_corner_action(tome::hal::CornerAction::ToggleFrontlight);
        CHECK(light.brightness() == 0);
        app.execute_corner_action(tome::hal::CornerAction::ToggleFrontlight);
        CHECK(light.brightness() == b_before);

        app.execute_corner_action(tome::hal::CornerAction::OpenToc);
        CHECK(app.current_view() == tome::ui::AppView::Toc);
    }

    // Reopen app and confirm corner tap/hold persisted in SQLite
    {
        tome::hal::mock::MockDisplay disp(1264, 1680, 300);
        tome::hal::mock::MockInput input;
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;
        tome::ui::AppConfig cfg;
        cfg.library_dir = dir.string();
        cfg.data_dir = data_dir;
        tome::ui::App app(disp, input, light, wifi, bt, cfg);
        CHECK(app.init());
        CHECK(app.gestures().corner_action(tome::hal::CornerSlot::TopLeft) ==
              tome::hal::CornerAction::BookmarkPage);
        CHECK(app.gestures().corner_hold_action(tome::hal::CornerSlot::TopLeft) ==
              tome::hal::CornerAction::ToggleWifi);
    }

    fs::remove_all(dir);
}

void test_custom_fonts_status_bar_and_rotation() {
    fs::path dir = make_temp_dir("fonts_status_rot");
    fs::path book = dir / "chapter_book.md";
    {
        std::ofstream f(book);
        f << "# Chapter One\n\n";
        for (int i = 0; i < 60; ++i) {
            f << "This is paragraph " << i
              << " of a synthetic book testing pagination counts and the bottom status bar.\n\n";
        }
    }

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    wifi.set_battery(73, false);

    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.fonts_dir = (fs::current_path() / "fonts").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());

    // Custom fonts loaded from fonts/ with KF Libron (KF_Libron-Regular.ttf) as default.
    if (fs::is_directory(cfg.fonts_dir)) {
        CHECK(app.fonts().has_family("KF Libron"));
        CHECK(app.fonts().has_family("JetBrains Mono NL"));
        CHECK(app.layout_config().font_name == "KF Libron");
    }

    // Bottom status bar format: <chapter name> - <battery>%, <left> / <read> / <total>
    CHECK(app.is_status_bar_visible() == true);
    std::string bar = app.reader_status_bar_text();
    CHECK(bar.find("73%") != std::string::npos);
    CHECK(bar.find(" / 1 / ") != std::string::npos);

    // Tapping bottom center zone toggles status bar off, then back on.
    app.render();
    int h = disp.height();
    int w = disp.width();
    input.push_tap(w / 2, h - 40, 100, 40);
    tome::hal::InputEvent ev;
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.is_status_bar_visible() == false);

    input.push_tap(w / 2, h - 40, 200, 40);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.is_status_bar_visible() == true);

    // Bottom-right corner hotspot still takes priority over status bar toggle.
    int b0 = light.brightness();
    input.push_tap(w - 20, h - 20, 300, 40);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(light.brightness() == std::min(100, b0 + 10));
    CHECK(app.is_status_bar_visible() == true);

    // Rotation swaps display & gesture viewport dimensions cleanly and updates page counts.
    app.set_screen_rotation(90, false);
    CHECK(disp.width() == 1680 && disp.height() == 1264);
    CHECK(app.gestures().config().width == 1680 && app.gestures().config().height == 1264);

    // In 90° landscape, tapping bottom center toggles status bar using rotated height (1264).
    input.push_tap(1680 / 2, 1264 - 30, 400, 40);
    while (input.poll_event(ev, 0)) app.handle_event(ev);
    CHECK(app.is_status_bar_visible() == false);

    // In 90° landscape, left 30% of 1680 -> PrevPage, right 30% of 1680 -> NextPage.
    tome::hal::UiAction act_right;
    app.gestures().process({tome::hal::InputEventType::TouchDown, 1500, 600, 0,
                            tome::hal::KeyCode::Unknown, 0, 500});
    act_right = app.gestures().process({tome::hal::InputEventType::TouchUp, 1500, 600, 0,
                                        tome::hal::KeyCode::Unknown, 0, 540});
    CHECK(act_right.type == tome::hal::UiActionType::NextPage);

    app.set_screen_rotation(0, false);
    CHECK(disp.width() == 1264 && disp.height() == 1680);

    // Physical Kobo Libra Colour buttons (KEY_F23=193 top, KEY_F24=194 bottom) adapt to rotation.
    CHECK(tome::hal::map_kobo_physical_key(194, 0) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(193, 0) == tome::hal::KeyCode::PagePrev);
    CHECK(tome::hal::map_kobo_physical_key(194, 90) == tome::hal::KeyCode::PagePrev);
    CHECK(tome::hal::map_kobo_physical_key(193, 90) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(194, 180) == tome::hal::KeyCode::PagePrev);
    CHECK(tome::hal::map_kobo_physical_key(193, 180) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(194, 270) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(193, 270) == tome::hal::KeyCode::PagePrev);

    fs::remove_all(dir);
}

void test_rotation_and_touch_bijection() {
    // 1. Replay real tome.log Elan Touchscreen coordinates for BOTH fb_rotate=1 and fb_rotate=3.
    int x = 0, y = 0;

    // fb_rotate=1 (21:21:56 run): top-right Settings tap raw=(1570, 1083) -> (1082, 110)
    tome::hal::transform_kobo_monza_touch(1570, 1083, 0, 1680, 0, 1264, 1264, 1680, 0, x, y, 1);
    CHECK(x >= 994 && x <= 1184);
    CHECK(y >= 48 && y <= 122);

    // fb_rotate=3 (22:12:48 run): right-side '+' tap raw=(437, 91) -> (1173, 436)
    tome::hal::transform_kobo_monza_touch(437, 91, 0, 1680, 0, 1264, 1264, 1680, 0, x, y, 3);
    CHECK(x >= 1150 && x <= 1200);
    CHECK(y >= 420 && y <= 460);

    // fb_rotate=3 (22:12:48 run): left-side '-' tap raw=(449, 1174) -> (90, 448)
    tome::hal::transform_kobo_monza_touch(449, 1174, 0, 1680, 0, 1264, 1264, 1680, 0, x, y, 3);
    CHECK(x >= 70 && x <= 120);
    CHECK(y >= 430 && y <= 470);

    // fb_rotate=3 is the exact 180° opposite of fb_rotate=1 for the same raw tap.
    int x1 = 0, y1 = 0, x3 = 0, y3 = 0;
    tome::hal::transform_kobo_monza_touch(1601, 180, 0, 1680, 0, 1264, 1264, 1680, 0, x1, y1, 1);
    tome::hal::transform_kobo_monza_touch(1601, 180, 0, 1680, 0, 1264, 1264, 1680, 0, x3, y3, 3);
    CHECK(x1 + x3 == 1263);
    CHECK(y1 + y3 == 1679);

    // 2. Algebraically verify bijection for all 4 fb_rotate x 4 app_rotation = 16 combinations!
    const int app_rots[4] = {0, 90, 180, 270};
    for (int fb_rot = 0; fb_rot < 4; ++fb_rot) {
        const int phys_w = (fb_rot == 0 || fb_rot == 2) ? 1680 : 1264;
        const int phys_h = (fb_rot == 0 || fb_rot == 2) ? 1264 : 1680;
        for (int ar : app_rots) {
            const int log_w = (ar == 90 || ar == 270) ? phys_h : phys_w;
            const int log_h = (ar == 90 || ar == 270) ? phys_w : phys_h;

            const int samples[4][2] = {
                {100, 120},
                {log_w - 101, 120},
                {100, log_h - 121},
                {log_w / 2, log_h / 2},
            };
            for (const auto& s : samples) {
                int lx = s[0], ly = s[1];
                int px = 0, py = 0;
                tome::hal::map_logical_to_physical_coords(lx, ly, phys_w, phys_h, ar, px, py);

                // Invert physical FB coords back to Elan raw coords for this fb_rotate
                int raw_x = 0, raw_y = 0;
                switch (fb_rot) {
                    case 0:
                        raw_x = (phys_w - 1) - px;
                        raw_y = (phys_h - 1) - py;
                        break;
                    case 2:
                        raw_x = px;
                        raw_y = py;
                        break;
                    case 3:
                        raw_x = py;
                        raw_y = (phys_w - 1) - px;
                        break;
                    case 1:
                    default:
                        raw_x = (phys_h - 1) - py;
                        raw_y = px;
                        break;
                }

                int out_x = 0, out_y = 0;
                tome::hal::transform_kobo_monza_touch(raw_x, raw_y, 0, 1680, 0, 1264,
                                                      log_w, log_h, ar, out_x, out_y, fb_rot);
                CHECK(std::abs(out_x - lx) <= 1);
                CHECK(std::abs(out_y - ly) <= 1);
            }
        }
    }
}

void test_standby_resume_debounce_and_cleanup() {
    fs::path dir = make_temp_dir("resume");
    fs::path book = dir / "book.txt";
    { std::ofstream(book) << "Standby resume test book content."; }

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    wifi.set_simulate_hw_suspend(true);

    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.render();

    int full_before = static_cast<int>(disp.refresh_stats().full_refreshes);
    int b0 = light.brightness();

    // Short press Power -> enters standby, suspends, resumes immediately, calls on_resume, forces FullCleanup.
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 1000});
    app.handle_event({tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 1100});
    CHECK(app.is_sleeping() == false);
    CHECK(disp.resume_count() == 1);
    CHECK(wifi.suspend_count() == 1);
    CHECK(light.brightness() == b0);
    CHECK(static_cast<int>(disp.refresh_stats().full_refreshes) >= full_before + 2);  // sleep + wake

    // Immediately inject a stale wakeup Power press/release with a wall-clock timestamp +10s later!
    // Must be debounced by monotonic clock so Tome does NOT double-sleep.
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 11000});
    app.handle_event({tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 11100});
    CHECK(app.is_sleeping() == false);
    CHECK(wifi.suspend_count() == 1);

    fs::remove_all(dir);
}

void test_settings_hitboxes_all_tabs() {
    fs::path dir = make_temp_dir("set_tabs");
    fs::path book = dir / "book.txt";
    { std::ofstream(book) << "Settings tab hitbox verification text."; }

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.set_view(tome::ui::AppView::Settings);
    app.settings_view().open(tome::ui::SettingsTab::Display);

    CHECK(tap_settings_tag(app, input, "tab_connectivity", 100));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::Connectivity);
    CHECK(tap_settings_tag(app, input, "conn_ssh", 200));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::SshDaemon);
    CHECK(tap_settings_tag(app, input, "tab_interface", 300));
    CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::Interface);
    CHECK(tap_settings_tag(app, input, "topbar_library", 400));
    CHECK(app.current_view() == tome::ui::AppView::Library);

    fs::remove_all(dir);
}

void test_every_screen_refresh_and_layout() {
    auto rects_overlap = [](const tome::hal::Rect& a, const tome::hal::Rect& b) {
        return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
    };

    auto check_non_blank = [](const tome::hal::mock::MockDisplay& disp, const char* label) {
        const int w = disp.width();
        const int h = disp.height();
        const uint32_t* fb = disp.framebuffer();
        bool has_light = false;
        bool has_dark = false;
        for (int y = 0; y < h; y += 4) {
            for (int x = 0; x < w; x += 4) {
                uint32_t px = fb[static_cast<std::size_t>(y) * w + x] & 0x00FFFFFFu;
                uint32_t r = (px >> 16) & 0xFFu;
                uint32_t g = (px >> 8) & 0xFFu;
                uint32_t b = px & 0xFFu;
                uint32_t lum = (r * 77u + g * 150u + b * 29u) >> 8;
                if (lum > 200u) has_light = true;
                if (lum < 120u) has_dark = true;
                if (has_light && has_dark) return;
            }
        }
        std::cerr << "[FAIL] screen '" << label << "' appears blank (light=" << has_light
                  << ", dark=" << has_dark << ")\n";
        ++g_failed;
    };

    auto check_hit_registry = [&](const tome::ui::HitRegistry& reg, int w, int h,
                                  bool modal_open, const char* label) {
        const auto& all = reg.entries();
        std::size_t start = 0;
        if (modal_open) {
            bool found_guard = false;
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (all[i].tag == "kb_guard") {
                    start = i + 1;  // Ignore kb_guard and everything underneath the modal.
                    found_guard = true;
                    break;
                }
            }
            if (!found_guard) {
                std::cerr << "[FAIL] screen '" << label << "' missing kb_guard while keyboard open\n";
                ++g_failed;
            }
        }

        for (std::size_t i = start; i < all.size(); ++i) {
            const auto& r = all[i].rect;
            if (r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 || r.x + r.w > w || r.y + r.h > h) {
                std::cerr << "[FAIL] screen '" << label << "' hitbox out of bounds: tag='"
                          << all[i].tag << "' rect=(" << r.x << "," << r.y << "," << r.w << ","
                          << r.h << ") screen=" << w << "x" << h << "\n";
                ++g_failed;
            }
            for (std::size_t j = i + 1; j < all.size(); ++j) {
                if (rects_overlap(r, all[j].rect)) {
                    std::cerr << "[FAIL] screen '" << label << "' overlapping hitboxes: '"
                              << all[i].tag << "' (" << r.x << "," << r.y << "," << r.w << ","
                              << r.h << ") vs '" << all[j].tag << "' (" << all[j].rect.x << ","
                              << all[j].rect.y << "," << all[j].rect.w << "," << all[j].rect.h
                              << ")\n";
                    ++g_failed;
                }
            }
        }
    };

    struct LayoutMode {
        const char* name;
        int rotation;
        bool overlay;
    };
    const LayoutMode modes[] = {
        {"portrait", 0, false},
        {"overlay", 0, true},
        {"landscape", 90, false},
    };

    for (const auto& lm : modes) {
        fs::path dir = make_temp_dir(std::string("every_screen_") + lm.name);
        fs::create_directories(dir / "Fiction");
        fs::path book = dir / "Fiction" / "Sample.md";
        {
            std::ofstream(book) << "# Chapter 1\n\nHello world from Tome.\n\n"
                                << "## Chapter 2\n\nSecond chapter text.\n";
        }

        tome::hal::mock::MockDisplay disp(1264, 1680, 300);
        tome::hal::mock::MockInput input;
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;

        tome::ui::AppConfig cfg;
        cfg.library_dir = dir.string();
        cfg.data_dir = (dir / "data").string();
        cfg.initial_book = book.string();

        tome::ui::App app(disp, input, light, wifi, bt, cfg);
        CHECK(app.init());
        if (lm.rotation != 0) {
            app.set_screen_rotation(lm.rotation, false);
        }

        const int w = disp.width();
        const int h = disp.height();

        auto verify_app_view = [&](tome::ui::AppView v, const char* label, bool check_toc = false) {
            app.set_view(v);
            app.render();
            CHECK(disp.refresh_stats().last_mode == tome::hal::RefreshMode::FullCleanup);
            check_non_blank(disp, label);
            if (check_toc) {
                check_hit_registry(app.toc_hits(), w, h, false, label);
            }
        };

        verify_app_view(tome::ui::AppView::Library, "Library_folders");
        // Enter first folder (handle_event already renders with FullCleanup)
        uint64_t full_before = disp.refresh_stats().full_refreshes;
        input.push_tap(300, 220, 100, 40);
        tome::hal::InputEvent ev;
        while (input.poll_event(ev, 0)) app.handle_event(ev);
        CHECK(disp.refresh_stats().full_refreshes > full_before);
        CHECK(disp.refresh_stats().last_mode == tome::hal::RefreshMode::FullCleanup);
        check_non_blank(disp, "Library_books");

        verify_app_view(tome::ui::AppView::Reader, "Reader");
        verify_app_view(tome::ui::AppView::Toc, "Toc", true);
        verify_app_view(tome::ui::AppView::Opds, "Opds");
        app.online_books_view().open(tome::ui::OnlineTab::Popular, false);
        verify_app_view(tome::ui::AppView::OnlineBooks, "OnlineBooks");
        check_hit_registry(app.online_books_view().hit_registry(), w, h,
                           app.online_books_view().keyboard_open(), "OnlineBooks");
        verify_app_view(tome::ui::AppView::Usbms, "Usbms");

        app.set_view(tome::ui::AppView::Settings);
        app.settings_view().set_overlay_mode(lm.overlay);

        auto verify_settings = [&](const char* label) {
            app.render();
            if (disp.refresh_stats().last_mode != tome::hal::RefreshMode::FullCleanup) {
                std::cerr << "[FAIL] " << lm.name << "/" << label
                          << " did not trigger FullCleanup (got mode="
                          << static_cast<int>(disp.refresh_stats().last_mode) << ")\n";
                ++g_failed;
            }
            check_non_blank(disp, label);
            check_hit_registry(app.settings_view().hit_registry(), w, h,
                               app.settings_view().keyboard_open(), label);
        };

        // Display p1 & p2
        app.settings_view().open(tome::ui::SettingsTab::Display);
        verify_settings("Display_p1");

        auto verify_last_full = [&](const char* label) {
            if (disp.refresh_stats().last_mode != tome::hal::RefreshMode::FullCleanup) {
                std::cerr << "[FAIL] " << lm.name << "/" << label
                          << " did not trigger FullCleanup (got mode="
                          << static_cast<int>(disp.refresh_stats().last_mode) << ")\n";
                ++g_failed;
            }
            check_non_blank(disp, label);
            check_hit_registry(app.settings_view().hit_registry(), w, h,
                               app.settings_view().keyboard_open(), label);
        };

        // In-place control update in Settings MUST use StandardText (never FastMono!)
        CHECK(tap_settings_tag(app, input, "disp_bright_plus", 200));
        CHECK(disp.refresh_stats().last_mode == tome::hal::RefreshMode::StandardText);
        CHECK(disp.refresh_stats().last_mode != tome::hal::RefreshMode::FastMono);

        app.settings_view().set_current_page(1);
        verify_settings("Display_p2");

        // Connectivity
        app.settings_view().open(tome::ui::SettingsTab::Connectivity);
        verify_settings("Connectivity");

        // Wi-Fi + power toggle (in-place StandardText) + keyboard modal
        app.settings_view().push_route(tome::ui::SettingsRoute::Wifi, "Wi-Fi");
        verify_settings("Wifi_off");

        CHECK(tap_settings_tag(app, input, "wifi_power", 300));
        CHECK(disp.refresh_stats().last_mode == tome::hal::RefreshMode::StandardText);
        CHECK(disp.refresh_stats().last_mode != tome::hal::RefreshMode::FastMono);
        check_hit_registry(app.settings_view().hit_registry(), w, h, false, "Wifi_on");

        CHECK(tap_settings_tag(app, input, "wifi_net_0", 400));
        verify_last_full("Wifi_keyboard");

        // Tap inside modal empty area; modal must absorb taps and not leak underneath.
        const auto* guard = app.settings_view().find_hit_tag("kb_guard");
        CHECK(guard != nullptr);
        if (guard) {
            int gx = guard->x + 6;
            int gy = guard->y + 6;
            input.push_tap(gx, gy, 500, 40);
            while (input.poll_event(ev, 0)) app.handle_event(ev);
            CHECK(app.settings_view().keyboard_open() == true);
            CHECK(app.settings_view().current_route() == tome::ui::SettingsRoute::Wifi);
        }
        CHECK(tap_settings_tag(app, input, "kb_cancel", 600));
        verify_last_full("Wifi_after_keyboard_close");

        // Bluetooth & 8BitDo Micro
        app.settings_view().open(tome::ui::SettingsTab::Connectivity);
        verify_settings("Connectivity_return");
        app.settings_view().push_route(tome::ui::SettingsRoute::Bluetooth, "Bluetooth");
        verify_settings("Bluetooth");
        app.settings_view().push_route(tome::ui::SettingsRoute::BluetoothController, "8BitDo Micro");
        verify_settings("BluetoothController");

        // Books API & Domains Manager
        app.settings_view().open(tome::ui::SettingsTab::Connectivity);
        verify_settings("Connectivity_bapi");
        app.settings_view().push_route(tome::ui::SettingsRoute::BooksApi, "Books API");
        verify_settings("BooksApi_p1");
        app.settings_view().set_current_page(1);
        verify_settings("BooksApi_p2");
        app.settings_view().push_route(tome::ui::SettingsRoute::BooksApiDomains, "API Domains");
        verify_settings("BooksApiDomains");

        // SSH Daemon
        app.settings_view().open(tome::ui::SettingsTab::Connectivity);
        verify_settings("Connectivity_ssh");
        app.settings_view().push_route(tome::ui::SettingsRoute::SshDaemon, "SSH Daemon");
        verify_settings("SshDaemon");

        // Network Advanced
        app.settings_view().open(tome::ui::SettingsTab::Connectivity);
        verify_settings("Connectivity_net");
        app.settings_view().push_route(tome::ui::SettingsRoute::NetworkAdvanced, "Network Advanced");
        verify_settings("NetworkAdvanced");

        // Interface p1 & p2
        app.settings_view().open(tome::ui::SettingsTab::Interface);
        verify_settings("Interface_p1");
        app.settings_view().set_current_page(1);
        verify_settings("Interface_p2");

        // Corner Config & Action Picker
        app.settings_view().open(tome::ui::SettingsTab::Interface);
        verify_settings("Interface_return");
        app.settings_view().push_route(tome::ui::SettingsRoute::CornerConfig, "Top Left", 0, 0);
        verify_settings("CornerConfig");
        app.settings_view().push_route(tome::ui::SettingsRoute::CornerActionPicker, "Single Tap", 0, 0);
        verify_settings("CornerActionPicker");

        fs::remove_all(dir);
    }
}

void test_corner_taps_disabled_in_settings_and_busy_input_queue() {
    fs::path dir = make_temp_dir("corner_busy");
    fs::create_directories(dir / "Fiction");
    fs::path book = dir / "Fiction" / "Novel.md";
    {
        std::ofstream(book) << "# Chapter 1\n\nSome text for testing corners and busy lock.\n";
    }

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;

    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.render();

    const int w = disp.width();
    const int h = disp.height();

    auto send_tap = [&](int x, int y, uint64_t t0, uint64_t dur = 40) {
        input.push_tap(x, y, t0, dur);
        tome::hal::InputEvent ev;
        while (input.poll_event(ev, 0)) app.handle_event(ev);
    };

    // 1. In Reader view, bottom-right corner tap works (brightness +10%).
    const int b0 = light.brightness();
    send_tap(w - 20, h - 20, 100, 40);
    CHECK(light.brightness() == std::min(100, b0 + 10));

    // 2. In Settings (both overlay and full-screen), corner taps & holds MUST be disabled.
    const bool dark0 = disp.dark_mode();
    const bool lock0 = app.is_touch_locked();
    const int b1 = light.brightness();
    for (bool overlay : {true, false}) {
        app.set_view(tome::ui::AppView::Settings);
        app.settings_view().set_overlay_mode(overlay);
        app.settings_view().open(tome::ui::SettingsTab::Display);
        app.render();

        // Short taps on all 4 corners
        send_tap(20, 20, 300, 40);
        send_tap(w - 20, 20, 400, 40);
        send_tap(20, h - 20, 500, 40);
        send_tap(w - 20, h - 20, 600, 40);

        // Long holds (700 ms) on all 4 corners
        send_tap(20, 20, 700, 700);
        send_tap(w - 20, 20, 1500, 700);
        send_tap(20, h - 20, 2300, 700);
        send_tap(w - 20, h - 20, 3100, 700);

        CHECK(disp.dark_mode() == dark0);
        CHECK(app.is_touch_locked() == lock0);
        CHECK(light.brightness() == b1);
    }

    // Horizontal swipe in Settings must NOT emit NextPage/PrevPage.
    {
        tome::hal::GestureConfig gc;
        gc.width = w;
        gc.height = h;
        tome::hal::GestureRecognizer gr(gc);
        gr.set_ui_mode(true);
        gr.process({tome::hal::InputEventType::TouchDown, 900, 500, 0,
                    tome::hal::KeyCode::Unknown, 0, 100});
        auto sw = gr.process({tome::hal::InputEventType::TouchUp, 200, 500, 0,
                              tome::hal::KeyCode::Unknown, 0, 220});
        CHECK(sw.type == tome::hal::UiActionType::TapPoint);
    }

    // 3. Busy indicator renders dark bottom bar & blocks touch events.
    app.set_view(tome::ui::AppView::Library);
    app.render();
    app.show_busy_indicator("Opening book...", 50);
    CHECK(app.is_busy() == true);
    CHECK(app.busy_text() == "Opening book...");
    // Bottom bar pixels at y = h - 28 should be dark (0x00141414).
    const uint32_t bar_px = disp.framebuffer()[static_cast<std::size_t>(h - 28) * w + 10] & 0x00FFFFFFu;
    CHECK(bar_px == 0x00141414u);

    // Direct touch events while busy MUST be ignored.
    app.handle_event({tome::hal::InputEventType::TouchDown, w - 50, 80, 0,
                      tome::hal::KeyCode::Unknown, 0, 4000});
    app.handle_event({tome::hal::InputEventType::TouchUp, w - 50, 80, 0,
                      tome::hal::KeyCode::Unknown, 0, 4040});
    CHECK(app.current_view() == tome::ui::AppView::Library);

    // Push 5 stray taps into MockInput queue while busy; clearing busy MUST drain all of them.
    for (int i = 0; i < 5; ++i) {
        input.push_tap(300, 220, 4100 + static_cast<uint64_t>(i * 100), 40);
    }
    CHECK(input.queued_count() == 10);
    const int drains_before = input.drain_count();
    app.clear_busy_indicator();
    CHECK(app.is_busy() == false);
    CHECK(input.drain_count() == drains_before + 1);
    CHECK(input.queued_count() == 0);

    // open_book() must also drain stale queued inputs accumulated during load.
    input.push_tap(300, 220, 5000, 40);
    const int drains_before_open = input.drain_count();
    CHECK(app.open_book(book.string()));
    CHECK(input.drain_count() > drains_before_open);
    CHECK(input.queued_count() == 0);

    // Post-busy cooldown drops an immediate touch right after clear_busy_indicator().
    {
        tome::hal::mock::MockDisplay d2(1264, 1680, 300);
        tome::hal::mock::MockInput i2;
        tome::hal::mock::MockFrontlight l2;
        tome::hal::mock::MockPowerWifi w2;
        tome::hal::mock::MockBluetooth b2;
        tome::ui::AppConfig c2;
        c2.library_dir = dir.string();
        c2.data_dir = (dir / "data2").string();
        c2.initial_book = book.string();
        c2.post_busy_cooldown_ms = 200;
        tome::ui::App app2(d2, i2, l2, w2, b2, c2);
        CHECK(app2.init());
        const int br0 = l2.brightness();
        // Immediate tap right after init() -> open_book() cooldown should be dropped.
        app2.handle_event({tome::hal::InputEventType::TouchDown, w - 20, h - 20, 0,
                           tome::hal::KeyCode::Unknown, 0, 100});
        app2.handle_event({tome::hal::InputEventType::TouchUp, w - 20, h - 20, 0,
                           tome::hal::KeyCode::Unknown, 0, 140});
        CHECK(l2.brightness() == br0);
    }

    fs::remove_all(dir);
}

void test_kaleido_blue_noise_and_cielab() {
    // 1. Blue-noise 64x64 mask histogram must be strictly uniform (16 entries per bin 0..255).
    const uint8_t* mask = tome::render::blue_noise_mask_64x64();
    std::array<int, 256> hist{};
    for (int i = 0; i < 4096; ++i) {
        ++hist[mask[i]];
    }
    for (int b = 0; b < 256; ++b) {
        CHECK(hist[static_cast<std::size_t>(b)] == 16);
    }

    // 2. Neutral grays stay strictly neutral (R==G==B, zero CFA color bleed).
    for (int g = 0; g <= 255; g += 15) {
        uint32_t out = tome::render::map_kaleido_pixel(
            static_cast<uint8_t>(g), static_cast<uint8_t>(g), static_cast<uint8_t>(g), g % 64, g / 4);
        uint8_t r = static_cast<uint8_t>((out >> 16) & 0xFFu);
        uint8_t gc = static_cast<uint8_t>((out >> 8) & 0xFFu);
        uint8_t b = static_cast<uint8_t>(out & 0xFFu);
        CHECK(r == gc && gc == b);
    }
    CHECK(tome::render::map_kaleido_pixel(8, 8, 8, 0, 0) == 0x00000000u);
    CHECK(tome::render::map_kaleido_pixel(250, 250, 250, 0, 0) == 0x00FFFFFFu);

    // 3. Chromatic pixels quantize strictly to Kaleido 3 4,096-color (RGB444, multiples of 17)
    //    and receive CIELAB vibrance/CFA lightness lift.
    tome::render::KaleidoConfig cfg;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            uint32_t out = tome::render::map_kaleido_pixel(160, 70, 50, x, y, cfg);
            uint8_t r = static_cast<uint8_t>((out >> 16) & 0xFFu);
            uint8_t g = static_cast<uint8_t>((out >> 8) & 0xFFu);
            uint8_t b = static_cast<uint8_t>(out & 0xFFu);
            CHECK((r % 17) == 0);
            CHECK((g % 17) == 0);
            CHECK((b % 17) == 0);
        }
    }
    tome::render::KaleidoConfig no_dither = cfg;
    no_dither.enable_blue_noise = false;
    uint32_t lifted = tome::render::map_kaleido_pixel(120, 60, 60, 0, 0, no_dither);
    CHECK(((lifted >> 16) & 0xFFu) >= 120u);

    // 4. Glyph contrast sharpening preserves endpoints and boosts mid-high stems.
    CHECK(tome::render::sharpen_eink_glyph_alpha(0) == 0);
    CHECK(tome::render::sharpen_eink_glyph_alpha(255) == 255);
    CHECK(tome::render::sharpen_eink_glyph_alpha(128) > 128);

    // 5. Fast color detector distinguishes grayscale pages from color pages.
    std::vector<uint32_t> gray_buf(256, 0x00404040u);
    CHECK(!tome::render::buffer_has_color(gray_buf.data(), gray_buf.size()));
    std::vector<uint32_t> color_buf(256, 0x00FFFFFFu);
    for (int i = 0; i < 16; ++i) color_buf[static_cast<std::size_t>(i)] = 0x00FF2020u;
    CHECK(tome::render::buffer_has_color(color_buf.data(), color_buf.size()));
}

void test_slate_dirty_region_diffing() {
    tome::hal::mock::MockDisplay disp(200, 120, 300);
    disp.clear(0xFF);
    disp.flush_full(tome::hal::RefreshMode::FullCleanup);
    const auto s0 = disp.refresh_stats();
    CHECK(s0.full_refreshes == 1);
    CHECK(s0.last_region.w == 200 && s0.last_region.h == 120);

    // Identical StandardText flush must be skipped as a no-op.
    disp.flush_full(tome::hal::RefreshMode::StandardText);
    const auto s1 = disp.refresh_stats();
    CHECK(s1.skipped_noop_refreshes == 1);
    CHECK(s1.partial_refreshes == s0.partial_refreshes);

    // Modifying a 40x20 rect inside a full-screen StandardText flush shrinks to 40x20 (800 px).
    tome::render::Canvas c(disp.framebuffer(), disp.width(), disp.height());
    c.fill_rect({30, 25, 40, 20}, 0x00101010u);
    disp.flush_full(tome::hal::RefreshMode::StandardText);
    const auto s2 = disp.refresh_stats();
    CHECK(s2.partial_refreshes == s0.partial_refreshes + 1);
    CHECK(s2.last_region.x == 30 && s2.last_region.y == 25);
    CHECK(s2.last_region.w == 40 && s2.last_region.h == 20);
    CHECK(s2.pixels_updated == s0.pixels_updated + 800u);

    // FullCleanup always flushes the full requested region even with no pixel delta.
    disp.flush_full(tome::hal::RefreshMode::FullCleanup);
    const auto s3 = disp.refresh_stats();
    CHECK(s3.full_refreshes == 2);
    CHECK(s3.last_region.w == 200 && s3.last_region.h == 120);
}

void test_palm_rejection_and_stylus_fast_path() {
    tome::hal::PalmRejectionFilter filter;
    CHECK(!filter.should_suppress_finger(100, 0));   // normal finger allowed
    CHECK(filter.should_suppress_finger(100, 2));    // MT_TOOL_PALM always suppressed

    filter.on_pen_event(500, true);
    CHECK(filter.should_suppress_finger(510, 0));    // finger suppressed while pen active
    filter.on_pen_event(600, false);
    CHECK(filter.should_suppress_finger(700, 0));    // still in 250ms cooldown
    CHECK(!filter.should_suppress_finger(900, 0));   // allowed after cooldown

    fs::path dir = make_temp_dir("stylus_fast");
    fs::path book = dir / "note.txt";
    { std::ofstream(book) << "Stylus test page with plenty of blank paper margin."; }

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.render();

    const uint64_t full_before = disp.refresh_stats().full_refreshes;
    const uint64_t stylus_before = disp.refresh_stats().stylus_flushes;

    app.handle_event({tome::hal::InputEventType::StylusDown, 200, 300, 0,
                      tome::hal::KeyCode::Unknown, 0, 1000, 512, false});
    app.handle_event({tome::hal::InputEventType::StylusMove, 260, 340, 0,
                      tome::hal::KeyCode::Unknown, 0, 1016, 768, false});
    app.handle_event({tome::hal::InputEventType::StylusUp, 300, 360, 0,
                      tome::hal::KeyCode::Unknown, 0, 1032, 0, false});

    const auto st = disp.refresh_stats();
    CHECK(st.full_refreshes == full_before);  // zero full redraws
    CHECK(st.stylus_flushes == stylus_before + 3u);
    CHECK(st.last_mode == tome::hal::RefreshMode::FastStylus);
    // Midpoint pixel along the stroke must be inked directly into presented framebuffer.
    CHECK(disp.presented_pixel(230, 320) == 0x00141414u);

    fs::remove_all(dir);
}

void test_zero_polling_timeout_and_pdf_prerender() {
    fs::path dir = make_temp_dir("zero_poll");
    fs::path book = dir / "idle.txt";
    { std::ofstream(book) << "Idle epoll deep-sleep verification."; }

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    cfg.initial_book = book.string();

    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());
    app.tick(1000);

    // Completely idle with Wi-Fi off -> infinite timeout (-1) for CPU deep sleep.
    CHECK(app.compute_next_poll_timeout_ms(1000) == -1);

    // Active toast -> finite positive timeout bounded to toast expiry.
    app.toggle_dark_mode();
    int toast_timeout = app.compute_next_poll_timeout_ms(1000);
    CHECK(toast_timeout > 0 && toast_timeout <= 2500);

    // Expire toast -> back to -1.
    app.tick(5000);
    CHECK(app.compute_next_poll_timeout_ms(5000) == -1);

    // Holding power button -> finite timer wakeup.
    app.handle_event({tome::hal::InputEventType::KeyPress, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 6000});
    int pwr_timeout = app.compute_next_poll_timeout_ms(6200);
    CHECK(pwr_timeout > 0 && pwr_timeout <= 2000);
    app.handle_event({tome::hal::InputEventType::KeyRelease, 0, 0, 0,
                      tome::hal::KeyCode::Power, 116, 6250});

    fs::remove_all(dir);
}

void test_buttons_accel_autorotate_and_bt_feedback() {
    // 1. Physical button mapping accounts for both app_rotation and kernel fb_rotate.
    // fb_rotate=1 (default): KEY_F24 (194) is bottom -> PageNext, KEY_F23 (193) is top -> PagePrev.
    CHECK(tome::hal::map_kobo_physical_key(194, 0, 1) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(193, 0, 1) == tome::hal::KeyCode::PagePrev);
    CHECK(tome::hal::map_kobo_physical_key(194, 180, 1) == tome::hal::KeyCode::PagePrev);
    CHECK(tome::hal::map_kobo_physical_key(193, 180, 1) == tome::hal::KeyCode::PageNext);

    // fb_rotate=3 (180° opposite of fb_rotate=1): buttons are inverted at app_rot=0, flipped back at app_rot=180.
    CHECK(tome::hal::map_kobo_physical_key(194, 0, 3) == tome::hal::KeyCode::PagePrev);
    CHECK(tome::hal::map_kobo_physical_key(193, 0, 3) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(194, 180, 3) == tome::hal::KeyCode::PageNext);
    CHECK(tome::hal::map_kobo_physical_key(193, 180, 3) == tome::hal::KeyCode::PagePrev);

    // 2. Accelerometer EV_MSC:MSC_RAW orientation helper.
    int deg = -1;
    CHECK(tome::hal::map_kobo_accel_msc_raw(0x18, deg) && deg == 0);
    CHECK(tome::hal::map_kobo_accel_msc_raw(0x19, deg) && deg == 90);
    CHECK(tome::hal::map_kobo_accel_msc_raw(0x17, deg) && deg == 180);
    CHECK(tome::hal::map_kobo_accel_msc_raw(0x1a, deg) && deg == 270);
    CHECK(!tome::hal::map_kobo_accel_msc_raw(0x1b, deg));
    CHECK(!tome::hal::map_kobo_accel_msc_raw(0x1c, deg));

    // 3. App auto-rotation responds to OrientationChanged and respects OrientationLock & auto_rotation flag.
    struct FailingBt : tome::hal::mock::MockBluetooth {
        bool fail_enable = false;
        bool set_powered(bool on) override {
            if (on && fail_enable) return false;
            return tome::hal::mock::MockBluetooth::set_powered(on);
        }
    };

    fs::path dir = make_temp_dir("autorot_bt");
    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    FailingBt bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();
    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());

    // Default auto_rotation should be enabled on fresh install.
    CHECK(app.auto_rotation() == true);

    auto send_orient = [&](int target_deg, uint64_t ts) {
        tome::hal::InputEvent ev{};
        ev.type = tome::hal::InputEventType::OrientationChanged;
        ev.orientation_deg = target_deg;
        ev.timestamp_ms = ts;
        app.handle_event(ev);
    };

    // MockDisplay has fb_rotate() == 1 (fb_deg == 0).
    send_orient(180, 1000);
    CHECK(app.screen_rotation() == 180);
    CHECK(disp.rotation() == 180);

    // Portrait lock allows 0/180, ignores 90/270.
    app.set_orientation_lock(tome::hal::OrientationLock::Portrait);
    send_orient(90, 1100);
    CHECK(app.screen_rotation() == 180);
    send_orient(0, 1200);
    CHECK(app.screen_rotation() == 0);

    // Landscape lock allows 90/270, ignores 0/180.
    app.set_orientation_lock(tome::hal::OrientationLock::Landscape);
    send_orient(180, 1300);
    CHECK(app.screen_rotation() == 0);
    send_orient(270, 1400);
    CHECK(app.screen_rotation() == 270);

    // Manual fixed rotation disables auto-rotation.
    app.set_orientation_lock(tome::hal::OrientationLock::Unlocked);
    app.set_screen_rotation(90, false);
    send_orient(0, 1500);
    CHECK(app.screen_rotation() == 90);

    // 4. Bluetooth toggle reports honest toast on failure vs success.
    bt.fail_enable = true;
    app.toggle_bluetooth();
    CHECK(app.last_toast() == "Bluetooth failed");
    CHECK(!bt.is_powered());

    bt.fail_enable = false;
    app.toggle_bluetooth();
    CHECK(app.last_toast() == "Bluetooth ON");
    CHECK(bt.is_powered());

    app.toggle_bluetooth();
    CHECK(app.last_toast() == "Bluetooth OFF");
    CHECK(!bt.is_powered());

    fs::remove_all(dir);
}

void test_mtk_bluedroid_dbus_parser() {
    const std::string sample = R"(method return time=1700000000.000000 sender=:1.42 -> destination=:1.50 serial=7 reply_serial=2
   array [
      dict entry(
         object path "/org/bluez/hci0"
         array [
            dict entry(
               string "org.bluez.Adapter1"
               array [
                  dict entry(
                     string "Powered"
                     variant                         boolean true
                  )
               ]
            )
         ]
      )
      dict entry(
         object path "/org/bluez/hci0/dev_E4_17_D8_AA_BB_CC"
         array [
            dict entry(
               string "org.bluez.Device1"
               array [
                  dict entry(
                     string "Address"
                     variant                         string "E4:17:D8:AA:BB:CC"
                  )
                  dict entry(
                     string "Name"
                     variant                         string "8BitDo Micro gamepad"
                  )
                  dict entry(
                     string "Paired"
                     variant                         boolean true
                  )
                  dict entry(
                     string "Connected"
                     variant                         boolean false
                  )
               ]
            )
         ]
      )
      dict entry(
         object path "/org/bluez/hci0/dev_11_22_33_44_55_66/service0001"
         array [
         ]
      )
      dict entry(
         object path "/org/bluez/hci0/dev_4A_F9_7A_B2_F6_69"
         array [
            dict entry(
               string "org.bluez.Device1"
               array [
                  dict entry(
                     string "Name"
                     variant                         string ""
                  )
                  dict entry(
                     string "Paired"
                     variant                         boolean false
                  )
                  dict entry(
                     string "Connected"
                     variant                         boolean false
                  )
               ]
            )
         ]
      )
      dict entry(
         object path "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF"
         array [
            dict entry(
               string "org.bluez.Device1"
               array [
                  dict entry(
                     string "Paired"
                     variant                         boolean false
                  )
                  dict entry(
                     string "Connected"
                     variant                         boolean true
                  )
               ]
            )
         ]
      )
   ]
)";

    auto devs = tome::hal::parse_mtk_bluedroid_objects(sample);
    CHECK(devs.size() == 2);
    if (devs.size() == 2) {
        CHECK(devs[0].mac == "E4:17:D8:AA:BB:CC");
        CHECK(devs[0].name == "8BitDo Micro gamepad");
        CHECK(devs[0].paired == true);
        CHECK(devs[0].connected == false);
        CHECK(devs[0].is_8bitdo == true);

        CHECK(devs[1].mac == "AA:BB:CC:DD:EE:FF");
        CHECK(devs[1].name == "AA:BB:CC:DD:EE:FF");  // Unnamed fallback to MAC
        CHECK(devs[1].paired == false);
        CHECK(devs[1].connected == true);
        CHECK(devs[1].is_8bitdo == false);
    }
}

void test_bt_kmode_forget_and_ssh_password_only() {
    using tome::hal::Bt8BitDoButton;
    using tome::hal::bt8bitdo_from_raw_code;

    // 8BitDo Micro K-mode factory default letter codes
    CHECK(bt8bitdo_from_raw_code(46) == Bt8BitDoButton::Up);     // KEY_C
    CHECK(bt8bitdo_from_raw_code(32) == Bt8BitDoButton::Down);   // KEY_D
    CHECK(bt8bitdo_from_raw_code(18) == Bt8BitDoButton::Left);   // KEY_E
    CHECK(bt8bitdo_from_raw_code(33) == Bt8BitDoButton::Right);  // KEY_F
    CHECK(bt8bitdo_from_raw_code(34) == Bt8BitDoButton::A);      // KEY_G
    CHECK(bt8bitdo_from_raw_code(36) == Bt8BitDoButton::B);      // KEY_J
    CHECK(bt8bitdo_from_raw_code(35) == Bt8BitDoButton::X);      // KEY_H
    CHECK(bt8bitdo_from_raw_code(23) == Bt8BitDoButton::Y);      // KEY_I
    CHECK(bt8bitdo_from_raw_code(37) == Bt8BitDoButton::L);      // KEY_K
    CHECK(bt8bitdo_from_raw_code(49) == Bt8BitDoButton::L2);     // KEY_N
    CHECK(bt8bitdo_from_raw_code(50) == Bt8BitDoButton::R);      // KEY_M
    CHECK(bt8bitdo_from_raw_code(24) == Bt8BitDoButton::R2);     // KEY_O
    CHECK(bt8bitdo_from_raw_code(38) == Bt8BitDoButton::Minus);  // KEY_L
    CHECK(bt8bitdo_from_raw_code(31) == Bt8BitDoButton::Plus);   // KEY_S

    fs::path dir = make_temp_dir("bt_ssh_pw");
    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();

    {
        tome::hal::mock::MockDisplay disp(1264, 1680, 300);
        tome::hal::mock::MockInput input;
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;

        // Direct MockBluetooth::remove_device check
        CHECK(bt.set_powered(true));
        auto initial = bt.known_devices();
        CHECK(!initial.empty());
        CHECK(bt.pair_and_connect(initial[0].mac));
        CHECK(!bt.remove_device("00:00:00:00:00:00"));

        tome::ui::App app(disp, input, light, wifi, bt, cfg);
        CHECK(app.init());
        app.set_view(tome::ui::AppView::Settings);
        app.settings_view().open(tome::ui::SettingsTab::Connectivity);

        // Forget button removes paired device from Bluetooth submenu list
        CHECK(tap_settings_tag(app, input, "conn_bt", 100));
        CHECK(tap_settings_tag(app, input, "bt_forget_0", 200));
        CHECK(bt.known_devices().empty());

        // SSH Password Only mode: cannot start with empty password
        CHECK(tap_settings_tag(app, input, "crumb_1", 300));
        CHECK(tap_settings_tag(app, input, "conn_ssh", 400));
        CHECK(tap_settings_tag(app, input, "ssh_auth_2", 500));
        CHECK(app.ssh_service().auth_mode() == tome::hal::SshAuthMode::PasswordOnly);
        CHECK(tap_settings_tag(app, input, "ssh_toggle", 600));
        CHECK(app.ssh_service().is_running() == false);
        CHECK(app.last_toast() == "Set an SSH password first");

        // Configure password via on-screen keyboard and verify SSH starts & persists
        CHECK(tap_settings_tag(app, input, "ssh_password", 700));
        CHECK(app.settings_view().keyboard_open() == true);
        CHECK(tap_settings_tag(app, input, "kb_key_k", 710));
        CHECK(tap_settings_tag(app, input, "kb_key_o", 720));
        CHECK(tap_settings_tag(app, input, "kb_key_b", 730));
        CHECK(tap_settings_tag(app, input, "kb_key_o", 740));
        CHECK(tap_settings_tag(app, input, "kb_save", 750));
        CHECK(app.settings_view().keyboard_open() == false);
        CHECK(app.ssh_service().password() == "kobo");
        CHECK(tap_settings_tag(app, input, "ssh_toggle", 760));
        CHECK(app.ssh_service().is_running() == true);
        CHECK(app.ssh_service().stop());
    }

    // Verify persistence across reload
    {
        tome::hal::mock::MockDisplay disp(1264, 1680, 300);
        tome::hal::mock::MockInput input;
        tome::hal::mock::MockFrontlight light;
        tome::hal::mock::MockPowerWifi wifi;
        tome::hal::mock::MockBluetooth bt;
        tome::ui::App app2(disp, input, light, wifi, bt, cfg);
        CHECK(app2.init());
        CHECK(app2.ssh_service().auth_mode() == tome::hal::SshAuthMode::PasswordOnly);
        CHECK(app2.ssh_service().password() == "kobo");
    }

    fs::remove_all(dir);
}

void test_koreader_one_off_sync() {
    using tome::library::load_koreader_metadata;
    using tome::library::parse_koreader_metadata_text;

    // 1. Parse realistic KOReader EPUB & PDF metadata snippets
    const std::string epub_lua = R"(
return {
    ["doc_pages"] = 443,
    ["last_xpointer"] = "/body/DocFragment[7]/body/p[3]/text().295",
    ["percent_finished"] = 0.57706049778962,
    ["summary"] = {
        ["status"] = "reading",
    },
}
)";
    auto em = parse_koreader_metadata_text(epub_lua);
    CHECK(em.found);
    CHECK(em.has_percent);
    CHECK(std::abs(em.percent_finished - 0.577f) < 0.01f);
    CHECK(em.doc_pages == 443);
    CHECK(em.doc_fragment == 7);
    CHECK(!em.finished);

    const std::string pdf_lua = R"(
return {
    ["doc_pages"] = 223,
    ["last_page"] = 29,
    ["percent_finished"] = 0.13004484304933,
    ["summary"] = {
        ["status"] = "complete",
    },
}
)";
    auto pm = parse_koreader_metadata_text(pdf_lua);
    CHECK(pm.found);
    CHECK(pm.last_page == 29);
    CHECK(pm.doc_pages == 223);
    CHECK(pm.finished);

    // 2. End-to-end one-off sync via scan_library_dir & App::open_book
    fs::path dir = make_temp_dir("ko_sync");
    fs::path books_dir = dir / ".books" / "SciFi";
    fs::create_directories(books_dir);

    fs::path book1 = books_dir / "Novel.EPUB";
    fs::path book1_sdr = books_dir / "Novel.sdr";
    fs::create_directories(book1_sdr);
    {
        std::ofstream out(book1);
        for (int i = 0; i < 6; ++i) {
            out << "# Chapter " << (i + 1) << "\n\n";
            for (int p = 0; p < 18; ++p) {
                out << "Paragraph " << p << " in chapter " << (i + 1)
                    << " with enough words to create multiple pages on screen for testing. ";
            }
            out << "\n\n";
        }
    }
    {
        std::ofstream out(book1_sdr / "metadata.EPUB.lua");
        out << R"(
return {
    ["percent_finished"] = 0.5,
    ["last_xpointer"] = "/body/DocFragment[3]/body/p[1]/text().0",
    ["summary"] = { ["status"] = "reading" },
}
)";
    }

    // Book 2: finished via status = "complete"
    fs::path book2 = books_dir / "Finished.md";
    fs::path book2_sdr = books_dir / "Finished.sdr";
    fs::create_directories(book2_sdr);
    {
        std::ofstream out(book2);
        out << "# Done Book\n\nSome completed reading text.\n";
    }
    {
        std::ofstream out(book2_sdr / "metadata.md.lua");
        out << R"(
return {
    ["percent_finished"] = 0.99,
    ["summary"] = { ["status"] = "complete" },
}
)";
    }

    // Book 3: no .sdr directory
    fs::path book3 = books_dir / "Plain.md";
    {
        std::ofstream out(book3);
        out << "# Plain Book\n\nNo sidecar metadata here.\n";
    }

    CHECK(!load_koreader_metadata(book3.string()).found);

    tome::ui::AppConfig cfg;
    cfg.library_dir = dir.string();
    cfg.data_dir = (dir / "data").string();

    tome::hal::mock::MockDisplay disp(1264, 1680, 300);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight light;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::App app(disp, input, light, wifi, bt, cfg);
    CHECK(app.init());

    // Verify scan imported metadata into DB & list_books()
    tome::library::BookRecord r1, r2, r3;
    CHECK(app.database().get_book_by_path(book1.string(), r1));
    CHECK(app.database().get_book_by_path(book2.string(), r2));
    CHECK(app.database().get_book_by_path(book3.string(), r3));

    tome::library::ReadingState s1, s2, s3;
    CHECK(app.database().load_reading_state(r1.id, s1));
    CHECK(s1.koreader_synced == 1);
    CHECK(std::abs(s1.percent_finished - 0.5f) < 0.01f);
    CHECK(!s1.finished);

    CHECK(app.database().load_reading_state(r2.id, s2));
    CHECK(s2.koreader_synced == 1);
    CHECK(s2.finished == true);

    CHECK(!app.database().load_reading_state(r3.id, s3));

    bool saw_b1_pct = false, saw_b2_fin = false;
    for (const auto& b : app.database().list_books()) {
        if (b.id == r1.id && std::abs(b.percent_finished - 0.5f) < 0.01f) saw_b1_pct = true;
        if (b.id == r2.id && b.finished) saw_b2_fin = true;
    }
    CHECK(saw_b1_pct);
    CHECK(saw_b2_fin);

    // Open book1 (note: markdown content stored in .EPUB? Use book2/markdown? Check!)
    // Actually open_book dispatches by extension, so rename test check to a .md with .sdr for real open!
    fs::path book4 = books_dir / "OpenSync.md";
    fs::path book4_sdr = books_dir / "OpenSync.sdr";
    fs::create_directories(book4_sdr);
    {
        std::ofstream out(book4);
        out << "# Open Sync\n\n";
        for (int i = 0; i < 60; ++i) {
            out << "## Section " << i << "\n\n"
                << "This is a long paragraph designed to span many pages so that a 50 percent "
                << "KOReader sync lands strictly past the first page of the document. "
                << "More filler words to make pagination deterministic and multi-page.\n\n";
        }
    }
    {
        std::ofstream out(book4_sdr / "metadata.md.lua");
        out << R"(
return {
    ["percent_finished"] = 0.5,
    ["summary"] = { ["status"] = "reading" },
}
)";
    }

    CHECK(app.open_book(book4.string()));
    tome::library::BookRecord r4;
    CHECK(app.database().get_book_by_path(book4.string(), r4));
    tome::library::ReadingState s4;
    CHECK(app.database().load_reading_state(r4.id, s4));
    CHECK(s4.koreader_synced == 2);  // Resolved once!
    CHECK(s4.page_idx > 0 || s4.chapter_idx > 0);

    // Update KOReader file to 95% and re-scan — Tome MUST NOT overwrite resolved state!
    {
        std::ofstream out(book4_sdr / "metadata.md.lua");
        out << R"(
return {
    ["percent_finished"] = 0.95,
    ["summary"] = { ["status"] = "complete" },
}
)";
    }
    const std::size_t saved_ch = s4.chapter_idx;
    const std::size_t saved_pg = s4.page_idx;
    app.database().scan_library_dir(dir.string());
    tome::library::ReadingState s4_after;
    CHECK(app.database().load_reading_state(r4.id, s4_after));
    CHECK(s4_after.koreader_synced == 2);
    CHECK(s4_after.chapter_idx == saved_ch);
    CHECK(s4_after.page_idx == saved_pg);
    CHECK(!s4_after.finished);

    fs::remove_all(dir);
}

void test_json_lite() {
    using tome::net::JsonValue;
    JsonValue v;
    std::string err;
    std::string sample = R"JSON({
        "success": 1,
        "flag": true,
        "empty": null,
        "pi": 3.14159,
        "text": "hello \"world\"\nline2\u0021",
        "unicode": "\u00e9",
        "arr": [1, 2, {"nested": "ok"}]
    })JSON";
    CHECK(JsonValue::parse(sample, v, &err));
    CHECK(v.is_object());
    CHECK(v.get("success").as_int64() == 1);
    CHECK(v.get("flag").as_bool() == true);
    CHECK(v.get("empty").is_null());
    CHECK(std::fabs(v.get("pi").as_double() - 3.14159) < 1e-6);
    CHECK(v.get("text").as_string() == "hello \"world\"\nline2!");
    CHECK(v.get("unicode").as_string() == "\xC3\xA9");
    CHECK(v.get("arr").size() == 3);
    CHECK(v.get("arr").at(2).get("nested").as_string() == "ok");
    CHECK(v.get("missing").is_null());

    // Round-trip dump & re-parse
    JsonValue roundtrip;
    CHECK(JsonValue::parse(v.dump(), roundtrip, &err));
    CHECK(roundtrip.get("text").as_string() == "hello \"world\"\nline2!");

    // Malformed JSON must fail cleanly
    JsonValue bad;
    CHECK(!JsonValue::parse("{unterminated", bad, &err));
    CHECK(!JsonValue::parse("[1, 2,]", bad, &err));
    CHECK(!JsonValue::parse("123 trailing", bad, &err));
}

void test_embedded_domains_and_db() {
    std::size_t count = 0;
    const auto* defs = tome::net::embedded_domains(count);
    CHECK(defs != nullptr);
    CHECK(count >= 2);
    bool found_sk = false;
    bool found_mortimer = false;
    for (std::size_t i = 0; i < count; ++i) {
        if (std::string(defs[i].domain) == "thieznbooksapi.sk") found_sk = true;
        if (std::string(defs[i].domain) == "mortimer.nl") found_mortimer = true;
    }
    CHECK(found_sk);
    CHECK(found_mortimer);

    fs::path dir = make_temp_dir("bapi_domains_db");
    tome::library::Database db;
    CHECK(db.open((dir / "tome.db").string()));
    auto list = db.list_api_domains();
    CHECK(list.size() == count);

    CHECK(db.upsert_api_domain({"custom.example.org", true, false, true, 0}));
    CHECK(db.list_api_domains().size() == count + 1);
    CHECK(db.set_api_domain_blocked_until("custom.example.org", 9999999999LL));
    bool found_custom = false;
    for (const auto& d : db.list_api_domains()) {
        if (d.domain == "custom.example.org") {
            found_custom = true;
            CHECK(d.is_custom);
            CHECK(d.blocked_until == 9999999999LL);
        }
    }
    CHECK(found_custom);

    CHECK(db.delete_api_domain("custom.example.org"));
    CHECK(db.list_api_domains().size() == count);

    CHECK(db.upsert_api_domain({"another.local", true, false, true, 0}));
    CHECK(db.reset_api_domains_to_defaults());
    CHECK(db.list_api_domains().size() == count);
    fs::remove_all(dir);
}

void test_books_api_helpers() {
    using tome::net::BooksApiClient;
    CHECK(BooksApiClient::normalize_base_url("thieznbooksapi.sk/") == "https://thieznbooksapi.sk");
    CHECK(BooksApiClient::normalize_base_url("  http://127.0.0.1:8080/  ") == "http://127.0.0.1:8080");
    CHECK(BooksApiClient::extract_host("https://sub.example.com:8443/path?a=1") == "sub.example.com");
    CHECK(BooksApiClient::resolve_url("https://example.com/a/b", "/c/d") == "https://example.com/c/d");
    CHECK(BooksApiClient::resolve_url("https://example.com/a/b", "rel.json") == "https://example.com/a/rel.json");
    CHECK(BooksApiClient::loggable_url("https://cdn.example/f?sig=secret#x") == "https://cdn.example/f");
    CHECK(BooksApiClient::usable_cover_url("/img/cover-not-exists.png").empty());
    CHECK(BooksApiClient::usable_cover_url("https://example.com/collections//abc.jpg").empty());
    CHECK(BooksApiClient::usable_cover_url("https://example.com/collections/userbooks/abc.jpg") ==
          "https://example.com/collections/userbooks/abc.jpg");
    CHECK(BooksApiClient::looks_like_bot_challenge("<html><title>Just a moment</title>DiamWall</html>"));
    CHECK(!BooksApiClient::looks_like_bot_challenge(R"({"title":"Just a moment","html":"<b>hi</b>"})"));
    CHECK(BooksApiClient::is_rate_limited("Too many logins #2. Try again later."));
    CHECK(BooksApiClient::is_credential_rejection("Incorrect email or password"));
    CHECK(!BooksApiClient::is_credential_rejection("Timeout"));
}

namespace {

class MockHttpTransport : public tome::net::HttpTransport {
public:
    using Handler = std::function<tome::net::HttpResponse(const tome::net::HttpRequest&)>;

    explicit MockHttpTransport(Handler h) : handler_(std::move(h)) {}

    tome::net::HttpResponse send(const tome::net::HttpRequest& req) override {
        return handler_(req);
    }

    tome::net::HttpResponse download_to_file(const tome::net::HttpRequest& req,
                                             const std::string& temp_path,
                                             const tome::net::ProgressCallback& progress_cb) override {
        tome::net::HttpResponse resp = handler_(req);
        if (!resp.transport_error.empty() && resp.status_code == 0) {
            return resp;
        }
        std::ofstream ofs(temp_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            resp.transport_error = "Failed to open temp file: " + temp_path;
            return resp;
        }
        ofs.write(resp.body.data(), static_cast<std::streamsize>(resp.body.size()));
        ofs.close();
        resp.bytes_received = resp.body.size();
        if (progress_cb) {
            progress_cb(resp.bytes_received, resp.bytes_received);
        }
        return resp;
    }

private:
    Handler handler_;
};

std::string find_req_header(const tome::net::HttpRequest& req, const std::string& lower_name) {
    for (const auto& kv : req.headers) {
        std::string k = kv.first;
        std::transform(k.begin(), k.end(), k.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (k == lower_name) return kv.second;
    }
    return "";
}

}  // namespace

void test_books_api_e2e() {
    using tome::net::BooksApiClient;
    using tome::net::HttpRequest;
    using tome::net::HttpResponse;

    const std::string kBase = "https://mock.booksapi.test";
    const std::string kCdnBase = "https://cdn.otherhost.test";

    bool rpc_decline = false;
    bool rpc_rate_limit = false;
    bool search_deny_once = false;
    bool search_429 = false;
    bool dl_html_quota = false;
    bool dl_empty = false;
    bool health_bot_challenge = false;
    bool health_waf_307 = false;
    bool health_downgrade = false;
    int eapi_login_hits = 0;

    std::string last_search_body;
    std::string last_search_source;
    std::string last_search_cookie;
    std::string last_waf_cookie;
    std::string last_cdn_cookie;
    bool saw_cdn_request = false;

    auto transport = std::make_shared<MockHttpTransport>([&](const HttpRequest& req) -> HttpResponse {
        std::string path = BooksApiClient::extract_path(req.url);
        std::string host = BooksApiClient::extract_host(req.url);

        if (host == "cdn.otherhost.test" && path == "/dl/101") {
            saw_cdn_request = true;
            last_cdn_cookie = find_req_header(req, "cookie");
            if (dl_html_quota) {
                return {200, {{"content-type", "text/html; charset=utf-8"}},
                        "<html>Daily limit reached</html>", "", 0, 0.01};
            }
            if (dl_empty) {
                return {200, {{"content-type", "text/plain"}}, "", "", 0, 0.01};
            }
            return {200, {{"content-type", "text/plain"}},
                    "Chapter 1\n\nThis is a downloaded test book.", "", 0, 0.01};
        }

        if (path == "/eapi/info/ok") {
            if (health_downgrade) {
                return {302, {{"location", "http://mock.booksapi.test/eapi/info/ok"}}, "", "", 0, 0.01};
            }
            if (health_waf_307) {
                std::string ck = find_req_header(req, "cookie");
                last_waf_cookie = ck;
                if (ck.find("waf_token=ok123") == std::string::npos) {
                    return {307,
                            {{"location", "/eapi/info/ok"},
                             {"set-cookie", "waf_token=ok123; Path=/; HttpOnly; SameSite=Lax"}},
                            "", "", 0, 0.01};
                }
                return {200, {{"content-type", "application/json"}}, R"({"success":1})", "", 0, 0.01};
            }
            if (health_bot_challenge) {
                return {513, {{"content-type", "text/html"}},
                        "<html><title>Verifying your browser</title>DiamWall</html>", "", 0, 0.01};
            }
            return {200, {{"content-type", "application/json"}}, R"({"success":1})", "", 0, 0.02};
        }
        if (path == "/rpc.php") {
            if (rpc_rate_limit) {
                return {200, {{"content-type", "application/json"}},
                        R"({"errors":["Too many logins #2. Try again later."],"response":{}})", "", 0, 0.01};
            }
            if (rpc_decline) {
                return {200, {{"content-type", "application/json"}},
                        R"({"errors":[],"response":{"validationError":true,"message":"Bad rpc"}})", "", 0, 0.01};
            }
            return {200, {{"content-type", "application/json"}},
                    R"({"errors":[],"response":{"user_id":4242,"user_key":"key_abc"}})", "", 0, 0.01};
        }
        if (path == "/eapi/user/login") {
            ++eapi_login_hits;
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"user":{"id":777,"remix_userkey":"eapi_key"}})", "", 0, 0.01};
        }
        if (path == "/eapi/book/search") {
            last_search_body = req.body;
            last_search_source = find_req_header(req, "source");
            last_search_cookie = find_req_header(req, "cookie");
            if (search_429) {
                return {429, {{"content-type", "application/json"}}, "", "", 0, 0.01};
            }
            if (search_deny_once) {
                search_deny_once = false;
                return {400, {{"content-type", "application/json"}},
                        R"({"success":0,"error":"Access denied"})", "", 0, 0.01};
            }
            return {200, {{"content-type", "application/json"}},
                    R"({"books":[{"id":"101","hash":"h101","title":"Public Domain Essay","author":"Jane Doe","year":"2024","extension":"txt","filesize":2048,"language":"english","description":"A clean test book."}],"pagination":{"total_items":1}})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/book/most-popular") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"books":[{"id":"202","hash":"h202","title":"Popular Classics","author":"John Smith","extension":"epub","filesizeString":"1.2 MB","language":"english"}]})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/user/book/recommended") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"books":[{"id":"303","hash":"h303","title":"Recommended Read","author":"Ada Lovelace","extension":"txt"}]})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/book/101/h101") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"book":{"id":"101","hash":"h101","title":"Public Domain Essay","author":"Jane Doe","extension":"txt","description":"Full expanded description.","pages":"120","publisher":"Open Press"}})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/book/101/h101/similar") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"books":[{"id":"404","hash":"h404","title":"Similar Book","author":"Alan Turing","extension":"pdf"}]})",
                    "", 0, 0.01};
        }
        if (path == "/papi/comments/book/101/0") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"comments":[{"user_name":"Bob","text":"Great read!","date":"2026-01-01"}]})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/user/book/saved") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"books":[{"id":"101","hash":"h101","title":"Saved Book","author":"Jane Doe","extension":"txt"}],"pagination":{"current":1,"total_pages":1}})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/user/book/downloaded") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"books":[{"id":"101","hash":"h101","title":"Downloaded Book","author":"Jane Doe","extension":"txt"}],"pagination":{"current":1,"total_pages":1}})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/user/book/101/save" || path == "/eapi/user/book/101/unsave" ||
            path == "/eapi/user/book/101/delete") {
            return {200, {{"content-type", "application/json"}}, R"({"success":1})", "", 0, 0.01};
        }
        if (path == "/papi/booklist/current-user/0") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"list":[{"id":55,"title":"Philosophy","books_count":1}]})",
                    "", 0, 0.01};
        }
        if (path == "/papi/booklist/55/get-books/1") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"books":[{"book":{"id":"505","hash":"h505","title":"Meditations","author":"Marcus Aurelius","extension":"epub"}}],"pagination":{"current":1,"total_pages":1}})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/user/profile") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"user":{"downloads_today":3,"downloads_limit":10}})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/info/domains/singlelogin") {
            return {200, {{"content-type", "application/json"}},
                    R"({"success":1,"domains":[{"domain":"mirror1.test","contentAvailable":true},{"domain":"mirror2.test","isRedirector":true}]})",
                    "", 0, 0.01};
        }
        if (path == "/eapi/book/101/h101/file") {
            return {200, {{"content-type", "application/json"}},
                    std::string(R"({"success":1,"file":{"downloadLink":")") + kBase +
                        R"(/dl/redirect/101","extension":"txt","allowDownload":true}})",
                    "", 0, 0.01};
        }
        if (path == "/dl/redirect/101") {
            // Cross-host 302 redirect to CDN — session cookie MUST be stripped on follow-up hop.
            return {302, {{"location", kCdnBase + "/dl/101"}}, "", "", 0, 0.01};
        }
        return {404, {{"content-type", "application/json"}}, R"({"error":"not found"})", "", 0, 0.01};
    });

    BooksApiClient api(transport);
    api.set_base_url(kBase);
    api.set_cache_ttl_sec(0);

    // Health check, bot challenge detection, 307 + Set-Cookie WAF hop, HTTPS->HTTP downgrade refusal
    CHECK(api.health_check(kBase).ok);

    health_waf_307 = true;
    CHECK(api.health_check(kBase).ok);
    CHECK(last_waf_cookie.find("waf_token=ok123") != std::string::npos);
    health_waf_307 = false;

    health_downgrade = true;
    auto dg = api.health_check(kBase);
    CHECK(!dg.ok && dg.error.find("Refusing to follow redirect from https to http") != std::string::npos);
    health_downgrade = false;

    health_bot_challenge = true;
    auto bhc = api.health_check(kBase);
    CHECK(!bhc.ok && BooksApiClient::is_blocked_error(bhc.error));
    health_bot_challenge = false;

    // Discover domain picks working mirror
    auto dr = api.discover_domain({{"mock.booksapi.test", true, false, true, 0}});
    CHECK(dr.ok && dr.working_base_url == kBase);

    // Login: primary rpc.php success
    auto l1 = api.login("reader@example.com", "secret");
    CHECK(l1.ok && l1.user_id == "4242" && l1.user_key == "key_abc" && l1.endpoint_used == "rpc.php");

    // Login: rate-limit stops fallback (no hit on /eapi/user/login)
    rpc_rate_limit = true;
    int before_eapi = eapi_login_hits;
    auto lr = api.login("reader@example.com", "secret");
    CHECK(!lr.ok && BooksApiClient::is_rate_limited(lr.error));
    CHECK(eapi_login_hits == before_eapi);
    rpc_rate_limit = false;

    // Login: rpc declined falls back to /eapi/user/login
    rpc_decline = true;
    auto l2 = api.login("reader@example.com", "secret");
    CHECK(l2.ok && l2.user_id == "777" && l2.endpoint_used == "/eapi/user/login");
    rpc_decline = false;

    // Search sends source header, session cookie, omits extensions for articles
    tome::net::SearchParams sp;
    sp.query = "essay";
    sp.languages = {"english"};
    sp.extensions = {"EPUB"};
    sp.content_type = "article";
    auto sr = api.search(sp);
    CHECK(sr.ok && sr.books.size() == 1 && sr.total_count == 1);
    CHECK(last_search_source == BooksApiClient::kSourceHeader);
    CHECK(last_search_cookie.find("remix_userid=777") != std::string::npos);
    CHECK(last_search_body.find("content_type=article") != std::string::npos);
    CHECK(last_search_body.find("extensions") == std::string::npos);

    // Search 400 Access denied triggers automatic re-login and succeeds
    search_deny_once = true;
    auto sr2 = api.search(sp);
    CHECK(sr2.ok && sr2.books.size() == 1);

    // Filtered most-popular falls back to unfiltered on 429
    search_429 = true;
    auto mp = api.get_most_popular({"english"}, {"EPUB"}, 1);
    CHECK(mp.ok && mp.filters_ignored && mp.books.size() == 1);
    search_429 = false;

    // Remaining endpoints
    CHECK(api.get_recommended().ok);
    CHECK(api.get_book_details("101", "h101").ok);
    CHECK(api.get_similar_books("101", "h101").ok);
    auto cm = api.get_book_comments("101");
    CHECK(cm.ok && cm.comments.size() == 1 && cm.comments[0].author == "Bob");
    CHECK(api.get_favorite_books(1).ok);
    CHECK(api.get_downloaded_books(1).ok);
    CHECK(api.favorite_book("101").ok);
    CHECK(api.unfavorite_book("101").ok);
    CHECK(api.delete_downloaded_book("101").ok);
    auto bls = api.get_booklists();
    CHECK(bls.ok && bls.booklists.size() == 1 && bls.booklists[0].id == 55);
    auto blb = api.get_booklist_books(55, 1);
    CHECK(blb.ok && blb.books.size() == 1 && blb.books[0].title == "Meditations");
    auto q = api.get_download_quota();
    CHECK(q.ok && q.quota.downloads_today == 3 && q.quota.downloads_limit == 10);
    auto doms = api.fetch_dynamic_domains();
    CHECK(doms.ok && doms.domains.size() == 2);

    // Session cookie scoping helpers
    CHECK(api.session_cookie_for(kBase + "/eapi/book/101").find("remix_userid=") != std::string::npos);
    CHECK(api.session_cookie_for(kCdnBase + "/file.epub").empty());

    // Download book across 302 cross-host redirect — verify cookie stripped & atomic rename
    fs::path dl_dir = make_temp_dir("bapi_dl");
    tome::net::ApiBook book;
    book.id = "101";
    book.hash = "h101";
    book.title = "Public Domain Essay";
    book.extension = "txt";

    saw_cdn_request = false;
    last_cdn_cookie = "SENTINEL";
    auto ok_dl = api.download_book(book, dl_dir.string());
    CHECK(ok_dl.ok && fs::exists(ok_dl.saved_path));
    CHECK(!fs::exists(ok_dl.saved_path + ".downloading"));
    CHECK(saw_cdn_request);
    CHECK(last_cdn_cookie.empty());

    // Existing file MUST survive HTML quota failure & empty body failure
    dl_html_quota = true;
    auto fail_html = api.download_book(book, dl_dir.string());
    CHECK(!fail_html.ok && fail_html.limit_reached);
    CHECK(fs::exists(ok_dl.saved_path));
    dl_html_quota = false;

    dl_empty = true;
    auto fail_empty = api.download_book(book, dl_dir.string());
    CHECK(!fail_empty.ok);
    CHECK(fs::exists(ok_dl.saved_path));
    dl_empty = false;

    fs::remove_all(dl_dir);
}

void test_books_api_ui_and_online_view() {
    fs::path dir = make_temp_dir("bapi_ui");
    tome::hal::mock::MockDisplay disp(1264, 1680);
    tome::hal::mock::MockInput input;
    tome::hal::mock::MockFrontlight fl;
    tome::hal::mock::MockPowerWifi wifi;
    tome::hal::mock::MockBluetooth bt;
    tome::ui::AppConfig cfg;
    cfg.library_dir = (dir / "lib").string();
    cfg.data_dir = (dir / "data").string();
    fs::create_directories(cfg.library_dir);

    tome::ui::App app(disp, input, fl, wifi, bt, cfg);
    CHECK(app.init());

    // Default embedded domains seeded in Settings -> Connectivity -> Books API -> Domains
    CHECK(app.database().list_api_domains().size() >= 2);
    app.set_view(tome::ui::AppView::Settings);
    app.settings_view().open(tome::ui::SettingsTab::Connectivity);
    app.settings_view().push_route(tome::ui::SettingsRoute::BooksApi, "Books API");
    app.settings_view().push_route(tome::ui::SettingsRoute::BooksApiDomains, "API Domains");
    app.render();

    // Open Add Domain keyboard and save custom domain
    CHECK(tap_settings_tag(app, input, "bapi_dom_add", 100));
    CHECK(app.settings_view().keyboard_open());
    for (const char* tag : {"kb_key_a", "kb_key_p", "kb_key_i", "kb_sym", "kb_key_.", "kb_sym",
                            "kb_key_t", "kb_key_e", "kb_key_s", "kb_key_t", "kb_save"}) {
        CHECK(tap_settings_tag(app, input, tag, 150));
    }
    CHECK(app.settings_view().state().books_api_base_url == "https://api.test");
    bool persisted = false;
    for (const auto& d : app.database().list_api_domains()) {
        if (d.domain == "api.test") persisted = true;
    }
    CHECK(persisted);

    // Inject mock transport for deterministic offline UI search + download & open into Reader
    auto mock_tp = std::make_shared<MockHttpTransport>(
        [](const tome::net::HttpRequest& req) -> tome::net::HttpResponse {
            std::string path = tome::net::BooksApiClient::extract_path(req.url);
            if (path == "/eapi/book/search") {
                return {200, {{"content-type", "application/json"}},
                        R"({"books":[{"id":"901","hash":"h901","title":"UI Mock Book","author":"Test Author","extension":"txt","description":"Opened straight from Online Library."}],"pagination":{"total_items":1}})",
                        "", 0, 0.01};
            }
            if (path == "/eapi/book/901/h901/file") {
                return {200, {{"content-type", "application/json"}},
                        R"({"success":1,"file":{"downloadLink":"https://cdn.example.test/dl/901","extension":"txt","allowDownload":true}})",
                        "", 0, 0.01};
            }
            if (path == "/dl/901") {
                return {200, {{"content-type", "text/plain"}},
                        "Hello from Online Library!\n\nSecond paragraph.", "", 0, 0.01};
            }
            return {404, {{"content-type", "application/json"}}, R"({"error":"not found"})", "", 0, 0.01};
        });
    app.books_api().set_transport(mock_tp);
    app.books_api().set_base_url("https://api.test");
    app.online_books_view().open(tome::ui::OnlineTab::Popular, false);
    app.set_view(tome::ui::AppView::OnlineBooks);
    app.online_books_view().run_search("mock");
    CHECK(app.online_books_view().books().size() == 1);
    app.render();

    const auto* book_r = app.online_books_view().find_hit_tag("online_book_0");
    CHECK(book_r != nullptr);
    if (book_r) {
        input.push_tap(book_r->x + book_r->w / 2, book_r->y + book_r->h / 2, 200, 40);
        tome::hal::InputEvent ev;
        while (input.poll_event(ev, 0)) app.handle_event(ev);
    }
    CHECK(app.online_books_view().sub_view() == tome::ui::OnlineSubView::BookDetail);
    app.render();

    const auto* dl_btn = app.online_books_view().find_hit_tag("detail_dl_open");
    CHECK(dl_btn != nullptr);
    if (dl_btn) {
        input.push_tap(dl_btn->x + dl_btn->w / 2, dl_btn->y + dl_btn->h / 2, 300, 40);
        tome::hal::InputEvent ev;
        while (input.poll_event(ev, 0)) app.handle_event(ev);
    }
    CHECK(app.current_view() == tome::ui::AppView::Reader);

    fs::remove_all(dir);
}

}  // namespace

int main() {
    run_test("document_formats", test_document_formats);
    run_test("typography_hyphenation_and_pagination", test_typography_hyphenation_and_pagination);
    run_test("hotspots_touch_lock_display_and_frontlight",
             test_hotspots_touch_lock_display_and_frontlight);
    run_test("sqlite_wifi_usbms_bluetooth", test_sqlite_wifi_usbms_bluetooth);
    run_test("opds_client_offline", test_opds_client_offline);
    run_test("kobo_monza_touch_replay", test_kobo_monza_touch_replay);
    run_test("settings_overlay_and_navigation", test_settings_overlay_and_navigation);
    run_test("settings_display_controls", test_settings_display_controls);
    run_test("settings_connectivity_and_ssh", test_settings_connectivity_and_ssh);
    run_test("settings_interface_hotspots", test_settings_interface_hotspots);
    run_test("custom_fonts_status_bar_and_rotation", test_custom_fonts_status_bar_and_rotation);
    run_test("rotation_and_touch_bijection", test_rotation_and_touch_bijection);
    run_test("standby_resume_debounce_and_cleanup", test_standby_resume_debounce_and_cleanup);
    run_test("settings_hitboxes_all_tabs", test_settings_hitboxes_all_tabs);
    run_test("every_screen_refresh_and_layout", test_every_screen_refresh_and_layout);
    run_test("corner_taps_disabled_in_settings_and_busy_input_queue",
             test_corner_taps_disabled_in_settings_and_busy_input_queue);
    run_test("kaleido_blue_noise_and_cielab", test_kaleido_blue_noise_and_cielab);
    run_test("slate_dirty_region_diffing", test_slate_dirty_region_diffing);
    run_test("palm_rejection_and_stylus_fast_path", test_palm_rejection_and_stylus_fast_path);
    run_test("zero_polling_timeout_and_pdf_prerender", test_zero_polling_timeout_and_pdf_prerender);
    run_test("buttons_accel_autorotate_and_bt_feedback",
             test_buttons_accel_autorotate_and_bt_feedback);
    run_test("mtk_bluedroid_dbus_parser", test_mtk_bluedroid_dbus_parser);
    run_test("bt_kmode_forget_and_ssh_password_only", test_bt_kmode_forget_and_ssh_password_only);
    run_test("koreader_one_off_sync", test_koreader_one_off_sync);
    run_test("json_lite", test_json_lite);
    run_test("embedded_domains_and_db", test_embedded_domains_and_db);
    run_test("books_api_helpers", test_books_api_helpers);
    run_test("books_api_e2e", test_books_api_e2e);
    run_test("books_api_ui_and_online_view", test_books_api_ui_and_online_view);

    std::cout << "\nSummary: " << g_passed << " test groups passed, " << g_failed << " assertions failed.\n";
    return g_failed == 0 ? 0 : 1;
}
