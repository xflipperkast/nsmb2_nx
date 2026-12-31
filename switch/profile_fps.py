"""Report hardware timings per upper-screen buffer change for selected samples."""
import argparse
from pathlib import Path
import re


def report(path, start, end):
    lines = path.read_text().splitlines()
    print("sample   flips/s   GPU ms   vertex ms   wait ms   other ms   nonwait ms   light reuse   shown/s   >25ms   >50ms")
    for number, line in enumerate(lines, 1):
        if not start <= number <= end:
            continue
        match = re.match(r"([\d.]+) top flips/s over ([\d.]+)s", line)
        values = dict(re.findall(r"(\w+)=([\d.]+)", line))
        if not match or not {"gpu_ms", "vertex", "wait"} <= values.keys():
            continue
        rate, seconds = map(float, match.groups())
        flips = round(rate * seconds)
        if not flips:
            continue
        gpu, vertex, wait = (float(values[k]) / flips for k in ("gpu_ms", "vertex", "wait"))
        # GPU timestamps and CPU waits overlap. Never add them together.
        other = seconds * 1000 / flips - wait - vertex
        total = int(values.get("light_total", 0))
        hits = int(values.get("light_hits", 0))
        reuse = f"{100 * hits / total:.1f}%" if total else "-"
        pacing = ""
        if "shown" in values:
            shown = int(values["shown"]) / seconds
            pacing = f" {shown:9.2f} {values['late']:>7} {values['stalls']:>7}"
        print(f"{number:6} {rate:9.2f} {gpu:8.2f} {vertex:11.2f} {wait:9.2f} {other:10.2f}"
              f" {vertex + other:12.2f} {reuse:>13}{pacing}")


def summarize(path, start, end):
    """Measure changed copies separately from guest LCD address swaps."""
    elapsed = 0.0
    swaps = 0
    totals = {}
    counts = {}
    samples = 0
    for number, line in enumerate(path.read_text().splitlines(), 1):
        if not start <= number <= end:
            continue
        match = re.match(r"([\d.]+) top flips/s over ([\d.]+)s", line)
        values = dict(re.findall(r"(\w+)=([\d.]+)", line))
        if not match or "shown" not in values:
            continue
        rate, seconds = map(float, match.groups())
        # A failed log open can leave two intervals of counts in one row.
        # Allow one frame of jitter and normal buffering of 10 ms audio blocks.
        if (seconds <= 0 or int(values["shown"]) > 60*seconds + 2
                or int(values.get("played", 0)) > 100*seconds + 10):
            print(f"Skipping inconsistent counters in sample {number}")
            continue
        elapsed += seconds
        swaps += round(rate*seconds)
        samples += 1
        for key in ("shown", "hd", "late", "stalls", "gpu_ms", "draw_ms", "export_ms",
                    "vertex", "wait", "read", "gap25", "empty", "dropped", "audio_err"):
            if key in values:
                counts[key] = counts.get(key, 0) + 1
                totals[key] = totals.get(key, 0) + float(values[key])
    if not samples:
        raise SystemExit("No usable framebuffer samples in this range")
    shown = int(totals["shown"])
    print(f"{samples} samples over {elapsed:.2f}s, {swaps/elapsed:.2f} guest swaps/s, "
          f"{shown} changed copies ({shown/elapsed:.2f}/s)")
    for key in ("hd", "gap25", "late", "stalls", "empty", "dropped"):
        if counts.get(key) == samples:
            print(f"{key}={totals[key]:.0f}", end=" ")
    if counts.get("audio_err") == samples:
        print(f"audio_error={bool(totals['audio_err'])}", end="")
    print()
    if shown:
        print("Milliseconds per changed copy")
        print(" ".join(f"{key}={totals[key]/shown:.2f}" for key in
                       ("gpu_ms", "draw_ms", "export_ms", "vertex", "wait", "read") if counts.get(key)==samples))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--start", type=int, default=1)
    parser.add_argument("--end", type=int, default=2**31)
    parser.add_argument("--summary", action="store_true", help="aggregate per changed framebuffer copy")
    args = parser.parse_args()
    action = summarize if args.summary else report
    action(args.log, args.start, args.end)
