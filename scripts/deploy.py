#!/usr/bin/env python3
"""Safe KoboRoot.tgz packager and USB deployment tool for Tome.

Designed for Kobo Libra Colour (MT8113). Strictly preserves existing KOReader
installations, existing NickelMenu configs, and user EPUB/PDF books.

Features:
- Unified ARMv7hf Docker toolchain (`tome-armhf`) with ccache incremental builds.
- Builds latest Dropbear SSH static ARMv7hf binaries (`dropbear`, `dropbearkey`, `scp`)
  using Kobo-friendly configure flags adapted from obynio/kobopatch-ssh, and installs
  them to `.adds/tome/bin/` if not already present on the device.
- SHA-256 deduplicated USB writes (`[UNCHANGED]` skips rewriting identical files).
- Auto-seeds `.adds/tome/ssh/authorized_keys` from `~/.ssh/id_ed25519.pub` or
  `~/.ssh/id_rsa.pub` if missing on the device.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import time


VERSION = "0.1.0"
REPO_ROOT = Path(__file__).resolve().parent.parent
DROPBEAR_BINARIES = ("dropbear", "dropbearkey", "scp")
TOOLCHAIN_IMAGE = "tome-armhf"
TOOLCHAIN_DOCKERFILE = REPO_ROOT / "docker" / "Dockerfile.kobo-armhf"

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


def safe_copy_verify(
    src: Path, dst: Path, rel_label: str, dry_run: bool, mode: int | None = None
) -> str:
    assert_safe_relpath(rel_label)
    src_hash = sha256_file(src)
    if dst.is_file() and sha256_file(dst) == src_hash:
        print(f"[UNCHANGED] {rel_label} (sha256={src_hash[:12]}...)")
        return src_hash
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


def ensure_docker_image(force_rebuild: bool = False) -> bool:
    """Build the unified `tome-armhf` image only when missing or Dockerfile hash changed."""
    if not TOOLCHAIN_DOCKERFILE.is_file():
        print(f"Error: missing {TOOLCHAIN_DOCKERFILE}", file=sys.stderr)
        return False

    df_hash = sha256_file(TOOLCHAIN_DOCKERFILE)[:16]
    if not force_rebuild:
        proc = subprocess.run(
            [
                "docker",
                "image",
                "inspect",
                "--format",
                '{{ index .Config.Labels "tome.dockerfile.sha256" }}',
                TOOLCHAIN_IMAGE,
            ],
            capture_output=True,
            text=True,
        )
        if proc.returncode == 0 and proc.stdout.strip() == df_hash:
            print(f"[SKIP] Docker image {TOOLCHAIN_IMAGE} is up to date ({df_hash})")
            return True

    print(f"[BUILD] Building unified Docker toolchain image {TOOLCHAIN_IMAGE} ({df_hash}) ...")
    rc = subprocess.call(
        [
            "docker",
            "build",
            "--label",
            f"tome.dockerfile.sha256={df_hash}",
            "-f",
            str(TOOLCHAIN_DOCKERFILE),
            "-t",
            TOOLCHAIN_IMAGE,
            str(REPO_ROOT),
        ]
    )
    return rc == 0


def build_tome_armhf() -> bool:
    """Incrementally cross-compile Tome ARMv7hf binary using ccache inside `tome-armhf`."""
    if not ensure_docker_image():
        return False
    print("[BUILD] Cross-compiling Tome ARMv7hf (ccache incremental) ...")
    rc = subprocess.call(
        ["docker", "run", "--rm", "-v", f"{REPO_ROOT}:/src", TOOLCHAIN_IMAGE]
    )
    return rc == 0


def build_dropbear_kobo(out_dir: Path, rebuild: bool = False) -> bool:
    """Build statically linked latest Dropbear ARMv7hf binaries inside `tome-armhf`."""
    have_all = all((out_dir / name).is_file() for name in DROPBEAR_BINARIES)
    if have_all and not rebuild:
        ver_file = out_dir / "DROPBEAR_VERSION"
        ver = ver_file.read_text(encoding="utf-8").strip() if ver_file.is_file() else "unknown"
        print(f"[SKIP] Using cached Dropbear ({ver}) in {out_dir}")
        return True

    if not ensure_docker_image():
        return False

    out_dir.mkdir(parents=True, exist_ok=True)
    print(f"[BUILD] Cross-compiling latest Dropbear ARMv7hf binaries into {out_dir} ...")
    rc = subprocess.call(
        [
            "docker",
            "run",
            "--rm",
            "--entrypoint",
            "/build-dropbear.sh",
            "-v",
            f"{out_dir.resolve()}:/out",
            TOOLCHAIN_IMAGE,
        ]
    )
    if rc != 0:
        print("Error: Dropbear cross-compilation failed.", file=sys.stderr)
        return False

    missing = [name for name in DROPBEAR_BINARIES if not (out_dir / name).is_file()]
    if missing:
        print(f"Error: Dropbear build did not produce: {', '.join(missing)}", file=sys.stderr)
        return False

    ver_file = out_dir / "DROPBEAR_VERSION"
    ver = ver_file.read_text(encoding="utf-8").strip() if ver_file.is_file() else "unknown"
    print(f"[OK] Built Dropbear {ver} into {out_dir}")
    return True


def seed_authorized_keys(target: Path, dry_run: bool) -> None:
    """Seed .adds/tome/ssh/authorized_keys from host SSH public key if missing on device."""
    auth_keys = target / ".adds" / "tome" / "ssh" / "authorized_keys"
    if auth_keys.is_file():
        return
    ssh_dir = Path.home() / ".ssh"
    for cand_name in ("id_ed25519.pub", "id_rsa.pub"):
        pub = ssh_dir / cand_name
        if pub.is_file():
            if dry_run:
                print(f"[DRY-RUN] seed {pub} -> {auth_keys}")
            else:
                auth_keys.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(pub, auth_keys)
                os.chmod(auth_keys, 0o600)
                print(f"[OK] Seeded SSH key from {cand_name} -> .adds/tome/ssh/authorized_keys")
            return


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Build, package, and safely deploy Tome (+ Dropbear SSH) to Kobo Libra Colour."
    )
    parser.add_argument("--target", type=Path, help="Path to mounted Kobo volume (auto-detected if omitted).")
    parser.add_argument("--binary", type=Path, help="Path to compiled tome binary (defaults to build-arm/tome).")
    parser.add_argument("--build", action="store_true",
                        help="Cross-compile Tome ARMv7hf binary via unified Docker image before deploying.")
    parser.add_argument("--lib-dir", type=Path, default=REPO_ROOT / "dist" / "kobo-lib",
                        help="Optional directory of ARM shared libraries to bundle.")
    parser.add_argument("--dropbear-dir", type=Path, default=REPO_ROOT / "dist" / "kobo-bin",
                        help="Directory to cache/load built Dropbear ARMv7hf binaries.")
    parser.add_argument("--fonts-dir", type=Path, default=REPO_ROOT / "fonts",
                        help="Directory of custom fonts (.ttf/.otf) to deploy to .adds/tome/fonts/.")
    parser.add_argument("--skip-dropbear", action="store_true",
                        help="Skip building and installing Dropbear SSH binaries.")
    parser.add_argument("--rebuild-dropbear", action="store_true",
                        help="Force rebuilding and reinstalling Dropbear SSH binaries.")
    parser.add_argument("--out-dir", type=Path, default=REPO_ROOT / "dist",
                        help="Output directory for generated KoboRoot.tgz.")
    parser.add_argument("--package-only", action="store_true",
                        help="Generate KoboRoot.tgz without modifying any USB device.")
    parser.add_argument("--dry-run", action="store_true",
                        help="Print planned actions without writing to the Kobo device.")
    args = parser.parse_args()

    tome_sh = REPO_ROOT / "kobo" / "tome.sh"
    tome_ctl = REPO_ROOT / "kobo" / "tome-ctl.sh"
    nm_entry = REPO_ROOT / "kobo" / "nickelmenu_tome"
    if not tome_sh.is_file() or not nm_entry.is_file():
        print("Error: missing kobo/tome.sh or kobo/nickelmenu_tome", file=sys.stderr)
        return 1

    if args.build and not build_tome_armhf():
        print("Error: ARMv7hf Tome cross-compilation failed.", file=sys.stderr)
        return 2

    binary_path = args.binary
    if binary_path is None:
        arm_bin = REPO_ROOT / "build-arm" / "tome"
        host_bin = REPO_ROOT / "build" / "tome"
        binary_path = arm_bin if arm_bin.is_file() else host_bin

    if not binary_path.is_file():
        print(
            f"Error: binary not found at {binary_path}.\n"
            "Pass --build to cross-compile automatically via Docker.",
            file=sys.stderr,
        )
        return 2

    def collect_font_files(fonts_root: Path) -> list[Path]:
        if not fonts_root.is_dir():
            return []
        return sorted(
            p for p in fonts_root.rglob("*")
            if p.is_file() and p.suffix.lower() in (".ttf", ".otf")
        )

    font_files = collect_font_files(args.fonts_dir)
    if args.fonts_dir.is_dir():
        has_libron = any(p.name == "KF_Libron-Regular.ttf" for p in font_files)
        if not has_libron:
            print(f"[WARN] Default font KF_Libron-Regular.ttf not found under {args.fonts_dir}",
                  file=sys.stderr)
        print(f"[FONTS] Found {len(font_files)} font file(s) in {args.fonts_dir}")
    else:
        print(f"[WARN] Fonts directory not found: {args.fonts_dir}", file=sys.stderr)

    out_tgz = args.out_dir / "KoboRoot.tgz"
    tgz_hash = build_kobo_root_tgz(out_tgz, tome_sh)
    print(f"[PACKAGED] {out_tgz} (sha256={tgz_hash[:12]}...)")

    if args.package_only:
        if not args.skip_dropbear:
            if not build_dropbear_kobo(args.dropbear_dir, rebuild=args.rebuild_dropbear):
                return 4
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
    if tome_ctl.is_file():
        safe_copy_verify(tome_ctl, target / ".adds" / "tome" / "tome-ctl.sh",
                         ".adds/tome/tome-ctl.sh", args.dry_run, mode=0o755)
    safe_copy_verify(nm_entry, target / ".adds" / "nm" / "tome",
                     ".adds/nm/tome", args.dry_run, mode=0o644)

    # Build and install Dropbear SSH server binaries if not already present on device.
    if not args.skip_dropbear:
        dev_bin_dir = target / ".adds" / "tome" / "bin"
        dropbear_present = (
            (dev_bin_dir / "dropbear").is_file()
            and (dev_bin_dir / "dropbearkey").is_file()
        )
        if dropbear_present and not args.rebuild_dropbear:
            print("[SKIP] Dropbear already present on device (.adds/tome/bin/dropbear).")
        else:
            if not build_dropbear_kobo(args.dropbear_dir, rebuild=args.rebuild_dropbear):
                return 4
            for name in DROPBEAR_BINARIES:
                rel = f".adds/tome/bin/{name}"
                safe_copy_verify(args.dropbear_dir / name, target / rel, rel,
                                 args.dry_run, mode=0o755)
            ver_file = args.dropbear_dir / "DROPBEAR_VERSION"
            if ver_file.is_file():
                rel = ".adds/tome/ssh/DROPBEAR_VERSION"
                safe_copy_verify(ver_file, target / rel, rel, args.dry_run, mode=0o644)
        seed_authorized_keys(target, args.dry_run)

    # Sync ARM shared libs (SHA-256 skips unchanged files for fast USB deploys).
    if args.lib_dir.is_dir():
        for lib_file in sorted(args.lib_dir.iterdir()):
            if lib_file.is_file():
                rel = f".adds/tome/lib/{lib_file.name}"
                safe_copy_verify(lib_file, target / rel, rel, args.dry_run, mode=0o755)

    # Sync custom fonts preserving subfolder layout (SHA-256 skips unchanged files).
    for font_file in font_files:
        rel_sub = font_file.relative_to(args.fonts_dir).as_posix()
        rel = f".adds/tome/fonts/{rel_sub}"
        safe_copy_verify(font_file, target / rel, rel, args.dry_run, mode=0o644)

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
    print("  4. Enable Settings -> Connectivity -> SSH Daemon to connect over port 2222.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
