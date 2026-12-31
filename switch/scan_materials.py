"""Inventory precompiled PICA vertex libraries and complete TEV register blocks."""
import argparse
from collections import Counter
from pathlib import Path
import re
import struct
from native_shader import libraries

STAGES = (0xc0, 0xc8, 0xd0, 0xd8, 0xf0, 0xf8)


def decode_stage(words, index, config):
    src, header, operand, combine, constant, scale = words
    args = []
    for k in range(3):
        shift = 4*k
        args.append(((src >> shift) & 15) | (((src >> (16+shift)) & 15) << 4)
                    | (((operand >> shift) & 15) << 8) | (((operand >> (12+shift)) & 7) << 12))
    op = (combine & 15) | (((combine >> 16) & 15) << 4)
    op |= (min(scale & 3, 2) << 8) | (min((scale >> 16) & 3, 2) << 10)
    if index < 4:
        op |= ((config >> (8+index)) & 1) << 12
        op |= ((config >> (12+index)) & 1) << 13
    return (*args, op)


def materials(data):
    for match in re.finditer(b"\xc0\x00\x4f\x80", data):
        start = match.start()-4
        if start < 0 or start+188 > len(data):
            continue
        for stride, config_at in ((28, 180), (24, 144)):
            stages = [struct.unpack_from("<6I", data, start+i*stride) for i in range(6)]
            if any(s[1] != 0x804f0000+reg for s, reg in zip(stages, STAGES)):
                continue
            config, header = struct.unpack_from("<II", data, start+config_at)
            if header != 0x200e0:
                continue
            packed = [decode_stage(s, i, config) for i, s in enumerate(stages)]
            while packed and packed[-1][0] == 0xff and not packed[-1][3] & 4095:
                packed.pop()
            yield tuple(x for stage in packed for x in stage)
            break
        else:
            yield None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--append", action="store_true", help="append new complete signatures to tev.txt")
    parser.add_argument("--captured", type=Path, help="additional missing-tev.txt from the Switch")
    args = parser.parse_args()
    table = Path(__file__).with_name("tev.txt")
    known = [tuple(int(x,16) for x in line.split()) for line in table.read_text().splitlines() if line.strip()]
    counts = Counter()
    for path in (Path("extracted/nsmb2-eur/code.bin"), Path("extracted/NSMB2-EUR.cxi")):
        libs = list(libraries(path))
        entries = sum(len(lib[2]) for lib in libs)
        found = Counter(materials(path.read_bytes()))
        partial = found.pop(None, 0)
        print(path.name, len(libs), "DVLB libraries,", entries, "entries,",
              sum(found.values()), "complete TEV blocks,", partial, "unresolved stage starts")
        counts.update(found)
    if args.captured:
        for line in args.captured.read_text().splitlines():
            if not line.strip():
                continue
            words = tuple(int(x,16) for x in line.split())
            if not (4 <= len(words) <= 24 and len(words)%4 == 0 and
                    all(0 <= word <= (0x3fff if i%4 == 3 else 0x7fff) for i, word in enumerate(words))):
                raise ValueError(f"Invalid combiner record in {args.captured}")
            counts[words] += 1
    new = [p for p in counts if p and p not in known]
    print(len(counts), "distinct signatures,", len(new), "missing from", len(known), "compiled patterns")
    if args.append and new:
        table.write_text(table.read_text().rstrip()+"\n"+"".join(" ".join(f"{x:x}" for x in p)+"\n" for p in new))


if __name__ == "__main__":
    main()
