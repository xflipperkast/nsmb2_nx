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

// The caller freezes packet offsets before releasing the workers. Each
// slice owns its triangle records, vertex indices and lighting cache.
struct PackJob {
    const State *source;
    const Triangle *triangles;
    unsigned count,geometry,first,state,textures,vp;
    unsigned duplicates=0,lightHits=0,lightCalls=0,projected=0;
    bool valid=false;
    bool write(std::vector<uint32_t> &words) {
        struct Seen { const ScreenVertex *src; uint32_t id; };
        Seen seen[128]{};
        LightingCache lighting;
        auto &st=*source;
        for(unsigned i=0;i<count;i++) {
            const auto &t=triangles[i];
            bool gpuLight=words[state+12]>1;
            unsigned base=geometry+i*(gpuLight?69:st.lighting?54:48);
            auto index=words.data()+words[7]+3*(first+i);
            auto dst=words.data()+base;
            dst[0]=state; dst[1]=textures;
            dst[2]=t.area?0:vp;
            if(i && !(i%128)) memset(seen,0,sizeof seen);
            if(!t.area) {
                for(unsigned j=0;j<3;j++) {
                    const auto &v=t.v[j];
                    uint32_t bits[3];
                    memcpy(bits,&v,sizeof bits);
                    auto &prev=seen[(bits[0]*0x9e3779b9u+bits[1]*0x85ebca6bu+bits[2]*0xc2b2ae35u)>>25];
                    if(prev.src && !memcmp(prev.src,&v,st.lighting?sizeof(v):15*sizeof(float))) {
                        index[j]=prev.id;
                        ++duplicates;
                        continue;
                    }
                    index[j]=(base<<2)|j;
                    prev={&v,index[j]};
                    memcpy(dst+3+15*j,&v,15*sizeof(float));
                    if(gpuLight) memcpy(dst+48+7*j,v.attr+11,7*sizeof(float));
                    else if(st.lighting) {
                        // Raw quaternion and view are already before perspective division.
                        lightHits+=lighting.lookup(v,dst[48+2*j],dst[49+2*j],st,true);
                        ++lightCalls;
                    }
                }
                projected+=3;
            } else {
                for(unsigned j=0;j<3;j++) {
                    if(std::abs(t.x[j])>16000 || std::abs(t.y[j])>16000) return false;
                    index[j]=(base<<2)|j;
                    dst[3+j]=uint16_t(t.x[j]) | (uint32_t(uint16_t(t.y[j]))<<16);
                    memcpy(dst+6+13*j,&t.v[j].z,13*sizeof(float));
                    if(gpuLight) memcpy(dst+48+7*j,t.v[j].attr+11,7*sizeof(float));
                    else if(st.lighting) {
                        lightHits+=lighting.lookup(t.v[j],dst[45+2*j],dst[46+2*j],st);
                        ++lightCalls;
                    }
                }
            }
        }
        return true;
    }
};

// Recover from an unsupported lighting state, packet limit or queue failure.
// The rest of the batch might already refer to different guest registers.
static void expand_model(Draw &d) {
    if(!d.model) return;
    auto saved=cur;
    auto pending=std::move(triangles);
    triangles.clear();
    cur=d.st;
    auto vertices=d.model->replay();
    const auto &idx=d.model->indices;
    for(size_t i=0;i<idx.size();i+=3)
        draw_triangle(vertices[idx[i]],vertices[idx[i+1]],vertices[idx[i+2]]);
    d.tris=std::move(triangles);
    d.model.reset();
    triangles=std::move(pending);
    cur=saved;
}

