# Architecture & Technical Design

This document details every change in **Project-PerfectTouch**, why it exists, which upstream ChromiumOS `gestures` mechanism it corresponds to, and how universal changes are kept strictly separated from Chromebook- and Jinlon-specific changes.

---

## 1. Universal Improvements (`patches/universal/0001-touchpad-cros-gestures-and-palm.patch`)

These modifications apply to all multi-touch touchpads / clickpads handled by `libinput` and contain **zero** device quirks or hardware model checks.

### 1.1 Gesture Spacing Ellipse (`50 × 45 mm`)
- **Files:** `src/evdev-mt-touchpad.h`, `src/evdev-mt-touchpad-thumb.c`
- **ChromiumOS reference:** `Metrics::CloseEnoughToGesture` (`src/finger_metrics.cc:22, 60`)
- **Problem:** Stock `libinput` uses a tight rectangular bound (`SCROLL_MM_X = 35 mm`, `SCROLL_MM_Y = 25 mm`). When two fingers land naturally spread slightly beyond `25 mm` vertically (common on modern glass touchpads or relaxed hand postures), `libinput` prematurely flags the lower finger as a thumb and turns an intended two-finger scroll into a sudden pointer jump ("cursor fly").
- **Change:** Introduces `tp_touches_close_enough_to_gesture(mm)` checking the ChromiumOS `50 × 45 mm` ellipse (`vert²·x² + horiz²·y² < vert²·horiz²`) for both speed-based and contextual thumb detection. Once outside the ellipse and past `THUMB_TIMEOUT`, the lower finger is consistently routed to pinch/thumb suppression.

### 1.2 Staggered Two-Finger Evaluation Window & Move Threshold
- **File:** `src/evdev-mt-touchpad-gestures.c`
- **ChromiumOS reference:** `ImmediateInterpreter::evaluation_timeout_` (`150 ms`) and `two_finger_move_distance_thresh_` (`7.0 mm`) (`src/immediate_interpreter.cc:1684`)
- **Problem:** When starting a two-finger scroll, one finger often begins moving a few milliseconds before the second finger settles. Stock `libinput` can immediately suppress the slightly lagging finger as a thumb, leaking cursor movement before (or instead of) scrolling.
- **Change:**
  - Sets `max_move = 7.0 mm` for 2-finger motion disambiguation (`GESTURE_2FG_MOVE_DISTANCE_THRESH`).
  - When two touches are inside the `50 × 45 mm` gesture ellipse and one has not yet exceeded `min_move`, defers thumb suppression until `150 ms` has elapsed since the oldest touch landed (`GESTURE_2FG_EVALUATION_TIMEOUT`).
- **Safeguard:** A genuinely resting thumb (`> 150 ms`) or a thumb outside the `50 × 45 mm` ellipse is still suppressed as normal (verified by `thumb_rest_250ms_suppr` and `thumb_far_outside_ellipse`).

### 1.3 Linear Max-Delta Scroll Tracking & Zero-Latency First Frame
- **File:** `src/evdev-mt-touchpad-gestures.c`
- **ChromiumOS reference:** `ScrollManager::FillResultScroll` (`src/immediate_interpreter.cc:270`) and `ImmediateInterpreter::FillResultGesture`
- **Problem:**
  1. Averaging deltas across both scrolling fingers halves scroll speed if one finger pauses slightly or hits the bezel.
  2. `tp_gesture_handle_state_scroll_start()` historically transitioned to `GESTURE_STATE_SCROLL` without emitting the delta of the triggering frame, adding one frame of startup latency.
- **Change:**
  - Adds `tp_get_max_touch_delta()` to select the active gesture touch with the largest displacement magnitude per frame.
  - Emits the initial scroll frame directly from `tp_gesture_handle_state_scroll_start()` after applying scroll constraints.

