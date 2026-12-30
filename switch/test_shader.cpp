// Compare every generated program against the unmodified Clockwork interpreter.
#include "indexed_model.h"
#include <bit>
#include <random>
#include <cmath>
#include <cstdio>
#include <cstdlib>
namespace pica {
using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*, uint8_t*);
Native find_native(const ShaderSetup &, uint32_t);
Native prepare_skin(Native,const ShaderSetup &,uint8_t *);
static FILE *packets;
static void check_packet(const ShaderSetup &s,const Vec4 *in,const Vec4 *ref,Native fn) {
    IndexedModel model;
    model.mode=s.b;
    model.program=fn;
    model.output.second=(s.b&0x400)!=0;
    model.output.texW=true;
    memcpy(model.constants,s.f,sizeof s.f);
    ModelField fields[7];
    for(unsigned i=0;i<7;i++) fields[i]={reinterpret_cast<const uint8_t*>(in+model.reg(i)),0,3,4};
    if(!model.capture(fields,0,1)) abort();
    model.indices={0};
    if(!model.preparePalette({0},0,false)) {
        if(in[7][0]!=21) abort();
        return;
    }
    Vertex expected;
    model.output.write(expected,ref);
    auto replay=model.replay();
    for(unsigned i=0;i<24;i++) {
        float a=expected.a[i],b=replay[0].a[i];
        if(a!=b && !(std::isnan(a) && std::isnan(b))) abort();
    }
    if(!packets || !std::isfinite(expected.a[3]) || fabsf(expected.a[3])<1) return;
    uint32_t data[512]{};
    data[2]=240; data[3]=400;
    data[32]=1;
    data[96]=32; data[97]=48; data[98]=16; data[99]=s.b;
    data[16]=std::bit_cast<uint32_t>(120.f); data[17]=std::bit_cast<uint32_t>(200.f);
    data[20]=std::bit_cast<uint32_t>(1.f);
    memcpy(data+100,model.constants,sizeof model.constants);
    for(unsigned i=0;i<7;i++) {
        Vec4 value=model.read(i,0);
        memcpy(data+96+IndexedModel::header+4*i,&value,16);
    }
    fwrite(data,sizeof data,1,packets);
    fwrite(&expected,sizeof expected,1,packets);
}

static void check_model_output() {
    Vec4 out[16]{};
    for(unsigned i=0;i<24;i++) out[i/4][i%4]=(int(i)-14)*0.4f;
    const int semantics[]={0,1,2,3,4,5,6,7,18,19,20,21,8,9,10,11,12,13,16,-1,14,15};
    for(unsigned flags=0;flags<8;flags++) {
        uint8_t src[24],dst[24];
        unsigned count=0;
        Vertex ref{},actual;
        for(unsigned k=0;k<22;k++) {
            if(k==19 || (k==11 && !(flags&1)) || (k==18 && !(flags&2)) ||
               (k>=20 && !(flags&4))) continue;
            src[count]=k;
            dst[count++]=semantics[k];
            ref.a[semantics[k]]=out[k/4][k%4];
        }
        for(unsigned i=0;i<4;i++) ref.a[COLOR+i]=std::fmin(std::fabs(ref.a[COLOR+i]),1.f);
        ModelOutput map;
        map.prepare(src,dst,count);
        if(!map.direct) abort();
        map.write(actual,out);
        if(memcmp(&actual,&ref,sizeof actual)) abort();
        ModelOutput invalid;
        dst[0]=1;
        invalid.prepare(src,dst,count);
        if(invalid.direct) abort();
    }
}
static unsigned tests, programs, skinned;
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
    for (int i=0; i<4096; ++i) {
        Vec4 in[16], ref[16]{}, actual[16]{};
        for (auto &v: in) for (float &f: v.v) f=value(rng);
        for (auto &v: s.f) for (float &f: v.v) f=value(rng);
        for (auto &v: s.i) for (auto &b: v) b=rng() % 5;
        if(i%8==0) {
            for(auto &v:in) v[0]=0.f;
            for(auto &v:s.f) v[0]=INFINITY;
        }
        static constexpr uint16_t modes[]={0xa683,0xa685,0xa605,0x2685,0x8285,0x8281,0x8283,0x0285,0x0205};
        s.b=rng();
        if(i<2048) s.b=modes[i%9];
        fn=find_native(s,entry);
        if(!fn) abort();
        if(i<2048 && (entry==427 || entry==433)) {
            s.f[93]={{0,1,2,3}};
            s.f[94][2]=.5f;
            s.f[7][2]=0;
            s.f[10]={{float(i%3),float(i/3%3),0,0}};
            for(float &id:in[7].v) id=float(rng()%20);
            if(i%5==0) in[8][2]=0;
            if(i%7==0) s.f[7][3]=0;
            if(i%17==0) in[7][0]=21;
        }
        run_shader(s,entry,in,ref);
        uint8_t reads[96]{};
        auto fast=prepare_skin(fn,s,reads);
        if(fast!=fn) check_packet(s,in,ref,fn);
        skinned+=fast!=fn;
        fn=fast;
        fn(s,in,actual,reads);
        auto changed=s;
        for(int k=0;k<96;k++) if(!reads[k])
            changed.f[k]={{11.f,12.f,13.f,14.f}};
        Vec4 ignored[16]{};
        run_shader(changed,entry,in,ignored);
        if(memcmp(ref,ignored,sizeof ref)) abort();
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
static void probe_fast(const ShaderSetup&,const Vec4 *in,Vec4 *out,uint8_t*) {
    out[0][0]=in[0][0]*in[0][1];
    out[1][0]=42;
}
static void probe_strict(const ShaderSetup&,const Vec4*,Vec4 *out,uint8_t*) {
    if(out[1][0]!=0) abort();
    ++retries;
}
static void check_retry() {
    ShaderSetup setup{};
    uint8_t reads[96]{};
    Vec4 in[16]{},out[16]{};
    // A previous invalid operation must neither force nor hide a retry.
    feraiseexcept(FE_INVALID);
    in[0]={{2,3,0,0}};
    checked<probe_fast,probe_strict>(setup,in,out,reads);
    if(retries || out[0][0]!=6 || !fetestexcept(FE_INVALID)) abort();
    in[0]={{0,INFINITY,0,0}};
    checked<probe_fast,probe_strict>(setup,in,out,reads);
    if(retries!=1 || out[0][0]!=0) abort();
    feclearexcept(FE_INVALID);
    checked<probe_fast,probe_strict>(setup,in,out,reads);
    if(retries!=2) abort();
}
}
int main(int argc,char **argv) {
    if(argc==2 && !(pica::packets=fopen(argv[1],"wb"))) return 1;
    pica::check_model_output();
    pica::check_retry();
    if(pica::mul(0.f,-INFINITY)!=0 || pica::mul(INFINITY,0.f)!=0 ||
       !std::isnan(pica::mul(NAN,1.f)) || !std::signbit(pica::mul(-0.f,1.f))) abort();
    pica::test_programs();
    if(pica::skinned<900) abort();
    printf("%u skin cases passed, ",pica::skinned);
    printf("%u programs, %u comparisons passed\n", pica::programs,pica::tests);
}
