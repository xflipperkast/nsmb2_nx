"""Specialize the pinned Clockwork vertex ALU for local DVLB programs."""
from pathlib import Path
import hashlib
import re
import struct
import sys


def libraries(path):
    data = path.read_bytes()

    def words(pos, count):
        return struct.unpack_from(f"<{count}I", data, pos)

    for marker in re.finditer(b"DVLB", data):
        start = marker.start()
        count, = words(start + 4, 1)
        if not 0 < count <= 64:
            continue
        base = start + 8 + count * 4
        if data[base:base+4] != b"DVLP":
            continue
        offset, size, table, length = words(base + 8, 4)
        if not 0 < size <= 4096 or not 0 < length <= 128:
            continue
        entries = [words(start + off + 8, 1)[0] for off in words(start + 8, count)]
        yield words(base + offset, size), words(base + table, length * 2)[::2], entries


def emit_alu(ins, desc):
    """Lower one instruction to named scalar registers and simultaneous writes."""
    op = ins >> 26
    if op >= 0x30:
        dst, idx = (ins >> 24) & 31, (ins >> 22) & 3
        regs = [(ins >> 17) & 31]
        if op >= 0x38:
            regs.extend([(ins >> 10) & 127, (ins >> 5) & 31])
        else:
            regs.extend([(ins >> 12) & 31, (ins >> 5) & 127])
    else:
        dst, idx = (ins >> 21) & 31, (ins >> 19) & 3
        if 0x18 <= op <= 0x1b:
            regs = [(ins >> 14) & 31, (ins >> 7) & 127]
        else:
            regs = [(ins >> 12) & 127, (ins >> 7) & 31]
    lines = ["{"]
    args = []
    for reg, shift in zip(regs, (5, 14, 23)):
        if reg >= 32:
            # Only the wide operand can address a uniform.
            offset = f"+addr[{idx-1}]" if idx else ""
            lines.append(f"const Vec4 &u=uniform({reg-32}{offset});")
        sign = "-" if desc & (1 << (shift-1)) else ""
        lanes = []
        for j in range(4):
            c = (desc >> (shift+6-2*j)) & 3
            value = (f"in[{reg}].v[{c}]" if reg < 16 else
                     f"r{reg}_{c}" if reg < 32 else f"u.v[{c}]")
            lanes.append(sign + value)
        args.append(lanes)
    a, b = args[:2]
    selected = [j for j in range(4) if desc & (8 >> j)]
    if op == 0x12:
        for j in selected:
            if j < 2:
                lines.append(f"addr[{j}]=int32_t({a[j]});")
    elif op in (0x2e, 0x2f):
        for j, shift in enumerate((24, 21)):
            lines.append(f"cond[{j}]=compare({a[j]},{b[j]},{(ins >> shift)&7});")
    else:
        # Keep dot products left-associated. A destination can alias a
        # differently swizzled input, so read every channel before writing.
        if op in (1, 2):
            dot = "+".join(f"product({a[j]},{b[j]})" for j in range(op+2))
            lines.append(f"const float dot={dot};")
        for j in selected:
            x, y = a[j], b[j]
            if op >= 0x30:
                expr = f"product({x},{y})+{args[2][j]}"
            elif op in (1, 2):
                expr = "dot"
            elif op in (0xc, 0xd):
                cmp = ">" if op == 0xc else "<"
                expr = f"{x}{cmp}{y}?{x}:{y}"
            else:
                expr = {
                    0: f"{x}+{y}", 5: f"std::exp2({a[0]})", 6: f"std::log2({a[0]})",
                    8: f"product({x},{y})", 10: f"{x}<{y}?1.f:0.f",
                    11: f"std::floor({x})", 14: f"1.f/{a[0]}",
                    15: f"1.f/std::sqrt({a[0]})", 0x13: x, 0x1b: f"{x}<{y}?1.f:0.f"
                }[op]
            lines.append(f"const float v{j}={expr};")
        for j in selected:
            target = f"out[{dst}].v[{j}]" if dst < 16 else f"r{dst}_{j}"
            lines.append(f"{target}=v{j};")
    return " ".join(lines + ["}"])


