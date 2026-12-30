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


def expression(op, a, b, c, exact_shift=False):
    if exact_shift:
        # Products and convex blends are in [0,65025]. For multiply-add
        # move the integer term outside division to preserve that bound.
        if op == 1:
            return f"(({a}*{b}*32897)>>23)"
        if op == 4:
            return f"((({a}*{c}+{b}*(255-{c}))*32897)>>23)"
        if op == 8:
            return f"min((({a}*{b}*32897)>>23)+{c},255)"
        if op == 9:
            return f"((min({a}+{b},255)*{c}*32897)>>23)"
    return {1: f"{a}*{b}/255", 2: f"min({a}+{b},255)", 3: f"clamp({a}+{b}-128,0,255)",
            4: f"({a}*{c}+{b}*(255-{c}))/255", 5: f"max({a}-{b},0)",
            8: f"min(({a}*{b}+255*{c})/255,255)", 9: f"min({a}+{b},255)*{c}/255"}.get(op, a)


def program(words, offset=0, exact_shift=False):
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
                lines.append("prev=(A*B*32897)>>23;" if exact_shift else "prev=A*B/255;")
            else:
                for ch, shift, scale in (("rgb", 0, 8), ("a", 4, 10)):
                    expr = expression(op >> shift & 15, "A."+ch, "B."+ch, "C."+ch, exact_shift)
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


def lit_material(words):
    # Match the full combiner state, independent of bundle ordering.
    key = " ".join(f"{w:x}" for w in words)
    ground = "302 3e e1 18 f3 1f ef 1 ff 1e ee 1003 f4 12 ef 8 f0 1e ef 9 ff 1f ef 108"
    castle = "302 3e e1 1018 f3 1f ef 1 ff 1e ee 3 1fd 12 ef 8 f0 1e ef 9 ff 1f ef 108"
    world = "302 3e e1 1018 f3 1e e2 1 ff 1d ee 1 f2 1f ef 2 f0 1e ef 109"
    if key not in (ground, castle, world):
        return None
    # floor(n / 255) == (n * 32897) >> 23 for 0 <= n <= 255^2.
    # Split off the integer addend before multiplying to stay within int32.
    shared = """
    #define MUL8(a,b) (((a)*(b)*32897)>>23)
    ivec3 lit=min(diffuse.rgb+MUL8(255-specular.a,unpack8(material.x).rgb),255);
    ivec3 tint=min(primary.rgb+unpack8(extra.x).rgb,255);
    prev.a=MUL8(primary.a,t0.a);
"""
    if key == world:
        return shared + """
    ivec3 base=MUL8(t0.rgb,unpack8(material.y).rgb);
    ivec3 shine=min(MUL8(base,lit)+specular.rgb,255);
    prev.rgb=min(MUL8(tint,shine)*2,255);
"""
    reflection = "t1.rgb" if key == ground else "(255-lit)"
    return shared + f"""
    ivec3 base=clamp(MUL8(t0.rgb,lit)+unpack8(material.z).rgb-128,0,255);
    ivec3 shine=min(base+MUL8({reflection},specular.rgb),255);
    ivec3 shade=MUL8(tint,shine);
    prev.rgb=min((MUL8(shade,shade)+shade)*2,255);
"""


def compile_bundle(patterns, out, compiler):
    import struct
    import subprocess
    from concurrent.futures import ThreadPoolExecutor
    src = Path("switch/raster.comp").read_text().replace("#version 460","#version 460\n#define SAMPLERS",1)
    start = src.index("    uint mode=wordAt")
    end = src.index("    if(!pass(wordAt(s+2)", start)
    # Specialized shaders receive draw-wide flags from the vertex stage.
    # Keep the generic fragment and compute paths as the reference.
    before, after = src[:start], src[end:]
    fields = {
        "wordAt(d)!=0":"(drawInfo.z&1u)!=0u",
        "wordAt(d+8)!=0":"(drawInfo.z&2u)!=0u",
        "wordAt(d+16)!=0":"(drawInfo.z&4u)!=0u",
        "wordAt(s+2)":"((drawInfo.z>>3)&7u)",
        "wordAt(s+3)":"((drawInfo.z>>6)&255u)",
        "wordAt(s+13)!=0":"(drawInfo.z&16384u)!=0u",
        "wordAt(s+22)==1":"(drawInfo.z&32768u)!=0u",
        "wordAt(s+6)!=0":"(drawInfo.z&65536u)!=0u",
        "wordAt(s+11)!=0":"(drawInfo.z&131072u)!=0u",
        "wordAt(s+10)==0":"(drawInfo.z&262144u)==0u",
        "wordAt(s+12)!=0":"(drawInfo.z&524288u)!=0u",
        "unpack8(wordAt(s+1))":"unpack8(drawInfo.w)",
    }
    prefix, body=before.split("    uint s=drawInfo.x",1)
    for old,new in fields.items():
        assert old in body or old in after, old
        body=body.replace(old,new)
        after=after.replace(old,new)
    before=prefix+"    uint s=drawInfo.x"+body
    # A draw without fog or exclusion clipping needs no fragment storage
    # reads. Forward the six packed material colors as flat attributes.
    compact=before[:before.index("    if((drawInfo.z&32768u)")] + before[before.index("#ifdef GRAPHICS\n    float w=1./zwq.y;"):]
    compact=compact.replace("layout(location=0) flat in", """layout(location=7) flat in uvec4 material;
layout(location=8) flat in uvec2 extra;
layout(location=0) flat in""")
    tail=after[:after.index("    if((drawInfo.z&16384u)")] + after[after.index("#ifdef GRAPHICS\n    resultColor="):]
    def build(item):
        i, words = item
        path = out / f"tev{i}.frag"
        expr=program(words, exact_shift=i>=len(patterns))
        if i>=len(patterns):
            for j,name in enumerate(("material.x","material.y","material.z","material.w","extra.x","extra.y")):
                expr=expr.replace(f"wordAt(d+{28+5*j}u)",name)
            expr = lit_material(words) or expr
            path.write_text(compact + expr + "\n" + tail)
        else:
            path.write_text(before + expr + "\n" + after)
        target = path.with_suffix(".dksh")
        subprocess.run([compiler, "-s", "frag", "-o", target, path], check=True)
        return target.read_bytes()
    with ThreadPoolExecutor(max_workers=4) as pool:
        blobs = list(pool.map(build, enumerate(patterns+patterns)))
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
