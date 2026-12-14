# libgestures — What Is Still Worth Porting

Research snapshot against two pinned sources (cloned into `upstream/`, gitignored):

| Tree | Revision | Meaning |
| :--- | :--- | :--- |
| `upstream/libgestures` | `a6d8df0795519770cb208c725c7c6edea2bdc7d0` (2026-12-02) | ChromiumOS `platform/gestures` HEAD; most recent commit is the brand-new *long-press-to-drag* feature |
| `upstream/libinput` | `5cf833b572f5a33663888da321dce0ba1abd82a2` (tag `1.32.0`) | Exact target of the existing patches |

The existing `0001`–`0003` patches port **9 mechanisms** (mapped hunk-by-hunk in `docs/architecture.md` §1–§4): the `50×45 mm` closeness ellipse, the `150 ms` 2-finger evaluation window + `7.0 mm` move threshold, max-delta scroll + zero-latency first frame, `HOLD` breakout / `200 ms` finger-leave debounce, `1.5 mm / 0.2×` 3- and 4-finger swipes, `200 ms` tap timeout, click-wiggle pinning, near-edge palm-deadlock release, and Chromebook top-edge palm gating. Nothing in the docs is marked "not ported" or TODO, so this document is the first explicit gap analysis.

---

## 0. Why most of libgestures is *not* portable as-is

libgestures is a **linked pipeline of 21 filters** wrapping a single `ImmediateInterpreter` leaf (touchpad stacks at `src/gestures.cc:544-607`, device-class dispatch at `:648-662`, default `Touchpad Stack Version = 2`). `SyncInterpret` walks state down the chain, `ConsumeGesture` walks gestures back up. libinput is instead one event-driven `tp_dispatch` with ~5 cooperating state machines (gesture, tap, thumb, palm, buttons) sharing a single `tp_touch_active()` gating layer (`upstream/libinput/src/evdev-mt-touchpad.c:786-804`).

- **Most libgestures thresholds are `PropRegistry` properties** (runtime-tunable by Chrome/xorg-conf), not compile-time constants. Every default literal in this doc is the *third constructor argument* (`DoubleProperty(reg, "name", default)`), i.e. the ChromeOS-tuned value for Chromebook hardware, **not** a universal truth. Porting a number without the surrounding state machine is a regression risk.
- **libinput has its own, more mature equivalents** for several filters: `tp_gesture_apply_scroll_constraints()` (`evdev-mt-touchpad-gestures.c:340-469`) is a time-based axis lock far more sophisticated than libgestures' single-frame `tan(50°)/tan(30°)` snap; `tp_motion_hysteresis()` (`evdev-mt-touchpad.c:193-239`) handles jitter via `ABS_* fuzz`; `tp_pin_fingers()` already handles clickpad press pinning. Replacing these with CrOS logic would be a downgrade.
- **Several filters need data libinput does not keep**: libgestures maintains an 8-frame `HardwareStateBuffer` and 20-frame `ScrollEventBuffer` (`immediate_interpreter.cc:810-811`); libinput has no equivalent history for pressure-change trend, Kendall-tau trend flags, or drumroll velocity history.
- **Several are hardware/stack-specific**: haptic force pads (`ABS_MT_PRESSURE` as grams), semi-MT `touch_cnt` correction, T5R2, firmware `MSC_TIMESTAMP`, Chrome UMA metrics, xorg activity logging, pointer/scroll acceleration curves (libinput exposes these as public config APIs instead).

Sections 1–3 rank what remains by value **and** portability. "Verdict" is the recommendation, not a claim that the port exists.

---

## 1. Tier A — worth porting (self-contained, fixes a real libinput gap)

### 1.1 Stationary-finger / pressure-change scroll suppression  ★ top pick

