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
    if op in (6, 7):
        return f"ivec3(dot3_8({a},{b}))"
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
                    if ch == "a" and (op & 15) == 7:
                        lines.append("prev.a=prev.r;")
                        continue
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


# (one-based combiner number, flat flags). Matches are exact, and an
# unknown flag combination uses the original compact shader.
HOT = [
    (1, 0x31), (3, 0x31), (6, 0x9), (6, 0x31),
    (7, 0x9), (8, 0x9), (8, 0x2031), (9, 0x8200b),
    (14, 0xb), (14, 0x8000b), (15, 0xb), (15, 0x8000b),
    (16, 0x9), (17, 0x31), (20, 0x31), (21, 0x31),
    (27, 0x9), (29, 0x80009), (30, 0x8000b), (31, 0x80009),
    (33, 0x31), (34, 0x8000b), (36, 0x31), (37, 0x80009),
    (38, 0x80009), (38, 0x82009), (38, 0x82031), (39, 0x80009),
    (40, 0x82031), (41, 0x8000b), (42, 0x8000f), (44, 0x83fe9),
    (47, 0x31), (48, 0x31), (53, 0x31), (58, 0x31),
    (31, 0x82031), (32, 0x31), (61, 0x31), (99, 0xb),
    (101, 0x8000b), (102, 0x8000b), (103, 0x8000b),
    (63, 0x31), (64, 0x31), (69, 0x80009), (70, 0xb),
    (4, 0x31), (11, 0xb), (137, 0x8000b), (142, 0x8000b), (166, 0xb),
]

def float_material(words):
    # All products and weighted sums fit exactly in FP32. Bias division
    # by 1/4 of a numerator unit to keep floor stable at exact multiples.
    key = " ".join(f"{w:x}" for w in words)
    title = "302 3e e1 1018 f3 1f e4 8 ff 1e ee 3 1fd 12 ef 8 f0 1e ef 9 ff 1f ef 108"
    world = "302 3e e1 1018 f3 1e e2 1 ff 1d ee 1 f2 1f ef 2 f0 1e ef 109"
    shared = """
    #define DIV8(n) floor(((n)+0.25)*(1./255.))
    #define PROD8(a,b) DIV8((a)*(b))
    vec4 p=vec4(primary), tex=vec4(t0);
    vec3 lit=min(vec3(diffuse.rgb)+PROD8(255.-float(specular.a),vec3(unpack8(material.x).rgb)),255.);
    vec3 tint=min(p.rgb+vec3(unpack8(extra.x).rgb),255.);
    float alpha=PROD8(p.a,tex.a);
"""
    # Full-screen map layers. Keep integer-equivalent rounding while using
    # a single fused multiply-add for the tint interpolation numerator.
    if key in ("33 44 2ee 44 ff 10 ee 1", "33 44 2ee 44 ff 0 ee 11"):
        # The two title materials differ only in alpha modulation.
        # All operands are integer-valued floats. Round down at each stage.
        tint = "vec4(primary.rgb,255.)" if key.endswith("ee 1") else "primary"
        return f"""
    float weight=float(material.x>>24);
    vec4 mixed=floor((t1*255.+(t0-t1)*weight+0.25)*(1./255.));
    vec4 output8=floor((mixed*{tint}+0.25)*(1./255.));
"""
    # Underwater scenery fades between two frames. The tint affects RGB
    # only. Mode 137 also modulates the blend by vertex RGB before tint.
    if key in ("33 44 2ee 44 ff 10 ee 1 ff 1e ee 1", "33 44 2ee 44 ff 11 ee 0 ff 1e ee 1"):
        modulate = "mixed.rgb=floor((mixed.rgb*primary.rgb+0.25)*(1./255.));" if "ff 10" in key else ""
        return f"""
    float weight=float(material.x>>24);
    vec4 mixed=floor((t1*255.+(t0-t1)*weight+0.25)*(1./255.));
    {modulate}
    vec3 tint=vec3(unpack8(material.z).rgb);
    vec4 output8=vec4(floor((mixed.rgb*tint+0.25)*(1./255.)),mixed.a);
"""
    if key == "33 4 2ee 1011 ff ee ee 11":
        return """
    vec4 base=floor((t0*vec4(t1.rgb,primary.a)+0.25)*(1./255.));
    vec4 output8=floor((base*vec4(unpack8(material.y))+0.25)*(1./255.));
"""
    # Water overlay adds independently truncated red and blue weights.
    if key == "2003 e4 ee 2018 600f e3 33 10 ff d3 33 20":
        return """
    vec4 k=vec4(unpack8(material.x));
    vec2 factors=vec2(k.a,float(material.y>>24));
    vec2 a=floor((primary.rb*factors+0.25)*(1./255.));
    vec3 rgb=floor((t0.rgb*t1.rgb+0.25)*(1./255.))+k.rgb;
    vec4 output8=min(vec4(rgb,a.x+a.y),255.);
"""
    if key == "0 33 ff 11":
        return """
    vec4 output8=floor((primary*t0+0.25)*(1./255.));
"""
    if key == "1 33 ee 11":
        return """
    vec4 output8=floor((vec4(diffuse.rgb,primary.a)*vec4(t0)+0.25)*(1./255.));
"""
    if key == "3 30 ee 11 f1 1e e3 4":
        return """
    vec3 k=vec3(unpack8(material.y).rgb);
    vec3 rgb=k*255.+(vec3(diffuse.rgb)-k)*vec3(t0.rgb);
    vec4 output8=floor((vec4(rgb,float(primary.a)*float(t0.a))+0.25)*(1./255.));
"""
    if key == title:
        return shared + """
    vec3 base=min(PROD8(tex.rgb,lit)+vec3(t1.rgb),255.);
    base=clamp(base+vec3(unpack8(material.z).rgb)-128.,0.,255.);
    vec3 shine=min(base+PROD8(255.-lit,vec3(specular.rgb)),255.);
    vec3 shade=PROD8(tint,shine);
    vec4 output8=vec4(min((PROD8(shade,shade)+shade)*2.,255.),alpha);
"""
    if key == world:
        return shared + """
    vec3 base=PROD8(tex.rgb,vec3(unpack8(material.y).rgb));
    vec3 shine=min(PROD8(base,lit)+vec3(specular.rgb),255.);
    vec4 output8=vec4(min(PROD8(tint,shine)*2.,255.),alpha);
"""
    return None


