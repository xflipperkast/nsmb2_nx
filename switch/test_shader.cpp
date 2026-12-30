// Compare every generated program against the unmodified Clockwork interpreter.
#include "internal.h"
#include <random>
#include <cmath>
#include <cstdio>
#include <cstdlib>
namespace pica {
using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*);
Native find_native(const ShaderSetup &, uint32_t);
static unsigned tests, programs;
template<size_t N, size_t M>
void check(const uint32_t (&code)[N], const uint32_t (&desc)[M], uint32_t entry) {
    ShaderSetup s{};
    memcpy(s.code, code, sizeof code);
    memcpy(s.swizzle, desc, sizeof desc);
    auto fn = find_native(s, entry);
    if (!fn) abort();
    // Code, descriptors and entry must all match before using generated code.
    if (find_native(s, 0xffff)) abort();
    s.code[0] ^= 1;
    if (find_native(s, entry)) abort();
    s.code[0] ^= 1;
    s.swizzle[0] ^= 1;
    if (find_native(s, entry)) abort();
    s.swizzle[0] ^= 1;
    std::mt19937 rng(123 + programs++);
    std::uniform_real_distribution<float> value(-3.f, 3.f);
    for (int i=0; i<512; ++i) {
        Vec4 in[16], ref[16]{}, actual[16]{};
        for (auto &v: in) for (float &f: v.v) f=value(rng);
        for (auto &v: s.f) for (float &f: v.v) f=value(rng);
        for (auto &v: s.i) for (auto &b: v) b=rng() % 5;
        s.b=rng();
        if (find_native(s, entry)!=fn) abort();
        run_shader(s,entry,in,ref);
        fn(s,in,actual);
        for (int r=0;r<16;r++) for (int j=0;j<4;j++) {
            float a=ref[r][j], b=actual[r][j];
            if (a!=b && !(std::isnan(a) && std::isnan(b))) {
                fprintf(stderr,"program %u case %d o%d.%d expected %g got %g\n",programs,i,r,j,a,b);
                exit(1);
            }
        }
        ++tests;
    }
}
}
#define TEST_NATIVE
#include "native.cpp"
int main() {
    pica::test_programs();
    printf("%u programs, %u comparisons passed\n", pica::programs,pica::tests);
}
