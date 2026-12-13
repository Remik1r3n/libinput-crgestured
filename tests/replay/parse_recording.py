#!/usr/bin/env python3
"""Convert a libinput-record YAML capture into the compact binary format used by replay_harness."""

import argparse
import struct
import yaml


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Convert a libinput-record YAML capture to replay_harness .bin format."
    )
    parser.add_argument("input_yml", help="Path to libinput-record YAML file")
    parser.add_argument("output_bin", help="Path to output .bin file")
    parser.add_argument(
        "--device-index",
        type=int,
        default=0,
        help="Index of the device in the recording (default: 0)",
    )
    args = parser.parse_args()

    with open(args.input_yml, "r", encoding="utf-8") as f:
        data = yaml.safe_load(f)

    events = data["devices"][args.device_index]["events"]
    count = 0
    with open(args.output_bin, "wb") as out:
        for blk in events:
            for sec, usec, etype, ecode, val in blk.get("evdev", []):
                t_us = int(sec) * 1000000 + int(usec)
                out.write(struct.pack("<QHHi", t_us, etype, ecode, val))
                count += 1

    print(f"Wrote {count} input_events to {args.output_bin}")


if __name__ == "__main__":
    main()
