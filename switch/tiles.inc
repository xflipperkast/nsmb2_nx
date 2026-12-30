// Included beside Clockwork's private rasterizer types. Each job has a single
// target pair. Incompatible state ends the job before the CPU fallback runs.
using Words = std::vector<uint32_t>;
static uint32_t rgba_word(Rgba c) {
    return c.r | (uint32_t(c.g)<<8) | (uint32_t(c.b)<<16) | (uint32_t(c.a)<<24);
}

// Recognize the UI's two constant colors modulated by one texture and
// vertex color. Only accept the exact operators, masks and buffer updates.
static unsigned ui_combiner(const unsigned *p) {
    if(p[8] || p[5]!=0xff || p[13] || p[10]!=0xff ||
       p[18]!=0x11 || p[23]!=0x88 || p[22]!=0xff ||
       p[28]!=0x11 || p[25]!=0 || p[26]!=0xff) return 0;
    if(p[15]==0xee && p[16]==0x1133 && p[20]==0xee && p[21]==0x33) return 1;
    if(p[16]==0xee && p[21]==0xee) {
        if(p[15]==0x133 && p[20]==0x1033) return 2;
        if(p[15]==0x33 && p[20]==0x1133) return 3;
    }
    return 0;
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

// area==0 marks an unprojected primitive. setup() never emits zero area.
// Preserve clip-space coordinates until the native vertex stage.
static void queue_projection(const Vertex &v0,const Vertex &v1,const Vertex &v2) {
    const Vertex *in[]={&v0,&v1,&v2};
    if(cur.cull==1 || cur.cull==2) {
        const float *a=v0.a,*b=v1.a,*c=v2.a;
        float winding=a[0]*(b[1]*c[3]-b[3]*c[1])+a[1]*(b[3]*c[0]-b[0]*c[3])
                     +a[3]*(b[0]*c[1]-b[1]*c[0]);
        if(cur.cull==1 ? winding>=0 : winding<=0) return;
    }
    auto &t=triangles.emplace_back();
    for(unsigned i=0;i<3;i++) {
        const float *a=in[i]->a;
        auto &v=t.v[i];
        v.x=a[POS]; v.y=a[POS+1]; v.z=a[POS+2]; v.inv_w=a[POS+3];
        memcpy(v.attr,a+COLOR,8*sizeof(float));
        v.attr[8]=a[TEX2]; v.attr[9]=a[TEX2+1]; v.attr[10]=a[TEX0_W];
        if(cur.lighting) {
            memcpy(v.attr+11,a+QUAT,4*sizeof(float));
            memcpy(v.attr+15,a+VIEW,3*sizeof(float));
        }
    }
}

// Rebuild ordinary triangles if a batch exceeds native packet limits.
static void project_fallback(Draw &draw) {
    auto saved=cur;
    cur=draw.st;
    std::erase_if(draw.tris,[](Triangle &t) {
        if(t.area) return false;
        ScreenVertex v[3]{};
        for(unsigned j=0;j<3;j++) {
            auto &a=t.v[j];
            float q=1.f/a.inv_w;
            v[j].x=(a.x*q+1)*cur.half_w+cur.vx;
            v[j].y=(a.y*q+1)*cur.half_h+cur.vy;
            v[j].z=cur.depth_offset+a.z*q*cur.depth_scale;
            v[j].inv_w=q;
            for(int k=0;k<(cur.lighting?18:11);k++) v[j].attr[k]=a.attr[k]*q;
        }
        return !setup(v[0],v[1],v[2],t);
    });
    cur=saved;
}

// The light registers and LUTs remain latched during one draw. Compare
// all eight input floats by bits, including signed zeros, before reuse.
struct LightingCache {
    struct Entry {
        float inv,attr[7];
        unsigned a,b;
    };
    Entry slots[128];
    uint64_t valid[2]{};
    bool lookup(const ScreenVertex &v,unsigned &a,unsigned &b,const State &st,bool raw=false) {
        float inv=raw?1.f:v.inv_w;
        uint32_t hash=std::bit_cast<uint32_t>(inv);
        for(int i=11;i<18;i++) hash=(hash^std::bit_cast<uint32_t>(v.attr[i]))*16777619u;
        unsigned index=hash>>25;
        uint64_t mask=1ULL<<(index&63);
        auto &e=slots[index];
        auto &bits=valid[index/64];
        bool hit=(bits&mask) && !memcmp(&e.inv,&inv,sizeof(float)) &&
                 !memcmp(e.attr,v.attr+11,sizeof e.attr);
        if(!hit) {
            float q[4],view[3],w=1.f/inv;
            for(int j=0;j<4;j++) q[j]=v.attr[11+j]*w;
            for(int j=0;j<3;j++) view[j]=v.attr[15+j]*w;
            Rgba primary{},secondary{},tex[4]{};
            fragment_lighting(*st.light,q,view,tex,primary,secondary);
            e.inv=inv;
            memcpy(e.attr,v.attr+11,sizeof e.attr);
            e.a=rgba_word(primary);
            e.b=rgba_word(secondary);
            bits|=mask;
        }
        a=e.a;
        b=e.b;
        return hit;
    }
};

static bool submit_tiles(size_t first, size_t end,const State *z) {
    const auto &s=batch[first].st;
    unsigned pixels=s.width*s.height;
    unsigned cb=s.color ? pixels*s.color_bpp : 0, db=z ? pixels*z->depth_bpp : 0;
    auto depth=z ? z->depth : nullptr;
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
    if(cb) ::sync_source(s.color,cb);
    if(db) ::sync_source(depth,db);
    words[0]=copy(s.color,cb);
    words[1]=copy(depth,db);
    words[2]=s.width; words[3]=s.height;
    words[4]=s.color_format; words[5]=cb ? s.color_bpp : 0;
    words[6]=db ? z->depth_bpp : 0;
    std::map<std::pair<const void *,unsigned>,unsigned> uploads;
    unsigned tris=0,projected=0,lightHits=0,lightCalls=0;
    for (size_t i=first;i<end;++i) {
        auto &d=batch[i];
        if(!hardware) project_fallback(d);
        auto &st=d.st;
        unsigned state=words.size();
        words.insert(words.end(), {
            st.tev_count+0u, rgba_word(st.tev_buffer_init), st.alpha_test ? st.alpha_func : 1u, st.alpha_ref,
            st.depth && st.depth_test ? st.depth_func : 1u, unsigned(st.depth && st.depth_write), unsigned(st.wbuffer), st.write_mask,
            st.blend ? st.blend_cfg : 0x01010000u, rgba_word(st.blend_const), unsigned(st.tex2_uses_tex1), unsigned(st.tex0_projected)
        });
        words.insert(words.end(),{unsigned(st.lighting),unsigned(st.fog),unsigned(st.fog_flip),rgba_word(st.fog_color),
            unsigned(st.depth && st.stencil),st.stencil_func,st.stencil_ops,st.stencil_ref,st.stencil_mask,st.stencil_write,
            st.scissor,unsigned(st.sx0),unsigned(st.sy0),unsigned(st.sx1),unsigned(st.sy1)});
        if (st.fog) copy(st.fog_lut,sizeof st.fog_lut);
        std::array<unsigned,8> descriptors[3];
        for (int k=0;k<3;++k) {
            auto &t=st.tex[k];
            unsigned offset=0;
            if (st.sample_tex[k]) {
                auto &pos=uploads[{t.data,t.bytes}];
                if (!pos) {
                    ::sync_source(t.data,t.bytes);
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
        if(hardware && st.tev_count==6)
            words[state]|=ui_combiner(words.data()+textures+24)<<8;
        float viewport[]={st.half_w,st.half_h,st.vx,st.vy,st.depth_scale,st.depth_offset};
        unsigned vp=hardware ? copy(viewport,sizeof viewport) : 0;
        unsigned geometry=words.size();
        LightingCache lighting;
        // Only the fallback consumes edge equations and bounding boxes.
        unsigned stride=st.lighting ? 53 : 47;
        if(hardware) {
            if(d.tris.size()>(0x400000-std::min(geometry,0x400000u))/stride) return false;
            words.resize(geometry+d.tris.size()*stride);
        }
        unsigned next=geometry;
        for (auto &t:d.tris) {
            if(hardware) {
                unsigned base=next;
                next+=stride;
                auto dst=words.data()+base;
                dst[0]=state; dst[1]=textures;
                if(!t.area) {
                    for(unsigned j=0;j<3;j++) {
                        memcpy(dst+2+15*j,&t.v[j],15*sizeof(float));
                        if(st.lighting) {
                            // Raw quaternion and view are already before perspective division.
                            auto &v=t.v[j];
                            lightHits+=lighting.lookup(v,dst[47+2*j],dst[48+2*j],st,true);
                            ++lightCalls;
                        }
                    }
                    vertices.insert(vertices.end(),{base|0x80000000u,vp,0,0});
                    projected+=3;
                } else {
                    vertices.push_back(base);
                    for(unsigned j=0;j<3;j++) {
                        if(std::abs(t.x[j])>16000 || std::abs(t.y[j])>16000) return false;
                        vertices.push_back(uint16_t(t.x[j]) | (uint32_t(uint16_t(t.y[j]))<<16));
                        memcpy(dst+2+13*j,&t.v[j].z,13*sizeof(float));
                        if(st.lighting) {
                            lightHits+=lighting.lookup(t.v[j],dst[41+2*j],dst[42+2*j],st);
                            ++lightCalls;
                        }
                    }
                }
                ++tris;
                continue;
            }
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
    if(lightCalls) ::count_lighting(lightHits,lightCalls);
    if(projected) ::count_projected(projected);
    return ::dispatch_tiles(words,records,s.color,cb,depth,db,tris);
}

static void render_tiles() {
    for (size_t i=0;i<batch.size();) {
        auto &s=batch[i].st;
        size_t end=i;
        const State *z=nullptr;
        unsigned merged=0;
        bool graphics=s.color && s.width<=1024 && s.height<=1024;
        while (end<batch.size()) {
            auto &n=batch[end].st;
            if(n.color!=s.color || n.width!=s.width || n.height!=s.height ||
               n.color_format!=s.color_format || !eligible(n)) break;
            // Keep a single depth attachment through color-only overlays.
            // Draws without a depth buffer explicitly disable all Z/S operations.
            if((!graphics || s.depth) && (n.depth!=s.depth || n.depth_format!=s.depth_format)) break;
            if(graphics && end-i==1024) break;
            if(n.depth && (!graphics || n.depth_test || n.depth_write || n.stencil)) {
                if(z && (n.depth!=z->depth || n.depth_format!=z->depth_format)) break;
                z=&n;
            }
            if(end>i && batch[end-1].st.depth!=n.depth) ++merged;
            ++end;
        }
        if(end>i && submit_tiles(i,end,z)) {
            if(merged) ::count_merge(merged);
            i=end; continue;
        }
        ::finish_draw();
        if (end==i) ++end;
        for (;i<end;++i) {
            project_fallback(batch[i]);
            ::count_cpu(batch[i].tris.size());
            for (auto &t:batch[i].tris) rasterize(batch[i].st,t,t.miny,t.maxy);
        }
    }
}
