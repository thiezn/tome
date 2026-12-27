#include "doc/pdf_document.hpp"

#ifdef TOME_HAS_MUPDF
#include <mupdf/fitz.h>
#endif

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <regex>

namespace tome::doc {

#ifdef TOME_HAS_MUPDF

PdfDocument::~PdfDocument() {
    if (doc_ && ctx_) {
        fz_drop_document(static_cast<fz_context*>(ctx_), static_cast<fz_document*>(doc_));
    }
    if (ctx_) {
        fz_drop_context(static_cast<fz_context*>(ctx_));
    }
}

std::unique_ptr<PdfDocument> PdfDocument::open(const std::string& path, std::string* error_out) {
    // 32 MB store limit to keep RAM usage low on Kobo Libra Colour.
    fz_context* ctx = fz_new_context(nullptr, nullptr, 32u << 20);
    if (!ctx) {
        if (error_out) *error_out = "Failed to initialize MuPDF context";
        return nullptr;
    }

    fz_document* fdoc = nullptr;
    int pages = 0;
    fz_try(ctx) {
        fz_register_document_handlers(ctx);
        fdoc = fz_open_document(ctx, path.c_str());
        pages = fz_count_pages(ctx, fdoc);
    }
    fz_catch(ctx) {
        if (error_out) *error_out = fz_caught_message(ctx);
        if (fdoc) fz_drop_document(ctx, fdoc);
        fz_drop_context(ctx);
        return nullptr;
    }

    auto doc = std::unique_ptr<PdfDocument>(new PdfDocument());
    doc->ctx_ = ctx;
    doc->doc_ = fdoc;
    doc->fixed_layout_ = true;
    doc->fixed_pages_ = static_cast<std::size_t>(std::max(0, pages));
    doc->meta_.format = "pdf";
    doc->meta_.title = stem_from_path(path);

    char meta_buf[256];
    if (fz_lookup_metadata(ctx, fdoc, FZ_META_INFO_TITLE, meta_buf, sizeof(meta_buf)) > 0 &&
        meta_buf[0] != '\0') {
        doc->meta_.title = meta_buf;
    }
    if (fz_lookup_metadata(ctx, fdoc, FZ_META_INFO_AUTHOR, meta_buf, sizeof(meta_buf)) > 0 &&
        meta_buf[0] != '\0') {
        doc->meta_.author = meta_buf;
    }

    Chapter ch;
    ch.title = doc->meta_.title;
    ch.href = path;
    doc->chapters_.push_back(std::move(ch));
    return doc;
}

bool PdfDocument::render_fixed_page(std::size_t page_idx, int w, int h, bool dark_mode,
                                    std::vector<uint8_t>& rgba_out) const {
    if (!ctx_ || !doc_ || page_idx >= fixed_pages_ || w <= 0 || h <= 0) return false;
    auto* ctx = static_cast<fz_context*>(ctx_);
    auto* fdoc = static_cast<fz_document*>(doc_);

    fz_page* volatile page = nullptr;
    fz_pixmap* volatile pix = nullptr;
    volatile bool ok = false;
    fz_try(ctx) {
        page = fz_load_page(ctx, fdoc, static_cast<int>(page_idx));
        fz_rect bounds = fz_bound_page(ctx, page);
        float pw = bounds.x1 - bounds.x0;
        float ph = bounds.y1 - bounds.y0;
        float scale = std::min(static_cast<float>(w) / std::max(1.0f, pw),
                               static_cast<float>(h) / std::max(1.0f, ph));
        fz_matrix ctm = fz_scale(scale, scale);
        pix = fz_new_pixmap_from_page(ctx, page, ctm, fz_device_rgb(ctx), 0);
        int rw = fz_pixmap_width(ctx, pix);
        int rh = fz_pixmap_height(ctx, pix);
        int n = fz_pixmap_components(ctx, pix);
        unsigned char* samples = fz_pixmap_samples(ctx, pix);

        rgba_out.assign(static_cast<std::size_t>(w) * h * 4, 255);
        int ox = (w - rw) / 2;
        int oy = (h - rh) / 2;
        for (int y = 0; y < rh && (y + oy) < h; ++y) {
            if (y + oy < 0) continue;
            for (int x = 0; x < rw && (x + ox) < w; ++x) {
                if (x + ox < 0) continue;
                const unsigned char* src = samples + (y * rw + x) * n;
                std::size_t dst_i = (static_cast<std::size_t>(y + oy) * w + (x + ox)) * 4;
                uint8_t r = src[0];
                uint8_t g = n > 1 ? src[1] : r;
                uint8_t b = n > 2 ? src[2] : r;
                if (dark_mode) {
                    r = static_cast<uint8_t>(255 - r);
                    g = static_cast<uint8_t>(255 - g);
                    b = static_cast<uint8_t>(255 - b);
                }
                rgba_out[dst_i + 0] = r;
                rgba_out[dst_i + 1] = g;
                rgba_out[dst_i + 2] = b;
                rgba_out[dst_i + 3] = 255;
            }
        }
        ok = true;
    }
    fz_always(ctx) {
        if (pix) fz_drop_pixmap(ctx, pix);
        if (page) fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        ok = false;
    }
    return ok;
}

#else  // Native built-in PDF fallback (no MuPDF dependency required)

namespace {

bool inflate_zlib(const uint8_t* src, std::size_t len, std::string& out) {
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(src);
    zs.avail_in = static_cast<uInt>(len);
    out.clear();
    char buf[8192];
    int ret = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&zs);
            return false;
        }
        out.append(buf, sizeof(buf) - zs.avail_out);
    } while (ret != Z_STREAM_END);
    inflateEnd(&zs);
    return true;
}