static bool submit_tiles(size_t first, size_t end,const State *z) {
    const auto &s=batch[first].st;
    unsigned pixels=s.width*s.height;
    unsigned cb=s.color ? pixels*s.color_bpp : 0, db=z ? pixels*z->depth_bpp : 0;
    auto depth=z ? z->depth : nullptr;
    static Words words;
    static Words records;
    static TextureSources sources;
    sources.ranges.clear();
    sources.limit=0x400000;
    records.clear();
    static std::vector<Words> tiles;
    unsigned count=pixels/64;
    // Keep an upper bound on render target storage and command list size.
    bool hardware=cb && s.width<=1024 && s.height<=1024 && end-first<=1024;
    static std::vector<PackJob> jobs;
    jobs.clear();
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
    // The two LCD passes share a padded target. Stage their planes
    // directly from guest VRAM after the inline geometry and indices.
    bool directPlanes=hardware && s.width==256 && s.height==416;
    // Direct LCD inputs are first read by dispatch_tiles after its
    // fence. Let the CPU pack the next batch during the previous draw.
    if(!directPlanes) {
        if(cb) ::sync_source(s.color,cb);
        if(db) ::sync_source(depth,db);
        words[0]=copy(s.color,cb);
        words[1]=copy(depth,db);
    }
    words[2]=s.width; words[3]=s.height;
    words[4]=s.color_format; words[5]=cb ? s.color_bpp : 0;
    words[6]=db ? z->depth_bpp : 0;
    std::map<std::pair<const void *,unsigned>,unsigned> uploads;
    struct ModelRange { const IndexedModel *model; unsigned first; };
    static std::vector<ModelRange> models;
    models.clear();
    unsigned duplicates=0,tris=0,projected=0,lightHits=0,lightCalls=0;
    for (size_t i=first;i<end;++i) {
        auto &d=batch[i];
        if(!hardware) { expand_model(d); project_fallback(d); }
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
                    if(hardware) pos=sources.add(t.data,t.bytes,t.addr);
                    if(!pos) {
                        pos=copy(t.data,t.bytes);
                        records.insert(records.end(),{pos,unsigned(words.size()),0,t.addr});
                    }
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
        // Low ten bits retain stage count and UI mode. The rest are flat
        // fragment inputs, shared by every pixel of a primitive.
        if(hardware) {
            unsigned mask=unsigned(descriptors[0][0]!=0) |
                          (unsigned(descriptors[1][0]!=0)<<1) |
                          (unsigned(descriptors[2][0]!=0)<<2);
            unsigned flags=mask | ((words[state+2]&7)<<3) | ((words[state+3]&255)<<6)
                | (unsigned(st.fog)<<14) | (unsigned(st.scissor==1)<<15)
                | (unsigned(st.wbuffer)<<16) | (unsigned(st.tex0_projected)<<17)
                | (unsigned(st.tex2_uses_tex1)<<18) | (unsigned(st.lighting)<<19);
            words[state]|=flags<<10;
        }
        float viewport[]={st.half_w,st.half_h,st.vx,st.vy,st.depth_scale,st.depth_offset};
        unsigned vp=hardware ? copy(viewport,sizeof viewport) : 0;
        if(hardware && st.lighting) {
            unsigned lights=pack_lights(*st.light,words);
            words[state+12]=lights;
            // PICA source 2 is secondary fragment color. Conservatively
            // inspect all operands, including alpha and unused arguments.
            if(lights>1 && !(words[lights]&16u)) {
                bool secondary=false;
                for(int j=0;j<st.tev_count;j++) for(int k=0;k<3;k++)
                    secondary|=st.tev[j].csrc[k]==2 || st.tev[j].asrc[k]==2;
                if(!secondary) words[lights]|=128u;
            }
        }
        if(d.model && words[state+12]==1) expand_model(d);
        unsigned geometry=words.size();
        if(d.model) {
            const auto &model=*d.model;
            bool shaded=bool(model.shaded);
            static_assert(sizeof(Vertex)==96 && POS==0 && QUAT==4 && COLOR==8 &&
                          TEX0==12 && TEX1==14 && TEX0_W==16 && VIEW==18 && TEX2==22);
            size_t endWord=geometry+(shaded ? 5 :
                                     IndexedModel::header+model.stream.size());
            if(endWord>0x400000) return false;
            if(shaded) {
                // The batch retains the immutable mesh through dispatch.
                // Stage it directly into the hardware vertex buffer.
                auto ptr=reinterpret_cast<const uint8_t*>(model.shaded->data());
                unsigned base=sources.add(ptr,model.shaded->size()*sizeof(Vertex),0,true);
                if(!base) return false;
                words.insert(words.end(),{state,textures,vp,geometry,base});
            } else {
                words.insert(words.end(),{state,textures,vp,model.mode});
                copy(model.constants,sizeof model.constants);
                // The batch owns the packed input until dispatch. Keep
                // the seven fetch descriptors inline and send the payload
                // straight to GPU staging, just like shaded mesh input.
                constexpr unsigned headerWords=15;
                bool direct=directPlanes && model.stream.size()>=headerWords+256;
                unsigned base=copy(model.stream.data(),direct ? headerWords*4 : model.stream.size()*4);
                if(direct) {
                    auto ptr=reinterpret_cast<const uint8_t*>(model.stream.data()+headerWords);
                    unsigned dst=sources.add(ptr,(model.stream.size()-headerWords)*4,0,true);
                    if(dst<base+headerWords) return false;
                    for(unsigned k=1;k<headerWords;k+=2)
                        words[base+k]+=4*(dst-base-headerWords);
                }
                words[base]=geometry;
            }
            models.push_back({&model,tris});
            unsigned n=model.indices.size();
            tris+=n/3;
            // The high bit distinguishes model index counts from triangle packet ends.
            records.insert(records.end(),{state,textures,geometry,0x80000000u|(unsigned(shaded)<<30)|(st.cull<<28)|n});
            continue;
        }
        if(hardware) {
            unsigned stride=words[state+12]>1 ? 69 : st.lighting ? 54 : 48;
            if(d.tris.size()>(0x400000-std::min(geometry,0x400000u))/stride) return false;
            words.resize(geometry+d.tris.size()*stride);
            for(unsigned k=0;k<d.tris.size();k+=128) {
                unsigned length=std::min(128u,unsigned(d.tris.size())-k);
                jobs.push_back({&st,d.tris.data()+k,length,geometry+k*stride,tris+k,state,textures,vp});
            }
            tris+=d.tris.size();
        } else for(auto &t:d.tris) {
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
        if(words.size()+size_t(tris)*3>sources.limit) return false;
        words.resize(words.size()+tris*3);
        if(directPlanes) {
            unsigned base=(words.size()+15)&~15u;
            if(base+(cb+db)/4>sources.limit) return false;
            words[0]=base;
            words[1]=base+cb/4;
        }
        for(const auto &range:models) {
            auto out=words.data()+words[7]+3*range.first;
            memcpy(out,range.model->indices.data(),4*range.model->indices.size());
        }
        auto pack=[&](size_t a,size_t b) {
            for(;a<b;a++) jobs[a].valid=jobs[a].write(words);
        };
        if(tris>=384 && jobs.size()>=3) ::pack_parallel(jobs.size(),pack);
        else pack(0,jobs.size());
        for(const auto &job:jobs) {
            if(!job.valid) return false;
            lightHits+=job.lightHits;
            lightCalls+=job.lightCalls;
            projected+=job.projected;
            duplicates+=job.duplicates;
        }
    }
    if (words.size()>0x400000) return false;
    if(lightCalls) ::count_lighting(lightHits,lightCalls);
    if(duplicates) ::count_indexed(duplicates);
    if(projected) ::count_projected(projected);
    if(!::dispatch_tiles(words,records,sources,s.color,cb,depth,db,tris)) return false;
    for(const auto &range:models) model_vertices+=range.model->vertexCount;
    return true;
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
            if(!graphics && (n.depth!=s.depth || n.depth_format!=s.depth_format)) break;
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
            expand_model(batch[i]);
            project_fallback(batch[i]);
            ::count_cpu(batch[i].tris.size());
            for (auto &t:batch[i].tris) rasterize(batch[i].st,t,t.miny,t.maxy);
        }
    }
}
