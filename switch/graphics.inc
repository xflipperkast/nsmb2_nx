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

// Render in the PICA surface coordinate system. All uploads, draws and
// readback conversions are ordered inside a single deko3d command list.
static void drawGraphics(Compute &g,const std::vector<uint32_t> &w,
                         const std::vector<uint32_t> &records,unsigned planes) {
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
    init(color,DkImageFormat_RGBA8_Unorm,0);
    init(depth,DkImageFormat_Z24S8,0x800000);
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
    bool sampled=prepareTextures(g,w,records);
    unsigned fast=0,slow=0,bound=0;
    unsigned slot=0;
    bool loadColor=!(planes&1),loadDepth=w[6] && !(planes&2);
    if(loadColor || loadDepth) {
        auto packet=static_cast<uint32_t*>(g.data.getCpuAddr());
        packet[8]=planes;
        convert(g.unpack);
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
    unsigned first=0;
    for(size_t i=0;i<records.size();i+=4) {
        if(!records[i+2]) continue;
        if(sampled) {
            unsigned mode=tev_mode(w.data()+records[i+1]+24,w[records[i]]&255);
            if(mode>g.programs.size()) mode=0;
            if(mode) ++fast; else ++slow;
            if(mode!=bound) {
                cmd.bindShaders(DkStageFlag_Fragment,{mode?&g.programs[mode-1]:&g.sampled});
                bound=mode;
            }
            cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(slot,slot),
                dkMakeTextureHandle(slot+1,slot+1),dkMakeTextureHandle(slot+2,slot+2)});
            slot+=3;
        }
        auto s=w.data()+records[i];
        unsigned count=(records[i+3]-records[i+2])/(s[12]?53:47)*3;
        if(!count) continue;
        DkScissor sc{0,0,width,height};
        if(s[22]==3) sc={s[23],s[24],std::min(width,s[25]+1)-s[23],std::min(height,s[26]+1)-s[24]};
        cmd.setScissors(0,{sc});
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
        cmd.draw(DkPrimitive_Triangles,count,1,first,0);
        first+=count;
    }
    specialized+=fast; generic+=slow;
    cmd.barrier(DkBarrier_Primitives,0);
    cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr()+48);
    cmd.copyImageToBuffer(cv,rect,cbuf);
    if(w[6]) cmd.copyImageToBuffer(dv,rect,zbuf);
    cmd.barrier(DkBarrier_Primitives,0);
    convert(g.pack);
}
