#!/usr/bin/env python3
"""Read live HX32062SE proximity telemetry or raw /dev/hf_manager ADC samples over ADB."""

import argparse
import base64
import struct
import subprocess
import sys
import time


def adb_shell(cmd: str) -> str:
    res = subprocess.run(["adb", "shell", cmd], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(res.stderr.strip() or res.stdout.strip() or f"adb rc={res.returncode}")
    return res.stdout


def watch_live_file(interval: float) -> None:
    print("Watching /data/vendor/sensor/q25_prox_live (Ctrl+C to stop)...")
    while True:
        try:
            out = adb_shell("cat /data/vendor/sensor/q25_prox_live 2>/dev/null || echo missing").strip()
        except Exception as exc:
            print(f"error: {exc}", file=sys.stderr)
            time.sleep(interval)
            continue
        ts = time.strftime("%H:%M:%S")
        if out == "missing":
            print(f"[{ts}] q25_prox_live not present (is proxy HAL loaded and proximity active?)")
        else:
            kv = dict(line.split("=", 1) for line in out.splitlines() if "=" in line)
            if kv.get("active") == "1":
                print(
                    f"[{ts}] state={kv.get('state')} raw={kv.get('raw')} "
                    f"base={kv.get('baseline')} peak={kv.get('peak')} "
                    f"near>={kv.get('near_thresh')} far<={kv.get('far_thresh')}"
                )
            else:
                print(f"[{ts}] active=0 (sensor idle)")
        time.sleep(interval)


def sample_hf_manager_raw(duration_s: float) -> None:
    # hf_manager_cmd: sensor_type=8 (proximity), action=6 (raw), len=1, data[0]=1
    cmd_raw_on = base64.b64encode(struct.pack("<BBBB48s", 8, 6, 1, 0, b"\x01")).decode("ascii")
    # action=1 (enable), len=16, delay_ns=50_000_000, latency=0
    cmd_en_on = base64.b64encode(
        struct.pack("<BBBB48s", 8, 1, 16, 0, struct.pack("<qq", 50_000_000, 0))
    ).decode("ascii")
    cmd_raw_off = base64.b64encode(struct.pack("<BBBB48s", 8, 6, 1, 0, b"\x00")).decode("ascii")
    cmd_en_off = base64.b64encode(struct.pack("<BBBB48s", 8, 0, 0, 0, b"")).decode("ascii")

    sh = (
        f"exec 3<>/dev/hf_manager && "
        f"echo {cmd_raw_on} | base64 -d | dd bs=52 count=1 >&3 2>/dev/null && "
        f"echo {cmd_en_on} | base64 -d | dd bs=52 count=1 >&3 2>/dev/null && "
        f"timeout {duration_s:.1f} dd bs=76 <&3 2>/dev/null | base64 -w0; "
        f"echo {cmd_raw_off} | base64 -d | dd bs=52 count=1 >&3 2>/dev/null; "
        f"echo {cmd_en_off} | base64 -d | dd bs=52 count=1 >&3 2>/dev/null; "
        f"exec 3>&-"
    )
    print(f"Sampling /dev/hf_manager raw proximity ADC for {duration_s:.1f}s...")
    raw_b64 = adb_shell(sh).strip()
    if not raw_b64:
        print("No data returned from /dev/hf_manager.")
        return
    blob = base64.b64decode(raw_b64)
    ev_size = 76
    for off in range(0, len(blob) - (len(blob) % ev_size), ev_size):
        ts, sensor_type, acc, action, pad, w0, w1, w2 = struct.unpack_from("<qBBBBiii", blob, off)
        if sensor_type == 8:
            print(f"ts={ts} action={action} word0={w0} word1={w1} word2={w2}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    p_live = sub.add_parser("live", help="Watch /data/vendor/sensor/q25_prox_live from the proxy HAL")
    p_live.add_argument("-i", "--interval", type=float, default=0.3)
    p_hf = sub.add_parser("raw", help="Directly sample /dev/hf_manager for a few seconds")
    p_hf.add_argument("-d", "--duration", type=float, default=5.0)
    args = parser.parse_args()
    if args.mode == "live":
        watch_live_file(args.interval)
    else:
        sample_hf_manager_raw(args.duration)


if __name__ == "__main__":
    main()
