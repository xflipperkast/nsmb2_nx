"""Specialize the pinned Clockwork vertex ALU for local DVLB programs."""
from pathlib import Path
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
            output.append(f"alu({ins}u,{sw}u);")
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
    init = body[body.index("    Vec4 tmp"):body.index("    auto push")]
    init = init[:init.index("    Frame stack")] + init[init.index("    static const Vec4 ones"):]
    arithmetic = body[body.index("            uint32_t s1"):body.index("            pc++;")]
    arithmetic = arithmetic.replace("dest, desc;", "dest;")
    arithmetic = re.sub(r"desc = s.swizzle\[.*?\];", "", arithmetic)
    arithmetic = arithmetic.replace("opcode %#x at %#x\", op, pc", "opcode %#x\", op")
    # GCC vector expressions map to NEON on the Switch and can run in
    # the same differential tests on x86. Preserve 0 * infinity and NaNs.
    yield "#include <fenv.h>"
    yield prefix
    yield """
static inline Vec4 native_product(Vec4 a,Vec4 b) {
    typedef float Lanes __attribute__((vector_size(16)));
    Lanes x,y;
    memcpy(&x,a.v,16);
    memcpy(&y,b.v,16);
    Lanes z=x*y;
    Lanes r=((z!=z)&(x==x)&(y==y)) ? Lanes{} : z;
    Vec4 out;
    memcpy(out.v,&r,16);
    return out;
}
"""
    for count, suffix in [(4, ""), (3, " + b[3]"), (3, "")]:
        old = "float d = " + " + ".join(f"mul(a[{i}], b[{i}])" for i in range(count)) + suffix + ";"
        new = "auto p = native_product(a,b); float d = " + " + ".join(f"p[{i}]" for i in range(count)) + suffix + ";"
        assert old in arithmetic
        arithmetic = arithmetic.replace(old,new)
    arithmetic = arithmetic.replace("for (int i = 0; i < 4; i++) r[i] = mul(a[i], b[i]);", "r=native_product(a,b);")
    arithmetic = arithmetic.replace("for (int i = 0; i < 4; i++) r[i] = mul(a[i], b[i]) + c[i];",
                                    "r=native_product(a,b); for(int i=0;i<4;i++) r[i]+=c[i];")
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
static void checked(const ShaderSetup &s,const Vec4 *in,Vec4 *out) {
#if defined(__aarch64__)
    auto saved=read_status();
    if(saved&1) write_status(saved&~1ULL);
    Fast(s,in,out);
    auto status=read_status();
    if(saved&1) write_status(saved|status);
    if(!(status&1)) return;
#else
    int saved=fetestexcept(FE_INVALID);
    feclearexcept(FE_INVALID);
    Fast(s,in,out);
    int status=fetestexcept(FE_INVALID);
    if(saved) feraiseexcept(FE_INVALID);
    if(!status) return;
#endif
    // The caller supplies zeroed output registers. Branches may change.
    memset(out,0,sizeof(Vec4)*16);
    Strict(s,in,out);
}
"""
    yield "using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*);"
    cases = []
    tests = []
    for index, (code, desc, entries) in enumerate(lib for path in paths for lib in libraries(path)):
        name = f"lib{index}"
        for tag, values in (("code", code), ("desc", desc)):
            yield f"static constexpr uint32_t {name}_{tag}[]={{" + ",".join(map(str, values)) + "};"
        cases.append(f"""if (s.code[0]=={name}_code[0] &&
            !memcmp(s.code,{name}_code,sizeof {name}_code) &&
            !memcmp(s.swizzle,{name}_desc,sizeof {name}_desc)) switch(entry) {{""")
        for entry in entries:
            fn = f"{name}_{entry}"
            program = translate(code, desc, entry)
            yield "template<bool strict>"
            yield f"static __attribute__((noinline)) void {fn}(const ShaderSetup &s,const Vec4 *in,Vec4 *out) {{"
            yield init
            yield "int repeat=0; auto alu=[&](uint32_t ins,uint32_t desc) __attribute__((always_inline)) {uint32_t op=ins>>26;"
            yield "auto product=[](Vec4 a,Vec4 b) { if constexpr(strict) return native_product(a,b); for(int i=0;i<4;i++) a[i]*=b[i]; return a; };"
            yield arithmetic.replace("native_product(a,b)", "product(a,b)") + "};"
            yield program + "}"
            cases.append(f"case {entry}: return checked<{fn}<false>,{fn}<true>>;")
            tests.append(f"check({name}_code,{name}_desc,{entry});")
        cases.append("}")
    yield "Native find_native(const ShaderSetup &s,uint32_t entry) {"
    yield "\n".join(cases)
    yield "return nullptr; }"
    yield "#ifdef TEST_NATIVE\nvoid test_programs() {"
    yield "\n".join(tests)
    yield "}\n#endif\n}"


if __name__ == "__main__":
    src, dest, *inputs = map(Path, sys.argv[1:])
    dest.write_text("\n".join(generate(src, inputs)) + "\n")
