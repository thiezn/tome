#pragma once

#include "doc/document.hpp"
#include "doc/zip_reader.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tome::doc {

class EpubDocument : public Document {
public:
    static std::unique_ptr<EpubDocument> open(const std::string& path, std::string* error_out = nullptr);

    const BookMetadata& metadata() const override { return meta_; }
    std::size_t chapter_count() const override { return spine_hrefs_.size(); }
    const Chapter& chapter(std::size_t idx) const override;

private:
    BookMetadata meta_;
    ZipReader zip_;
    std::vector<std::string> spine_hrefs_;
    mutable std::vector<std::optional<Chapter>> chapters_;
};

}  // namespace tome::doc