- **libgestures:** `ScrollManager::FillResultScroll()` (`immediate_interpreter.cc:262-354`) calls `SuppressStationaryFingerMovement()` (`:439-478`) and `StationaryFingerPressureChangingSignificantly()` (`:198-260`). If a scrolling finger's pressure is changing monotonically faster than `800/s` (hysteresis `600/s`, over a `0.016 s` window — props at `:176-182`), the frame is untrusted: **repeat the previous scroll event in the same direction** instead of emitting a janky zero-length frame before the fling (`:311-331`). If all fingers are detected stationary (speed + anchored-position hysteresis, `:442-477`), the scroll buffer is cleared (`:333-336`).
- **libinput gap:** `tp_gesture_handle_state_scroll()` emits `evdev_post_scroll()` on every frame with no pressure/energy check. When a finger lifts during a two-finger scroll, the remaining finger's pressure ramp produces a spurious final delta → the same "cursor-fly / dropped frame" class the project already fights.
- **Portability:** High. Needs only `t->pressure` (already in `struct tp_touch`, `evdev-mt-touchpad.h`), the previous-frame delta, and a small per-touch `stationary_start` point + last `(pressure, time)`. No pipeline, no `HardwareStateBuffer`. The "repeat previous scroll" behavior maps directly onto `tp->scroll` state.
- **Risk / gate:** `ABS_MT_PRESSURE` is optional — Jinlon reports it, many touchpads do not. Must be a **no-op when pressure is unavailable**, and the `800/s` value is in *raw sensor units*, so it needs a per-device scale (a quirk or normalization) rather than a hard-coded literal. Ship behind a new quirk `Attr...` or a conservative normalized threshold; add a replay fixture with a pressure ramp at scroll end.
- **Verdict:** Port the *concept* (pressure-ramp → hold last scroll; stationary → drop frame) with a normalized threshold. Do **not** copy `800/s` verbatim.

### 1.2 Motion-tap prevention (post-movement tap guard)

- **libgestures:** `TapToClickManager::UpdateTapState` `kIdle` case (`tap_to_click_manager.cc:519-529`) refuses to begin a tap unless `now - last_movement_timestamp_ >= motion_tap_prevent_timeout_` (`0.05 s`, `:294`). Also `thumb_click_prevention_timeout_ = 0.15` (`:295`, used at `:431`) and `keyboard_palm_prevent_timeout_ = 0.5` (`immediate_interpreter.cc:900-903`) suppress taps after thumb contact / keyboard use.
- **libinput gap:** libinput has DWT (disable-while-typing, `DEFAULT_KEYBOARD_ACTIVITY_TIMEOUT_1/2 = 200/500 ms`, `evdev-mt-touchpad.c:41-46`) and a `1.3 mm` `DEFAULT_TAP_MOVE_THRESHOLD` (`tap.c:36,1210`), but **no short guard against a tap immediately after pointer motion**. Lifting a finger after a 1-finger drag and quickly re-tapping can produce an accidental click.
- **Portability:** High. `tp_tap_handle_state()` already iterates touches (`tap.c:1234`); add a `last_motion_time` on the dispatch and gate `TAP_EVENT_TOUCH` on a `50 ms` quiet period. Self-contained, no new data.
- **Risk:** `50 ms` is ChromeOS-tuned; a too-long guard eats deliberate fast double-taps. Keep it short and configurable; verify against the existing 2-finger-tap fixture (`events_2fg_tap.bin`) and add a "tap right after drag" case.
- **Verdict:** Port. Small, isolated, low-risk, plausible consumer-visible bug fix.

### 1.3 Long-press-to-drag (new in HEAD, off by default)

- **libgestures:** commit `a6d8df0` "Add long-press-to-drag gesture". When `long_press_drag_enable_` is true, a stationary `kFirstTapBegan` whose timer reaches `max(tap_timeout_, long_press_drag_timeout_)` (`0.2 s`) emits `GESTURES_BUTTON_LEFT` and transitions into the existing `kDrag` state (`tap_to_click_manager.cc:329-331, 531-556`), reusing all tap-drag handling. Guards: `!Moving(hwstate, tap_move_dist_)` and no newly-added fingers (`:547-550`).
- **libinput gap:** libinput has tap-and-drag (`tp->tap.drag_enabled`, `tap.c`) with `DEFAULT_DRAG_TIMEOUT_PERIOD_BASE = 160 ms` + `20 ms/finger` (`tap.c:33-35`), but requires a *double-tap-then-hold* to start a drag. A single stationary long press does not start a drag.
- **Portability:** Medium-high. The gesture state machine already has `TAP_STATE_*` drag states and timers; this is one extra timer path from `TOUCH_BEGIN`/idle, reusing `tp_tap_handle_event()`. It maps onto `libinput` hold gestures (`gesture_notify_hold_begin`, `gestures.c:3186`) conceptually but is a distinct *button-down* feature.
- **Risk:** This is a **behavioral feature**, not a fix; enabling it by default would change click behavior for everyone. ChromeOS ships it disabled (`long_press_drag_enable_ = false`). Must be an opt-in config/quirk, and it can conflict with libinput's own hold-gesture API and with palm detection (a resting palm would trigger a drag). Needs hardware gating + palm checks.
- **Verdict:** Worth prototyping as an **opt-in** feature, not a universal patch. Highest conceptual novelty, highest regression surface.

