# Porting, Packaging, and Upstreaming Guide

## 1. Choosing Which Patches to Apply

The patches are intentionally independent and non-overlapping:

- **Standard Linux laptop (ThinkPad, Dell XPS, Framework, etc.):**
  Apply only `patches/universal/0001-touchpad-cros-gestures-and-palm.patch`.
  *(Applying `0002` and `0003` as well is harmless because both are strictly hardware-gated, but `0001` alone gives you 100% of the universal behavior.)*
- **Another Chromebook model:**
  Apply `0001` + `0002`. Verify your device has `ModelChromebook=1` in `/usr/share/libinput/50-system-google.quirks` (or add a quirk in `/etc/libinput/local-overrides.quirks`).
- **HP Chromebook Elite c1030 (`Jinlon`):**
  Apply `0001` + `0002` + `0003` (default in `packaging/arch/PKGBUILD`).

---

## 2. Rebasing onto Newer `libinput` Releases

All patches currently target **`libinput 1.32.0`**. When a new upstream release (e.g. `1.33.0`) ships:

1. Check out the new tag in a `libinput` git clone.
2. Test each patch independently with `git apply --check`:
   ```bash
   git apply --check patches/universal/0001-touchpad-cros-gestures-and-palm.patch
   git apply --check patches/chromebook/0002-chromebook-disable-top-edge-palm.patch
   git apply --check patches/devices/jinlon/0003-quirks-hp-chromebook-jinlon.patch
   ```
3. If any hunk shifts, apply with `git apply --3way` or `patch -Np1` and regenerate cleanly via `git diff`.
4. Compile `libinput` and run the offline replay regression suite against your new build before installing:
   ```bash
   make -C tests/replay clean
   LIBINPUT_LIBDIR=/path/to/libinput/build make -C tests/replay test
   ```
   *(If testing an uninstalled build, set `LIBINPUT_QUIRKS_DIR=/path/to/libinput/quirks` as well so the updated `50-system-google.quirks` is loaded.)*

---

## 3. Recording and Testing Your Own Touchpad Traces

If you encounter a gesture or palm-rejection issue on your hardware:

1. Capture raw evdev events with `libinput record`:
   ```bash
   sudo libinput record /dev/input/eventX -o my-trace.yml
   ```
2. Convert the YAML capture into the replay binary format:
   ```bash
   tests/replay/parse_recording.py my-trace.yml my-trace.bin
   ```
3. Run the virtual-clock harness with verbose logging:
   ```bash
   make -C tests/replay
   LD_PRELOAD=tests/replay/libreplay_shim.so \
     tests/replay/replay_harness \
     --dev-node=/dev/input/eventX \
     --events=my-trace.bin \
     --verbose --log=replay.log
   ```

> **Note:** `tests/replay/replay_shim.c` synthesizes the `absinfo` geometry of the Jinlon Elan touchpad (`3684×2196` at `31 u/mm`). When replaying recordings from a different touchpad model, update `configure_jinlon_elan()` in `replay_shim.c` to match your `libinput record` device descriptor.

---

## 4. Upstreaming Considerations

- **`0003-quirks-hp-chromebook-jinlon.patch`:** Ready to submit directly to [freedesktop/libinput](https://gitlab.freedesktop.org/libinput/libinput) as a standalone quirk MR (alongside a `libinput record` output from the Jinlon touchpad, as requested by `libinput`'s quirk submission guidelines).
- **`0002-chromebook-disable-top-edge-palm.patch`:** Small, isolated, and gated behind `QUIRK_MODEL_CHROMEBOOK`; easy to propose independently if desired.
- **`0001-touchpad-cros-gestures-and-palm.patch`:** Combines multiple behavioral changes that upstream `libinput` would likely review as separate, narrowly scoped MRs with `litest` unit tests (e.g., `CloseEnoughToGesture` ellipse, `HOLD` instant breakout, edge-palm deadlock release, click-wiggle timeouts).
