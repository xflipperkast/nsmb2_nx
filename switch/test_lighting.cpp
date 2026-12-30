// Generate model packets and reference lighting for test_lighting.py.
#include "gpu_lighting.cpp"
#include <random>
#include <cstdio>
#include <cassert>
int main() {
    using namespace pica;
    std::mt19937 rng(42);
    auto value=[&] { return std::uniform_real_distribution<float>(-1,1)(rng); };
    auto color=[&] { return Vec3{fabsf(value()),fabsf(value()),fabsf(value())}*.35f; };
    for(int k=0;k<256;k++) {
        LightingState s{};
        s.count=1+k%3;
        s.disable_dist=s.disable_spot=255;
        s.primary_alpha=k&1; s.secondary_alpha=k&2;
        s.clamp_highlights=k&4;
        s.ambient=color();
        for(int i=0;i<s.count;i++) {
            auto &l=s.lights[i];
            l.directional=k&1; l.two_sided=k&2; l.geo0=k&4; l.geo1=k&8;
            l.position={value(),value(),value()}; l.spot=color();
            l.diffuse=color(); l.ambient=color();
            l.specular0=color(); l.specular1=color();
        }
        for(auto u:{&s.d0,&s.d1,&s.rr,&s.rg,&s.rb,&s.fr})
            *u={bool(rng()%2),bool(rng()%2),unsigned(rng()%5),.5f};
        for(auto &lut:s.luts) for(auto &e:lut) e=rng()&0xffffff;
        std::vector<uint32_t> w(256);
        w[2]=400; w[3]=240; w[32]=1; w[128]=32; w[129]=64;
        w[44]=pack_lights(s,w);
        assert(w[44]==256);
        s.shadow=true;
        assert(pack_lights(s,w)==1);
        s.shadow=false;
        for(int j=0;j<3;j++) {
            float q[]={value(),value(),value(),value()},v[]={value(),value(),value()};
            Rgba a{},b{},tex[4]{};
            fragment_lighting(s,q,v,tex,a,b);
            memcpy(&w[8+2*j],&a,4); memcpy(&w[9+2*j],&b,4);
            unsigned p=128+48+7*j;
            memcpy(&w[p],q,16); memcpy(&w[p+4],v,12);
            w[128+7+13*j]=std::bit_cast<uint32_t>(1.f);
        }
        w.resize(2048);
        fwrite(w.data(),4,w.size(),stdout);
    }
}
