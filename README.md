# libinput-crgestured

Some libinput patches to let you have ChromeOS-grade touchpad responsiveness, two-finger scrolling reliability, and palm/click-wiggle filtering for Linux.

Developed and battle-tested on an **HP Chromebook Elite c1030 (`Jinlon`)** running Arch Linux, with **universal touchpad improvements** strictly separated from **Chromebook-gated** and **Jinlon-specific** hardware changes.

---

## Patch Scope Overview

Every change is organized into independent, non-overlapping patches against **`libinput 1.32.0`** so non-Chromebook users can adopt only what benefits their hardware (or build the full set safely, since device patches are hardware-gated):

| Scope | Patch / File | Who Benefits | Summary |
| :--- | :--- | :--- | :--- |
| **Universal** | [`patches/universal/0001-touchpad-cros-gestures-and-palm.patch`](patches/universal/0001-touchpad-cros-gestures-and-palm.patch) | **Most Linux laptops / touchpads** | Ports core ChromiumOS `gestures` behaviors: `50×45 mm` gesture ellipse, `150 ms` 2-finger evaluation window, `7.0 mm` 2-finger move threshold, max-delta linear scrolling, zero-latency first scroll frame, instant `HOLD` breakout on finger arrival, `200 ms` finger-leave debounce, snappier 3/4-finger swipes, `200 ms` tap timeout, `ClickWiggleFilterInterpreter` clickpad pinning, and near-edge 2-finger palm-deadlock release. |
| **Chromebook** | [`patches/chromebook/0002-chromebook-disable-top-edge-palm.patch`](patches/chromebook/0002-chromebook-disable-top-edge-palm.patch) | **Chromebooks (`ModelChromebook=1`)** | Disables `libinput`'s 5% upper-edge palm zone on Chromebooks, matching ChromiumOS `filter_top_edge_ = false`. Strictly gated by `QUIRK_MODEL_CHROMEBOOK` (no-op on other laptops). |
| **Device (`Jinlon`)** | [`patches/devices/jinlon/0003-quirks-hp-chromebook-jinlon.patch`](patches/devices/jinlon/0003-quirks-hp-chromebook-jinlon.patch)<br>[`quirks/90-hp-chromebook-jinlon.quirks`](quirks/90-hp-chromebook-jinlon.quirks) | **HP Chromebook Elite c1030 (`Jinlon`) only** | Adds `50-system-google.quirks` entry for Jinlon's Elan I2C touchpad (`04f3:00ac`): `ModelChromebook=1`, `AttrPressureRange=none` (prevents light-touch drops from generic Elantech `10:8` thresholds), and `AttrPalmPressureThreshold=64`. |

> All three patches apply cleanly to upstream `libinput 1.32.0` independently or together.

---

## Verified Results

### Offline Replay on Real Touchpad Captures (Jinlon Elan Touchpad)

| Capture | Stock `libinput 1.32.0` | Patched (`0001`–`0003`) |
| :--- | :--- | :--- |
| **Capture #1** (88 two-finger sequences) | `76 / 86` clean scrolls<br>`7` cursor-fly + scroll, `2` pure cursor-fly, `1` tiny pointer leak, `2` dropped | **`87 / 88` clean scrolls**<br>`0` pure cursor-fly, `0` dropped *(remaining 1 is a genuine 1-finger move before the 2nd finger landed)* |
| **Capture #2** (159 two-finger sequences) | Frequent staggered-landing cursor jumps & dropped touches | **`159 / 159` (100%) clean scrolls**<br>`0` cursor-fly, `0` pointer leaks |

### Synthetic Regression Suite

All **17 / 17** deterministic replay scenarios in [`tests/replay/`](tests/replay/) pass, verifying:
- Asymmetric 2-finger scrolling, `HOLD` → 2-finger instant breakout, post-click 2-finger scrolling, and fast 1-finger → 2-finger transitions
- Pinch zoom, 2-finger tap (right-click), and quick 3-finger swipes remain intact
- Click-wiggle suppression on clickpad press/release without breaking 1-finger or 2-finger click-and-drag
- Split-palm (`< 4 mm`), stale resting edge-palm (`> 200 ms`), far thumb, resting thumb (`> 150 ms`), and high-pressure palm rejection remain intact
- Top-edge touch works on Chromebooks

