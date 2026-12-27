# Tome

Lightweight, high-performance custom C++17 e-reader targeting the **Kobo Libra Colour** (MediaTek MT8113 SoC, ARMv7hf Linux, 1264×1680 300 DPI Kaleido 3 E Ink display).

Tome runs as a standalone user-space binary inside a minimal chroot/bind-mounted runtime environment, stopping Kobo's stock `nickel` UI while keeping the kernel drivers, E Ink framebuffer, input devices, and existing **KOReader + EPUB library** completely untouched.

---

## Key Features

- **Document Formats**: EPUB, HTML/XHTML, Markdown (CommonMark via `md4c`), plain text (`.txt`), and PDF (MuPDF backend when available, built-in native text/stream extractor fallback).
- **Typography & Layout**:
  - FreeType + HarfBuzz shaping with a bounded 4 MB LRU glyph cache.
  - Bundled SIL OFL 1.1 fonts embedded directly into the binary: **Academico** (Serif, R/B/I/BI), **Lato** (Sans, R/I), and **Source Code Pro** (Mono, R/B).
  - Dynamic font-size scaling, paragraph spacing, adjustable margins, and line height.
  - Compact Liang-style English hyphenation + **Knuth-Plass** optimal line breaking with justification.
  - Persistent SQLite pagination cache + 3-page (`page - 1`, `page`, `page + 1`) pre-rendered buffer cache for near-instant page turns.
- **Hardware Abstraction Layer (HAL)** cleanly separated under `src/hal/`:
  - **Display**: `/dev/fb0` mmap + Kobo/MTK E Ink refresh modes (`FastMono`/A2/DU, `StandardText`/GL16, `FullCleanup`/GC16), periodic ghosting cleanup, and LUT-based Light/Dark mode inversion.
  - **Input & 4 Corner Hotspots**: `epoll` + `inotify` over `/dev/input/event*` (touchscreen, physical page-turn buttons, Bluetooth HID hotplug).
    - Default corners (all configurable):
      - **Top-Left**: Toggle Light / Dark mode
      - **Top-Right**: Toggle Touch Lock (physical & Bluetooth buttons stay active; long-press ≥ 600 ms unlocks touch)
      - **Bottom-Right**: Frontlight brightness +10%
      - **Bottom-Left**: Frontlight brightness −10%
  - **Frontlight**: Dual-channel brightness and warmth (color temperature) with perceptual gamma 2.2 PWM curve.
  - **Power, Wi-Fi & USBMS**: Wi-Fi is **off by default**, woken on demand with reference counting (`wpa_supplicant` + `dhcpcd`/`udhcpc`), and auto-disabled immediately after idle timeout. USB Mass Storage gadget toggle with safe unmount/remount of `/mnt/onboard` (plus MTP/ADB fallback hook).
  - **Bluetooth HID**: BlueZ integration (`bluetoothctl`/`rfkill`, safe `execvp` without shell interpolation) with pre-mapped **8BitDo Micro** keyboard/gamepad bindings.
- **Library, Persistence & Online Catalog**:
  - SQLite WAL database storing per-book reading progress (chapter, page), per-book font/layout/theme settings, pagination cache, device settings, and OPDS catalogs.
  - Recursive library scanner that discovers books while skipping hidden directories (`.kobo`, `.adds`, `.git`, etc.) so KOReader files are never modified.
  - Standards-based **OPDS 1.2** catalog client (`libcurl` + `expat` Atom/OpenSearch XML) supporting Standard Ebooks, Project Gutenberg, and self-hosted Calibre Content Server with configurable URL and optional credentials stored strictly on-device.

---

## Repository Structure

