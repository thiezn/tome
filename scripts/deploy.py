#!/usr/bin/env python3
"""Safe KoboRoot.tgz packager and USB deployment tool for Tome.

Designed for Kobo Libra Colour (MT8113). Strictly preserves existing KOReader
installations, existing NickelMenu configs, and user EPUB/PDF books.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import os
from pathlib import Path
import shutil
import sys
import tarfile
import time


VERSION = "0.1.0"
REPO_ROOT = Path(__file__).resolve().parent.parent

# Paths we must NEVER modify or delete on the device.
PROTECTED_PREFIXES = (
    ".adds/koreader",
    ".adds/nm/koreader",
    ".adds/nm/config",
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def detect_kobo_mount() -> Path | None:
    candidates = [Path("/Volumes/KOBOeReader")]
    for base in (Path("/media"), Path("/run/media")):
        if base.is_dir():
            for child in base.rglob("KOBOeReader"):
                if child.is_dir():
                    candidates.append(child)
    for c in candidates:
        if c.is_dir() and (c / ".kobo").is_dir():
            return c
    return None


def add_bytes_to_tar(tf: tarfile.TarFile, arcname: str, data: bytes, mode: int = 0o644) -> None:
    info = tarfile.TarInfo(name=arcname)
    info.size = len(data)
    info.mode = mode
    info.uid = 0
    info.gid = 0
    info.uname = "root"
    info.gname = "root"
    info.mtime = int(time.time())
    tf.addfile(info, io.BytesIO(data))


def add_dir_to_tar(tf: tarfile.TarFile, arcname: str, mode: int = 0o755) -> None:
    info = tarfile.TarInfo(name=arcname)
    info.type = tarfile.DIRTYPE
    info.mode = mode
    info.uid = 0
    info.gid = 0
    info.uname = "root"
    info.gname = "root"
    info.mtime = int(time.time())
    tf.addfile(info)


def build_kobo_root_tgz(out_tgz: Path, tome_sh_path: Path) -> str:
    out_tgz.parent.mkdir(parents=True, exist_ok=True)
    wrapper = (
        "#!/bin/sh\n"
        "# Installed by Tome KoboRoot.tgz — delegates to /mnt/onboard/.adds/tome/tome.sh\n"
        "exec /mnt/onboard/.adds/tome/tome.sh \"$@\"\n"
    ).encode("utf-8")
    version_bytes = (VERSION + "\n").encode("utf-8")

    with tarfile.open(out_tgz, "w:gz", format=tarfile.GNU_FORMAT) as tf:
        add_dir_to_tar(tf, "usr")
        add_dir_to_tar(tf, "usr/local")
        add_dir_to_tar(tf, "usr/local/tome")
        add_bytes_to_tar(tf, "usr/local/tome/launch_tome.sh", wrapper, mode=0o755)
        add_bytes_to_tar(tf, "usr/local/tome/VERSION", version_bytes, mode=0o644)
        add_bytes_to_tar(
            tf,
            "usr/local/tome/tome.sh.ref",
            tome_sh_path.read_bytes(),
            mode=0o755,
        )

    return sha256_file(out_tgz)


def assert_safe_relpath(rel: str) -> None:
    norm = rel.replace("\\", "/").lstrip("/")
    for prot in PROTECTED_PREFIXES:
        if norm == prot or norm.startswith(prot + "/"):
            raise RuntimeError(f"Refusing to touch protected KOReader path: {norm}")


def safe_copy_verify(src: Path, dst: Path, rel_label: str, dry_run: bool, mode: int | None = None) -> str:
    assert_safe_relpath(rel_label)
    src_hash = sha256_file(src)
    if dry_run:
        print(f"[DRY-RUN] copy {src} -> {dst} (sha256={src_hash[:12]}...)")
        return src_hash
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    if mode is not None:
        os.chmod(dst, mode)
    dst_hash = sha256_file(dst)
    if dst_hash != src_hash:
        raise RuntimeError(f"Checksum mismatch after copying {dst}")
    print(f"[OK] {rel_label} (sha256={dst_hash[:12]}...)")
    return dst_hash


def main() -> int:
    parser = argparse.ArgumentParser(description="Package and safely deploy Tome to Kobo Libra Colour.")
    parser.add_argument("--target", type=Path, help="Path to mounted Kobo volume (auto-detected if omitted).")
    parser.add_argument("--binary", type=Path, help="Path to compiled tome binary (defaults to build-arm/tome).")
    parser.add_argument("--lib-dir", type=Path, default=REPO_ROOT / "dist" / "kobo-lib",
                        help="Optional directory of ARM shared libraries to bundle.")
    parser.add_argument("--out-dir", type=Path, default=REPO_ROOT / "dist",
                        help="Output directory for generated KoboRoot.tgz.")
    parser.add_argument("--package-only", action="store_true",
                        help="Generate KoboRoot.tgz without modifying any USB device.")
    parser.add_argument("--dry-run", action="store_true",
                        help="Print planned actions without writing to the Kobo device.")
    args = parser.parse_args()

    tome_sh = REPO_ROOT / "kobo" / "tome.sh"
    nm_entry = REPO_ROOT / "kobo" / "nickelmenu_tome"
    if not tome_sh.is_file() or not nm_entry.is_file():
        print("Error: missing kobo/tome.sh or kobo/nickelmenu_tome", file=sys.stderr)
        return 1

    binary_path = args.binary
    if binary_path is None:
        arm_bin = REPO_ROOT / "build-arm" / "tome"
        host_bin = REPO_ROOT / "build" / "tome"
        binary_path = arm_bin if arm_bin.is_file() else host_bin

    if not binary_path.is_file():
        print(
            f"Error: binary not found at {binary_path}.\n"
            "Build ARMv7 binary first with:\n"
            "  docker build -f docker/Dockerfile.kobo-armhf -t tome-armhf .\n"
            "  docker run --rm -v \"$PWD:/src\" tome-armhf",
            file=sys.stderr,
        )
        return 2

    out_tgz = args.out_dir / "KoboRoot.tgz"
    tgz_hash = build_kobo_root_tgz(out_tgz, tome_sh)
    print(f"[PACKAGED] {out_tgz} (sha256={tgz_hash[:12]}...)")

    if args.package_only:
        print("Package-only mode complete; no device was modified.")
        return 0

    target = args.target or detect_kobo_mount()
    if target is None or not target.is_dir():
        print(
            "Error: could not find a mounted Kobo Libra Colour volume.\n"
            "Pass --target /Volumes/KOBOeReader or use --package-only.",
            file=sys.stderr,
        )
        return 3

    print(f"Deploying Tome v{VERSION} to: {target}")
    print("Safety guarantee: KOReader (.adds/koreader/), existing NickelMenu files, and books will NOT be modified.")

    # Stage isolated Tome runtime under .adds/tome/
    safe_copy_verify(binary_path, target / ".adds" / "tome" / "bin" / "tome",
                     ".adds/tome/bin/tome", args.dry_run, mode=0o755)
    safe_copy_verify(tome_sh, target / ".adds" / "tome" / "tome.sh",
                     ".adds/tome/tome.sh", args.dry_run, mode=0o755)
    safe_copy_verify(nm_entry, target / ".adds" / "nm" / "tome",
                     ".adds/nm/tome", args.dry_run, mode=0o644)

    # Optionally copy ARM shared libs if present.
    if args.lib_dir.is_dir():
        for lib_file in sorted(args.lib_dir.iterdir()):
            if lib_file.is_file():
                rel = f".adds/tome/lib/{lib_file.name}"
                safe_copy_verify(lib_file, target / rel, rel, args.dry_run, mode=0o755)

    # Stage standard KoboRoot.tgz for safe system update.
    safe_copy_verify(out_tgz, target / ".kobo" / "KoboRoot.tgz",
                     ".kobo/KoboRoot.tgz", args.dry_run, mode=0o644)

    # Record version file.
    version_path = target / ".adds" / "tome" / "VERSION"
    if not args.dry_run:
        version_path.parent.mkdir(parents=True, exist_ok=True)
        version_path.write_text(VERSION + "\n", encoding="utf-8")

    print("\nDeployment complete! Next steps:")
    print("  1. Safely eject your Kobo Libra Colour from USB.")
    print("  2. Kobo will apply .kobo/KoboRoot.tgz and reboot into Nickel.")
    print("  3. Open NickelMenu -> Launch Tome (KOReader & EPUBs remain untouched).")
    print("  4. Use 'Exit to Nickel' or 'Reboot to Nickel' inside Tome's menu to return.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