---

## Quick Start

### Arch Linux (Recommended)

Build and install drop-in replacement packages (`libinput` + `libinput-tools`) from [`packaging/arch/PKGBUILD`](packaging/arch/PKGBUILD):

```bash
cd packaging/arch
makepkg -si
```

To build **universal patches only** (excluding Chromebook and Jinlon patches):

```bash
cd packaging/arch
CRGESTURED_SCOPE=universal makepkg -si
```

Log out and back in (or restart your Wayland compositor / display manager) so the updated `libinput.so` is loaded.

> **Note:** Because the package replaces `extra/libinput`, consider adding `IgnorePkg = libinput libinput-tools` to `/etc/pacman.conf` or rebuilding after upstream `libinput` upgrades.

### Building from Source (Any Distro)

```bash
git clone --branch 1.32.0 --depth 1 https://gitlab.freedesktop.org/libinput/libinput.git
cd libinput

# Universal improvements (for any Linux laptop):
patch -Np1 -i /path/to/libinput-crgestured/patches/universal/0001-touchpad-cros-gestures-and-palm.patch

# Optional — Chromebooks only (safe on all machines, gated by ModelChromebook=1):
patch -Np1 -i /path/to/libinput-crgestured/patches/chromebook/0002-chromebook-disable-top-edge-palm.patch

# Optional — HP Chromebook Elite c1030 (Jinlon) hardware quirk:
patch -Np1 -i /path/to/libinput-crgestured/patches/devices/jinlon/0003-quirks-hp-chromebook-jinlon.patch

meson setup build -Ddocumentation=false -Dtests=false
meson compile -C build
sudo meson install -C build
```

### Jinlon Quirk Only (Without Rebuilding `libinput`)

If you only want the HP Chromebook Elite c1030 (`Jinlon`) quirk on stock `libinput` (or alongside a universal-only build):

```bash
sudo install -Dm644 quirks/90-hp-chromebook-jinlon.quirks /etc/libinput/local-overrides.quirks
```

Verify active quirks with:

```bash
libinput quirks list /dev/input/eventX
```

---

## Running the Replay Regression Suite

[`tests/replay/`](tests/replay/) contains an offline virtual-clock `libinput` harness and 17 synthetic regression fixtures (requiring `libinput`, `libevdev`, `gcc`, `pkg-config`, and `python3`):

```bash
make -C tests/replay test
```

On non-Jinlon hardware, pass an existing touchpad evdev node via `REPLAY_DEV_NODE` so `libinput` can resolve udev properties (note that the two Chromebook/Jinlon-specific cases expect the Jinlon quirk to be active):

```bash
REPLAY_DEV_NODE=/dev/input/eventX make -C tests/replay test
```

---

## Documentation

- [`docs/architecture.md`](docs/architecture.md) — Detailed technical breakdown of every patch hunk, ChromiumOS reference parameters, and safety invariants.
- [`docs/porting-and-upstreaming.md`](docs/porting-and-upstreaming.md) — Rebasing onto newer `libinput` releases, non-Arch packaging tips, and upstreaming notes.
- [`docs/libgestures-future-ports.md`](docs/libgestures-future-ports.md) — Gap analysis of unported `libgestures` mechanisms and what is worth porting next.

## Repository Layout

```text
.
├── patches/
│   ├── universal/      # 0001: Universal ChromiumOS-inspired touchpad improvements
│   ├── chromebook/     # 0002: Chromebook top-edge palm zone disable
│   └── devices/jinlon/ # 0003: HP Chromebook Elite c1030 (Jinlon) quirk
├── quirks/             # Standalone local-overrides.quirks file for Jinlon
├── packaging/arch/     # Arch Linux PKGBUILD
├── tests/replay/       # Virtual-clock libinput replay harness & 17 synthetic fixtures
├── docs/               # Architecture & porting documentation
└── LICENSE             # MIT License
```

## License

MIT License — see [`LICENSE`](LICENSE). Matches `libinput`'s MIT license to keep patches freely reusable and upstreamable.
