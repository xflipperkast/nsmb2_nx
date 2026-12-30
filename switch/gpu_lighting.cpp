// Compile alongside Clockwork's private LightingState definition.
#include "video/lighting.cpp"
#include <bit>
#include <vector>

namespace pica {
// State word 12 is zero for unlit draws, one for CPU lighting or an
// absolute word offset for GPU lighting. Only upload active lookup tables.
unsigned pack_lights(const LightingState &s,std::vector<uint32_t> &w) {
    if(s.shadow || s.bump_mode || s.count<1 || s.count>8) return 1;
    for(int i=0;i<s.count;i++) {
        const auto &l=s.lights[i];
        if(!(s.disable_dist>>l.num&1) || (s.sp.enabled && !(s.disable_spot>>l.num&1))) return 1;
    }
    const LutUse *uses[]={&s.d0,&s.d1,&s.rr,&s.rg,&s.rb,&s.fr};
    constexpr unsigned tables[]={D0,D1,RR,RG,RB,FR};
    for(auto u:uses) if(u->enabled && u->input>SP) return 1;

    unsigned base=w.size();
    auto vec=[&](Vec3 v) {
        for(float f:{v.x,v.y,v.z}) w.push_back(std::bit_cast<uint32_t>(f));
    };
    w.push_back(unsigned(s.count)|(s.primary_alpha<<4)|(s.secondary_alpha<<5)|(s.clamp_highlights<<6));
    vec(s.ambient);
    w.resize(base+16);
    for(int i=0;i<s.count;i++) {
        const auto &l=s.lights[i];
        w.push_back(l.directional|(l.two_sided<<1)|(l.geo0<<2)|(l.geo1<<3));
        vec(l.position); vec(l.ambient); vec(l.diffuse);
        vec(l.specular0); vec(l.specular1); vec(l.spot);
    }
    for(unsigned k=0;k<6;k++) {
        const auto &u=*uses[k];
        if(!u.enabled) continue;
        w[base+4+2*k]=(unsigned(w.size())<<4)|(u.abs<<3)|u.input;
        w[base+5+2*k]=std::bit_cast<uint32_t>(u.scale);
        const auto *lut=s.luts[tables[k]];
        w.insert(w.end(),lut,lut+256);
    }
    return base;
}
}
