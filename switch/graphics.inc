// Accept a clear only after comparing the complete plane. Rows are tiled,
// but the pixel byte pattern repeats unchanged even for RGB8 and D24.
static unsigned clear_planes(const std::vector<uint32_t> &w,const uint8_t *color=nullptr,const uint8_t *depth=nullptr) {
    if(!w[7]) return 0;
    unsigned mask=0;
    for(unsigned i=0;i<2;++i) {
        unsigned bpp=w[5+i];
        if(!bpp) continue;
        size_t bytes=size_t(w[2])*w[3]*bpp;
        auto p=i ? depth : color;
        if(!p) p=reinterpret_cast<const uint8_t*>(w.data()+w[i]);
        if(!memcmp(p,p+bpp,bytes-bpp)) mask|=1u<<i;
    }
    return mask;
}

// Two adjacent trapezoids split along an arbitrary shared diagonal.
// The corner identities prove coverage in 1/16-pixel screen coordinates.
// Only accept the first four triangles, with unconditional RGB writes.
static bool replacesView(const std::vector<uint32_t>& w,const std::vector<uint32_t>& records) {
    unsigned n=0;
    for(size_t i=0;i<records.size() && n<4;i+=4) {
        if(!records[i+2]) continue;
        if(records[i+3]>>31) return false;
        unsigned light=w[records[i]+12];
        n+=(records[i+3]-records[i+2])/(light>1 ? 69 : light ? 54 : 48);
    }
    if(n<4) return false;
    if(w[2]!=256 || w[3]!=416 || !w[7] || w[7]>w.size() || w.size()-w[7]<12) return false;
    unsigned xy[12];
    for(unsigned j=0;j<12;j++) {
        unsigned idx=w[w[7]+j],t=idx>>2,k=idx&3;
        if(k>=3 || t+6>w.size() || w[t]+size_t(27)>w.size() || w[t+2]) return false;
        const auto *s=w.data()+w[t];
        if(s[2]!=1 || s[4]!=1 || (s[7]&7)!=7 || s[16] ||
           s[22]!=3 || s[23] || s[24] || s[25]!=239 || s[26]!=399) return false;
        if(s[8]!=0x01010000) {
            // Standard source-alpha blending reduces to replacement for
            // vertex * ETC1 with repeat wrapping and unit alpha and q.
            // Test every vertex so fades still load the destination.
            if(s[8]!=0x76760000 || s[0]!=(9u<<10 | 1u) ||
               w[t+1]+size_t(28)>w.size() || t+12+13*k>w.size()) return false;
            auto d=w.data()+w[t+1],v=w.data()+t+6+13*k;
            if(!d[0] || d[3]!=12 || d[4]!=2 || d[5]!=2 ||
               d[24]!=0 || d[25]!=0x33 || d[26]!=0xff || d[27]!=0x11 ||
               v[1]!=0x3f800000 || v[5]!=0x3f800000) return false;
        }
        xy[j]=w[t+3+k];
    }
    constexpr unsigned right=240*16, bottom=(400*16)<<16;
    unsigned a=xy[0], b=xy[1];
    if(a==right && (b&65535)==right && b<=bottom+right &&
       !(xy[2]&65535) && xy[2]<=bottom) {
        unsigned c=xy[2];
        const unsigned rotated[]={right,b,c,right,c,0,bottom,c,b,bottom,b,right+bottom};
        if(!memcmp(xy,rotated,sizeof rotated)) return true;
    }
    if(a>right || b<bottom || b>bottom+right) return false;
    const unsigned cover[]={a,b,bottom,a,bottom,0,right,right+bottom,b,right,b,a};
    return !memcmp(xy,cover,sizeof cover);
}

