#include "doc/epub_document.hpp"

#include "doc/html_document.hpp"

#include <expat.h>

#include <cstring>
#include <unordered_map>

namespace tome::doc {
namespace {

std::string local_name(const XML_Char* name) {
    const char* colon = std::strrchr(name, ':');
    return colon ? std::string(colon + 1) : std::string(name);
}

std::string dir_of(const std::string& path) {
    auto slash = path.find_last_of('/');
    if (slash == std::string::npos) return "";
    return path.substr(0, slash + 1);
}

struct ContainerCtx {
    std::string opf_path;
};

void XMLCALL container_start(void* user, const XML_Char* name, const XML_Char** attrs) {
    auto* ctx = static_cast<ContainerCtx*>(user);
    if (local_name(name) == "rootfile" && ctx->opf_path.empty()) {
        for (int i = 0; attrs[i]; i += 2) {
            if (std::strcmp(attrs[i], "full-path") == 0) {
                ctx->opf_path = attrs[i + 1];
                break;
            }
        }
    }
}

struct ManifestItem {
    std::string href;
    std::string media_type;
};

struct OpfCtx {
    std::string title;
    std::string author;
    std::string language;
    std::unordered_map<std::string, ManifestItem> manifest;
    std::vector<std::string> spine;
    std::string current_tag;
    std::string text_buf;
};

void XMLCALL opf_start(void* user, const XML_Char* name, const XML_Char** attrs) {
    auto* ctx = static_cast<OpfCtx*>(user);
    std::string ln = local_name(name);
    ctx->current_tag = ln;
    ctx->text_buf.clear();

    if (ln == "item") {
        std::string id, href, mt;
        for (int i = 0; attrs[i]; i += 2) {
            if (std::strcmp(attrs[i], "id") == 0) id = attrs[i + 1];
            else if (std::strcmp(attrs[i], "href") == 0) href = attrs[i + 1];
            else if (std::strcmp(attrs[i], "media-type") == 0) mt = attrs[i + 1];
        }
        if (!id.empty() && !href.empty()) {
            ctx->manifest[id] = {href, mt};
        }
    } else if (ln == "itemref") {
        for (int i = 0; attrs[i]; i += 2) {
            if (std::strcmp(attrs[i], "idref") == 0) {
                ctx->spine.emplace_back(attrs[i + 1]);
                break;
            }
        }
    }
}

void XMLCALL opf_char(void* user, const XML_Char* s, int len) {
    auto* ctx = static_cast<OpfCtx*>(user);
    if (ctx->current_tag == "title" || ctx->current_tag == "creator" ||
        ctx->current_tag == "language") {
        ctx->text_buf.append(s, static_cast<std::size_t>(len));
    }
}

void XMLCALL opf_end(void* user, const XML_Char* name) {
    auto* ctx = static_cast<OpfCtx*>(user);
    std::string ln = local_name(name);
    if (ln == "title" && ctx->title.empty() && !ctx->text_buf.empty()) {
        ctx->title = ctx->text_buf;
    } else if (ln == "creator" && ctx->author.empty() && !ctx->text_buf.empty()) {
        ctx->author = ctx->text_buf;
    } else if (ln == "language" && !ctx->text_buf.empty()) {
        ctx->language = ctx->text_buf;
    }
    ctx->current_tag.clear();
    ctx->text_buf.clear();
}

}  // namespace

std::unique_ptr<EpubDocument> EpubDocument::open(const std::string& path, std::string* error_out) {
    auto doc = std::unique_ptr<EpubDocument>(new EpubDocument());
    if (!doc->zip_.open_file(path)) {
        if (error_out) *error_out = "Invalid EPUB/ZIP archive: " + path;
        return nullptr;
    }

    std::string container_xml;
    if (!doc->zip_.read_entry("META-INF/container.xml", container_xml)) {
        if (error_out) *error_out = "EPUB missing META-INF/container.xml";
        return nullptr;
    }

    ContainerCtx cctx;
    {
        XML_Parser p = XML_ParserCreate(nullptr);
        XML_SetUserData(p, &cctx);
        XML_SetElementHandler(p, container_start, nullptr);
        XML_Parse(p, container_xml.data(), static_cast<int>(container_xml.size()), XML_TRUE);
        XML_ParserFree(p);
    }
    if (cctx.opf_path.empty()) {
        if (error_out) *error_out = "EPUB container.xml has no rootfile";
        return nullptr;
    }

    std::string opf_xml;
    if (!doc->zip_.read_entry(cctx.opf_path, opf_xml)) {
        if (error_out) *error_out = "EPUB missing OPF: " + cctx.opf_path;
        return nullptr;
    }

    OpfCtx octx;
    {
        XML_Parser p = XML_ParserCreate(nullptr);
        XML_SetUserData(p, &octx);
        XML_SetElementHandler(p, opf_start, opf_end);
        XML_SetCharacterDataHandler(p, opf_char);
        XML_Parse(p, opf_xml.data(), static_cast<int>(opf_xml.size()), XML_TRUE);
        XML_ParserFree(p);
    }

    doc->meta_.format = "epub";
    doc->meta_.title = octx.title.empty() ? stem_from_path(path) : octx.title;
    doc->meta_.author = octx.author;
    if (!octx.language.empty()) doc->meta_.language = octx.language;

    const std::string base_dir = dir_of(ZipReader::normalize_path(cctx.opf_path));

    // Lazy loading: store validated spine hrefs without parsing every chapter up-front.
    for (const auto& idref : octx.spine) {
        auto it = octx.manifest.find(idref);
        if (it == octx.manifest.end()) continue;
        std::string entry_path = ZipReader::normalize_path(base_dir + it->second.href);
        if (doc->zip_.has_entry(entry_path)) {
            doc->spine_hrefs_.push_back(std::move(entry_path));
        }
    }

    if (doc->spine_hrefs_.empty()) {
        if (error_out) *error_out = "EPUB contains no readable chapters";
        return nullptr;
    }

    doc->chapters_.resize(doc->spine_hrefs_.size());
    return doc;
}

const Chapter& EpubDocument::chapter(std::size_t idx) const {
    auto& slot = chapters_.at(idx);
    if (!slot.has_value()) {
        Chapter ch;
        ch.href = spine_hrefs_.at(idx);
        std::string xhtml;
        if (zip_.read_entry(ch.href, xhtml)) {
            std::string ch_title;
            ch.blocks = parse_html_to_blocks(xhtml, &ch_title);
            ch.title = ch_title.empty() ? ("Chapter " + std::to_string(idx + 1)) : ch_title;
        } else {
            ch.title = "Chapter " + std::to_string(idx + 1);
        }
        if (ch.blocks.empty()) {
            Block blk;
            blk.type = BlockType::Paragraph;
            blk.spans.push_back({"(Empty section)", {}});
            ch.blocks.push_back(std::move(blk));
        }
        slot = std::move(ch);
    }
    return *slot;
}

}  // namespace tome::doc
