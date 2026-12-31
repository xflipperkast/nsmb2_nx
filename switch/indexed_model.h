#pragma once
#include "internal.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <memory>
#include <vector>

namespace pica {
#include "model_output.inc"

// Each attribute is either one fixed Vec4 or a field in a packed stream.
// The stride and component type map directly to deko3d vertex fetch.
struct ModelField {
    const uint8_t *data;
    unsigned stride,type,count;
    unsigned bytes() const { return count*(type==3?4:type==2?2:1); }
};

struct IndexedModel {
    static constexpr unsigned header=4+96*4;
    using Program=void (*)(const ShaderSetup&,const Vec4*,Vec4*,uint8_t*);
    Program program;
    ModelOutput output;
    unsigned mode,span,vertexCount;
    Vec4 constants[96];
    std::vector<unsigned> stream,indices;
    std::shared_ptr<const std::vector<Vertex>> shaded;

    unsigned source(unsigned unit) const {
        float s=constants[10][unit];
        return s==2 ? 2 : s==1 ? 1 : 0;
    }
    unsigned reg(unsigned i) const {
        const unsigned inputs[]={0,1,3,4+source(0),4+source(1),7,8};
        return inputs[i];
    }

    // Snapshot only the indexed span. Interleaved attributes share one
    // contiguous transfer. Never read beyond the final required component.
    bool capture(const ModelField (&fields)[7],unsigned first,unsigned length,
                 const uint32_t *gather=nullptr) {
        span=length;
        if(!length || length>65536) return false;
        // Reserve once for the common single interleaved buffer and
        // fixed attributes. Multiple streams can still grow as needed.
        if(!gather) {
            unsigned stride=0;
            for(auto &field:fields) stride=std::max(stride,field.stride);
            stream.reserve(15+7*5+(size_t(stride)*span+3)/4);
        }
        stream.assign(15,0);
        unsigned done=0;
        for(unsigned i=0;i<7;i++) {
            if(done&(1u<<i)) continue;
            const auto &f=fields[i];
            unsigned mask=1u<<i;
            uintptr_t lo=uintptr_t(f.data),hi=lo+f.bytes();
            for(unsigned j=i+1;j<7;j++) {
                const auto &other=fields[j];
                if((done>>j)&1 || other.stride!=f.stride) continue;
                uintptr_t a=uintptr_t(other.data);
                auto low=std::min(lo,a),high=std::max(hi,a+other.bytes());
                if(a!=uintptr_t(f.data) && high-low>f.stride) continue;
                lo=low; hi=high; mask|=1u<<j;
            }
            size_t width=hi-lo;
            if(width>f.stride && f.stride && gather) return false;
            size_t bytes=width+size_t(span-1)*f.stride;
            unsigned offset=stream.size()*4;
            if(offset+bytes>0x400000) return false;
            stream.resize(stream.size()+(bytes+3)/4+1);
            auto src=reinterpret_cast<const uint8_t*>(lo);
            auto dst=reinterpret_cast<uint8_t*>(stream.data())+offset;
            if(gather && f.stride) {
                for(unsigned k=0;k<span;k++)
                    memcpy(dst+k*f.stride,src+size_t(gather[k])*f.stride,width);
            } else memcpy(dst,src+size_t(first)*f.stride,bytes);
            for(unsigned j=i;j<7;j++) if(mask&(1u<<j)) {
                const auto &a=fields[j];
                stream[1+2*j]=offset+unsigned(uintptr_t(a.data)-lo);
                stream[2+2*j]=a.stride|(a.type<<8)|((a.count-1)<<10);
            }
            done|=mask;
        }
        return true;
    }