### 1.4 Finger-Count Transitions & Instant `HOLD` Breakout
- **File:** `src/evdev-mt-touchpad-gestures.c`
- **ChromiumOS reference:** `FlingStopFilterInterpreter::fling_stop_timeout_` (`30 ms`), `ImmediateInterpreter::change_timeout_` (`200 ms`)
- **Problem:**
  - If a finger rests briefly and enters `GESTURE_STATE_HOLD` / `GESTURE_STATE_HOLD_AND_MOTION`, adding a second finger to scroll waited for `DEFAULT_GESTURE_SWITCH_TIMEOUT` (`100 ms`), creating noticeable startup lag.
  - Conversely, lifting one finger slightly before the other at the end of a scroll could fall back to 1-finger pointer motion within `100 ms`, causing an unintended cursor twitch.
- **Change:**
  - Lowers `QUICK_GESTURE_HOLD_TIMEOUT` from `40 ms` to `30 ms`.
  - Immediately cancels `HOLD` / `HOLD_AND_MOTION` and updates `finger_count` when additional fingers arrive (no arrival debounce).
  - Extends finger-leave debounce (`active_touches < finger_count`) to `GESTURE_FINGER_LEAVE_TIMEOUT` (`200 ms`).

### 1.5 Snappier 3- and 4-Finger Swipes
- **File:** `src/evdev-mt-touchpad-gestures.c`
- **ChromiumOS reference:** `ImmediateInterpreter::GetMultiFingerGestureType` (`src/immediate_interpreter.cc:873-884, 2407`)
- **Change:** For 3- and 4-finger touches moving in the same direction, triggers swipe (or 3-finger drag-or-swipe if enabled) once the leading finger moves `>= 1.5 mm` and the lagging finger moves `>= 0.2 × lead_mm`.

### 1.6 Tap-to-Click Timeout
- **File:** `src/evdev-mt-touchpad-tap.c`
- **ChromiumOS reference:** `TapToClickManager::tap_timeout_` (`200 ms`)
- **Change:** Increases `DEFAULT_TAP_TIMEOUT_PERIOD` from `180 ms` to `200 ms`.

### 1.7 Click-Wiggle Suppression on Clickpads
- **Files:** `src/evdev-mt-touchpad.c`, `src/evdev-mt-touchpad.h`
- **ChromiumOS reference:** `ClickWiggleFilterInterpreter` (`src/click_wiggle_filter_interpreter.cc`: `5.5 mm`, `250 ms` press, `75 ms` release)
- **Problem:** Pressing or releasing a mechanical clickpad frequently shifts the finger by `2–4 mm`, exceeding stock `libinput`'s `1.5 mm` unpin threshold and causing misclicks or accidental drags.
- **Change:**
  - Pins active touches with a `5.5 mm` radius and timeout: `250 ms` on physical button press, `75 ms` on single-finger release.
  - Moves `tp_unpin_finger()` before the `!t->dirty` early-continue in `tp_process_state()` so timeout-based unpins happen promptly even without motion frames.
  - **Safeguards:**
    - While a physical button is held with `>= 2` fingers down (e.g., thumb click-and-drag), the clicking finger unpins by distance only (`>= 5.5 mm`) so micro-wobbles never leak into the dragging finger (`2fg_click_drag_400ms`).
    - When `buttons.state == 0 && nfingers_down >= 2`, pinned state is cleared immediately so a post-click two-finger scroll is never blocked (`post_click_2fg_scroll`).

### 1.8 Near-Edge Two-Finger Palm Deadlock Release
- **File:** `src/evdev-mt-touchpad.c` (`tp_palm_detect_multifinger`)
- **ChromiumOS reference:** `PalmClassifyingFilterInterpreter::FingerNearOtherFinger` (`palm_split_max_distance_ = 4.0 mm`) + `Metrics::CloseEnoughToGesture`
- **Problem:** Starting a two-finger scroll near the left or right edge can classify both touches as `PALM_EDGE`, leaving neither able to release the other.
- **Change:** If two fresh touches (both `< 200 ms` since `PALM_EDGE` classification) are inside the `50 × 45 mm` gesture ellipse **and** at least `4.0 mm` apart, both are released from `PALM_EDGE`.
- **Safeguards:**
  - Single palms that split into two adjacent contacts (`< 4.0 mm` apart) remain rejected (`split_palm_rejected`).
  - Stale resting palms (`>= 200 ms`) remain locked (`stale_edge_palm_rejected`).

