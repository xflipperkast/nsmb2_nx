// Accept a clear only after comparing the complete plane. Rows are tiled,
// but the pixel byte pattern repeats unchanged even for RGB8 and D24.
static unsigned clear_planes(const std::vector<uint32_t> &w) {
    if(!w[7]) return 0;
    unsigned mask=0;
    for(unsigned i=0;i<2;++i) {
        unsigned bpp=w[5+i];
        if(!bpp) continue;
        size_t bytes=size_t(w[2])*w[3]*bpp;
        auto p=reinterpret_cast<const uint8_t*>(w.data()+w[i]);
        if(!memcmp(p,p+bpp,bytes-bpp)) mask|=1u<<i;
    }
    return mask;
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
static void bindMesh(dk::CmdBuf &cmd,DkGpuAddr addr,unsigned geometry,unsigned words) {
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
    unsigned base=geometry+4;
    cmd.bindVtxBuffers(0,{DkBufExtents{addr+4*base,4*(words-base)},
                          DkBufExtents{addr+4*(base-1),4}});
    cmd.bindVtxAttribState(attr);
    cmd.bindVtxBufferState({DkVtxBufferState{96,0},DkVtxBufferState{4,1}});
}

// Render in the PICA surface coordinate system. All uploads, draws and
// readback conversions are ordered inside a single deko3d command list.
static void drawGraphics(Compute &g,const std::vector<uint32_t> &w,
                         const std::vector<uint32_t> &records,unsigned planes,bool native16,unsigned resident) {
    auto &cmd=g.cmd;
    unsigned width=w[2],height=w[3];
    dk::Image color,depth;
    auto init=[&](dk::Image &img,DkImageFormat format,unsigned offset) {
        dk::ImageLayout layout;
        dk::ImageLayoutMaker{g.device}.setDimensions(width,height).setFormat(format)
            .setFlags(DkImageFlags_UsageRender).initialize(layout);
        if(layout.getSize()>0x800000) fatal("oversize render surface");
        img.initialize(layout,g.images,offset);
    };
    init(color,native16 ? DkImageFormat_BGR565_Unorm : DkImageFormat_RGBA8_Unorm,0);
    init(depth,native16 ? DkImageFormat_Z16 : DkImageFormat_Z24S8,0x800000);
    dk::ImageView cv{color},dv{depth};
    DkImageRect rect{0,0,0,width,height,1};
    // A zero pitch asks deko3d for tightly packed rows (pitch is in bytes).
    DkCopyBuf cbuf{g.linear.getGpuAddr(),0,0};
    DkCopyBuf zbuf{g.linear.getGpuAddr()+0x400000,0,0};
    auto convert=[&](dk::Shader &shader) {
        cmd.bindShaders(DkStageFlag_Compute,{&shader});
        cmd.bindStorageBuffer(DkStage_Compute,0,g.data.getGpuAddr(),g.data.getSize());
        cmd.bindStorageBuffer(DkStage_Compute,1,g.linear.getGpuAddr(),g.linear.getSize());
        cmd.dispatchCompute(width/8,height/8,1);
    };
    static std::vector<std::pair<unsigned,unsigned>> needed;
    needed.clear();
    bool sampled=prepareTextures(g,w,records,needed);
    auto packet=static_cast<uint32_t*>(g.data.getCpuAddr());
    auto copy=[&](size_t a,size_t b) {
        memcpy(packet+a,w.data()+a,(b-a)*4);
    };
    copy(0,w[0]);
    unsigned skip=planes|resident;
    packet[8]=skip;
    if(!(skip&1)) copy(w[0],w[1]);
    size_t tail=w[1]+size_t(width)*height*w[6]/4;
    if(w[6] && !(skip&2)) copy(w[1],tail);
    savedBytes+=stage_ranges(records,tail,w.size(),sampled,needed,copy);
    unsigned fast=0,slow=0,bound=0;
    unsigned slot=0;
    bool loadColor=!(skip&1),loadDepth=w[6] && !(skip&2);
    if(loadColor || loadDepth) {
        convert(native16 ? g.load16 : g.unpack);
        cmd.barrier(DkBarrier_Primitives,0);
        if(loadColor) cmd.copyBufferToImage(cbuf,cv,rect);
        if(loadDepth) cmd.copyBufferToImage(zbuf,dv,rect);
        cmd.barrier(DkBarrier_Primitives,0);
    } else ++noImport;
    cmd.bindRenderTargets({&cv},w[6]?&dv:nullptr);
    cmd.setScissors(0,{DkScissor{0,0,width,height}});
    if(planes&1) {
        auto c=pica::fb_decode(w[4],reinterpret_cast<const uint8_t*>(w.data()+w[0]));
        cmd.clearColor(0,DkColorMask_RGBA,c.r/255.f,c.g/255.f,c.b/255.f,c.a/255.f);
        ++cleared;
    }
    if(planes&2) {
        unsigned z=w[w[1]];
        if(w[6]==2) z=((z&65535u)<<8)|((z>>8)&255u);
        cmd.clearDepthStencil(true,float(z&0xffffffu)/16777215.f,255,w[6]==4?z>>24:0);
        ++zClears;
    }
    cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr()+32);
    cmd.setViewports(0,{DkViewport{0,0,float(width),float(height),0,1}});
    cmd.bindShaders(DkStageFlag_GraphicsMask,{&g.vertex,sampled?&g.sampled:&g.fragment});
    for(auto stage:{DkStage_Vertex,DkStage_Fragment})
        cmd.bindStorageBuffer(stage,0,g.data.getGpuAddr(),g.data.getSize());
    cmd.bindRasterizerState(dk::RasterizerState{}.setCullMode(DkFace_None));
    cmd.bindMultisampleState(dk::MultisampleState{});
    constexpr DkCompareOp cmp[]={DkCompareOp_Never,DkCompareOp_Always,DkCompareOp_Equal,
        DkCompareOp_NotEqual,DkCompareOp_Less,DkCompareOp_Lequal,DkCompareOp_Greater,DkCompareOp_Gequal};
    constexpr DkBlendFactor factors[]={DkBlendFactor_Zero,DkBlendFactor_One,
        DkBlendFactor_SrcColor,DkBlendFactor_InvSrcColor,DkBlendFactor_DstColor,DkBlendFactor_InvDstColor,
        DkBlendFactor_SrcAlpha,DkBlendFactor_InvSrcAlpha,DkBlendFactor_DstAlpha,DkBlendFactor_InvDstAlpha,
        DkBlendFactor_ConstColor,DkBlendFactor_InvConstColor,DkBlendFactor_ConstAlpha,DkBlendFactor_InvConstAlpha,
        DkBlendFactor_SrcAlphaSaturate,DkBlendFactor_Zero};
    cmd.bindIdxBuffer(DkIdxFormat_Uint32,g.data.getGpuAddr()+4*w[7]);
    unsigned first=0;
    unsigned vertexMode=0,cullMode=0;
    const unsigned *activeViewport=nullptr;
    const unsigned *lastState=nullptr,*lastTextures=nullptr;
    for(size_t i=0;i<records.size();i+=4) {
        if(!records[i+2]) continue;
        if(sampled) {
            unsigned mode=tev_mode(w.data()+records[i+1]+24,w[records[i]]&255);
            auto state=w.data()+records[i];
            if(mode && !state[13] && state[22]!=1) {
                mode+=g.programs.size()/2;
                ++compactDraws;
            }
            if(mode>g.programs.size()) mode=0;
            if(mode) ++fast; else ++slow;
            if(mode!=bound) {
                cmd.bindShaders(DkStageFlag_Fragment,{mode?&g.programs[mode-1]:&g.sampled});
                bound=mode;
            }
            auto textures=w.data()+records[i+1];
            if(!lastTextures || memcmp(lastTextures,textures,24*sizeof(unsigned))) {
                cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(slot,slot),
                    dkMakeTextureHandle(slot+1,slot+1),dkMakeTextureHandle(slot+2,slot+2)});
                lastTextures=textures;
            }
            slot+=3;
        }
        auto s=w.data()+records[i];
        unsigned end=records[i+3];
        bool model=(end>>31)!=0;
        unsigned count=model ? (end&0x0fffffffu) : (end-records[i+2])/(s[12]>1?69: s[12]?54:48)*3;
        if(!count) continue;
        // Padded surfaces are larger than the game's clip viewport.
        auto viewport=model ? w.data()+w[records[i+2]+2] : nullptr;
        if(viewport && (!activeViewport || memcmp(activeViewport,viewport,16))) {
            float vp[4];
            memcpy(vp,viewport,sizeof vp);
            cmd.setViewports(0,{DkViewport{vp[2],vp[3],2*vp[0],2*vp[1],0,1}});
        } else if(!model && activeViewport) {
            cmd.setViewports(0,{DkViewport{0,0,float(width),float(height),0,1}});
        }
        activeViewport=viewport;
        bool mesh=model && (end&0x40000000u);
        if(mesh) {
            bindMesh(cmd,g.data.getGpuAddr(),records[i+2],w.size());
            meshInputs+=count;
        } else if(model) bindModel(cmd,g.data.getGpuAddr(),w.data(),records[i+2],w.size());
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
        if(cullMode!=nextCull) {
            cullMode=nextCull;
            auto face=cullMode==1 ? DkFace_Back : cullMode==2 ? DkFace_Front : DkFace_None;
            cmd.bindRasterizerState(dk::RasterizerState{}.setCullMode(face));
        }
        // Reuse only the fixed-function state. Each primitive still
        // selects its own shader constants, texture coordinates and flags.
        auto prev=lastState;
        lastState=s;
        if(!prev || memcmp(prev+22,s+22,5*sizeof(unsigned))) {
            DkScissor sc{0,0,width,height};
            if(s[22]==3) sc={s[23],s[24],std::min(width,s[25]+1)-s[23],std::min(height,s[26]+1)-s[24]};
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
        cmd.drawIndexed(DkPrimitive_Triangles,count,1,first,0,0);
        first+=count;
    }
    specialized+=fast; generic+=slow;
    cmd.barrier(DkBarrier_Primitives,0);
    cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr()+48);
    cmd.copyImageToBuffer(cv,rect,cbuf);
    if(w[6]) cmd.copyImageToBuffer(dv,rect,zbuf);
    cmd.barrier(DkBarrier_Primitives,0);
    convert(native16 ? g.store16 : g.pack);
}