    Vec4 read(unsigned field,unsigned index) const {
        unsigned format=stream[2+field*2];
        auto p=reinterpret_cast<const uint8_t*>(stream.data())+stream[1+field*2]+index*(format&255);
        unsigned count=(format>>10)+1;
        Vec4 v={{0,0,0,1}};
        switch((format>>8)&3) {
        case 0: for(unsigned j=0;j<count;j++) v[j]=int8_t(p[j]); break;
        case 1: for(unsigned j=0;j<count;j++) v[j]=p[j]; break;
        case 2: for(unsigned j=0;j<count;j++) {
            int16_t x;
            memcpy(&x,p+2*j,2);
            v[j]=x;
        } break;
        case 3: memcpy(&v,p,count*4); break;
        }
        return v;
    }

    // Most models use byte indices. Validate them in their original format
    // and record the actual palette rows before scheduling the draw.
    bool collectBones(unsigned index,unsigned &palette) const {
        unsigned fmt=stream[12],count=(fmt>>10)+1;
        if(((fmt>>8)&3)<2) {
            auto p=reinterpret_cast<const uint8_t*>(stream.data())+stream[11]+index*(fmt&255);
            if(p[0]>=20) return false;
            palette|=1u<<p[0];
            if(!(mode&2)) return true;
            unsigned second=count>=2 ? p[1] : 0;
            if(second>=20) return false;
            palette|=1u<<second;
            unsigned third=count>=3 ? p[2] : 0;
            if(third<20) palette|=1u<<third;
            else if(read(6,index)[2]!=0) return false;
            return true;
        }
        auto ids=read(5,index);
        unsigned used=(mode&2) ? (read(6,index)[2]!=0 ? 3 : 2) : 1;
        for(unsigned i=0;i<used;i++) {
            float id=ids[i];
            if(!(id>=0 && id<20) || id!=float(unsigned(id))) return false;
            palette|=1u<<unsigned(id);
        }
        return true;
    }

    bool preparePalette(const std::vector<uint32_t> &unique,unsigned first,bool compact) {
        unsigned mask=0;
        if(!(stream[12]&255) && (!(mode&2) || !(stream[14]&255))) {
            if(!collectBones(0,mask)) return false;
        } else {
            // A dense span has already been bounds checked. Test the
            // complete range, falling back to individual IDs on any hole
            // that does not contain a valid palette index.
            if(unique.empty()) {
                for(unsigned k=0;k<span;k++) if(!collectBones(k,mask)) return false;
            } else for(unsigned k=0;k<unique.size();k++)
                if(!collectBones(compact?k:unique[k]-first,mask)) return false;
        }
        // Upload only live constants. Row 80 and 81 overlap palette slot
        // 18, and must retain the stereo controls even when it is unused.
        auto stereo=constants[80],depth=constants[81];
        for(unsigned k=0;k<20;k++) if(!(mask&(1u<<k)))
            memset(constants+25+3*k,0,3*sizeof(Vec4));
        if(!(mask&(1u<<18))) {
            constants[80]={{stereo[0],stereo[1]==0 ? 0.f : stereo[1],0,0}};
            constants[81]={{depth[0],0,0,0}};
        }
        constants[9]={};
        constants[13]={};
        if(!(mode&1024)) constants[14]=constants[15]={};
        memset(constants+16,0,4*sizeof(Vec4));
        memset(constants+22,0,3*sizeof(Vec4));
        constants[85]={};
        return true;
    }

    // Only needed on packet overflow or software fallback. Replay from the
    // snapshot rather than reading a later draw's attributes or uniforms.
    std::vector<Vertex> replay() const {
        if(shaded) return *shaded;
        ShaderSetup setup{};
        setup.b=mode;
        memcpy(setup.f,constants,sizeof constants);
        std::vector<Vertex> out(span);
        std::vector<uint8_t> done(span);
        uint8_t reads[96]{};
        for(auto k:indices) {
            if(done[k]) continue;
            done[k]=1;
            Vec4 in[16]{},raw[16]{};
            for(unsigned j=0;j<7;j++) in[reg(j)]=read(j,k);
            program(setup,in,raw,reads);
            output.write(out[k],raw);
        }
        return out;
    }
};
bool queue_model(IndexedModel &&);
}
