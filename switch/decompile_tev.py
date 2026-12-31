"""Decode captured combiner words to readable 8-bit RGB/alpha expressions."""
import argparse
from pathlib import Path

SOURCES = {0: "vertex", 1: "diffuse", 2: "specular", 3: "texture0",
           4: "texture1", 5: "texture2", 13: "buffer", 15: "previous"}


def operand(word, alpha, stage):
    source = (word >> (4 if alpha else 0)) & 15
    op = (word >> (12 if alpha else 8)) & 15
    name = f"constant{stage}" if source == 14 else SOURCES.get(source, "zero")
    rgb = ("rgb", "aaa", "rrr", "rgb", "ggg", "ggg", "bbb", "bbb")
    channel = "argb"[min(3, op//2)] if alpha else rgb[op//2]
    value = f"{name}.{channel}"
    return f"(255 - {value})" if op & 1 else value


def combine(op, a, b, c):
    return {0: a, 1: f"mul8({a}, {b})", 2: f"sat({a} + {b})",
            3: f"sat({a} + {b} - 128)", 4: f"mix8({b}, {a}, {c})",
            6: f"dot3_8({a}, {b})", 7: f"dot3_8({a}, {b})",
            5: f"sat({a} - {b})", 8: f"sat(mul8({a}, {b}) + {c})",
            9: f"mul8(sat({a} + {b}), {c})"}[op]


def decode(words):
    assert len(words) % 4 == 0 and 4 <= len(words) <= 24
    yield "previous = zero"
    yield "buffer = pending = initialBuffer"
    for stage in range(len(words)//4):
        a, b, c, control = words[stage*4:stage*4+4]
        yield f"# Stage {stage}"
        for alpha, channel in enumerate(("rgb", "a")):
            if alpha and (control & 15) == 7:
                yield "result.a = result.r"
                continue
            args = [operand(v, alpha, stage) for v in (a, b, c)]
            value = combine((control >> (4*alpha)) & 15, *args)
            shift = (control >> (8+2*alpha)) & 3
            if shift:
                value = f"sat({1 << shift} * {value})"
            yield f"result.{channel} = {value}"
        yield "previous = result"
        yield "buffer = pending"
        for bit, channel in ((4096, "rgb"), (8192, "a")):
            if control & bit:
                yield f"pending.{channel} = result.{channel}"
    yield "return previous"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("modes", type=int, nargs="*", help="one-based IDs, default all")
    modes = parser.parse_args().modes
    lines = Path(__file__).with_name("tev.txt").read_text().splitlines()
    patterns = [[int(x, 16) for x in line.split()] for line in lines if line.strip()]
    print("# sat clamps to 0..255, mul8 floors a*b/255, mix8 floors (a*(255-t)+b*t)/255")
    for mode in modes or range(1, len(patterns)+1):
        if not 1 <= mode <= len(patterns):
            parser.error(f"unknown mode {mode}")
        print(f"\n# Material {mode}")
        print(*decode(patterns[mode-1]), sep="\n")