def translate(code, desc, entry):
    # Specialize the return stack at build time. Two calls to the same PC
    # with different continuations get distinct labels. Uniforms stay dynamic.
    labels = {}
    pending = []
    output = []

    def branch(pc, stack):
        while stack and pc == stack[-1][0] and len(stack[-1]) == 2:
            pc = stack[-1][1]
            stack = stack[:-1]
        state = pc, stack
        if state not in labels:
            if len(labels) >= 4096 or len(stack) > 16 or pc >= len(code):
                raise ValueError("Unexpected control flow")
            labels[state] = f"L{len(labels)}"
            pending.append(state)
        return "goto " + labels[state] + ";"

    branch(entry, ())
    for pc, stack in pending:
        if stack and pc == stack[-1][0] and len(stack[-1]) == 3:
            _, start, i = stack[-1]
            output.append(labels[pc, stack] + ":")
            output.append(f"addr[2]+=s.i[{i}][2]; if(repeat-->0) " + branch(start, stack))
            output.append(branch(pc, stack[:-1]))
            continue
        ins = code[pc]
        op = ins >> 26
        dst, num = (ins >> 10) & 4095, ins & 255
        uniform = f"((s.b >> {(ins >> 22) & 15}) & 1)"
        test = f"evaluate({ins}u)"
        output.append(labels[pc, stack] + ":")
        if op == 0x22:
            output.append("return;")
            continue
        if op < 0x20 or op >= 0x2e:
            sw = desc[ins & (31 if op >= 0x30 else 127)]
            output.append(emit_alu(ins, sw))
        elif op in (0x24, 0x25, 0x26):
            call = branch(dst, stack + ((dst + num, pc + 1),))
            if op == 0x24:
                output.append(call)
                continue
            output.append(f"if ({test if op == 0x25 else uniform}) " + call)
        elif op in (0x27, 0x28):
            yes = branch(pc + 1, stack + ((dst, dst + num),))
            no = branch(dst, stack + ((dst + num, dst + num),))
            output.append(f"if ({uniform if op == 0x27 else test}) {yes} {no}")
            continue
        elif op in (0x2c, 0x2d):
            if dst <= pc:
                raise ValueError("Backward jump")
            if op == 0x2d:
                test = f"{uniform} != {num & 1}"
            output.append(f"if ({test}) " + branch(dst, stack))
        elif op == 0x29:
            # One loop in the European release, no nested loops.
            i = (ins >> 22) & 3
            output.append(f"addr[2]=s.i[{i}][1]; repeat=s.i[{i}][0];")
            if any(len(frame) == 3 for frame in stack):
                raise ValueError("Nested loop")
            output.append(branch(pc + 1, stack + ((dst + 1, pc + 1, i),)))
            continue
        elif op not in (0x21, 0x2a, 0x2b):
            raise ValueError(hex(op))
        output.append(branch(pc + 1, stack))
    return "\n".join(output)