---

## 2. Tier B — worth a scoped experiment (needs history or hefty state)

### 2.1 Drumroll / quick-move tracking-ID correction

- **libgestures:** `LookaheadFilterInterpreter` (`:165-315`) buffers up to `90 ms` (`kMaxDelay = 0.09`, default `max_delay_ = 0.017`) of `HardwareState`s. A single finger that jumps farther than `dt · 400 mm/s` while **not** reversing direction and with a >`15×` speed change is flagged as a *drumroll* (sensor re-assigning the same physical finger to a new slot): it is given a new tracking ID + `GESTURES_FINGER_NO_TAP` (`:252-285`). Aborted if two fingers drumroll together or another finger co-moves (`:287-315`, `co_move_ratio_ = 1.2`). Quick-move detection (`:228-249`, `3 mm`) restores an ID wrongly split by a previous drumroll.
- **libinput gap:** libinput trusts kernel slot tracking IDs; a semi-MT / noisy sensor jump becomes a `TOUCH_END`+`TOUCH_BEGIN` → pointer jump or lost scroll. libinput has `tp_fake_finger_count()` heuristics (`evdev-mt-touchpad.c:262-340`) but no velocity-history-based ID repair.
- **Portability:** Low-medium. Requires a 3-frame position history per touch plus delayed event dispatch (libinput processes frames synchronously in `tp_process_state`). The buffering alone is an architectural change with latency cost.
- **Verdict:** Only as a **quirk-gated** fix for known-bad semi-MT devices, with replays from that hardware. Not a universal patch.

### 2.2 Palm classifier refinements (envelope + stationary palm + pointing palm)

- **libgestures:** `PalmClassifyingFilterInterpreter::UpdatePalmState` (`palm_classifying_filter_interpreter.cc:170-296`): pressure-scaled edge envelope `8 + (p/200)·(14−8) mm` (`:155-162`), large palm via `pressure ≥ 200 || touch_major ≥ 75` (`:188-196`), **stationary palm after `2.0 s` within `4 mm`** (`:268-295`), and **pointing palm release** when a classified palm moves `> 8 mm` with `< 0.3 mm` reverse motion (`:252-266`, `palm_pointing_min_dist_ = 8.0`).
- **libinput gap:** libinput's palm model is largely static: `PALM_EDGE` (zone-based, `tp_palm_detect_edge()` `evdev-mt-touchpad.c:1003-1038`), `PALM_PRESSURE` (single `default_palm_threshold = 130`, `:3528-3541`), `PALM_TOUCH_SIZE`, plus `tp_palm_detect_move_out_of_edge()` (`:906-936`). There is **no** "stationary palm" and no "pointing palm release" — a palm that lands then starts pointing stays suppressed, and a resting edge contact is never re-evaluated.
- **Portability:** Medium. `t->palm.time`/`palm.first` already exist (`evdev-mt-touchpad.h:490-515`), `major/minor` are available. The stationary-palm and pointing-release rules are incremental additions to `tp_palm_detect()` (`:1068-1093`).
- **Risk:** Palm heuristics are the most hardware-sensitive part of the stack; `200`/`75`/`2 s`/`8 mm` are ChromeOS sensor values. Adding a stationary-palm rule risks suppressing a legitimately resting thumb during a two-finger scroll — exactly the deadlock `0001` §1.8 fixes. Must be validated against all 6 existing palm fixtures (`split_palm`, `stale_edge_palm`, `palm_pressure`, `thumb_*`).
- **Verdict:** Port **pointing-palm release** first (clearly missing, low conflict); treat stationary-palm as a Jinlon-quirk experiment only.

### 2.3 Thumb–pinch disambiguation & pressure-difference thumb detection

