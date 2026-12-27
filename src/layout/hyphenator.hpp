#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace tome::layout {

class Hyphenator {
public:
    Hyphenator() = default;

    // Returns valid ASCII/byte break indices inside `word` respecting min_left=2, min_right=3.
    std::vector<std::size_t> break_points(const std::string& word) const;
};

}  // namespace tome::layout
