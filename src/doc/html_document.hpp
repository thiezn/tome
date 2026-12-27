#pragma once

#include "doc/document.hpp"

#include <memory>
#include <string>
#include <vector>

namespace tome::doc {

std::vector<Block> parse_html_to_blocks(const std::string& html, std::string* title_out = nullptr);

class HtmlDocument : public Document {
public:
    static std::unique_ptr<HtmlDocument> open(const std::string& path, std::string* error_out = nullptr);

    const BookMetadata& metadata() const override { return meta_; }
    std::size_t chapter_count() const override { return chapters_.size(); }
    const Chapter& chapter(std::size_t idx) const override { return chapters_.at(idx); }

private:
    BookMetadata meta_;
    std::vector<Chapter> chapters_;
};

}  // namespace tome::doc
