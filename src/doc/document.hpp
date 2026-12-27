#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tome::doc {

struct InlineStyle {
    bool bold = false;
    bool italic = false;
    bool mono = false;

    bool operator==(const InlineStyle& o) const {
        return bold == o.bold && italic == o.italic && mono == o.mono;
    }
};

struct InlineSpan {
    std::string text;
    InlineStyle style{};
};

enum class BlockType {
    Heading1,
    Heading2,
    Heading3,
    Paragraph,
    CodeBlock,
    BlockQuote,
    ListItem,
    HorizontalRule
};

struct Block {
    BlockType type = BlockType::Paragraph;
    std::vector<InlineSpan> spans;
};

struct Chapter {
    std::string title;
    std::string href;
    std::vector<Block> blocks;
};

struct BookMetadata {
    std::string title;
    std::string author;
    std::string language = "en";
    std::string format;
};

class Document {
public:
    virtual ~Document() = default;

    virtual const BookMetadata& metadata() const = 0;
    virtual std::size_t chapter_count() const = 0;
    virtual const Chapter& chapter(std::size_t idx) const = 0;

    virtual bool is_fixed_layout() const { return false; }
    virtual std::size_t fixed_page_count() const { return 0; }
    virtual bool render_fixed_page(std::size_t /*page_idx*/, int /*w*/, int /*h*/,
                                   bool /*dark_mode*/, std::vector<uint8_t>& /*rgba_out*/) const {
        return false;
    }
};

std::string format_from_extension(const std::string& path);
std::string stem_from_path(const std::string& path);
bool read_entire_file(const std::string& path, std::string& out);
std::unique_ptr<Document> open_document(const std::string& path, std::string* error_out = nullptr);

}  // namespace tome::doc
