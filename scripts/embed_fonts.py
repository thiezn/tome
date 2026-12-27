#!/usr/bin/env python3
"""Embed bundled font files into generated C++ source/header files."""

from pathlib import Path
import sys


FONT_SPECS = [
    ("academico_regular", "Academico-Regular.otf", "Serif", "Regular"),
    ("academico_bold", "Academico-Bold.otf", "Serif", "Bold"),
    ("academico_italic", "Academico-Italic.otf", "Serif", "Italic"),
    ("academico_bold_italic", "Academico-BoldItalic.otf", "Serif", "BoldItalic"),
    ("lato_regular", "Lato-Regular.ttf", "Sans", "Regular"),
    ("lato_italic", "Lato-RegularItalic.ttf", "Sans", "Italic"),
    ("sourcecodepro_regular", "SourceCodePro-Regular.ttf", "Mono", "Regular"),
    ("sourcecodepro_bold", "SourceCodePro-Bold.ttf", "Mono", "Bold"),
]


def format_bytes(data: bytes, indent: str = "    ") -> str:
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i : i + 16]
        lines.append(indent + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    return "\n".join(lines)


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <fonts_dir> <output_dir>", file=sys.stderr)
        return 1

    fonts_dir = Path(sys.argv[1])
    out_dir = Path(sys.argv[2])
    out_dir.mkdir(parents=True, exist_ok=True)

    hpp_path = out_dir / "embedded_fonts.hpp"
    cpp_path = out_dir / "embedded_fonts.cpp"

    hpp_content = """#pragma once

#include <cstddef>
#include <cstdint>

namespace tome::fonts {

struct EmbeddedFont {
    const char* id;
    const char* family;
    const char* style;
    const uint8_t* data;
    std::size_t size;
};

const EmbeddedFont* embedded_fonts(std::size_t& count);
const EmbeddedFont* find_embedded_font(const char* family, const char* style);

}  // namespace tome::fonts
"""

    arrays = []
    entries = []
    for symbol, filename, family, style in FONT_SPECS:
        path = fonts_dir / filename
        if not path.is_file():
            print(f"Missing font file: {path}", file=sys.stderr)
            return 2
        data = path.read_bytes()
        arrays.append(
            f"const uint8_t k_{symbol}[{len(data)}] = {{\n{format_bytes(data)}\n}};\n"
        )
        entries.append(
            f'    {{"{symbol}", "{family}", "{style}", k_{symbol}, sizeof(k_{symbol})}},'
        )

    cpp_content = (
        '#include "embedded_fonts.hpp"\n\n'
        "#include <cstring>\n\n"
        "namespace tome::fonts {\n"
        "namespace {\n\n"
        + "\n".join(arrays)
        + "\nconst EmbeddedFont k_fonts[] = {\n"
        + "\n".join(entries)
        + "\n};\n\n"
        "}  // namespace\n\n"
        "const EmbeddedFont* embedded_fonts(std::size_t& count) {\n"
        "    count = sizeof(k_fonts) / sizeof(k_fonts[0]);\n"
        "    return k_fonts;\n"
        "}\n\n"
        "const EmbeddedFont* find_embedded_font(const char* family, const char* style) {\n"
        "    std::size_t count = 0;\n"
        "    const EmbeddedFont* all = embedded_fonts(count);\n"
        "    for (std::size_t i = 0; i < count; ++i) {\n"
        "        if (std::strcmp(all[i].family, family) == 0 &&\n"
        "            std::strcmp(all[i].style, style) == 0) {\n"
        "            return &all[i];\n"
        "        }\n"
        "    }\n"
        "    for (std::size_t i = 0; i < count; ++i) {\n"
        "        if (std::strcmp(all[i].family, family) == 0 &&\n"
        "            std::strcmp(all[i].style, \"Regular\") == 0) {\n"
        "            return &all[i];\n"
        "        }\n"
        "    }\n"
        "    return count > 0 ? &all[0] : nullptr;\n"
        "}\n\n"
        "}  // namespace tome::fonts\n"
    )

    hpp_path.write_text(hpp_content, encoding="utf-8")
    cpp_path.write_text(cpp_content, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
