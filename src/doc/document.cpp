#include "doc/document.hpp"

#include "doc/epub_document.hpp"
#include "doc/html_document.hpp"
#include "doc/markdown_document.hpp"
#include "doc/pdf_document.hpp"
#include "doc/text_document.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace tome::doc {

std::string format_from_extension(const std::string& path) {
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

std::string stem_from_path(const std::string& path) {
    auto slash = path.find_last_of("/\\");
    std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
    auto dot = name.rfind('.');
    if (dot != std::string::npos) name.resize(dot);
    return name;
}

bool read_entire_file(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

std::unique_ptr<Document> open_document(const std::string& path, std::string* error_out) {
    std::string ext = format_from_extension(path);
    std::unique_ptr<Document> doc;

    if (ext == "epub") {
        doc = EpubDocument::open(path, error_out);
    } else if (ext == "html" || ext == "htm" || ext == "xhtml") {
        doc = HtmlDocument::open(path, error_out);
    } else if (ext == "md" || ext == "markdown") {
        doc = MarkdownDocument::open(path, error_out);
    } else if (ext == "txt" || ext == "text") {
        doc = TextDocument::open(path, error_out);
    } else if (ext == "pdf") {
        doc = PdfDocument::open(path, error_out);
    } else {
        if (error_out) *error_out = "Unsupported format: " + ext;
        return nullptr;
    }

    if (!doc && error_out && error_out->empty()) {
        *error_out = "Failed to open document: " + path;
    }
    return doc;
}

}  // namespace tome::doc