---

## 2. Chromebook-Specific Change (`patches/chromebook/0002-chromebook-disable-top-edge-palm.patch`)

- **File:** `src/evdev-mt-touchpad.c` (`tp_init_palmdetect_edge`)
- **ChromiumOS reference:** `PalmClassifyingFilterInterpreter::filter_top_edge_ = false`
- **Change:** Skips creating the 5% upper-edge palm zone when `evdev_device_has_model_quirk(device, QUIRK_MODEL_CHROMEBOOK)` is true.
- **Scope:** Strictly gated by `ModelChromebook=1`. Non-Chromebook laptops keep stock `libinput` top-edge palm rejection unchanged.

---

## 3. Device-Specific Quirk: HP Chromebook Elite c1030 / Jinlon (`patches/devices/jinlon/0003-quirks-hp-chromebook-jinlon.patch`)

- **File:** `quirks/50-system-google.quirks` (standalone copy in `quirks/90-hp-chromebook-jinlon.quirks`)
- **Hardware:** HP Chromebook Elite c1030 (`Jinlon`), Elan I2C touchpad (`04f3:00ac`, resolution `31×31` units/mm, `ABS_X 0..3684`, `ABS_Y 0..2196`, `ABS_MT_PRESSURE 0..255`).
- **Root Cause on Stock `libinput`:**
  - Stock `libinput` matched Jinlon only against generic Elantech quirks (`AttrPressureRange=10:8`), causing light multi-finger touches (pressure `< 10`) to drop intermittently or fail to register simultaneously.
  - Jinlon also lacked a `ModelChromebook=1` entry and a calibrated palm pressure threshold.
- **Quirk Settings:**
  ```ini
  [HP Chromebook Elite c1030]
  MatchUdevType=touchpad
  MatchName=Elan Touchpad
  MatchDMIModalias=dmi:*svnGoogle:*pnJinlon:*
  ModelChromebook=1
  AttrPressureRange=none
  AttrPalmPressureThreshold=64
  ```

---

## 4. Parameter Comparison Summary

| Parameter | Stock `libinput 1.32.0` | Project-PerfectTouch | ChromiumOS `gestures` |
| :--- | :--- | :--- | :--- |
| Gesture spacing bound | `35 × 25 mm` rect | `50 × 45 mm` ellipse | `50 × 45 mm` ellipse |
| 2fg evaluation timeout | *(none)* | `150 ms` | `150 ms` |
| 2fg move distance thresh | `max_move` default | `7.0 mm` | `7.0 mm` |
| 2fg scroll delta source | Average of touches | Max magnitude touch | Max magnitude touch |
| Quick hold timeout | `40 ms` | `30 ms` | `30 ms` |
| Finger-leave debounce | `100 ms` | `200 ms` | `200 ms` |
| Finger-arrival from `HOLD` | `100 ms` debounce | Immediate | Immediate |
| 3/4fg swipe threshold | `min_move` both | `1.5 mm` lead, `0.2×` lag | `1.5 mm` / `0.2×` |
| Tap timeout | `180 ms` | `200 ms` | `200 ms` |
| Click-wiggle max dist | `1.5 mm` | `5.5 mm` | `5.5 mm` |
| Click-wiggle timeout | *(distance only)* | `250 ms` down / `75 ms` up | `250 ms` / `75 ms` |
| Split-palm min distance | *(N/A)* | `4.0 mm` | `4.0 mm` |
| Top-edge palm (Chromebook) | `5%` height | Disabled (`ModelChromebook=1`) | Disabled |