// The hardware sampler only touches decoded images. Raw texture bytes
// are consumed by decode jobs or by the generic unsampled fallback.
// Preserve packet offsets so cached packets stay byte-comparable.
template<class Copy>
static size_t stage_ranges(const std::vector<uint32_t> &records,size_t start,size_t end,
                           bool sampled,std::vector<std::pair<unsigned,unsigned>> &needed,Copy copy) {
    size_t saved=0;
    if(sampled) {
        std::sort(needed.begin(),needed.end());
        auto next=needed.begin();
        for(size_t i=0;i<records.size();i+=4) {
            if(records[i+2]) continue;
            unsigned a=records[i],b=records[i+1];
            if(b-a<256) continue;
            // A source can be shared by different descriptors. Copy the
            // union of requested intervals, even when they overlap.
            while(next!=needed.end() && next->first<a) ++next;
            unsigned cursor=a;
            while(next!=needed.end() && next->first<b) {
                if(cursor<next->first) {
                    if(start<cursor) copy(start,cursor);
                    saved+=(next->first-cursor)*4;
                    start=next->first;
                }
                cursor=std::max(cursor,next->second);
                ++next;
            }
            if(cursor<b) {
                if(start<cursor) copy(start,cursor);
                saved+=(b-cursor)*4;
                start=b;
            }
        }
    }
    if(start<end) copy(start,end);
    return saved;
}

// Expanded triangles carry their own state and material pointers in the
// index stream. Only fixed-function state and bound samplers must agree.
// Indexed model streams instead have one address per draw and cannot join.
static bool samePipeline(const unsigned *a,const unsigned *b) {
    return (a[12]>1)==(b[12]>1) && a[4]==b[4] && a[5]==b[5] &&
           !memcmp(a+7,b+7,3*sizeof(unsigned)) && !memcmp(a+16,b+16,11*sizeof(unsigned));
}
static bool sameSamplers(const unsigned *a,const unsigned *b) {
    for(unsigned i=0;i<24;i+=8)
        if(a[i]!=b[i] || (a[i] && memcmp(a+i+1,b+i+1,7*sizeof(unsigned)))) return false;
    return true;
}

// The last attribute is an instance constant containing the word address
// of this draw. Fixed PICA attributes also advance per instance (one draw).
static void bindModel(dk::CmdBuf &cmd,DkGpuAddr addr,const unsigned *data,
                      unsigned geometry,unsigned words) {
    constexpr DkVtxAttribSize sizes[][4]={
        {DkVtxAttribSize_1x8,DkVtxAttribSize_2x8,DkVtxAttribSize_3x8,DkVtxAttribSize_4x8},
        {DkVtxAttribSize_1x16,DkVtxAttribSize_2x16,DkVtxAttribSize_3x16,DkVtxAttribSize_4x16},
        {DkVtxAttribSize_1x32,DkVtxAttribSize_2x32,DkVtxAttribSize_3x32,DkVtxAttribSize_4x32}};
    constexpr DkVtxAttribType types[]={DkVtxAttribType_Sscaled,DkVtxAttribType_Uscaled,
                                     DkVtxAttribType_Sscaled,DkVtxAttribType_Float};
    std::array<DkVtxAttribState,8> attr{};
    std::array<DkVtxBufferState,8> buffers{};
    std::array<DkBufExtents,8> ranges{};
    unsigned base=geometry+388;
    for(unsigned i=0;i<7;i++) {
        unsigned offset=data[base+1+2*i],fmt=data[base+2+2*i];
        unsigned stride=fmt&255,type=(fmt>>8)&3;
        attr[i].bufferId=i;
        unsigned size=fmt>>10;
        // Fetch packed xyz through the native four-lane byte/short formats.
        // The shader consumes xyz only. Tint may use the implicit alpha.
        if(size==2 && type<3 && i!=2) size=3;
        attr[i].size=sizes[type<2 ? 0 : type-1][size];
        attr[i].type=types[type];
        attr[i].offset=offset&3;
        buffers[i]={stride?stride:16u,unsigned(!stride)};
        unsigned pos=4*base+(offset&~3u);
        ranges[i]={addr+pos,4*words-pos};
    }
    attr[7]={7,0,0,DkVtxAttribSize_1x32,DkVtxAttribType_Uint,0};
    buffers[7]={4,1};
    ranges[7]={addr+4*base,4};
    cmd.bindVtxBuffers(0,ranges);
    cmd.bindVtxAttribState(attr);
    cmd.bindVtxBufferState(buffers);
}