- **libgestures:** `ImmediateInterpreter::UpdateThumbState` (`immediate_interpreter.cc:1353-1500`) uses `two_finger_pressure_diff_thresh_ = 32` × `factor = 1.65`, `thumb_movement_factor_ = 0.5`, `thumb_speed_factor_ = 0.5`, `thumb_eval_timeout_ = 0.06`; plus dedicated pinch evaluation timeouts (`pinch_evaluation_timeout_ = 0.1`, `thumb_pinch_evaluation_timeout_ = 0.25`, `thumb_pinch_min_movement_ = 0.8`, `thumb_pinch_movement_ratio_ = 20`) and `TwoFingersGesturing()` dampened-zone logic (`:2122-2181`).
- **libinput gap:** libinput's thumb detection (`evdev-mt-touchpad-thumb.c`) uses speed counting, the bottom 15%/8% exclusion lines, pressure/size quirks, and (after `0001`) the 50×45 mm ellipse. It has **no pressure-difference between the two fingers**, no separate pinch-evaluation timeout (`DEFAULT_GESTURE_PINCH_TIMEOUT = 300 ms` for everything), and the scout confirmed no `pressure.*diff` anywhere in `evdev-mt-touchpad*.c`.
- **Portability:** Medium. `t->pressure` is available; needs a two-touch comparison helper (similar shape to the already-ported `tp_touches_close_enough_to_gesture()`). Requires `ABS_MT_PRESSURE`.
- **Risk:** Pressure-diff thumb detection is a *heuristic on a heuristic*; on pressure-less touchpads it must be entirely skipped. The `300 ms → 100/250 ms` split also interacts with the existing pinch test `events_2fg_pinch.bin`.
- **Verdict:** Experiment, pressure-gated; lower priority than §1.1 which uses the same signal for a clearer bug.

### 2.4 `FlingStopFilterInterpreter` done properly

- Currently `0001` only borrowed its `30 ms` constant as `QUICK_GESTURE_HOLD_TIMEOUT` (`docs/architecture.md` §1.4). The actual filter (`fling_stop_filter_interpreter.cc:23-137`) emits `GESTURES_FLING_TAP_DOWN` with an `extra_delay_ = 0.055 s` when `num_new_fingers >= 2` arrive during a fling (`:50-63`), cancelling inertia before a new gesture starts.
- libinput handles fling cancellation through compositor-side `LIBINPUT_POINTER_AXIS_SOURCE_FINGER` + gesture state transitions, not a filter. There is no clean insertion point without duplicating state.
- **Verdict:** Already adequately represented by the ported constant; no further port.

---

## 3. Tier C — do NOT port (equivalent exists, or wrong layer / hardware)

