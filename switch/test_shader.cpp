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
        if(i%8==0) {
            for(auto &v:in) v[0]=0.f;
            for(auto &v:s.f) v[0]=INFINITY;
        }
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
namespace pica {
static int retries;
static void probe_fast(const ShaderSetup&,const Vec4 *in,Vec4 *out) {
    out[0][0]=in[0][0]*in[0][1];
    out[1][0]=42;
}
static void probe_strict(const ShaderSetup&,const Vec4*,Vec4 *out) {
    if(out[1][0]!=0) abort();
    ++retries;
}
static void check_retry() {
    ShaderSetup setup{};
    Vec4 in[16]{},out[16]{};
    // A previous invalid operation must neither force nor hide a retry.
    feraiseexcept(FE_INVALID);
    in[0]={{2,3,0,0}};
    checked<probe_fast,probe_strict>(setup,in,out);
    if(retries || out[0][0]!=6 || !fetestexcept(FE_INVALID)) abort();
    in[0]={{0,INFINITY,0,0}};
    checked<probe_fast,probe_strict>(setup,in,out);
    if(retries!=1 || out[0][0]!=0) abort();
    feclearexcept(FE_INVALID);
    checked<probe_fast,probe_strict>(setup,in,out);
    if(retries!=2) abort();
}
}
int main() {
    pica::check_retry();
    auto p=pica::native_product({{0.f,INFINITY,NAN,-0.f}},{{-INFINITY,0.f,1.f,1.f}});
    if(p[0]!=0 || p[1]!=0 || !std::isnan(p[2]) || !std::signbit(p[3])) abort();
    pica::test_programs();
    printf("%u programs, %u comparisons passed\n", pica::programs,pica::tests);
}
