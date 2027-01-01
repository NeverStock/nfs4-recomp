// Switch GLES scene streaming. Collect a view before touching the GL
// buffers. Lighting and environment UVs can be reused as soon as emit
// returns. Each vertex is copied with the exact per-pass colour/UV.
// The depth-writing pass owns the silhouette. Later distance palettes
// supply the remaining light for the same surface, with no new coverage.
static constexpr int cutout_light=5;
static int scene_layer_blend(int blend,bool first,bool write_depth,bool cutout){
    if(first)return blend;
    if(blend<0&&write_depth&&cutout)return cutout_light;
    return blend==2?2:1;
}
static float scene_cutoff(int blend,bool cutout){
    return cutout&&(blend<0||blend==cutout_light)?.5f:0.f;
}
static void scene_blend(int blend){
    // Both halves of a mixed window use identical triangles. The opaque
    // frame has already written depth wherever it owns the pixel. At a
    // half-texel tie, let that one decision select the visible material.
    glDepthFunc(blend==cutout_light?GL_EQUAL:blend==nfs4switch::masked_glass?GL_LESS:GL_LEQUAL);
    if(blend<0){glDisable(GL_BLEND);return;}
    glEnable(GL_BLEND);
    glBlendEquation(blend==2?GL_FUNC_REVERSE_SUBTRACT:GL_FUNC_ADD);
    if(blend==cutout_light){
        // The shader has already divided out bilinear coverage. Applying
        // it again would darken the accepted side of the edge.
        glBlendFunc(GL_ONE,GL_ONE);
    }else if(blend==nfs4switch::masked_glass){
        // The solid pass already selected the frame at half coverage.
        // Fading the glass again here exposes the bright reflection below.
        glBlendColor(0,0,0,128.f/255.f);
        glBlendFunc(GL_CONSTANT_ALPHA,GL_ONE_MINUS_CONSTANT_ALPHA);
    }else glBlendFunc(GL_SRC_ALPHA,blend==0?GL_ONE_MINUS_SRC_ALPHA:GL_ONE);
}
struct ViewStream {
    using Matrix=scene_geometry::ClipBasis;
    struct Range {
        Matrix basis;
        std::array<float,4> arch;
        GLuint texture;
        int blend;
        bool two_sided,cutout,depth,car,baked;
        unsigned start,count;
    };
    std::vector<Range> ranges;
    std::vector<mesh::Vertex> vertices;
    struct Store { GLuint id=0;size_t capacity=0; };
    std::array<Store,3> stores{};
    unsigned cursor=0;

    // Reserve the initial grid during loading. Keep the usual growth path
    // for denser views and retain the same three GPU buffers across frames.
    void bind_store(Store& store,size_t bytes){
        if(!store.id)glGenBuffers(1,&store.id);
        glBindBuffer(GL_ARRAY_BUFFER,store.id);
        if(store.capacity<bytes){
            constexpr size_t quantum=128*1024;
            const auto capacity=((bytes+quantum-1)/quantum)*quantum;
            glBufferData(GL_ARRAY_BUFFER,capacity,nullptr,GL_STREAM_DRAW);
            if(const auto error=glGetError())unavailable("Switch scene stream resize",error);
            store.capacity=capacity;
        }
    }
    void prepare(){
        constexpr size_t initial=64*1024;
        ranges.reserve(512);
        vertices.reserve(initial);
        for(auto& store:stores)bind_store(store,initial*sizeof(mesh::Vertex));
        glBindBuffer(GL_ARRAY_BUFFER,0);
    }
    void release(){
        for(auto& store:stores){
            if(store.id)glDeleteBuffers(1,&store.id);
            store={};
        }
        cursor=0;
        std::vector<Range>().swap(ranges);
        std::vector<mesh::Vertex>().swap(vertices);
    }