# Keep alpha, depth and all discard decisions on the exact byte path.
# For native-depth draws interpolate RGB at sampler precision. Folding
# the per-stage truncation into a half-unit bias avoids a systematic
# brightness increase when several stages multiply consecutive colors.
def direct_rgb(mode):
    if mode in (14,15,137,142):
        tint = {14:"v",15:"v",137:"v*unpackUnorm4x8(material.z).rgb",
                142:"unpackUnorm4x8(material.z).rgb"}[mode]
        return f"""
    vec3 mixedRGB=mix(b,a,unpackUnorm4x8(material.x).a);
    vec3 rgb=mixedRGB*{tint}-{1.5 if mode==137 else 1.0}/255.;
"""
    if mode==166:
        return "    vec3 rgb=a*b+unpackUnorm4x8(material.x).rgb-0.5/255.;"
    if mode==103:
        return "    vec3 rgb=a*b*unpackUnorm4x8(material.y).rgb-1./255.;"
    if mode==6:
        return "    vec3 rgb=v*a-0.5/255.;"
    if mode==37:
        return "    vec3 rgb=clamp(light0.rgb*(w/255.),0.,1.)*a-0.5/255.;"
    if mode==38:
        return """
    vec3 l=clamp(light0.rgb*(w/255.)+unpackUnorm4x8(material.x).rgb*
        (1.-clamp(light1.a*(w/255.),0.,1.))-0.5/255.,0.,1.);
    vec3 t=min(v+unpackUnorm4x8(extra.x).rgb,1.);
    vec3 base=max(a*unpackUnorm4x8(material.y).rgb-0.5/255.,0.);
    vec3 shine=clamp(base*l+light1.rgb*(w/255.)-0.5/255.,0.,1.);
    vec3 rgb=2.*(t*shine-0.5/255.);
"""
    return None

