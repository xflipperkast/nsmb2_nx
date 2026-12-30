// A batch completes before the next one starts. Never reclaim a texture
// mid-batch, since earlier draws in the same list still reference it.
static std::atomic<unsigned> sampledDraws{},decodedTextures{};
static bool prepareTextures(Compute &g,const std::vector<uint32_t> &w,
                            const std::vector<uint32_t> &records) {
    struct Entry {
        unsigned offset,width,height,fmt;
        std::vector<uint32_t> source;
    };
    static std::unordered_multimap<uint32_t,Entry> cache;
    static unsigned used=0;
    auto reset=[] { cache.clear(); used=0; return false; };
    auto base=static_cast<uint8_t*>(g.descriptors.getCpuAddr());
    auto images=reinterpret_cast<dk::ImageDescriptor*>(base);
    auto samplers=reinterpret_cast<dk::SamplerDescriptor*>(base+0x20000);
    auto jobs=reinterpret_cast<uint32_t*>(base+0x40000);
    unsigned count=0,n=0;
    std::unordered_map<unsigned,unsigned> sizes;
    for(size_t i=0;i<records.size();i+=4)
        if(!records[i+2]) sizes[records[i]]=records[i+1]-records[i];
    constexpr DkWrapMode wrap[]={DkWrapMode_ClampToEdge,DkWrapMode_ClampToBorder,
        DkWrapMode_Repeat,DkWrapMode_MirroredRepeat,DkWrapMode_ClampToEdge,
        DkWrapMode_ClampToBorder,DkWrapMode_Repeat,DkWrapMode_Repeat};
    for(size_t i=0;i<records.size();i+=4) {
        if(!records[i+2]) continue;
        for(unsigned unit=0;unit<3;unit++,n++) {
            unsigned d=records[i+1]+8*unit;
            const auto t=w.data()+d;
            if(!t[0]) {
                memset(base+n*32,0,32);
                memset(base+0x20000+n*32,0,32);
                continue;
            }
            unsigned width=t[1],height=t[2],len=sizes[t[0]];
            if(!len || width<8 || height<8 || width>2048 || height>2048) return reset();
            auto src=w.data()+t[0];
            // Only a lookup hint. Verify all bytes, including ETC alpha.
            uint32_t key=len;
            for(unsigned k=0;k<16;k++) key=key*16777619u ^ src[k*len/16];
            auto range=cache.equal_range(key);
            Entry *hit=nullptr;
            for(auto it=range.first;it!=range.second;++it) {
                auto &e=it->second;
                if(e.width==width && e.height==height && e.fmt==t[3] &&
                   e.source.size()==len && !memcmp(src,e.source.data(),len*4)) {
                    hit=&e; break;
                }
            }
            unsigned stride=std::max(32u,width);
            dk::ImageLayout layout;
            dk::ImageLayoutMaker{g.device}.setDimensions(width,height).setFormat(DkImageFormat_RGBA8_Unorm)
                .setFlags(DkImageFlags_PitchLinear).setPitchStride(stride*4).initialize(layout);
            if(!hit) {
                unsigned bytes=(layout.getSize()+511)&~511u;
                if(bytes>g.texels.getSize()-used || count+width*height/64>262144) return reset();
                hit=&cache.emplace(key,Entry{used,width,height,t[3],{src,src+len}})->second;
                used+=bytes;
                for(unsigned y=0;y<height;y+=8) for(unsigned x=0;x<width;x+=8) {
                    auto j=jobs+4*count++;
                    j[0]=d; j[1]=hit->offset/4; j[2]=x|(y<<16); j[3]=stride;
                }
                ++decodedTextures;
            }
            dk::Image img;
            img.initialize(layout,g.texels,hit->offset);
            images[n].initialize(dk::ImageView{img});
            auto f=t[6]?DkFilter_Linear:DkFilter_Nearest;
            unsigned b=t[7];
            samplers[n].initialize(dk::Sampler{}.setFilter(f,f).setWrapMode(wrap[t[4]&7],wrap[t[5]&7])
                .setBorderColor((b&255)/255.f,((b>>8)&255)/255.f,((b>>16)&255)/255.f,(b>>24)/255.f));
        }
    }
    if(!n) return false;
    auto addr=g.descriptors.getGpuAddr();
    auto &cmd=g.cmd;
    g.descriptors.flushCpuCache(0,(n*32+63)&~63u);
    g.descriptors.flushCpuCache(0x20000,(n*32+63)&~63u);
    if(count) {
        unsigned padded=count<512?count:(count+511)&~511u;
        memset(jobs+count*4,0,(padded-count)*16);
        g.descriptors.flushCpuCache(0x40000,(padded*16+63)&~63u);
        cmd.bindShaders(DkStageFlag_Compute,{&g.decode});
        cmd.bindStorageBuffer(DkStage_Compute,0,g.data.getGpuAddr(),g.data.getSize());
        cmd.bindStorageBuffer(DkStage_Compute,1,g.texels.getGpuAddr(),g.texels.getSize());
        cmd.bindStorageBuffer(DkStage_Compute,2,addr+0x40000,0x400000);
        cmd.dispatchCompute(std::min(count,512u),(count+511)/512,1);
    }
    cmd.barrier(DkBarrier_Primitives,DkInvalidateFlags_Image|DkInvalidateFlags_Descriptors);
    cmd.bindImageDescriptorSet(addr,4096);
    cmd.bindSamplerDescriptorSet(addr+0x20000,4096);
    sampledDraws+=n/3;
    return true;
}