def generate(source, paths):
    src = source.read_text()
    prefix, body = src.split("void run_shader(", 1)
    init = body[body.index("    auto evaluate"):body.index("    auto push")]
    yield "#include <fenv.h>"
    yield prefix
    # The PICA defines 0 * infinity as zero. A normal ARM multiply sets
    # FPSR.IOC for that case. Retry the vertex with strict arithmetic if
    # any instruction raised invalid. Keep status private to this thread.
    yield """
#if defined(__aarch64__)
static inline uint64_t read_status() {
    uint64_t value;
    asm volatile("mrs %0, fpsr" : "=r"(value) :: "memory");
    return value;
}
static inline void write_status(uint64_t value) {
    asm volatile("msr fpsr, %0" :: "r"(value) : "memory");
}
#endif
template<auto Fast,auto Strict>
static void checked(const ShaderSetup &s,const Vec4 *in,Vec4 *out,uint8_t *reads) {
#if defined(__aarch64__)
    auto saved=read_status();
    if(saved&1) write_status(saved&~1ULL);
    Fast(s,in,out,reads);
    auto status=read_status();
    if(saved&1) write_status(saved|status);
    if(!(status&1)) return;
#else
    int saved=fetestexcept(FE_INVALID);
    feclearexcept(FE_INVALID);
    Fast(s,in,out,reads);
    int status=fetestexcept(FE_INVALID);
    if(saved) feraiseexcept(FE_INVALID);
    if(!status) return;
#endif
    // The caller supplies zeroed output registers. Branches may change.
    memset(out,0,sizeof(Vec4)*16);
    Strict(s,in,out,reads);
}
"""
    yield "using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*, uint8_t*);"
    cases = []
    tests = []
    for index, (code, desc, entries) in enumerate(lib for path in paths for lib in libraries(path)):
        name = f"lib{index}"
        if index==8:
            packed=struct.pack(f"<{len(code)+len(desc)}I", *code, *desc)
            if hashlib.sha256(packed).hexdigest() != "39d7c9b85b4c93817d55277b889663896d4eaa39f51dd7d583cf9038bfef2800":
                raise ValueError("Unexpected model shader, check skin.inc against the local DVLB")
        for tag, values in (("code", code), ("desc", desc)):
            yield f"static constexpr uint32_t {name}_{tag}[]={{" + ",".join(map(str, values)) + "};"
        cases.append(f"""if (s.code[0]=={name}_code[0] &&
            !memcmp(s.code,{name}_code,sizeof {name}_code) &&
            !memcmp(s.swizzle,{name}_desc,sizeof {name}_desc)) switch(entry) {{""")
        for entry in entries:
            fn = f"{name}_{entry}"
            program = translate(code, desc, entry)
            yield "template<bool strict,int flags=-1>"
            yield f"static __attribute__((noinline)) void {fn}(const ShaderSetup &s,const Vec4 *in,Vec4 *out,uint8_t *reads) {{"
            yield """int32_t addr[3]={}; int repeat=0;
    bool cond[2]={};
    auto product=[](float a,float b) { if constexpr(strict) return mul(a,b); else return a*b; };
    static const Vec4 ones={{1,1,1,1}};
    auto uniform=[&](int i) __attribute__((always_inline)) -> const Vec4& {
        if(unsigned(i)>=96) return ones;
        reads[i]=1;
        return s.f[i];
    };"""
            yield init
            yield "float " + ",".join(f"r{i}_{c}=0" for i in range(16,32) for c in range(4)) + ";"
            yield program.replace("s.b >>", "(flags<0 ? int(s.b) : flags) >>") + "}"
            # Programs identified in the ground, map and castle traces. Select
            # once per draw. All other combinations keep runtime branching.
            variants = {427:(0xa683,0xa685,0xa605,0x2685),
                        433:(0x8285,0x8281,0x8283,0x0285,0x0205)}
            cases.append(f"case {entry}:")
            if index == 8:
                for bits in variants.get(entry, ()):
                    cases.append(f"if(s.b=={bits}) return checked<{fn}<false,{bits}>,{fn}<true>>;")
            cases.append(f"return checked<{fn}<false>,{fn}<true>>;")
            tests.append(f"check({name}_code,{name}_desc,{entry});")
        cases.append("}")
    yield '#include "skin.inc"'
    yield "Native find_native(const ShaderSetup &s,uint32_t entry) {"
    yield "\n".join(cases)
    yield "return nullptr; }"
    yield "#ifdef TEST_NATIVE\nvoid test_programs() {"
    yield "\n".join(tests)
    yield "}\n#endif\n}"


if __name__ == "__main__":
    src, dest, *inputs = map(Path, sys.argv[1:])
    dest.write_text("\n".join(generate(src, inputs)) + "\n")