std::string unescape_pdf_string(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            char next = raw[++i];
            switch (next) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case '(': out.push_back('('); break;
                case ')': out.push_back(')'); break;
                case '\\': out.push_back('\\'); break;
                default:
                    if (next >= '0' && next <= '7') {
                        int val = next - '0';
                        for (int k = 0; k < 2 && i + 1 < raw.size() &&
                                        raw[i + 1] >= '0' && raw[i + 1] <= '7';
                             ++k) {
                            val = val * 8 + (raw[++i] - '0');
                        }
                        out.push_back(static_cast<char>(val));
                    } else {
                        out.push_back(next);
                    }
                    break;
            }
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string extract_text_from_content_stream(const std::string& content) {
    std::string result;
    std::size_t pos = 0;
    while ((pos = content.find("BT", pos)) != std::string::npos) {
        std::size_t end_bt = content.find("ET", pos + 2);
        if (end_bt == std::string::npos) break;
        std::string block = content.substr(pos + 2, end_bt - (pos + 2));
        std::string line;

        for (std::size_t i = 0; i < block.size(); ++i) {
            if (block[i] == '(') {
                int depth = 1;
                std::string raw;
                ++i;
                while (i < block.size() && depth > 0) {
                    if (block[i] == '\\' && i + 1 < block.size()) {
                        raw.push_back(block[i]);
                        raw.push_back(block[i + 1]);
                        i += 2;
                        continue;
                    }
                    if (block[i] == '(') ++depth;
                    else if (block[i] == ')') --depth;
                    if (depth > 0) raw.push_back(block[i]);
                    ++i;
                }
                if (i > 0) --i;
                std::string txt = unescape_pdf_string(raw);
                if (!txt.empty()) {
                    if (!line.empty() && line.back() != ' ' && txt.front() != ' ') {
                        line.push_back(' ');
                    }
                    line += txt;
                }
            } else if (i + 1 < block.size() &&
                       ((block[i] == 'T' && (block[i + 1] == 'd' || block[i + 1] == 'D' ||
                                             block[i + 1] == '*')) ||
                        block[i] == '\'' || block[i] == '"')) {
                if (!line.empty()) {
                    result += line;
                    result.push_back('\n');
                    line.clear();
                }
            }
        }
        if (!line.empty()) {
            result += line;
            result.push_back('\n');
        }
        pos = end_bt + 2;
    }
    return result;
}

std::string extract_info_field(const std::string& pdf, const std::string& key) {
    std::string needle = "/" + key;
    std::size_t pos = pdf.find(needle);
    if (pos == std::string::npos) return "";
    pos += needle.size();
    while (pos < pdf.size() && std::isspace(static_cast<unsigned char>(pdf[pos]))) ++pos;
    if (pos >= pdf.size() || pdf[pos] != '(') return "";
    ++pos;
    std::string raw;
    while (pos < pdf.size() && pdf[pos] != ')') {
        if (pdf[pos] == '\\' && pos + 1 < pdf.size()) {
            raw.push_back(pdf[pos]);
            raw.push_back(pdf[pos + 1]);
            pos += 2;
        } else {
            raw.push_back(pdf[pos++]);
        }
    }
    return unescape_pdf_string(raw);
}

}  // namespace