| Mechanism | libgestures ref | Why not |
| :--- | :--- | :--- |
| Scroll axis snap `tan(50°)/tan(30°)` | `immediate_interpreter.cc:305-309` | libinput `tp_gesture_apply_scroll_constraints()` (`gestures.c:340-469`) is a time-decayed, direction-consistency axis lock with diagonal breakout — strictly more capable. Copying the single-frame snap would regress free/diagonal scrolling. |
| Pointer & scroll acceleration curves | `accel_filter_interpreter.cc:20-162` | libinput exposes acceleration as a public config API with its own profiles; constants are ChromeOS-tuned polynomials. Wrong layer. |
| `BoxFilterInterpreter` dead-band | `box_filter_interpreter.cc:13-74` | Default `0.0` (disabled); libinput's `evdev_hysteresis()` / `ABS fuzz` covers jitter (`evdev-mt-touchpad.c:193-239, 3703-3725`). |
| `IirFilterInterpreter` low-pass | `iir_filter_interpreter.cc:32-50` | 2nd-order Butterworth on positions; **dropped from stack v2** (`gestures.cc:580-607`). Known-obsolete in CrOS itself. |
| `SensorJump` / `SplitCorrecting` / `NonLinearity` / `T5R2Correcting` | respective `src/*.cc` | All disabled by default and dropped from stack v2; device/table-driven corrections for specific sensors. Belongs in udev quirks / kernel, not libinput core. |
| `StationaryWiggleFilterInterpreter` | `stationary_wiggle_filter_interpreter.cc:16-99` | Disabled by default (`enabled_ = false`), 5-sample bandpass energy. Overlaps libinput hysteresis; the *useful* stationary-detection idea is better captured by §1.1. |
| `FingerMergeFilterInterpreter` | `finger_merge_filter_interpreter.cc:18-183` | Disabled by default; needs `touch_major`/pressure windows (51–83, 280–380) in raw units for one sensor family. |
| `HapticButtonGeneratorFilterInterpreter` | `haptic_button_generator_filter_interpreter.cc:17-285` | Force-pad grams thresholds (90–160 g). No `ABS_MT_FORCE` path in libinput; hardware-specific. |
| `StuckButtonInhibitorFilterInterpreter` | `stuck_button_inhibitor_filter_interpreter.cc:12-83` | Workaround for Chrome input stack losing button-up; libinput reads `BTN_*` state directly. |
| `Metrics` / `Logging` / `Timestamp` filters | respective `src/*.cc` | UMA telemetry, xorg activity logs, firmware `MSC_TIMESTAMP`. Infrastructure, not gesture behavior. |
| `IntegralGestureFilterInterpreter` | `integral_gesture_filter_interpreter.cc:17-73` | Fractional-wheel accumulation for mice; libinput already emits high-resolution scroll values. |
| `TrendClassifyingFilterInterpreter` | `trend_classifying_filter_interpreter.cc:20-83` | Kendall-tau over 20 samples × 6 axes, consumed only by `PalmIsArrivingOrDeparting` / `TwoFingersGesturing`. Too much state for the marginal gain; would have to be ported *with* its consumers. |
| `FlingStop` extra-delay (see §2.4) | `fling_stop_filter_interpreter.cc` | No clean insertion point; constant already borrowed. |
| `bottom_zone_size_`, right-click zone, `keyboard_palm_prevent` | `immediate_interpreter.cc:885-903`, `:2437-2455` | Overlaps libinput software button areas (`evdev-mt-touchpad-buttons.c:590-609`) and DWT (`evdev-mt-touchpad.c:41-46`). |

---

## 4. Recommended order of work

1. **§1.1 stationary / pressure-change scroll suppression** — same signal class as the project's core scroll-reliability mission, self-contained, replay-testable. Normalize the threshold; no hard-coded `800/s`.
2. **§1.2 motion-tap prevention** — smallest patch, clear bug fix, low risk.
3. **§2.2 pointing-palm release** — isolated increment to `tp_palm_detect()`; validate against all palm fixtures.
4. **§1.3 long-press-to-drag** — opt-in feature only; prototype behind a quirk/config, gated by palm checks.
5. **§2.1 / §2.3** — only with real hardware captures from affected devices; not universal patches.

Every Tier-A/B addition must follow the project's existing discipline: a new replay fixture in `tests/replay/fixtures/`, a hunk in `patches/universal/` (or a hardware-gated `patches/devices/...` where a sensor quirk is needed), a row in `docs/architecture.md` §4, and `make -C tests/replay test` staying at 17+/17+ passing. Note that libinput's state-machine sources carry a "DO NOT EDIT — update the SVG diagram" notice (`evdev-mt-touchpad-gestures.c:70-73`, `tap.c:54-58`); any tap/palm state change should update `doc/touchpad-*-state-machine.svg` upstream when proposing the patch.

---

## 5. Reproducing this snapshot

```bash
# upstream/ is gitignored; clones are local and reproducible:
git clone --depth 1 https://chromium.googlesource.com/chromiumos/platform/gestures upstream/libgestures
git clone --depth 1 --branch 1.32.0 https://gitlab.freedesktop.org/libinput/libinput.git upstream/libinput
# (On a slow link, `px` from ~/.zshrc sets http(s)_proxy=http://127.0.0.1:1088 first.)
```

Useful anchors: `upstream/libgestures/src/gestures.cc:544-646` (pipeline assembly), `src/immediate_interpreter.cc` (core recognizer, 2923 lines), `src/tap_to_click_manager.cc` (tap/drag), `src/palm_classifying_filter_interpreter.cc` + its header (best-annotated palm spec), `src/finger_metrics.cc:22-78` (ellipse). Property defaults are the third ctor argument of every `DoubleProperty`/`IntProperty`/`BoolProperty` registration.