```text
tome/
├── CMakeLists.txt
├── cmake/kobo-armhf.cmake         # ARMv7hf cross-compilation toolchain
├── docker/Dockerfile.kobo-armhf   # Reproducible Debian Bookworm ARMv7 build image
├── assets/fonts/                  # Bundled OFL fonts (Academico, Lato, Source Code Pro)
├── kobo/
│   ├── tome.sh                    # Safe chroot launcher (stops nickel, restores/reboots on exit)
│   └── nickelmenu_tome            # Isolated NickelMenu entry (never modifies KOReader)
├── scripts/
│   ├── embed_fonts.py             # Build-time font byte-array generator
│   └── deploy.py                  # Safe KoboRoot.tgz packager & USB deployer
├── src/
│   ├── main.cpp
│   ├── hal/                       # Interfaces + gesture recognizer
│   │   ├── kobo/                  # Kobo Libra Colour (MT8113) Linux backends
│   │   └── mock/                  # Offline headless test HAL + SDL2 desktop simulator
│   ├── doc/                       # ZIP, EPUB, HTML, Markdown, TXT, PDF loaders
│   ├── render/                    # FreeType/HarfBuzz FontManager + XRGB8888 Canvas
│   ├── layout/                    # Liang hyphenator + Knuth-Plass Paginator + PageRenderCache
│   ├── library/                   # SQLite DB & read-only library scanner
│   ├── net/                       # OPDS 1.2 + OpenSearch client (on-demand Wi-Fi)
│   └── ui/                        # Retained-mode E Ink app & views
└── tests/test_main.cpp            # Comprehensive offline CTest suite
```

---

## Build & Offline Testing (macOS / Linux)

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Launch the interactive **SDL2 desktop simulator** (when SDL2 is installed):

```sh
./build/tome --sim --library-dir /path/to/books --data-dir /tmp/tome_data
```

Simulator controls:
- `Left` / `Right` arrows: Physical Prev / Next page buttons
- `1` / `2` / `3` / `4`: Corner hotspots (Dark Mode / Touch Lock / Brightness− / Brightness+)
- `B`: Simulated 8BitDo Micro page-next button
- `Esc` / `M`: Settings / Menu overlay
- Mouse click/drag: Touch tap/swipe zones (hold ≥ 600 ms on Top-Right corner to unlock touch)

---

## Cross-Compilation for Kobo Libra Colour (ARMv7hf)

The Kobo Libra Colour (MT8113) runs a 32-bit `arm-linux-gnueabihf` userland. Build reproducibly with Docker:

```sh
docker build -f docker/Dockerfile.kobo-armhf -t tome-armhf .
docker run --rm -v "$PWD:/src" tome-armhf
```

This produces `build-arm/tome` and collects required ARM shared libraries into `dist/kobo-lib/`.

---

## Safe Deployment (Preserving KOReader & EPUBs)

`scripts/deploy.py` creates a standard `.kobo/KoboRoot.tgz`, installs Tome in its own isolated directory (`/mnt/onboard/.adds/tome/`), and adds a single menu file (`/mnt/onboard/.adds/nm/tome`). It **never** modifies or deletes `/mnt/onboard/.adds/koreader/`, existing NickelMenu entries, or your EPUB books.

```sh
# Package only (no writes to USB device)
python3 scripts/deploy.py --package-only --binary build-arm/tome

# Deploy directly to USB-connected Kobo Libra Colour
python3 scripts/deploy.py --binary build-arm/tome
```

After deploying:
1. Safely eject the Kobo Libra Colour.
2. Kobo will apply `.kobo/KoboRoot.tgz` and reboot back into Nickel.
3. Open **NickelMenu → Launch Tome** (existing **KOReader** stays untouched).
4. Inside Tome's menu, choose **Exit to Nickel** (exit code `0`) or **Reboot to Nickel** (exit code `42`).

---

## 8BitDo Micro Pairing

Set the 8BitDo Micro switch to **K** (Keyboard mode) for simplest pairing, then use Tome's Bluetooth settings menu (powered by BlueZ). Default mappings:
- `KEY_RIGHT` / `KEY_PAGEDOWN` / `BTN_A` / `BTN_TR`: Next page
- `KEY_LEFT` / `KEY_PAGEUP` / `BTN_B` / `BTN_TL`: Previous page
- `KEY_UP` / `KEY_VOLUMEUP`: Frontlight brightness +
- `KEY_DOWN` / `KEY_VOLUMEDOWN`: Frontlight brightness −
- `KEY_D`: Toggle Dark mode
- `KEY_M` / `KEY_MENU`: Open menu

---

## License

MIT License for Tome source code. Bundled fonts are licensed under SIL Open Font License 1.1 (`assets/fonts/OFL-LICENSES.txt`).