PdfDocument::~PdfDocument() = default;

std::unique_ptr<PdfDocument> PdfDocument::open(const std::string& path, std::string* error_out) {
    std::string raw;
    if (!read_entire_file(path, raw)) {
        if (error_out) *error_out = "Unable to read PDF file: " + path;
        return nullptr;
    }
    if (raw.rfind("%PDF-", 0) != 0) {
        if (error_out) *error_out = "Not a valid PDF file (missing %PDF- header)";
        return nullptr;
    }

    auto doc = std::unique_ptr<PdfDocument>(new PdfDocument());
    doc->meta_.format = "pdf";
    std::string title = extract_info_field(raw, "Title");
    doc->meta_.title = title.empty() ? stem_from_path(path) : title;
    doc->meta_.author = extract_info_field(raw, "Author");

    std::vector<Chapter> pages;
    std::size_t search = 0;
    int page_num = 1;
    constexpr std::size_t kMaxStreamBytes = 512u * 1024u;
    constexpr int kMaxExtractedPages = 250;

    while (static_cast<int>(pages.size()) < kMaxExtractedPages &&
           (search = raw.find("stream", search)) != std::string::npos) {
        // Ensure keyword boundary ("stream\n" or "stream\r\n")
        std::size_t header_start = raw.rfind("<<", search);
        std::string dict = (header_start != std::string::npos && search - header_start < 1024)
                               ? raw.substr(header_start, search - header_start)
                               : "";
        std::size_t data_start = search + 6;
        if (data_start < raw.size() && raw[data_start] == '\r') ++data_start;
        if (data_start < raw.size() && raw[data_start] == '\n') ++data_start;
        else {
            search += 6;
            continue;
        }

        std::size_t endstream = raw.find("endstream", data_start);
        if (endstream == std::string::npos) break;
        std::size_t data_end = endstream;
        while (data_end > data_start && (raw[data_end - 1] == '\n' || raw[data_end - 1] == '\r')) {
            --data_end;
        }

        // Skip large binary/image/font streams to keep opening fast on E Ink hardware.
        if (dict.find("/Subtype /Image") != std::string::npos ||
            dict.find("/Subtype/Image") != std::string::npos ||
            dict.find("/Subtype /Type1C") != std::string::npos ||
            dict.find("/Subtype /CIDFontType0C") != std::string::npos ||
            dict.find("/Subtype /OpenType") != std::string::npos ||
            (data_end - data_start) > kMaxStreamBytes) {
            search = endstream + 9;
            continue;
        }

        std::string decoded;
        if (dict.find("/FlateDecode") != std::string::npos) {
            if (!inflate_zlib(reinterpret_cast<const uint8_t*>(raw.data() + data_start),
                              data_end - data_start, decoded)) {
                search = endstream + 9;
                continue;
            }
        } else {
            decoded.assign(raw.data() + data_start, data_end - data_start);
        }

        std::string text = extract_text_from_content_stream(decoded);
        if (!text.empty()) {
            Chapter ch;
            ch.title = "Page " + std::to_string(page_num++);
            ch.href = path + "#page=" + std::to_string(page_num - 1);

            std::size_t lp = 0;
            while (lp < text.size()) {
                std::size_t nl = text.find('\n', lp);
                std::string line = (nl == std::string::npos) ? text.substr(lp)
                                                             : text.substr(lp, nl - lp);
                if (!line.empty()) {
                    Block blk;
                    blk.type = BlockType::Paragraph;
                    blk.spans.push_back({std::move(line), {}});
                    ch.blocks.push_back(std::move(blk));
                }
                if (nl == std::string::npos) break;
                lp = nl + 1;
            }

            if (!ch.blocks.empty()) {
                pages.push_back(std::move(ch));
            }
        }

        search = endstream + 9;
    }

    if (pages.empty()) {
        Chapter ch;
        ch.title = doc->meta_.title;
        ch.href = path;
        Block blk;
        blk.type = BlockType::Paragraph;
        blk.spans.push_back(
            {"(PDF opened with built-in text extractor; install MuPDF for full rasterized PDF rendering.)", {}});
        ch.blocks.push_back(std::move(blk));
        pages.push_back(std::move(ch));
    }

    doc->chapters_ = std::move(pages);
    return doc;
}

bool PdfDocument::render_fixed_page(std::size_t, int, int, bool, std::vector<uint8_t>&) const {
    return false;
}

#endif  // TOME_HAS_MUPDF

}  // namespace tome::doc
