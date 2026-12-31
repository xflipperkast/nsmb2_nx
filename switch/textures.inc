// The previous packet has completed. Images referenced by this packet
// cannot be patched until the next fence, even if they only have one user.
static std::atomic<unsigned> unchangedTiles{},decodeTiles{};

// Guest textures are stored bottom-up in whole Morton tiles. The GPU
// decodes each tile independently, including its ETC alpha plane.
template<class Emit>
static unsigned emit_updates(const uint32_t *src,uint32_t *previous,unsigned len,
                             unsigned width,unsigned height,Emit emit) {
    unsigned tiles=width*height/64,step=len/tiles,skipped=0;
    // Animated atlases change only a few tiles among thousands. Compare
    // whole spans first, then locate the exact changed tiles in each span.
    for(unsigned first=0;first<tiles;first+=32) {
        unsigned end=std::min(first+32,tiles);
        if(previous && end-first>=8 && !memcmp(src+first*step,previous+first*step,(end-first)*step*4)) {
            skipped+=end-first;
            continue;
        }
        for(unsigned i=first;i<end;i++) {
            unsigned offset=i*step;
            if(previous) {
                if(!memcmp(src+offset,previous+offset,step*4)) {
                    ++skipped;
                    continue;
                }
                memcpy(previous+offset,src+offset,step*4);
            }
            emit((i%(width/8))*8,height-8-(i/(width/8))*8);
        }
    }
    return skipped;
}
static std::atomic<unsigned> sampledDraws{},decodedTextures{};
static bool prepareTextures(Compute &g,const std::vector<uint32_t> &w,
                            const std::vector<uint32_t> &records,const TextureSources &sources,
                            std::vector<std::pair<unsigned,unsigned>> &needed) {
    struct Entry {
        unsigned offset,width,height,fmt;
        std::vector<uint32_t> source;
        unsigned key=0;
        uint64_t packet=0;
    };
    static std::unordered_multimap<uint32_t,Entry> cache;
    static unsigned used=0;
    static std::unordered_map<unsigned,Entry*> recent;
    static uint64_t packet=0;
    ++packet;
    auto reset=[] { recent.clear(); cache.clear(); used=0; return false; };
    auto base=static_cast<uint8_t*>(g.descriptors.getCpuAddr());
    auto images=reinterpret_cast<dk::ImageDescriptor*>(base);
    auto samplers=reinterpret_cast<dk::SamplerDescriptor*>(base+0x20000);
    auto jobs=reinterpret_cast<uint32_t*>(base+0x40000);
    unsigned count=0,n=0;
    struct Source {
        unsigned length,address;
        const uint32_t *data;
        unsigned descriptor=0;
        const uint32_t *settings=nullptr;
    };
    std::unordered_map<unsigned,Source> sizes;
    for(const auto &r:sources.ranges) if(!r.vertex) sizes[r.start]={r.end-r.start,r.address,r.src};
    for(size_t i=0;i<records.size();i+=4)
        if(!records[i+2]) sizes[records[i]]={records[i+1]-records[i],records[i+3],w.data()+records[i]};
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
            unsigned width=t[1],height=t[2];
            auto &source=sizes.at(t[0]);
            // Repeated bindings of this exact packet descriptor have
            // already validated the bytes and emitted all decode work.
            if(source.settings && !memcmp(t+1,source.settings+1,7*sizeof(unsigned))) {
                memcpy(base+n*32,base+source.descriptor*32,32);
                memcpy(base+0x20000+n*32,base+0x20000+source.descriptor*32,32);
                continue;
            }
            source.settings=t;
            source.descriptor=n;
            unsigned len=source.length,address=source.address;
            auto src=source.data;
            if(!len || width<8 || height<8 || width>2048 || height>2048) return reset();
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
            unsigned stride=(width+15u)&~15u;
            dk::ImageLayout layout;
            dk::ImageLayoutMaker{g.device}.setDimensions(width,height).setFormat(DkImageFormat_RGBA8_Unorm)
                .setFlags(DkImageFlags_CustomTileSize).setTileSize(DkTileSize_OneGob).initialize(layout);
            if(!hit) {
                unsigned bytes=(layout.getSize()+511)&~511u;
                unsigned tiles=width*height/64;
                if(count+tiles>262144 || len%tiles) return reset();
                auto &prior=recent[address];
                uint32_t *previous=nullptr;
                if(prior && prior->packet!=packet && prior->width==width &&
                   prior->height==height && prior->fmt==t[3] && prior->source.size()==len) {
                    auto candidates=cache.equal_range(prior->key);
                    for(auto it=candidates.first;it!=candidates.second;++it) {
                        if(&it->second!=prior) continue;
                        auto node=cache.extract(it);
                        node.key()=key;
                        hit=&cache.insert(std::move(node))->second;
                        previous=hit->source.data();
                        break;
                    }
                }
                if(!hit) {
                    unsigned align=layout.getAlignment();
                    used=(used+align-1)&~(align-1);
                    if(used>g.texels.getSize() || bytes>g.texels.getSize()-used) return reset();
                    hit=&cache.emplace(key,Entry{used,width,height,t[3],{src,src+len}})->second;
                    used+=bytes;
                }
                hit->key=key;
                prior=hit;
                // Dense updates use one full interval. Sparse updates need
                // only the source tiles consumed by this packet's decoder.
                size_t mark=needed.size();
                unsigned firstJob=count;
                bool sparse=previous && len>=256;
                unchangedTiles+=emit_updates(src,previous,len,width,height,[&](unsigned x,unsigned y) {
                    auto j=jobs+4*count++;
                    // The native decoder runs on one aligned tile. ETC keeps
                    // the descriptor for its four compressed subblocks.
                    unsigned tile=((height-8-y)/8)*(width/8)+x/8;
                    unsigned start=t[0]+tile*(len/tiles);
                    if(sparse) {
                        if(count-firstJob>std::min(tiles/8,512u)) {
                            sparse=false;
                            needed.resize(mark);
                        } else {
                            unsigned end=start+len/tiles;
                            if(needed.size()>mark && needed.back().second==start)
                                needed.back().second=end;
                            else needed.emplace_back(start,end);
                        }
                    }
                    unsigned base=t[3]<12 ? start : d;
                    j[0]=base|(t[3]<<24);
                    j[1]=hit->offset/4; j[2]=x|(y<<16); j[3]=stride;
                });
                if(!sparse) needed.emplace_back(t[0],t[0]+len);
                ++decodedTextures;
            }
            hit->packet=packet;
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
        decodeTiles+=count;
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