    void append(GLuint texture,const Buffers& data,unsigned first,unsigned n,
                unsigned offset,unsigned size,bool both,bool keyed,int blend,
                const Matrix& basis,bool depth,bool car,bool baked,const u32* light,
                const mesh::Surface* uv,const std::array<float,4>* clip){
        const auto arch=clip?*clip:std::array<float,4>{};
        const auto start=unsigned(vertices.size());
        // Local indices may restart at zero for each published batch.
        // Check against the actual batch (including reflection ranges).
        // Append the final value once, including any dynamic attributes.
        for(unsigned i=0;i<size;++i){
            const auto j=data.order[offset+i];
            if(j>=n)unavailable("Switch scene index outside batch",j);
            auto v=data.points[first+j];
            if(uv){
                v.u=uv[j].u; v.v=uv[j].v; v.color=uv[j].color;
            }else if(light)v.color=light[j];
            vertices.push_back(v);
        }
        if(!ranges.empty()){
            auto& last=ranges.back();
            if(texture==last.texture && blend==last.blend && both==last.two_sided &&
               keyed==last.cutout && depth==last.depth && car==last.car &&
               baked==last.baked && arch==last.arch && basis==last.basis){
                last.count+=size;
                return;
            }
        }
        ranges.push_back({basis,arch,texture,blend,both,keyed,depth,car,baked,start,size});
    }
    void submit(){
        if(ranges.empty())return;
        // Leave recent views available to the GPU. Reuse storage as the
        // triangle count varies, with normal GL synchronization on wrap.
        auto& store=stores[cursor];
        cursor=(cursor+1)%stores.size();
        const size_t bytes=vertices.size()*sizeof(mesh::Vertex);
        bind_store(store,bytes);
        glBufferSubData(GL_ARRAY_BUFFER,0,bytes,vertices.data());
        if(const auto error=glGetError())unavailable("Switch scene stream upload",error);
        const auto& p=scene_program;
        glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,sizeof(mesh::Vertex),nullptr);
        glVertexAttribPointer(p.uv,2,GL_FLOAT,GL_FALSE,sizeof(mesh::Vertex),
                              reinterpret_cast<const void*>(offsetof(mesh::Vertex,u)));
        glVertexAttribPointer(p.color,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(mesh::Vertex),
                              reinterpret_cast<const void*>(offsetof(mesh::Vertex,color)));
        const Range* prev=nullptr;
        for(const auto& r:ranges){
            if(!prev||r.two_sided!=prev->two_sided){
                if(r.two_sided)glDisable(GL_CULL_FACE);
                else glEnable(GL_CULL_FACE);
            }
            if(!r.two_sided)winding(reflected_view&&!r.car);
            if(!prev||prev->depth!=r.depth||prev->car!=r.car){
                glDepthMask(r.depth?GL_TRUE:GL_FALSE);
                scene_mask(r.depth,r.car,false);
            }
            if(!prev||prev->blend!=r.blend){
                scene_blend(r.blend);
                glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,r.blend<0?GL_TRUE:GL_FALSE);
                glUniform1i(p.translucent,r.blend>=0);
            }
            if(!prev||prev->blend!=r.blend||prev->cutout!=r.cutout)
                glUniform1f(p.cutoff,scene_cutoff(r.blend,r.cutout));
            if(!prev||prev->arch!=r.arch)glUniform4fv(p.arch,1,r.arch.data());
            if(!prev||prev->basis!=r.basis)glUniformMatrix4fv(p.basis,1,GL_FALSE,r.basis.data());
            if(!prev||prev->texture!=r.texture)bind(0,r.texture);
            if(!prev||prev->baked!=r.baked)glUniform1f(p.light_scale,r.baked?1.f:2.f);
            glDrawArrays(GL_TRIANGLES,r.start,r.count);
            prev=&r;
        }
        if(prev&&(prev->blend==nfs4switch::masked_glass||prev->blend==cutout_light))
            glDepthFunc(GL_LEQUAL);
        ranges.clear();
        vertices.clear();
    }
};
static ViewStream& stream();
