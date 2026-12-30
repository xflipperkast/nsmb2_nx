"""Specialize the PICA vertex interpreter for ARM64 NEON."""
from pathlib import Path
import sys

source, dest = map(Path, sys.argv[1:])
s = source.read_text()
a = s.index("    auto swizzle =")
b = s.index("    auto evaluate =", a)
s = s[:a] + """    auto swizzle = [](const Vec4 &v, uint32_t selector, bool negate) {
        static constexpr auto table = [] {
            std::array<std::array<uint8_t,16>,256> indices{};
            for (int i=0;i<256;++i)
                for (int j=0;j<16;++j)
                    indices[i][j] = 4*((i>>(6-2*(j/4)))&3) + j%4;
            return indices;
        }();
        auto bytes = vreinterpretq_u8_f32(vld1q_f32(v.v));
        auto shuffled = vqtbl1q_u8(bytes, vld1q_u8(table[selector].data()));
        auto sign = vdupq_n_u32(uint32_t(negate)<<31);
        Vec4 r;
        vst1q_f32(r.v,vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_u8(shuffled),sign)));
        return r;
    };
    auto product = [](Vec4 a, Vec4 b) {
        auto x=vld1q_f32(a.v), y=vld1q_f32(b.v);
        auto p=vmulq_f32(x,y);
        // PICA returns zero for zero times infinity. Preserve input NaNs.
        auto valid=vandq_u32(vceqq_f32(x,x),vceqq_f32(y,y));
        auto invalid=vbicq_u32(valid,vceqq_f32(p,p));
        Vec4 result;
        vst1q_f32(result.v, vbslq_f32(invalid,vdupq_n_f32(0.f),p));
        return result;
    };
""" + s[b:]
for count, suffix in [(4, ""), (3, " + b[3]"), (3, "")]:
    old = "float d = " + " + ".join(f"mul(a[{i}], b[{i}])" for i in range(count)) + suffix + ";"
    new = "auto p = product(a,b); float d = " + " + ".join(f"p[{i}]" for i in range(count)) + suffix + ";"
    assert old in s
    s = s.replace(old,new)
s = s.replace("for (int i = 0; i < 4; i++) r[i] = mul(a[i], b[i]);", "r=product(a,b);")
s = s.replace("for (int i = 0; i < 4; i++) r[i] = mul(a[i], b[i]) + c[i];",
              "auto p=product(a,b); vst1q_f32(r.v,vaddq_f32(vld1q_f32(p.v),vld1q_f32(c.v)));")
dest.write_text("#include <arm_neon.h>\n#include <array>\n" + s)
