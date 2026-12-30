#pragma once
#include <cstdint>

// The Switch front end scans only FrameBufferInfo's left address. The EU
// game submits two 0x190-byte top lists with independent command-buffer
// jumps, then a different bottom list. Match the complete observed layout,
// including the rotating left/right LCD pairs. Never suppress other targets.
struct MonoDisplay {
    static constexpr uint32_t target=0x1f0b8000, bytes=256*416*2;
    uint32_t list=0,left=0;
    bool cleared=false,right=false;
    uint32_t candidate=0, spacing=0;

    static uint32_t partner(uint32_t addr) {
        switch(addr) {
        case 0x1f000000: return 0x1f0ec000;
        case 0x1f034000: return 0x1f120000;
        case 0x1f300000: return 0x1f390000;
        default: return 0;
        }
    }

    void reset() {
        list=left=candidate=0;
        right=cleared=false;
    }

    // Called with the GSP lock held. A nonzero return is the linear LCD
    // source to mirror into the unused right framebuffer before its IRQ.
    uint32_t command(const uint32_t *c) {
        unsigned op=c[0]&255;
        if(op==3 && c[1]==target && c[3]==0x1a00100 && c[4]==c[3] && c[5]==0x2200) {
            if(candidate && c[2]==partner(left)) {
                auto src=right ? left : 0u;
                spacing=candidate;
                reset();
                return src;
            }
            if(list && !left && partner(c[2])) { left=c[2]; return 0; }
        }
        if(op==2 && left && !cleared && !candidate && c[1]==target && !c[2] &&
           c[3]==target+bytes && c[4]==0x1f35c000 && c[5]==0xffff &&
           c[6]==0x1f390000 && c[7]==0x10001) {
            cleared=true;
            return 0;
        }
        if(op==1 && c[2]==0x190 && !c[3]) {
            // The UI variable-length lists and render-to-texture passes
            // are separate. Require the exact spacing seen in each pair.
            const uint32_t gap=c[1]-list;
            if(left && !candidate && gap>=0x190 && gap<0x10000 && !(gap&15)) {
                candidate=gap;
                right=gap==spacing;
                return 0;
            }
            reset();
            list=c[1];
        } else reset();
        return 0;
    }
};