// Offsets are the Vertex semantic indices, in floats. The final stream
// advances per instance to keep the shared packet address out of each vertex.
static void bindMesh(dk::CmdBuf &cmd,DkGpuAddr addr,unsigned geometry,unsigned base,bool configure) {
    cmd.bindVtxBuffers(0,{DkBufExtents{addr+4*base,4*(0x400000u-base)},
                          DkBufExtents{addr+4*(geometry+3),4}});
    // A run of shaded meshes shares one interleaved Vertex declaration.
    // Only the stream bases advance until the next vertex mode change.
    if(!configure) return;
    constexpr DkVtxAttribSize sizes[]={DkVtxAttribSize_4x32,DkVtxAttribSize_4x32,
        DkVtxAttribSize_4x32,DkVtxAttribSize_4x32,DkVtxAttribSize_1x32,
        DkVtxAttribSize_3x32,DkVtxAttribSize_2x32};
    constexpr unsigned offsets[]={0,4,8,12,16,18,22};
    std::array<DkVtxAttribState,8> attr{};
    for(unsigned i=0;i<7;i++) {
        attr[i].offset=offsets[i]*4;
        attr[i].size=sizes[i];
        attr[i].type=DkVtxAttribType_Float;
    }
    attr[7]={1,0,0,DkVtxAttribSize_1x32,DkVtxAttribType_Uint,0};
    cmd.bindVtxAttribState(attr);
    cmd.bindVtxBufferState({DkVtxBufferState{96,0},DkVtxBufferState{4,1}});
}

// Render in the PICA surface coordinate system. All uploads, draws and
// readback conversions are ordered inside a single deko3d command list.
static void setupTargets(Compute &g,unsigned width,unsigned height,unsigned scale,
                         bool native16,dk::Image &color,dk::Image &depth,unsigned offset=0) {
    auto init=[&](dk::Image &img,DkImageFormat format,unsigned offset) {
        dk::ImageLayout layout;
        dk::ImageLayoutMaker maker{g.device};
        maker.setDimensions(width*scale,height*scale).setFormat(format);
        if(scale==4) maker.setFlags(DkImageFlags_UsageRender | DkImageFlags_CustomTileSize)
                          .setTileSize(DkTileSize_SixteenGobs);
        else maker.setFlags(DkImageFlags_UsageRender);
        maker.initialize(layout);
        if(layout.getSize()>0x800000-(offset%0x800000)) fatal("oversize render surface");
        img.initialize(layout,g.images,offset);
    };
    init(color,native16 ? DkImageFormat_BGR565_Unorm : DkImageFormat_RGBA8_Unorm,offset);
    init(depth,native16 ? DkImageFormat_Z16 : DkImageFormat_Z24S8,0x800000+offset);
}
static void convertSurface(Compute &g, dk::Shader &shader, unsigned width, unsigned height,bool border=false) {
    g.cmd.bindShaders(DkStageFlag_Compute,{&shader});
    g.cmd.bindStorageBuffer(DkStage_Compute,0,g.data.getGpuAddr(),g.data.getSize());
    if(border || &shader==&g.store4x)
        g.cmd.bindStorageBuffer(DkStage_Compute,1,g.images.getGpuAddr(),g.images.getSize());
    else g.cmd.bindStorageBuffer(DkStage_Compute,1,g.linear.getGpuAddr(),g.linear.getSize());
    g.cmd.bindStorageBuffer(DkStage_Compute,2,g.hd.getGpuAddr()+hdSlot*hdBytes,hdBytes);
    g.cmd.dispatchCompute(width/8,&shader==&g.store4x ? height/4 : height/8,1);
}

// The first block row includes the visible right edge after rotation.
// Use the image copy engine for this strip. Raw buffer reads there can
// scramble HUD glyphs on hardware. Keep the remaining 12 rows direct.
static void resolve4x(Compute &g, dk::ImageView &color, dk::ImageView &depth, bool hasDepth) {
    constexpr unsigned stripBytes=1024*128*2;
    DkImageRect strip{0,0,0,1024,128,1};
    auto base=g.linear.getGpuAddr();
    g.cmd.copyImageToBuffer(color,strip,DkCopyBuf{base,0,0});
    if(hasDepth) g.cmd.copyImageToBuffer(depth,strip,DkCopyBuf{base+stripBytes,0,0});
    g.cmd.barrier(DkBarrier_Primitives,0);
    g.cmd.bindStorageBuffer(DkStage_Compute,3,base,2*stripBytes);
    convertSurface(g,g.store4x,256,416);
}

