#include "doc/html_document.hpp"

#include <gumbo.h>

#include <cctype>

namespace tome::doc {
namespace {

struct WalkState {
    std::vector<Block> blocks;
    std::string* title_out = nullptr;
    bool in_title = false;
    std::string title_buf;

    void append_text(Block& blk, const std::string& raw, InlineStyle style, bool preserve_ws) {
        std::string text;
        text.reserve(raw.size());
        bool prev_space = blk.spans.empty()
                              ? true
                              : (!blk.spans.back().text.empty() &&
                                 std::isspace(static_cast<unsigned char>(blk.spans.back().text.back())));

        for (char c : raw) {
            if (preserve_ws) {
                if (c != '\r') text.push_back(c);
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                if (!prev_space) {
                    text.push_back(' ');
                    prev_space = true;
                }
            } else {
                text.push_back(c);
                prev_space = false;
            }
        }

        if (text.empty()) return;
        if (!blk.spans.empty() && blk.spans.back().style == style) {
            blk.spans.back().text += text;
        } else {
            blk.spans.push_back({std::move(text), style});
        }
    }

    void trim_trailing_space(Block& blk) {
        while (!blk.spans.empty()) {
            auto& t = blk.spans.back().text;
            while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) {
                t.pop_back();
            }
            if (t.empty()) {
                blk.spans.pop_back();
            } else {
                break;
            }
        }
    }

    void flush_block(Block& blk) {
        if (blk.type != BlockType::CodeBlock) {
            trim_trailing_space(blk);
        }
        if (!blk.spans.empty()) {
            blocks.push_back(std::move(blk));
        }
        blk = Block{};
    }

    void walk_inline(const GumboNode* node, Block& blk, InlineStyle style, bool preserve_ws) {
        if (!node) return;
        if (node->type == GUMBO_NODE_TEXT || node->type == GUMBO_NODE_CDATA) {
            append_text(blk, node->v.text.text, style, preserve_ws);
            return;
        }
        if (node->type != GUMBO_NODE_ELEMENT) return;

        GumboTag tag = node->v.element.tag;
        if (tag == GUMBO_TAG_SCRIPT || tag == GUMBO_TAG_STYLE) return;
        if (tag == GUMBO_TAG_BR) {
            blk.spans.push_back({"\n", style});
            return;
        }

        InlineStyle next = style;
        if (tag == GUMBO_TAG_B || tag == GUMBO_TAG_STRONG) next.bold = true;
        if (tag == GUMBO_TAG_I || tag == GUMBO_TAG_EM || tag == GUMBO_TAG_CITE) next.italic = true;
        if (tag == GUMBO_TAG_CODE || tag == GUMBO_TAG_KBD || tag == GUMBO_TAG_SAMP ||
            tag == GUMBO_TAG_TT) {
            next.mono = true;
        }

        const GumboVector& children = node->v.element.children;
        for (unsigned int i = 0; i < children.length; ++i) {
            walk_inline(static_cast<const GumboNode*>(children.data[i]), blk, next, preserve_ws);
        }
    }

    void walk_block(const GumboNode* node) {
        if (!node) return;
        if (node->type == GUMBO_NODE_TEXT) {
            std::string s = node->v.text.text;
            bool has_non_ws = false;
            for (char c : s) {
                if (!std::isspace(static_cast<unsigned char>(c))) {
                    has_non_ws = true;
                    break;
                }
            }
            if (has_non_ws) {
                if (in_title) {
                    title_buf += s;
                } else {
                    Block blk;
                    blk.type = BlockType::Paragraph;
                    append_text(blk, s, {}, false);
                    flush_block(blk);
                }
            }
            return;
        }
        if (node->type != GUMBO_NODE_ELEMENT) return;

        GumboTag tag = node->v.element.tag;
        if (tag == GUMBO_TAG_SCRIPT || tag == GUMBO_TAG_STYLE || tag == GUMBO_TAG_NOSCRIPT) {
            return;
        }
        if (tag == GUMBO_TAG_TITLE) {
            in_title = true;
            title_buf.clear();
            const GumboVector& children = node->v.element.children;
            for (unsigned int i = 0; i < children.length; ++i) {
                walk_block(static_cast<const GumboNode*>(children.data[i]));
            }
            in_title = false;
            if (title_out && title_out->empty()) *title_out = title_buf;
            return;
        }
        if (tag == GUMBO_TAG_HR) {
            Block blk;
            blk.type = BlockType::HorizontalRule;
            blocks.push_back(std::move(blk));
            return;
        }

        auto make_and_walk = [&](BlockType bt, bool preserve_ws, InlineStyle init_style) {
            Block blk;
            blk.type = bt;
            const GumboVector& children = node->v.element.children;
            for (unsigned int i = 0; i < children.length; ++i) {
                walk_inline(static_cast<const GumboNode*>(children.data[i]), blk, init_style,
                            preserve_ws);
            }
            flush_block(blk);
        };

        switch (tag) {
            case GUMBO_TAG_H1:
                make_and_walk(BlockType::Heading1, false, {true, false, false});
                return;
            case GUMBO_TAG_H2:
                make_and_walk(BlockType::Heading2, false, {true, false, false});
                return;
            case GUMBO_TAG_H3:
            case GUMBO_TAG_H4:
            case GUMBO_TAG_H5:
            case GUMBO_TAG_H6:
                make_and_walk(BlockType::Heading3, false, {true, false, false});
                return;
            case GUMBO_TAG_P:
                make_and_walk(BlockType::Paragraph, false, {});
                return;
            case GUMBO_TAG_PRE:
                make_and_walk(BlockType::CodeBlock, true, {false, false, true});
                return;
            case GUMBO_TAG_BLOCKQUOTE:
                make_and_walk(BlockType::BlockQuote, false, {false, true, false});
                return;
            case GUMBO_TAG_LI: {
                Block blk;
                blk.type = BlockType::ListItem;
                blk.spans.push_back({"\xE2\x80\xA2 ", {}});
                const GumboVector& children = node->v.element.children;
                for (unsigned int i = 0; i < children.length; ++i) {
                    walk_inline(static_cast<const GumboNode*>(children.data[i]), blk, {}, false);
                }
                flush_block(blk);
                return;
            }
            default:
                break;
        }

        const GumboVector& children = node->v.element.children;
        for (unsigned int i = 0; i < children.length; ++i) {
            walk_block(static_cast<const GumboNode*>(children.data[i]));
        }
    }
};

}  // namespace

std::vector<Block> parse_html_to_blocks(const std::string& html, std::string* title_out) {
    GumboOutput* output = gumbo_parse_with_options(&kGumboDefaultOptions, html.data(), html.size());
    WalkState state;
    state.title_out = title_out;
    if (output && output->root) {
        state.walk_block(output->root);
    }
    if (output) {
        gumbo_destroy_output(&kGumboDefaultOptions, output);
    }
    return std::move(state.blocks);
}

std::unique_ptr<HtmlDocument> HtmlDocument::open(const std::string& path, std::string* error_out) {
    std::string html;
    if (!read_entire_file(path, html)) {
        if (error_out) *error_out = "Unable to read HTML file: " + path;
        return nullptr;
    }

    auto doc = std::unique_ptr<HtmlDocument>(new HtmlDocument());
    doc->meta_.format = "html";
    std::string title;
    Chapter ch;
    ch.href = path;
    ch.blocks = parse_html_to_blocks(html, &title);
    doc->meta_.title = title.empty() ? stem_from_path(path) : title;
    ch.title = doc->meta_.title;
    doc->chapters_.push_back(std::move(ch));
    return doc;
}

}  // namespace tome::doc
