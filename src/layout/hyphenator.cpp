#include "layout/hyphenator.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace tome::layout {
namespace {

// Compact Liang-style English hyphenation pattern subset (digits encode break weights:
// odd weights allow a break, even weights inhibit breaks).
constexpr const char* kPatterns[] = {
    ".ach4",   ".anti1",  ".auto1",  ".com1",   ".con1",   ".de1",    ".dis1",
    ".ex1",    ".extra1", ".fore1",  ".in1",    ".inter1", ".intro1", ".mis1",
    ".multi1", ".non1",   ".over1",  ".para1",  ".per1",   ".poly1",  ".post1",
    ".pre1",   ".pro1",   ".re1",    ".semi1",  ".sub1",   ".super1", ".trans1",
    ".un1",    ".under1", "4able.",  "4ation.", "4ator.",  "4ement.", "4ence.",
    "4ency.",  "4er.",    "4ful.",   "4ible.",  "4ical.",  "4icate.", "4icity.",
    "4ify.",   "4ing.",   "4ish.",   "4ism.",   "4ist.",   "4ition.", "4ity.",
    "4ive.",   "4ize.",   "4less.",  "4logy.",  "4ly.",    "4ment.",  "4ness.",
    "4ogy.",   "4ory.",   "4ous.",   "4ship.",  "4sion.",  "4tion.",  "4tive.",
    "4tory.",  "4ture.",  "a1b",     "a1c",     "a1d",     "a1g",     "a1m",
    "a1n",     "a1p",     "a1t",     "a1v",     "al1l",    "am1p",    "an1t",
    "ar1d",    "ar1t",    "b1b",     "b1l",     "b1r",     "c1c",     "c1k",
    "c1l",     "c1r",     "d1d",     "d1g",     "d1r",     "e1b",     "e1c",
    "e1d",     "e1g",     "e1m",     "e1n",     "e1p",     "e1r",     "e1s",
    "e1t",     "e1v",     "en1t",    "er1n",    "f1f",     "f1l",     "f1r",
    "g1g",     "g1r",     "i1b",     "i1c",     "i1d",     "i1f",     "i1g",
    "i1l",     "i1m",     "i1n",     "i1p",     "i1r",     "i1s",     "i1t",
    "i1v",     "ic1a",    "in1g",    "l1b",     "l1d",     "l1l",     "l1m",
    "l1p",     "l1t",     "m1b",     "m1m",     "m1p",     "n1c",     "n1d",
    "n1g",     "n1n",     "n1s",     "n1t",     "o1b",     "o1c",     "o1d",
    "o1g",     "o1l",     "o1m",     "o1n",     "o1p",     "o1r",     "o1s",
    "o1t",     "o1v",     "p1h",     "p1l",     "p1p",     "p1r",     "r1c",
    "r1d",     "r1g",     "r1k",     "r1m",     "r1n",     "r1p",     "r1r",
    "r1s",     "r1t",     "s1c",     "s1m",     "s1p",     "s1s",     "s1t",
    "t1c",     "t1h",     "t1l",     "t1r",     "t1t",     "u1b",     "u1c",
    "u1d",     "u1l",     "u1m",     "u1n",     "u1p",     "u1r",     "u1s",
    "u1t",     "v1e",     "2ch",     "2sh",     "2th",     "2ph",     "2wh",
    "2qu",     "2ck",     "2ng",     "2st.",    "2nd.",    "2rd.",    "2ld.",
};

bool is_ascii_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

}  // namespace

std::vector<std::size_t> Hyphenator::break_points(const std::string& word) const {
    std::vector<std::size_t> breaks;
    constexpr std::size_t kMinLen = 6;
    constexpr std::size_t kMinLeft = 2;
    constexpr std::size_t kMinRight = 3;

    if (word.size() < kMinLen) return breaks;
    for (char c : word) {
        if (!is_ascii_alpha(c)) return breaks;
    }

    std::string padded;
    padded.reserve(word.size() + 2);
    padded.push_back('.');
    for (char c : word) padded.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    padded.push_back('.');

    std::vector<int> points(padded.size() + 1, 0);

    for (const char* pat : kPatterns) {
        std::string letters;
        std::vector<int> vals;
        for (const char* p = pat; *p; ++p) {
            if (*p >= '0' && *p <= '9') {
                vals.push_back(*p - '0');
            } else {
                if (vals.size() == letters.size()) vals.push_back(0);
                letters.push_back(*p);
            }
        }
        if (vals.size() <= letters.size()) vals.push_back(0);

        std::size_t pos = 0;
        while ((pos = padded.find(letters, pos)) != std::string::npos) {
            for (std::size_t k = 0; k < vals.size(); ++k) {
                if (pos + k < points.size()) {
                    points[pos + k] = std::max(points[pos + k], vals[k]);
                }
            }
            ++pos;
        }
    }

    // Map padded boundary index back to word byte index (padded[1] == word[0]).
    for (std::size_t i = kMinLeft + 1; i <= word.size() + 1 - kMinRight; ++i) {
        if (points[i] % 2 == 1) {
            breaks.push_back(i - 1);
        }
    }

    return breaks;
}

}  // namespace tome::layout
