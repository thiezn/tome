#!/usr/bin/env python3
"""Embed assets/domains.json into generated C++ source/header files."""

import json
import sys
from pathlib import Path


def c_escape(s: str) -> str:
    return (
        s.replace("\\", "\\\\")
        .replace('"', '\\"')
        .replace("\r", "\\r")
        .replace("\n", "\\n")
        .replace("\t", "\\t")
    )


def format_json_chunks(text: str) -> str:
    lines = text.splitlines(keepends=True)
    if not lines:
        return '    ""'
    return "\n".join(f'    "{c_escape(line)}"' for line in lines)


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <domains_json> <output_dir>", file=sys.stderr)
        return 1

    domains_path = Path(sys.argv[1])
    out_dir = Path(sys.argv[2])
    out_dir.mkdir(parents=True, exist_ok=True)

    raw_text = domains_path.read_text(encoding="utf-8")
    parsed = json.loads(raw_text)
    entries = []
    for item in parsed.get("domains", []):
        if not isinstance(item, dict):
            continue
        domain = str(item.get("domain", "")).strip()
        if not domain:
            continue
        content_available = bool(item.get("contentAvailable", True))
        is_redirector = bool(item.get("isRedirector", False))
        entries.append((domain, content_available, is_redirector))

    hpp_path = out_dir / "embedded_domains.hpp"
    cpp_path = out_dir / "embedded_domains.cpp"

    hpp_content = """#pragma once

#include <cstddef>

namespace tome::net {

struct EmbeddedDomain {
    const char* domain;
    bool content_available;
    bool is_redirector;
};

const char* embedded_domains_json();
const EmbeddedDomain* embedded_domains(std::size_t& count);

}  // namespace tome::net
"""

    entry_lines = []
    for domain, content_available, is_redirector in entries:
        ca_str = "true" if content_available else "false"
        ir_str = "true" if is_redirector else "false"
        entry_lines.append(f'    {{"{c_escape(domain)}", {ca_str}, {ir_str}}},')

    cpp_content = (
        '#include "embedded_domains.hpp"\n\n'
        "namespace tome::net {\n"
        "namespace {\n\n"
        "const char k_embedded_domains_json[] =\n"
        + format_json_chunks(raw_text)
        + ";\n\n"
        "const EmbeddedDomain k_embedded_domains[] = {\n"
        + "\n".join(entry_lines)
        + "\n};\n\n"
        "}  // namespace\n\n"
        "const char* embedded_domains_json() {\n"
        "    return k_embedded_domains_json;\n"
        "}\n\n"
        "const EmbeddedDomain* embedded_domains(std::size_t& count) {\n"
        f"    count = {len(entries)};\n"
        "    return k_embedded_domains;\n"
        "}\n\n"
        "}  // namespace tome::net\n"
    )

    hpp_path.write_text(hpp_content, encoding="utf-8")
    cpp_path.write_text(cpp_content, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
