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
    unsigned confirmed[2]{};
    bool predicted=false;
    // A transfer already queued behind the list is stronger evidence
    // than a distance between lists, which varies with visible geometry.
    static bool isTopTransfer(const uint32_t *c) {
        return c && (c[0]&255)==3 && c[1]==target && c[3]==0x1a00100 &&
               c[4]==c[3] && c[5]==0x2200;
    }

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
        right=cleared=predicted=false;
    }

    // Called with the GSP lock held. A nonzero return is the linear LCD
    // source to mirror into the unused right framebuffer before its IRQ.
    uint32_t command(const uint32_t *c,const uint32_t *next=nullptr) {
        unsigned op=c[0]&255;
        if(candidate && !(isTopTransfer(c) && c[2]==partner(left))) {
            confirmed[cleared]=0;
            spacing=0;
        }
        if(isTopTransfer(c)) {
            if(candidate && c[2]==partner(left)) {
                auto src=right ? left : 0u;
                spacing=candidate;
                if(confirmed[cleared]<16) ++confirmed[cleared];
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
            // are separate. A queued transfer always overrides prediction.
            const uint32_t gap=c[1]-list;
            // Crowded editor rooms exceed 64 KiB between eye lists.
            // Still require aligned, forward lists in the same submission
            // range and a paired transfer or an established pattern.
            if(left && !candidate && gap>=0x190 && gap<0x100000 && !(gap&15)) {
                candidate=gap;
                // The variable-length geometry between the eye lists
                // changes with object count. For split submissions learn
                // the repeating pair independently for each clear layout.
                predicted=!next && gap!=spacing && confirmed[cleared]>=16;
                right=next ? isTopTransfer(next) && next[2]==partner(left) : gap==spacing || predicted;
                return 0;
            }
            reset();
            list=c[1];
        } else reset();
        return 0;
    }
};

// Three rotating LCD buffers are available. Hold at most two completed
// transfers, so a late frame followed by an early one survives VBlank.
// Guest swap and interrupt semantics stay independent of host scanout.
struct TopScanout {
    uint32_t first=0,second=0;
    unsigned idle=0;
    void completed(const uint32_t *c) {
        if(c[1]!=MonoDisplay::target || !MonoDisplay::partner(c[2]) ||
           c[3]!=0x1a00100 || c[4]!=c[3] || c[5]!=0x2200) return;
        auto addr=c[2];
        if(first==addr || second==addr) { first=second=0; }
        if(second) { first=second; second=0; }
        (first ? second : first)=addr;
        idle=1;
    }
    uint32_t next(uint32_t addr,uint32_t stride,uint32_t format) {
        uint32_t offset=addr&0x3fff;
        if(stride!=512 || (format&7)!=2 || !MonoDisplay::partner(addr-offset) ||
           offset>16*512+32 || (offset%512)>32 || (offset&1)) {
            *this={};
            return addr;
        }
        if(first) {
            uint32_t result=first+offset;
            first=second;
            second=0;
            return result;
        }
        // Avoid displaying an older guest swap during a one-tick gap.
        if(idle) { idle=0; return 0; }
        return addr;
    }
};
