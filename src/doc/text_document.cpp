#include "doc/text_document.hpp"

#include <sstream>

namespace tome::doc {

std::unique_ptr<TextDocument> TextDocument::open(const std::string& path, std::string* error_out) {
    std::string raw;
    if (!read_entire_file(path, raw)) {
        if (error_out) *error_out = "Unable to read text file: " + path;
        return nullptr;
    }

    auto doc = std::unique_ptr<TextDocument>(new TextDocument());
    doc->meta_.format = "txt";
    doc->meta_.title = stem_from_path(path);

    std::vector<Block> blocks;
    std::string para;
    std::istringstream iss(raw);
    std::string line;

    auto flush_para = [&]() {
        if (!para.empty()) {
            Block blk;
            blk.type = BlockType::Paragraph;
            blk.spans.push_back({std::move(para), {}});
            blocks.push_back(std::move(blk));
            para.clear();
        }
    };

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        bool blank = true;
        for (char c : line) {
            if (c != ' ' && c != '\t') {
                blank = false;
                break;
            }
        }
        if (blank) {
            flush_para();
        } else {
            if (!para.empty()) para.push_back(' ');
            para += line;
        }
    }
    flush_para();

    if (blocks.empty()) {
        Block blk;
        blk.type = BlockType::Paragraph;
        blk.spans.push_back({"(Empty document)", {}});
        blocks.push_back(std::move(blk));
    }

    constexpr std::size_t kBlocksPerChapter = 400;
    std::size_t idx = 0;
    int part = 1;
    while (idx < blocks.size()) {
        std::size_t end = std::min(blocks.size(), idx + kBlocksPerChapter);
        Chapter ch;
        ch.href = path + "#part" + std::to_string(part);
        ch.title = (blocks.size() > kBlocksPerChapter)
                       ? (doc->meta_.title + " — Part " + std::to_string(part))
                       : doc->meta_.title;
        ch.blocks.reserve(end - idx);
        for (std::size_t i = idx; i < end; ++i) {
            ch.blocks.push_back(std::move(blocks[i]));
        }
        doc->chapters_.push_back(std::move(ch));
        idx = end;
        ++part;
    }

    return doc;
}

}  // namespace tome::doc
