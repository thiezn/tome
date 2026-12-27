#include "doc/markdown_document.hpp"

#include <md4c.h>

namespace tome::doc {
namespace {

struct MdCtx {
    std::vector<Block> blocks;
    Block current;
    bool in_block = false;
    bool in_list_item = false;
    int bold_depth = 0;
    int italic_depth = 0;
    int mono_depth = 0;
    std::string* title_out = nullptr;

    InlineStyle style() const {
        return {bold_depth > 0, italic_depth > 0, mono_depth > 0};
    }

    void start_block(BlockType type) {
        if (in_block && !current.spans.empty()) {
            blocks.push_back(std::move(current));
        }
        current = {};
        current.type = type;
        in_block = true;
    }

    void finish_block() {
        if (!in_block) return;
        if (current.type == BlockType::Heading1 && title_out && title_out->empty()) {
            std::string t;
            for (const auto& s : current.spans) t += s.text;
            *title_out = t;
        }
        if (current.type == BlockType::HorizontalRule || !current.spans.empty()) {
            blocks.push_back(std::move(current));
        }
        current = {};
        in_block = false;
    }
};

int enter_block_cb(MD_BLOCKTYPE type, void* detail, void* userdata) {
    auto* ctx = static_cast<MdCtx*>(userdata);
    switch (type) {
        case MD_BLOCK_H: {
            auto* h = static_cast<MD_BLOCK_H_DETAIL*>(detail);
            if (h->level == 1) ctx->start_block(BlockType::Heading1);
            else if (h->level == 2) ctx->start_block(BlockType::Heading2);
            else ctx->start_block(BlockType::Heading3);
            ctx->bold_depth++;
            break;
        }
        case MD_BLOCK_P:
            if (!ctx->in_list_item) {
                ctx->start_block(BlockType::Paragraph);
            }
            break;
        case MD_BLOCK_CODE:
            ctx->start_block(BlockType::CodeBlock);
            ctx->mono_depth++;
            break;
        case MD_BLOCK_QUOTE:
            ctx->start_block(BlockType::BlockQuote);
            ctx->italic_depth++;
            break;
        case MD_BLOCK_LI:
            ctx->in_list_item = true;
            ctx->start_block(BlockType::ListItem);
            ctx->current.spans.push_back({"\xE2\x80\xA2 ", {}});
            break;
        case MD_BLOCK_HR:
            ctx->start_block(BlockType::HorizontalRule);
            ctx->finish_block();
            break;
        default:
            break;
    }
    return 0;
}

int leave_block_cb(MD_BLOCKTYPE type, void* /*detail*/, void* userdata) {
    auto* ctx = static_cast<MdCtx*>(userdata);
    switch (type) {
        case MD_BLOCK_H:
            if (ctx->bold_depth > 0) ctx->bold_depth--;
            ctx->finish_block();
            break;
        case MD_BLOCK_P:
            if (!ctx->in_list_item) ctx->finish_block();
            break;
        case MD_BLOCK_CODE:
            if (ctx->mono_depth > 0) ctx->mono_depth--;
            ctx->finish_block();
            break;
        case MD_BLOCK_QUOTE:
            if (ctx->italic_depth > 0) ctx->italic_depth--;
            ctx->finish_block();
            break;
        case MD_BLOCK_LI:
            ctx->in_list_item = false;
            ctx->finish_block();
            break;
        default:
            break;
    }
    return 0;
}

int enter_span_cb(MD_SPANTYPE type, void* /*detail*/, void* userdata) {
    auto* ctx = static_cast<MdCtx*>(userdata);
    if (type == MD_SPAN_STRONG) ctx->bold_depth++;
    else if (type == MD_SPAN_EM) ctx->italic_depth++;
    else if (type == MD_SPAN_CODE) ctx->mono_depth++;
    return 0;
}

int leave_span_cb(MD_SPANTYPE type, void* /*detail*/, void* userdata) {
    auto* ctx = static_cast<MdCtx*>(userdata);
    if (type == MD_SPAN_STRONG && ctx->bold_depth > 0) ctx->bold_depth--;
    else if (type == MD_SPAN_EM && ctx->italic_depth > 0) ctx->italic_depth--;
    else if (type == MD_SPAN_CODE && ctx->mono_depth > 0) ctx->mono_depth--;
    return 0;
}

int text_cb(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* userdata) {
    auto* ctx = static_cast<MdCtx*>(userdata);
    if (!ctx->in_block) return 0;

    std::string chunk;
    if (type == MD_TEXT_SOFTBR) {
        chunk = (ctx->current.type == BlockType::CodeBlock) ? "\n" : " ";
    } else if (type == MD_TEXT_BR) {
        chunk = "\n";
    } else {
        chunk.assign(text, size);
    }

    InlineStyle st = ctx->style();
    if (!ctx->current.spans.empty() && ctx->current.spans.back().style == st) {
        ctx->current.spans.back().text += chunk;
    } else {
        ctx->current.spans.push_back({std::move(chunk), st});
    }
    return 0;
}

}  // namespace

std::vector<Block> parse_markdown_to_blocks(const std::string& md, std::string* title_out) {
    MdCtx ctx;
    ctx.title_out = title_out;

    MD_PARSER parser{};
    parser.abi_version = 0;
    parser.flags = MD_DIALECT_GITHUB;
    parser.enter_block = enter_block_cb;
    parser.leave_block = leave_block_cb;
    parser.enter_span = enter_span_cb;
    parser.leave_span = leave_span_cb;
    parser.text = text_cb;

    md_parse(md.data(), static_cast<MD_SIZE>(md.size()), &parser, &ctx);
    return std::move(ctx.blocks);
}

std::unique_ptr<MarkdownDocument> MarkdownDocument::open(const std::string& path,
                                                         std::string* error_out) {
    std::string md;
    if (!read_entire_file(path, md)) {
        if (error_out) *error_out = "Unable to read Markdown file: " + path;
        return nullptr;
    }

    auto doc = std::unique_ptr<MarkdownDocument>(new MarkdownDocument());
    doc->meta_.format = "md";
    std::string title;
    Chapter ch;
    ch.href = path;
    ch.blocks = parse_markdown_to_blocks(md, &title);
    doc->meta_.title = title.empty() ? stem_from_path(path) : title;
    ch.title = doc->meta_.title;
    doc->chapters_.push_back(std::move(ch));
    return doc;
}

}  // namespace tome::doc
