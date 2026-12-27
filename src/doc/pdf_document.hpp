#pragma once

#include "doc/document.hpp"

#include <memory>
#include <string>
#include <vector>

namespace tome::doc {

class PdfDocument : public Document {
public:
    ~PdfDocument() override;

    static std::unique_ptr<PdfDocument> open(const std::string& path,
                                             std::string* error_out = nullptr);

    const BookMetadata& metadata() const override { return meta_; }
    std::size_t chapter_count() const override { return chapters_.size(); }
    const Chapter& chapter(std::size_t idx) const override { return chapters_.at(idx); }

    bool is_fixed_layout() const override { return fixed_layout_; }
    std::size_t fixed_page_count() const override { return fixed_pages_; }
    bool render_fixed_page(std::size_t page_idx, int w, int h, bool dark_mode,
                           std::vector<uint8_t>& rgba_out) const override;

private:
    BookMetadata meta_;
    std::vector<Chapter> chapters_;
    bool fixed_layout_ = false;
    std::size_t fixed_pages_ = 0;
#ifdef TOME_HAS_MUPDF
    void* ctx_ = nullptr;
    void* doc_ = nullptr;
#endif
};

}  // namespace tome::doc
