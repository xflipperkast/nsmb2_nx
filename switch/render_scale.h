#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>

// The game reuses one padded 256x416 render target for both rotated LCDs.
// Loading cards use variable-length command lists, sometimes submitted
// separately from their transfer. A full 240x400 scissor identifies the
// upper view even when the scissor test is disabled. The bottom LCD is only 240x320.
inline constexpr unsigned topScale=4;
inline bool upperView(const std::vector<uint32_t>& w,const std::vector<uint32_t>& records) {
    for(std::size_t i=0;i+3<records.size();i+=4) {
        if(!records[i+2]) continue;
        auto off=records[i];
        if(w.size()<27 || off>w.size()-27) return false;
        auto s=w.data()+off;
        if((s[22]==0 || s[22]==3) && !s[23] && !s[24] && s[25]==239 && s[26]==399) return true;
    }
    return false;
}

// The initial lit scenery pass identifies gameplay before any HUD is
// submitted. The title logo has an unlit 6,7,8 sequence instead. These
// are one-based material numbers from the European combiner inventory.
struct SceneLayers {
    bool map=false,course=false,title=false,sky=false,litScene=false;
    void observe(unsigned material,unsigned flags,unsigned depth,bool write) {
        bool lit=(flags & (1u<<19))!=0;
        if(material==6 && flags==9 && depth==1 && write) sky=true;
        if(lit && write && depth!=1)litScene=true;
        if(lit && write && (material==37 || material==38)) map=true;
        if(lit && write && depth!=1 && (material==31 || material==29 || material==30 ||
                                        material==32 || material==33 || material==34)) course=true;
        if(!lit && write && depth==4 && (material==7 || material==8)) title=true;
    }
    bool wide(unsigned mode) const {
        return mode==2 || (mode==1 && !title && (map || course || (sky && litScene)));
    }
};
