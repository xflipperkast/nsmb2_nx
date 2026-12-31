// The generated program pointer identifies the exact DVLB, entry point,
// swizzles and Boolean mode. Preserve the assembler across partial draws.
template<bool dense=false,class Index>
static bool submit_model(const VertexLoader &loader,const OutputMap &map,
                         const std::vector<uint32_t> &unique,const std::vector<int32_t> &slot,
                         unsigned n,Index index_at) {
    if(!native || deferring || draw_log_state==2 || (!dense && unique.size()<32) ||
       unique.size()>65536 || n>262144 || !start_mesh(0)) return false;
    unsigned topology=(regs[PRIMITIVE_CONFIG]>>8)&3;
    bool list=topology==0 || topology==3;
    if(list ? (assembler.list_count || n%3) : (assembler.ready || assembler.next!=0)) return false;
    uint8_t reads[96]{};
    if(!map.model.direct || (map.model.second && !(vs.b&0x400)) ||
       prepare_skin(native,vs,nullptr)==native) return false;

    unsigned first,length;
    bool compact=false;
    if constexpr(dense) {
        // Keep the original hardware index order. Min/max over contiguous
        // byte or short streams vectorizes without a scatter table.
        unsigned lo=65535,hi=0;
        for(unsigned i=0;i<n;i++) {
            unsigned k=index_at(i);
            lo=std::min(lo,k); hi=std::max(hi,k);
        }
        first=lo;
        length=hi-lo+1;
        if(length<6 || length>n || length>65536) return false;
    } else {
        auto bounds=std::minmax_element(unique.begin(),unique.end());
        first=*bounds.first;
        length=*bounds.second-first+1;
        compact=length>2*unique.size();
    }
    IndexedModel model;
    model.program=native;
    model.mode=vs.b;
    model.output=map.model;
    memcpy(model.constants,vs.f,sizeof model.constants);
    VertexFeed feed(loader,(regs[VS_INPUT_CONFIG]&15)+1,
        regs[VS_INPUT_MAP_LO] | (uint64_t(regs[VS_INPUT_MAP_HI])<<32));
    ModelField fields[7];
    for(unsigned i=0;i<7;i++) {
        unsigned reg=model.reg(i);
        fields[i]={reinterpret_cast<const uint8_t*>(&feed.in[reg]),0,3,4};
        for(unsigned j=0;j<feed.count;j++) if(feed.fields[j].reg==reg) {
            auto &a=feed.fields[j].src;
            fields[i]={a.data,a.stride,a.type,a.count};
        }
    }
    model.vertexCount=dense ? length : unique.size();
    model_candidates+=model.vertexCount;
    if(!model.capture(fields,first,compact ? unique.size() : length,compact ? unique.data() : nullptr) ||
       !model.preparePalette(unique,first,compact)) return false;

    auto at=[&](unsigned i){
        unsigned index=index_at(i);
        return compact ? unsigned(slot[index]) : index-first;
    };
    auto &dst=model.indices;
    unsigned prev[2]{},next=0;
    if(list) {
        dst.resize(n);
        for(unsigned i=0;i<n;i++) dst[i]=at(i);
    } else {
        dst.reserve((n-2)*3);
        prev[0]=at(0); prev[1]=at(1);
        next=topology==1 ? 0 : 1;
        for(unsigned i=2;i<n;i++) {
            unsigned k=at(i);
            dst.push_back(prev[0]); dst.push_back(prev[1]); dst.push_back(k);
            prev[next]=k;
            if(topology==1) next^=1;
        }
    }
    if(!queue_model(std::move(model))) return false;
    // Desktop uses the final W to classify the scene. The fixed Switch
    // layout never reads it. Only a live strip/fan needs CPU vertices.
    if(!list) {
        auto shade_one=[&](unsigned k) {
            feed.read(compact ? unique[k] : first+k);
            return shade_mapped(feed.in,map,reads);
        };
        assembler.buffer[0]=shade_one(prev[0]);
        assembler.buffer[1]=shade_one(prev[1]);
        assembler.ready=true;
        assembler.next=next;
    }
    return true;
}

// Preserve complete lists, strips and fans as indexed draws even when a
// shader has no native model specialization. Skip trivially invisible
// triangles before uploading. The GPU clips and culls the remaining ones.
template<class Index>
static bool submit_shaded(const MeshEntry *mesh,const std::vector<Vertex> &vertices,const std::vector<uint8_t> &clip,
                          const std::vector<int32_t> &slot,unsigned n,Index index_at) {
    if(deferring || draw_log_state==2 || n<48 || n>262144 || !start_mesh(0)) return false;
    unsigned topology=(regs[PRIMITIVE_CONFIG]>>8)&3;
    bool list=topology==0 || topology==3;
    if(list ? (assembler.list_count || n%3) : (assembler.ready || assembler.next!=0)) return false;
    IndexedModel model{};
    auto &dst=model.indices;
    dst.reserve(list ? n : (n-2)*3);
    auto at=[&](unsigned i){ return unsigned(slot[index_at(i)]); };
    auto triangle=[&](unsigned a,unsigned b,unsigned c) {
        // Horizontal rejection uses the final vertex shader frustum in wide mode.
        if(clip[a]&clip[b]&clip[c]&(wideCandidate?~12u:~0u)) return true;
        // Handle crossings of the eye plane with the existing CPU clipper.
        if((clip[a]|clip[b]|clip[c])&64) return false;
        dst.push_back(a); dst.push_back(b); dst.push_back(c);
        return true;
    };
    unsigned prev[2]{},next=0;
    if(list) {
        for(unsigned i=0;i<n;i+=3) if(!triangle(at(i),at(i+1),at(i+2))) return false;
    } else {
        prev[0]=at(0); prev[1]=at(1);
        next=topology==1 ? 0 : 1;
        for(unsigned i=2;i<n;i++) {
            unsigned k=at(i);
            if(!triangle(prev[0],prev[1],k)) return false;
            prev[next]=k;
            if(topology==1) next^=1;
        }
    }
    if(!dst.empty()) {
        model.shaded=mesh ? mesh->vertices : std::make_shared<std::vector<Vertex>>(vertices);
        if(!queue_model(std::move(model))) return false;
    }
    if(!list) {
        assembler.buffer[0]=vertices[prev[0]];
        assembler.buffer[1]=vertices[prev[1]];
        assembler.ready=true;
        assembler.next=next;
    }
    return true;
}
