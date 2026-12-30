"""Report hardware timings per upper-screen buffer change for selected samples."""
import argparse
from pathlib import Path
import re


def report(path, start, end):
    lines = path.read_text().splitlines()
    print("sample   flips/s   GPU ms   vertex ms   wait ms   other ms   nonwait ms   light reuse")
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
        print(f"{number:6} {rate:9.2f} {gpu:8.2f} {vertex:11.2f} {wait:9.2f} {other:10.2f}"
              f" {vertex + other:12.2f} {reuse:>13}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--start", type=int, default=1)
    parser.add_argument("--end", type=int, default=2**31)
    args = parser.parse_args()
    report(args.log, args.start, args.end)
