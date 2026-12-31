#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

// The low end of the staging block holds packet data. Large texture
// sources reserve addresses from the high end. Only the CPU sees the
// guest pointers, and only until dispatch returns.
struct TextureSources {
    struct Range { unsigned start,end,address; const uint32_t *src; bool vertex; };
    std::vector<Range> ranges;
    unsigned limit=0x400000;
    unsigned add(const uint8_t *ptr,unsigned bytes,unsigned address,bool vertex=false) {
        if(!bytes || (!vertex && bytes<4096) || ((uintptr_t(ptr)|bytes)&3) || bytes/4>=limit) return 0;
        unsigned end=limit;
        limit-=bytes/4;
        ranges.push_back({limit,end,address,reinterpret_cast<const uint32_t*>(ptr),vertex});
        return limit;
    }
    template<class Copy>
    size_t stage(bool sampled,const std::vector<std::pair<unsigned,unsigned>> &needed,Copy copy) const {
        if(ranges.empty()) return 0;
        // stage_ranges has sorted the decoder requests. Coalesce overlaps
        // belonging to the same source, including format aliases.
        auto next=std::lower_bound(needed.begin(),needed.end(),std::pair{limit,0u});
        size_t saved=0;
        for(auto it=ranges.rbegin();it!=ranges.rend();++it) {
            unsigned cursor=it->start;
            // The input assembler always consumes the complete vertex
            // stream, independent of which textures require decoding.
            if(!sampled || it->vertex) {
                copy(cursor,it->end,it->src);
                continue;
            }
            while(next!=needed.end() && next->first<it->end) {
                unsigned a=next->first,b=next->second;
                ++next;
                while(next!=needed.end() && next->first<it->end && next->first<=b) {
                    b=std::max(b,next->second);
                    ++next;
                }
                saved+=a-cursor;
                copy(a,b,it->src+(a-it->start));
                cursor=b;
            }
            saved+=it->end-cursor;
        }
        return saved*4;
    }
};
