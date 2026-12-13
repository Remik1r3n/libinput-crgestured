#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HARNESS="$SCRIPT_DIR/replay_harness"
SHIM="$SCRIPT_DIR/libreplay_shim.so"
FIXTURES="$SCRIPT_DIR/fixtures"

if [[ ! -x "$HARNESS" || ! -f "$SHIM" ]]; then
  echo "ERROR: Build the harness first with 'make'." >&2
  exit 1
fi

pass=0
fail=0

run_case() {
  local name="$1"
  local file="$FIXTURES/$2"
  local expr="$3"

  local out
  if ! out="$(LD_PRELOAD="$SHIM" "$HARNESS" --events="$file" 2>&1)"; then
    echo "FAIL  $name (harness exited non-zero)"
    echo "$out" | sed 's/^/  /'
    fail=$((fail + 1))
    return
  fi

  local row
  row="$(echo "$out" | awk '/^[[:space:]]*1[[:space:]]*\|/ {print; exit}')"
  if [[ -z "$row" ]]; then
    echo "FAIL  $name (missing sequence #1 row)"
    echo "$out" | sed 's/^/  /'
    fail=$((fail + 1))
    return
  fi

  local hw_f ptr_ev ptr_dist scr_ev scr_dist pinch swipe btn status
  IFS='|' read -r _ hw_f ptr_ev ptr_dist scr_ev scr_dist pinch swipe btn status <<< "$row"
  hw_f="${hw_f// /}"
  ptr_ev="${ptr_ev// /}"
  ptr_dist="${ptr_dist// /}"
  scr_ev="${scr_ev// /}"
  scr_dist="${scr_dist// /}"
  pinch="${pinch// /}"
  swipe="${swipe// /}"
  btn="${btn// /}"
  status="${status// /}"

  if python3 -c "
hw_f=$hw_f; ptr_ev=$ptr_ev; ptr_dist=$ptr_dist; scr_ev=$scr_ev; scr_dist=$scr_dist
pinch=$pinch; swipe=$swipe; btn=$btn; status='$status'
assert ($expr), f'got ptr_ev={ptr_ev} scr_ev={scr_ev} pinch={pinch} swipe={swipe} btn={btn} status={status}'
"; then
    printf "PASS  %-34s (ptr=%-2s scr=%-2s pinch=%-1s swipe=%-1s btn=%-1s %s)\n" \
      "$name" "$ptr_ev" "$scr_ev" "$pinch" "$swipe" "$btn" "$status"
    pass=$((pass + 1))
  else
    echo "FAIL  $name (expected: $expr)"
    echo "  row: $row"
    fail=$((fail + 1))
  fi
}

echo "Running Project-PerfectTouch replay regression suite..."
echo

# Universal gesture, scroll, palm, thumb, and click-wiggle cases
run_case "asymmetric_2fg_scroll"     "events_asymmetric_2fg_scroll.bin"   "status == 'CLEAN_SCROLL' and ptr_ev == 0 and scr_ev >= 5"
run_case "hold_to_2fg"               "events_hold_to_2fg.bin"             "status == 'CLEAN_SCROLL' and ptr_ev == 0 and scr_ev >= 5"
run_case "post_click_2fg_scroll"     "events_post_click_2fg_scroll.bin"   "status == 'CLEAN_SCROLL' and ptr_ev == 0 and scr_ev >= 5 and btn == 2"
run_case "fast_1fg_to_2fg_32mm"      "events_fast_1fg_to_2fg_32mm.bin"    "ptr_ev > 0 and scr_ev >= 5"
run_case "2fg_pinch"                 "events_2fg_pinch.bin"               "pinch >= 3 and ptr_ev == 0 and scr_ev == 0"
run_case "2fg_tap"                   "events_2fg_tap.bin"                 "btn == 2 and ptr_ev == 0 and scr_ev == 0"
run_case "3fg_swipe_quick"           "events_3fg_swipe_quick.bin"         "swipe >= 1 and ptr_ev == 0 and scr_ev == 0"
run_case "click_wiggle_suppressed"   "events_click_wiggle.bin"            "btn == 2 and ptr_ev == 0"
run_case "click_drag_unpins"         "events_click_drag.bin"              "btn == 2 and ptr_ev >= 3"
run_case "2fg_click_drag_400ms"      "events_2fg_click_drag_400ms.bin"    "btn == 2 and ptr_ev >= 10 and scr_ev == 0"
run_case "split_palm_rejected"       "events_split_palm.bin"              "ptr_ev == 0 and scr_ev == 0"
run_case "stale_edge_palm_rejected"  "events_stale_edge_palm.bin"         "ptr_ev == 0 and scr_ev == 0"
run_case "thumb_within_eval_window"  "events_thumb_test.bin"              "ptr_ev == 0 and scr_ev == 0"
run_case "thumb_rest_250ms_suppr"    "events_thumb_rest_250ms.bin"        "ptr_ev >= 5 and scr_ev == 0"
run_case "thumb_far_outside_ellipse" "events_thumb_far.bin"               "ptr_ev >= 1 and scr_ev == 0"

# Chromebook / Jinlon device-specific quirk cases
run_case "palm_pressure_jinlon"      "events_palm_pressure.bin"           "ptr_ev == 0 and scr_ev == 0"
run_case "top_edge_touch_chromebook" "events_top_edge_touch.bin"          "ptr_ev >= 5"

echo
echo "Summary: $pass passed, $fail failed"
[[ "$fail" -eq 0 ]]