// Reconstruct the views only when a guest read interrupts a split pass.
// g.images and the original packet remain owned until retire_draw returns.
static void exportIntermediate(Compute &g, bool hasDepth) {
    constexpr unsigned width=256,height=416;
    unsigned scale=passScale;
    constexpr bool native16=true;
    dk::Image color,depth;
    setupTargets(g,width,height,scale,native16,color,depth);
    dk::ImageView cv{color},dv{depth};
    DkImageRect rect{0,0,0,width*scale,height*scale,1};
    // A zero pitch asks deko3d for tightly packed rows (pitch is in bytes).
    DkCopyBuf cbuf{g.linear.getGpuAddr(),0,0};
    DkCopyBuf zbuf{g.linear.getGpuAddr()+0x400000,0,0};
    if(scale==4) return resolve4x(g,cv,dv,hasDepth);
    g.cmd.copyImageToBuffer(cv,rect,cbuf);
    if(hasDepth) g.cmd.copyImageToBuffer(dv,rect,zbuf);
    g.cmd.barrier(DkBarrier_Primitives,0);
    convertSurface(g,g.store16,width,height);
}
static void drawGraphics(Compute &g,const std::vector<uint32_t> &w,
                         const std::vector<uint32_t> &records,const TextureSources &sources,unsigned planes,bool native16,unsigned resident,unsigned scale,bool scanout,bool deferExport,const uint8_t *initialColor,const uint8_t *initialDepth) {
    auto &cmd=g.cmd;
    unsigned width=w[2],height=w[3];
    dk::Image color,depth;
    setupTargets(g,width,height,scale,native16,color,depth);
    dk::ImageView cv{color},dv{depth};
    DkImageRect rect{0,0,0,width*scale,height*scale,1};
    // A zero pitch asks deko3d for tightly packed rows (pitch is in bytes).
    DkCopyBuf cbuf{g.linear.getGpuAddr(),0,0};
    DkCopyBuf zbuf{g.linear.getGpuAddr()+0x400000,0,0};
    static std::vector<std::pair<unsigned,unsigned>> needed;
    needed.clear();
    bool sampled=prepareTextures(g,w,records,sources,needed);
    auto packet=static_cast<uint32_t*>(g.data.getCpuAddr());
    // Flush only ranges written to this packet. Bridge small holes to
    // avoid a cache maintenance call for every scattered texture tile.
    size_t dirtyStart=0,dirtyEnd=0;
    auto flush=[&] {
        g.data.flushCpuCache(dirtyStart*4,(dirtyEnd-dirtyStart)*4);
    };
    auto write=[&](size_t a,size_t b,const uint32_t *src) {
        if(a>dirtyEnd+4096) {
            flush();
            dirtyStart=a&~size_t(15);
        }
        memcpy(packet+a,src,(b-a)*4);
        dirtyEnd=(b+15)&~size_t(15);
    };
    auto copy=[&](size_t a,size_t b) { write(a,b,w.data()+a); };
    bool directPlanes=w[0]>=w.size();
    copy(0,directPlanes ? 9 : w[0]);
    unsigned skip=planes|resident;
    bool opaqueView=scale==4 && replacesView(w,records);
    bool border=opaqueView && !(skip&1) && (skip&2 || !w[6]);
    packet[8]=(passWide ? 64u : 0u) | (border ? 32u : 0u) | skip | (scale>1 ? (scanout ? 4u : 12u) : 0u) | (scale==4 ? 16u : 0u);
    size_t tail=w[1]+size_t(width)*height*w[6]/4;
    if(directPlanes) savedBytes+=stage_ranges(records,9,w.size(),sampled,needed,copy);
    if(!(skip&1)) write(w[0],w[1],reinterpret_cast<const uint32_t*>(initialColor));
    if(w[6] && !(skip&2)) write(w[1],tail,reinterpret_cast<const uint32_t*>(initialDepth));
    if(!directPlanes) savedBytes+=stage_ranges(records,tail,w.size(),sampled,needed,copy);
    savedBytes+=sources.stage(sampled,needed,write);
    flush();
    unsigned fast=0,slow=0,bound=0;
    unsigned slot=0;
    bool loadColor=!(skip&1),loadDepth=w[6] && !(skip&2);
    if(border) {
        convertSurface(g,g.load16,width,height,true);
        cmd.barrier(DkBarrier_Primitives,0);
    } else if(loadColor || loadDepth) {
        convertSurface(g,native16 ? g.load16 : g.unpack,width,height);
        cmd.barrier(DkBarrier_Primitives,0);
        if(loadColor) cmd.copyBufferToImage(cbuf,cv,rect);
        if(loadDepth) cmd.copyBufferToImage(zbuf,dv,rect);
        cmd.barrier(DkBarrier_Primitives,0);
    } else ++noImport;
    // One 4x RGB565 target uses less than half of each 8 MiB plane.
    // Duplicate only environment draws into those unused halves on one frame.
    dk::Image skyColor,skyDepth;
    if(grabSky)setupTargets(g,width,height,scale,native16,skyColor,skyDepth,0x400000);
    dk::ImageView skyView{grabSky?skyColor:color},skyZ{grabSky?skyDepth:depth};
    if(grabSky&&!skyContinue){
        cmd.bindRenderTargets({&skyView},&skyZ);
        cmd.clearColor(0,DkColorMask_RGBA,0.f,0.f,0.f,1.f);
        cmd.clearDepthStencil(true,1.f,0,0);
    }
    cmd.bindRenderTargets({&cv},w[6]?&dv:nullptr);
    cmd.setScissors(0,{DkScissor{0,0,width*scale,height*scale}});
    if(planes&1) {
        auto c=pica::fb_decode(w[4],initialColor);
        cmd.clearColor(0,DkColorMask_RGBA,c.r/255.f,c.g/255.f,c.b/255.f,c.a/255.f);
        ++cleared;
    }
    if(planes&2) {
        unsigned z;
        memcpy(&z,initialDepth,sizeof z);
        if(w[6]==2) z=((z&65535u)<<8)|((z>>8)&255u);
        cmd.clearDepthStencil(true,float(z&0xffffffu)/16777215.f,255,w[6]==4?z>>24:0);
        ++zClears;
    }
    cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr()+32);
    cmd.setViewports(0,{DkViewport{0,0,float(width*scale),float(height*scale),0,1}});
    cmd.bindShaders(DkStageFlag_GraphicsMask,{&g.vertex,sampled?&g.sampled:&g.fragment});
    for(auto stage:{DkStage_Vertex,DkStage_Fragment})
        cmd.bindStorageBuffer(stage,0,g.data.getGpuAddr(),g.data.getSize());
    cmd.bindRasterizerState(dk::RasterizerState{}.setDepthClampEnable(true).setCullMode(DkFace_None));
    cmd.bindMultisampleState(dk::MultisampleState{});
    constexpr DkCompareOp cmp[]={DkCompareOp_Never,DkCompareOp_Always,DkCompareOp_Equal,
        DkCompareOp_NotEqual,DkCompareOp_Less,DkCompareOp_Lequal,DkCompareOp_Greater,DkCompareOp_Gequal};
    constexpr DkBlendFactor factors[]={DkBlendFactor_Zero,DkBlendFactor_One,
        DkBlendFactor_SrcColor,DkBlendFactor_InvSrcColor,DkBlendFactor_DstColor,DkBlendFactor_InvDstColor,
        DkBlendFactor_SrcAlpha,DkBlendFactor_InvSrcAlpha,DkBlendFactor_DstAlpha,DkBlendFactor_InvDstAlpha,
        DkBlendFactor_ConstColor,DkBlendFactor_InvConstColor,DkBlendFactor_ConstAlpha,DkBlendFactor_InvConstAlpha,
        DkBlendFactor_SrcAlphaSaturate,DkBlendFactor_Zero};
    cmd.bindIdxBuffer(DkIdxFormat_Uint32,g.data.getGpuAddr()+4*w[7]);
    unsigned first=0,joined=0,diffuseOnly=0;
    unsigned vertexMode=0,cullMode=0;
    const unsigned *activeViewport=nullptr;
    const unsigned *lastState=nullptr,*lastTextures=nullptr;
    auto fragment=[&](size_t i,bool nativeZ) {
        auto s=w.data()+records[i];
        unsigned id=tev_mode(w.data()+records[i+1]+24,s[0]&255);
        if(!id) id=overlay_mode(w.data()+records[i+1]+24,s[0]&255);
        if(id && !s[13] && s[22]!=1) id=compact_mode(id,s[0]>>10);
        if(nativeZ && id>2*tevCount) id+=hotCount;
        return id<=g.programs.size() ? id : 0u;
    };
    for(size_t i=0;i<records.size();i+=4) {
        if(!records[i+2]) continue;
        // Indexed vertices already emit -clip.z with the original W.
        // PICA maps it to offset - scale * NDC depth. Leave W-buffer
        // and out-of-range transforms on the fragment-depth path.
        bool model=(records[i+3]>>31)!=0;
        auto viewport=model ? w.data()+w[records[i+2]+2] : nullptr;
        float vp[6]={};
        if(model) memcpy(vp,viewport,sizeof vp);
        float nearZ=vp[5],farZ=nearZ-vp[4];
        bool nativeZ=!model || (nearZ>=0 && nearZ<=1 && farZ>=0 && farZ<=1);
        if(sampled) {
            unsigned mode=fragment(i,nativeZ);
            if(mode>2*tevCount+hotCount) ++fixedDepth;
            if(mode>tevCount) ++compactDraws;
            if(mode) ++fast;
            else {
                ++slow;
                note_material(w.data()+records[i+1]+24,w[records[i]]&255);
            }
            if(mode!=bound) {
                cmd.bindShaders(DkStageFlag_Fragment,{mode?&g.programs[mode-1]:&g.sampled});
                bound=mode;
            }
            auto textures=w.data()+records[i+1];
            if(!lastTextures || !sameSamplers(lastTextures,textures)) {
                cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(slot,slot),
                    dkMakeTextureHandle(slot+1,slot+1),dkMakeTextureHandle(slot+2,slot+2)});
                lastTextures=textures;
            }
            slot+=3;
        }
        auto s=w.data()+records[i];
        unsigned end=records[i+3];
        unsigned count=model ? (end&0x0fffffffu) : (end-records[i+2])/(s[12]>1?69: s[12]?54:48)*3;
        if(!count) continue;
        // Padded surfaces are larger than the game's clip viewport.
        if(viewport && (!activeViewport || memcmp(activeViewport,viewport,sizeof vp))) {
            cmd.setViewports(0,{DkViewport{scale*vp[2],scale*vp[3],2*scale*vp[0],2*scale*vp[1],nativeZ?nearZ:0.f,nativeZ?farZ:1.f}});
        } else if(!model && activeViewport) {
            cmd.setViewports(0,{DkViewport{0,0,float(width*scale),float(height*scale),0,1}});
        }

        bool mesh=model && (end&0x40000000u);
        if(mesh) {
            bindMesh(cmd,g.data.getGpuAddr(),records[i+2],w[records[i+2]+4],vertexMode!=3);
            meshInputs+=count;
        } else if(model) bindModel(cmd,g.data.getGpuAddr(),w.data(),records[i+2],g.data.getSize()/4);
        else if(vertexMode>=2) {
            // Restore valid default attributes and disable the hardware streams.
            dkCmdBufBindVtxAttribState(cmd,nullptr,0);
            dkCmdBufBindVtxBufferState(cmd,nullptr,0);
        }
        unsigned nextMode=mesh ? 3 : model ? 2 : unsigned(s[12]>1);
        if(vertexMode!=nextMode) {
            vertexMode=nextMode;
            cmd.bindShaders(DkStageFlag_Vertex,{mesh?&g.meshVertex:model?&g.modelVertex:vertexMode?&g.litVertex:&g.vertex});
        }
        unsigned nextCull=model ? (end>>28)&3 : 0;
        if(cullMode!=nextCull || model!=(activeViewport!=nullptr)) {
            cullMode=nextCull;
            auto face=cullMode==1 ? DkFace_Back : cullMode==2 ? DkFace_Front : DkFace_None;
            cmd.bindRasterizerState(dk::RasterizerState{}.setDepthClampEnable(!model).setCullMode(face));
        }
        activeViewport=viewport;
        // Reuse only the fixed-function state. Each primitive still
        // selects its own shader constants, texture coordinates and flags.
        auto prev=lastState;
        lastState=s;
        if(!prev || memcmp(prev+22,s+22,5*sizeof(unsigned))) {
            DkScissor sc{0,0,width,height};
            if(s[22]==3) sc={s[23],s[24],std::min(width,s[25]+1)-s[23],std::min(height,s[26]+1)-s[24]};
            sc.x*=scale; sc.y*=scale; sc.width*=scale; sc.height*=scale;
            cmd.setScissors(0,{sc});
        }
        if(!prev || memcmp(prev+7,s+7,3*sizeof(unsigned))) {
            unsigned cfg=s[8],k=s[9];
            bool blend=cfg!=0x01010000;
            cmd.bindColorState(dk::ColorState{}.setBlendEnable(0,blend));
            cmd.bindColorWriteState(dk::ColorWriteState{}.setMask(0,s[7]));
            if(blend) {
                dk::BlendState b;
                b.setFactors(factors[(cfg>>16)&15],factors[(cfg>>20)&15],factors[(cfg>>24)&15],factors[cfg>>28]);
                b.setColorBlendOp(DkBlendOp(1+(cfg&7))).setAlphaBlendOp(DkBlendOp(1+((cfg>>8)&7)));
                cmd.bindBlendStates(0,{b});
                cmd.setBlendConst((k&255)/255.f,((k>>8)&255)/255.f,((k>>16)&255)/255.f,(k>>24)/255.f);
            }
        }
        if(!prev || prev[4]!=s[4] || prev[5]!=s[5] || memcmp(prev+16,s+16,6*sizeof(unsigned))) {
            dk::DepthStencilState ds;
            ds.setDepthTestEnable(w[6] && (s[4]!=1 || s[5])).setDepthWriteEnable(w[6] && s[5])
              .setDepthCompareOp(cmp[s[4]&7]).setStencilTestEnable(w[6] && s[16]);
            if(w[6] && s[16]) {
                auto fail=DkStencilOp(1+(s[18]&7)), zfail=DkStencilOp(1+((s[18]>>4)&7));
                auto pass=DkStencilOp(1+((s[18]>>8)&7));
                ds.setStencilFrontCompareOp(cmp[s[17]&7]).setStencilBackCompareOp(cmp[s[17]&7])
                  .setStencilFrontFailOp(fail).setStencilBackFailOp(fail)
                  .setStencilFrontDepthFailOp(zfail).setStencilBackDepthFailOp(zfail)
                  .setStencilFrontPassOp(pass).setStencilBackPassOp(pass);
                cmd.setStencil(DkFace_FrontAndBack,s[21],s[19],s[20]);
            }
            cmd.bindDepthStencilState(ds);
        }
        if(s[12]>1 && (w[s[12]]&128)) ++diffuseOnly;
        if(!model && sampled && bound) {
            for(size_t j=i+4;j<records.size();j+=4) {
                if(!records[j+2]) continue;
                auto next=w.data()+records[j];
                if((records[j+3]>>31) || !samePipeline(s,next) ||
                   !sameSamplers(lastTextures,w.data()+records[j+1]) || fragment(j,true)!=bound) break;
                unsigned stride=next[12]>1?69:next[12]?54:48;
                count+=(records[j+3]-records[j+2])/stride*3;
                slot+=3;
                i=j;
                ++joined;
            }
        }
        if(opaqueView && first==0 && count==12 && s[8]==0x76760000) {
            cmd.bindColorState(dk::ColorState{}.setBlendEnable(0,false));
            lastState=nullptr;
        }
        cmd.drawIndexed(DkPrimitive_Triangles,count,1,first,0,0);
        if(grabSky){
            auto tex=w.data()+records[i+1];
            unsigned id=tev_mode(tex+24,s[0]&255);
            if((id>=6&&id<=16)&&tex[1]<1024&&!(tex[1]==512&&tex[2]==512)){
                cmd.bindRenderTargets({&skyView},&skyZ);
                cmd.drawIndexed(DkPrimitive_Triangles,count,1,first,0,0);
                cmd.bindRenderTargets({&cv},&dv);
            }
        }
        first+=count;
    }
    combinedDraws+=joined; diffuseDraws+=diffuseOnly;
    specialized+=fast; generic+=slow;
    cmd.barrier(DkBarrier_Primitives,0);
    cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr()+48);
    if(grabSky&&!deferExport){
        cmd.copyImageToBuffer(skyView,rect,DkCopyBuf{g.sky.getGpuAddr(),0,0});
        cmd.barrier(DkBarrier_Primitives,0);
        skyQueued=true;grabSky=false;
    }
    if(deferExport) return;
    if(scale==4) return resolve4x(g,cv,dv,w[6]);
    cmd.copyImageToBuffer(cv,rect,cbuf);
    if(w[6]) cmd.copyImageToBuffer(dv,rect,zbuf);
    cmd.barrier(DkBarrier_Primitives,0);
    convertSurface(g,native16 ? g.store16 : g.pack,width,height);
}
