// Included beside Clockwork's private rasterizer types. Each job has a single
// target pair. Incompatible state ends the job before the CPU fallback runs.
using Words = std::vector<uint32_t>;
static uint32_t rgba_word(Rgba c) {
    return c.r | (uint32_t(c.g)<<8) | (uint32_t(c.b)<<16) | (uint32_t(c.a)<<24);
}

static bool eligible(const State &s) {
    if (s.wide || s.color_format > 4 ||
        (s.width | s.height) % 8 || (!s.blend && s.logic != 3)) return false;
    for (int i=0; i<s.tev_count; ++i) {
        auto &t=s.tev[i];
        if (t.ccomb==6 || t.ccomb==7) return false;
    }
    for (int i=0;i<3;i++) {
        const auto &t=s.tex[i];
        if (s.sample_tex[i] && ((t.width & (t.width-1)) || (t.height & (t.height-1)))) return false;
    }
    return true;
}

static bool submit_tiles(size_t first, size_t end) {
    const auto &s=batch[first].st;
    unsigned pixels=s.width*s.height;
    unsigned cb=s.color ? pixels*s.color_bpp : 0, db=s.depth ? pixels*s.depth_bpp : 0;
    static Words words;
    static Words records;
    records.clear();
    static std::vector<Words> tiles;
    unsigned count=pixels/64;
    // Keep an upper bound on render target storage and command list size.
    bool hardware=cb && s.width<=1024 && s.height<=1024 && end-first<=1024;
    static Words vertices;
    vertices.clear();
    if(hardware) count=0;
    tiles.resize(count);
    for (auto &tile:tiles) tile.clear();
    words.assign(8+count+1, 0);
    auto copy=[&](const void *ptr,unsigned bytes) {
        unsigned pos=words.size();
        if (bytes) {
            words.resize(pos+(bytes+3)/4);
            memcpy(words.data()+pos,ptr,bytes);
        }
        return pos;
    };
    words[0]=copy(s.color,cb);
    words[1]=copy(s.depth,db);
    words[2]=s.width; words[3]=s.height;
    words[4]=s.color_format; words[5]=cb ? s.color_bpp : 0;
    words[6]=db ? s.depth_bpp : 0;
    std::map<std::pair<const void *,unsigned>,unsigned> uploads;
    unsigned tris=0;
    for (size_t i=first;i<end;++i) {
        auto &d=batch[i];
        auto &st=d.st;
        unsigned state=words.size();
        words.insert(words.end(), {
            st.tev_count+0u, rgba_word(st.tev_buffer_init), st.alpha_test ? st.alpha_func : 1u, st.alpha_ref,
            st.depth_test ? st.depth_func : 1u, unsigned(st.depth_write), unsigned(st.wbuffer), st.write_mask,
            st.blend ? st.blend_cfg : 0x01010000u, rgba_word(st.blend_const), unsigned(st.tex2_uses_tex1), unsigned(st.tex0_projected)
        });
        words.insert(words.end(),{unsigned(st.lighting),unsigned(st.fog),unsigned(st.fog_flip),rgba_word(st.fog_color),
            unsigned(st.stencil),st.stencil_func,st.stencil_ops,st.stencil_ref,st.stencil_mask,st.stencil_write,
            st.scissor,unsigned(st.sx0),unsigned(st.sy0),unsigned(st.sx1),unsigned(st.sy1)});
        if (st.fog) copy(st.fog_lut,sizeof st.fog_lut);
        std::array<unsigned,8> descriptors[3];
        for (int k=0;k<3;++k) {
            auto &t=st.tex[k];
            unsigned offset=0;
            if (st.sample_tex[k]) {
                auto &pos=uploads[{t.data,t.bytes}];
                if (!pos) {
                    pos=copy(t.data,t.bytes);
                    records.insert(records.end(),{pos,unsigned(words.size()),0,0});
                }
                offset=pos;
            }
            // Texture descriptors are contiguous even when a texture was just uploaded.

            descriptors[k]={offset,t.width,t.height,t.format,unsigned(t.wrap_s),unsigned(t.wrap_t),
                            unsigned(t.mag_linear),rgba_word(t.border)};
        }
        unsigned textures=words.size();
        for (auto &desc:descriptors) words.insert(words.end(),desc.begin(),desc.end());
        for (int j=0;j<st.tev_count;++j) {
            auto &t=st.tev[j];
            for (int k=0;k<3;++k)
                words.push_back(t.csrc[k] | (t.asrc[k]<<4) | (t.cop[k]<<8) | (t.aop[k]<<12));
            words.push_back(t.ccomb | (t.acomb<<4) | (t.cscale<<8) | (t.ascale<<10) |
                            (t.update_color<<12) | (t.update_alpha<<13));
            words.push_back(rgba_word(t.constant));
        }
        unsigned geometry=words.size();
        for (auto &t:d.tris) {
            unsigned base=words.size();
            words.insert(words.end(),{state,textures,std::bit_cast<uint32_t>(1.f/float(t.area))});
            for (int j=0;j<3;++j) {
                if (std::abs(t.x[j])>16000 || std::abs(t.y[j])>16000) return false;
                int a=(j+1)%3,b=(j+2)%3;
                int dx=t.x[b]-t.x[a],dy=t.y[b]-t.y[a];
                words.insert(words.end(),{unsigned(-dy),unsigned(dx),unsigned(dy*t.x[a]-dx*t.y[a]),
                    unsigned(dy>0 || (!dy && dx<0) ? 0 : 1)});
            }
            for (auto &v:t.v) copy(&v.z,13*sizeof(float));
            words.insert(words.end(),{unsigned(t.minx),unsigned(t.maxx),unsigned(t.miny),unsigned(t.maxy)});
            if(hardware) {
                vertices.push_back(base);
                for(int j=0;j<3;j++)
                    vertices.push_back(uint16_t(t.x[j]) | (uint32_t(uint16_t(t.y[j]))<<16));
            } else {
            // Only dispatch a tile if each edge can pass at least one sample.
            // The maximum of a linear edge equation is at a corner.
            int bias[3];
            for(int j=0;j<3;++j) {
                const auto *e=&words[base+3+4*j];
                bias[j]=int(e[2])-int(e[3])+112*(std::max(0,int(e[0]))+std::max(0,int(e[1])));
            }
            for(int y=t.miny/8;y<=t.maxy/8;++y) {
                int row[3];
                for(int j=0;j<3;++j) row[j]=bias[j]+int(words[base+4+4*j])*(128*y+8);
                for(int x=t.minx/8;x<=t.maxx/8;++x) {
                    int px=128*x+8;
                    if ((row[0]+px*int(words[base+3]) |
                         row[1]+px*int(words[base+7]) |
                         row[2]+px*int(words[base+11]))>=0)
                        tiles[y*(s.width/8)+x].push_back(base);
                }
            }
            }
            ++tris;
            // Evaluate the game's lighting LUTs per vertex, then interpolate on the GPU.
            if (st.lighting) for (auto &v:t.v) {
                float q[4],view[3];
                float w=1.f/v.inv_w;
                for (int j=0;j<4;++j) q[j]=v.attr[11+j]*w;
                for (int j=0;j<3;++j) view[j]=v.attr[15+j]*w;
                Rgba a{},b{},tex[4]{};
                fragment_lighting(*st.light,q,view,tex,a,b);
                words.push_back(rgba_word(a));
                words.push_back(rgba_word(b));
            }
        }
        records.insert(records.end(),{state,textures,geometry,unsigned(words.size())});
        if (words.size()>0x400000) return false;
    }
    for (unsigned i=0;i<count;++i) {
        words[8+i]=words.size();
        words.insert(words.end(),tiles[i].begin(),tiles[i].end());
    }
    words[8+count]=words.size();
    if(hardware) {
        words[7]=words.size();
        words.insert(words.end(),vertices.begin(),vertices.end());
    }
    if (words.size()>0x400000) return false;
    return ::dispatch_tiles(words,records,s.color,cb,s.depth,db,tris);
}

static void render_tiles() {
    for (size_t i=0;i<batch.size();) {
        auto &s=batch[i].st;
        size_t end=i;
        while (end<batch.size()) {
            auto &n=batch[end].st;
            if (n.color!=s.color || n.depth!=s.depth || n.width!=s.width || n.height!=s.height ||
                n.color_format!=s.color_format || n.depth_format!=s.depth_format || !eligible(n)) break;
            ++end;
        }
        if (end>i && submit_tiles(i,end)) { i=end; continue; }
        if (end==i) ++end;
        for (;i<end;++i) {
            ::count_cpu(batch[i].tris.size());
            for (auto &t:batch[i].tris) rasterize(batch[i].st,t,t.miny,t.maxy);
        }
    }
}