def variants(patterns):
    assert len(set(HOT)) == len(HOT)
    for slot, (mode, flags) in enumerate(HOT):
        assert 1 <= mode <= len(patterns) and flags < (1<<20) and not flags & 0xc000
        yield mode, flags, 2*len(patterns)+slot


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
    # Keep the byte-valued operands in FP32 for the direct materials.
    # Preserve the reference rounding before any combiner operations.
    native_prefix=compact[:compact.index("    ivec4 primary=ivec4(clamp(color")] + """
    vec4 primary=floor(clamp(color*(255.*w)+0.5,0.,255.));
    vec4 t0=floor(textureLod(tex0,uv01.xy*w,0.)*255.+0.5);
    vec4 t1=(drawInfo.z&2u)!=0u ? floor(textureLod(tex1,uv01.zw*w,0.)*255.+0.5) : vec4(0.);
    vec4 diffuse=(drawInfo.z&524288u)!=0u ? floor(clamp(light0*w+0.5,0.,255.)) : vec4(0.);
    vec4 specular=(drawInfo.z&524288u)!=0u ? floor(clamp(light1*w+0.5,0.,255.)) : vec4(0.);
#endif
"""
    def build(item):
        i, words = item
        path = out / f"tev{i}.frag"
        expr=program(words, exact_shift=i>=len(patterns))
        if i>=len(patterns):
            for j,name in enumerate(("material.x","material.y","material.z","material.w","extra.x","extra.y")):
                expr=expr.replace(f"wordAt(d+{28+5*j}u)",name)
            expr = lit_material(words) or expr
            code = compact + expr + "\n" + tail
            if i>=2*len(patterns):
                native = float_material(words)
                draw_flags=HOT[(i-2*len(patterns)) % len(HOT)][1]
                if native and (draw_flags & 0x20005)==1:
                    code = native_prefix + native + tail.replace("prev.a","output8.a").replace("vec4(prev)","output8")
                slot = i-2*len(patterns)
                flags = HOT[slot % len(HOT)][1]
                if slot >= len(HOT):
                    assert not flags & 65536
                    code = code.replace("    gl_FragDepth=clamp(z,0.,1.);","")
                    mode=HOT[slot-len(HOT)][0]
                    rgb=direct_rgb(mode)
                    if rgb and "vec4 output8=" in code:
                        old="    resultColor=output8*(1./255.);"
                        assert old in code
                        code=code.replace(old, """
    vec3 v=clamp(color.rgb*w,0.,1.);
    vec3 aRGB=textureLod(tex0,uv01.xy*w,0.).rgb;
    vec3 bRGB=textureLod(tex1,uv01.zw*w,0.).rgb;
    {
    vec3 a=aRGB,b=bRGB;
""" + rgb + """
    resultColor=vec4(clamp(rgb,0.,1.),output8.a*(1./255.));
    }""")
                if ((flags>>3)&7)==1:
                    code = "\n".join(line for line in code.splitlines() if not line.startswith("    if(!pass("))+"\n"
                code = code.replace("drawInfo.z",f"{flags}u")
            path.write_text(code)
        else:
            path.write_text(before + expr + "\n" + after)
        target = path.with_suffix(".dksh")
        subprocess.run([compiler, "-s", "frag", "-o", target, path], check=True)
        return target.read_bytes()
    with ThreadPoolExecutor(max_workers=4) as pool:
        blobs = list(pool.map(build, enumerate(patterns+patterns+2*[patterns[m-1] for m,_,_ in variants(patterns)])))
    # Match the 256-byte alignment and shader arena in deko.cpp.
    size = sum((struct.unpack_from("<I", blob, 12)[0]+255)&~255 for blob in blobs)
    if len(blobs)>512 or size>0x200000:
        raise ValueError(f"Switch shader arena exceeded ({len(blobs)} programs, {size} bytes)")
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
    # UI draws leave three stale material stages in the PICA registers.
    # Only reuse a suffix when its first stage replaces both channels and the
    # delayed combiner buffer has identical input on both paths.
    cpp.append("""static unsigned overlay_mode(const unsigned *p,unsigned n) {
        if(n!=6) return 0;""")
    for start in (1,2,3):
        writes = "|".join(f"p[{5*j+3}]" for j in range(start))
        seen_suffix = set()
        for mode, words in enumerate(patterns, 1):
            if len(words)!=24 or any(op&0x3000 for op in words[3:4*start:4]):
                continue
            suffix = words[4*start:]
            # An unused operand can still contain a previous-stage selector.
            # Only the operands consumed by each channel matter.
            def reads(stage, source):
                for shift in (0,4):
                    op = (stage[3] >> shift) & 15
                    count = 1 if op==0 else 2 if op in (1,2,3,5,6,7) else 3
                    if any(((v>>shift)&15)==source for v in stage[:count]):
                        return True
                return False
            if suffix in seen_suffix or reads(suffix,15):
                continue
            seen_suffix.add(suffix)
            checks = [f"p[{5*start+i+i//4}]=={v}u" for i,v in enumerate(suffix)]
            if any(reads(suffix[j:],13) for j in range(0,len(suffix),4)):
                checks.append(f"!(({writes})&0x3000u)")
            cpp.append("if("+" && ".join(checks)+f") return {mode};")
    cpp.append("return 0; }")
    cpp.append(f"constexpr unsigned hotCount={len(HOT)};")
    cpp.append(f"constexpr unsigned tevCount={len(patterns)};")
    cpp.append("static unsigned compact_mode(unsigned mode,unsigned flags) { switch((mode<<20)|flags) {")
    for mode, flags, index in variants(patterns):
        cpp.append(f"case {(mode<<20)|flags}u: return {index+1}u;")
    cpp.append("default: return mode+tevCount; } }")
    (out/"tev.inc").write_text("\n".join(cpp)+"\n")
    src = Path("switch/raster.comp").read_text()
    (out/"SAMPLERS.glsl").write_text(src.replace("#version 460","#version 460\n#define SAMPLERS",1))


if __name__ == "__main__":
    patterns = [tuple(int(x,16) for x in line.split()) for line in
                Path("switch/tev.txt").read_text().splitlines() if line.strip()]
    generate(patterns, Path(sys.argv[1]))
    if len(sys.argv)>2:
        compile_bundle(patterns, Path(sys.argv[1]), sys.argv[2])
