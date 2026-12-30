"""Compile observed PICA combiner signatures to direct integer GLSL expressions."""
from pathlib import Path
import sys


def arg(spec, k):
    source = {0: "primary", 1: "diffuse", 2: "specular", 3: "t0", 4: "t1",
              5: "t2", 13: "buf", 14: k, 15: "prev"}
    rgb = source.get(spec & 15, "ivec4(0)")
    alpha = source.get(spec >> 4 & 15, "ivec4(0)")
    co, ao = spec >> 8 & 15, spec >> 12
    if not co and not ao and rgb == alpha:
        return rgb
    ch = "rgb" if co < 2 or 6 <= co < 8 else "aaa" if co < 4 else "rrr" if co < 6 else "ggg" if co < 12 else "bbb"
    ac = "a" if ao < 2 else "r" if ao < 4 else "g" if ao < 6 else "b"
    return f'ivec4({"255-" if co & 1 else ""}{rgb}.{ch},{"255-" if ao & 1 else ""}{alpha}.{ac})'


def expression(op, a, b, c):
    return {1: f"{a}*{b}/255", 2: f"min({a}+{b},255)", 3: f"clamp({a}+{b}-128,0,255)",
            4: f"({a}*{c}+{b}*(255-{c}))/255", 5: f"max({a}-{b},0)",
            8: f"min(({a}*{b}+255*{c})/255,255)", 9: f"min({a}+{b},255)*{c}/255"}.get(op, a)


def program(words, offset=0):
    lines = []
    for i in range(0, len(words), 4):
        op = words[i+3]
        k = f"unpack8(wordAt(d+{28+5*(offset+i//4)}u))"
        a, b, c = [arg(x, k) for x in words[i:i+3]]
        if op & 4095 == 0:
            if a != "prev":
                lines.append(f"prev={a};")
        else:
            lines.append("{")
            for name, val in zip("ABC", (a, b, c)):
                lines.append(f"ivec4 {name}={val};")
            if op & 4095 == 17:
                lines.append("prev=A*B/255;")
            else:
                for ch, shift, scale in (("rgb", 0, 8), ("a", 4, 10)):
                    expr = expression(op >> shift & 15, "A."+ch, "B."+ch, "C."+ch)
                    lines.append(f"prev.{ch}=min(({expr})<<{op >> scale & 3},255);")
            lines.append("}")
        lines.append("buf=nextBuf;")
        if op & 4096:
            lines.append("nextBuf.rgb=prev.rgb;")
        if op & 8192:
            lines.append("nextBuf.a=prev.a;")
    return "\n".join(lines)


def decision_tree(bodies, field, first=0):
    if len(bodies) == 1:
        return bodies[0]
    mid = len(bodies)//2
    return (f"if({field}<{first+mid}u) {{\n" + decision_tree(bodies[:mid], field, first)
            + "\n} else {\n" + decision_tree(bodies[mid:], field, first+mid) + "\n}")


def stages(patterns):
    # The test harness selects a program with a branch. On hardware each
    # program has its own entry point with no per-pixel dispatch.
    return list(range(1,len(patterns)+1)), decision_tree([program(w) for w in patterns], "mode", 1)


def compile_bundle(patterns, out, compiler):
    import struct
    import subprocess
    from concurrent.futures import ThreadPoolExecutor
    src = Path("switch/raster.comp").read_text().replace("#version 460","#version 460\n#define SAMPLERS",1)
    start = src.index("    uint mode=wordAt")
    end = src.index("    if(!pass(wordAt(s+2)", start)
    def build(item):
        i, words = item
        path = out / f"tev{i}.frag"
        path.write_text(src[:start] + program(words) + "\n" + src[end:])
        target = path.with_suffix(".dksh")
        subprocess.run([compiler, "-s", "frag", "-o", target, path], check=True)
        return target.read_bytes()
    with ThreadPoolExecutor(max_workers=4) as pool:
        blobs = list(pool.map(build, enumerate(patterns)))
    with (out / "romfs" / "tev.bin").open("wb") as file:
        file.write(struct.pack("<I", len(blobs)))
        for blob in blobs:
            file.write(struct.pack("<I", len(blob)))
            file.write(blob)


def generate(patterns, out):
    cpp = ["""static unsigned tev_mode(const unsigned *p,unsigned n) {
    unsigned h=n;
    for(unsigned i=0;i<n;i++) for(unsigned j=0;j<4;j++) h=h*16777619u^p[i*5+j];
    switch(h) {"""]
    ids, glsl = stages(patterns)
    seen = set()
    for index, words in zip(ids, patterns):
        n = len(words)//4
        assert 1 <= n <= 6 and len(words)==n*4
        h = n
        for x in words:
            h = h*16777619 & 0xffffffff ^ x
        assert h not in seen
        seen.add(h)
        cpp.append(f"case {h}u: {{ static constexpr unsigned code[]={{"+",".join(map(str,words))+"};")
        cpp.append(f"if(n!={n}) return 0;")
        cpp.append("for(unsigned i=0;i<n;i++) if(memcmp(code+4*i,p+5*i,16)) return 0;")
        cpp.append(f"return {index};"+"}")
    cpp.append("default: return 0; } }")
    (out/"tev.inc").write_text("\n".join(cpp)+"\n")
    src = Path("switch/raster.comp").read_text()
    (out/"SAMPLERS.glsl").write_text(src.replace("#version 460","#version 460\n#define SAMPLERS",1))


if __name__ == "__main__":
    patterns = [tuple(int(x,16) for x in line.split()) for line in
                Path("switch/tev.txt").read_text().splitlines() if line.strip()]
    generate(patterns, Path(sys.argv[1]))
    if len(sys.argv)>2:
        compile_bundle(patterns, Path(sys.argv[1]), sys.argv[2])
