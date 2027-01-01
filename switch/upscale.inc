// The two scan-out pages are always native. Only the current camera pass
// borrows a smaller color/depth/stencil surface. Resolve it before the HUD.
#include "upscale_shaders.inc"
struct RaceScale {
    struct Filter {
        GLuint id=0;
        GLint size=-1;
        bool init(const char* source){
            id=program(shader::FullscreenVs120,source,false,true);
            if(!id)return false;
            size=glGetUniformLocation(id,"uInputSize");
            glUseProgram(id);
            glUniform1i(glGetUniformLocation(id,"uInput"),0);
            return size>=0;
        }
        void draw(const Target& src,const Target& dst)const{
            glBindFramebuffer(GL_FRAMEBUFFER,dst.fbo);
            glViewport(0,0,dst.pixel_w,dst.pixel_h);
            glUseProgram(id);
            bind(0,src.color);
            glUniform2f(size,src.pixel_w,src.pixel_h);
            glDrawArrays(GL_TRIANGLE_STRIP,0,4);
        }
        void release(){
            if(id)glDeleteProgram(id);
            id=0;
        }
    } filter,sharpen;
    // Keep one spare color attachment. The original page retains its depth
    // and stencil buffers, and pending camera work stays on the GPU.
    GLuint aa_program=0,aa_color=0;
    GLint aa_mode=-1;
    bool aa_reported=false;
    Target scene,intermediate;
    Target* page=nullptr;
    unsigned mode=0;
    bool prepared=false,awaiting_camera=false;

    static void destroy(Target& surface){
        if(surface.fbo)glDeleteFramebuffers(1,&surface.fbo);
        if(surface.depth)glDeleteRenderbuffers(1,&surface.depth);
        if(surface.color)glDeleteTextures(1,&surface.color);
        surface={};
    }
    void release(){
        if(page)finish();
        if(aa_color)glDeleteTextures(1,&aa_color);
        if(aa_program)glDeleteProgram(aa_program);
        aa_color=aa_program=0;
        aa_reported=false;
        destroy(scene);
        destroy(intermediate);
        filter.release();
        sharpen.release();
        mode=0;
        prepared=awaiting_camera=false;
    }
    void prepare(){
        if(prepared)return;
        prepared=true;
        const auto& options=nfs4::graphics::display;
        if(options.aa&&options.hd_ui){
            aa_program=program(shader::FullscreenVs120,shader::SwitchSceneAA);
            aa_mode=glGetUniformLocation(aa_program,"uRaceAA");
            glUseProgram(aa_program);
            glUniform1i(glGetUniformLocation(aa_program,"uVram"),0);
            glUniform2f(glGetUniformLocation(aa_program,"uPixel"),1.f/width,1.f/height);
            aa_color=texture(0,width,height,true);
            glUseProgram(0);
        }
        constexpr int sizes[][2]={{992,558},{854,480},{752,423},{640,360}};
        constexpr const char* modes[]={"Off","Bilinear","Bicubic","FSR 1"};
        const unsigned q=options.upscale_quality;
        if(!options.upscaler||options.upscaler>3||q>=4)return;
        scene.pixel_w=sizes[q][0];
        scene.pixel_h=sizes[q][1];
        mode=options.upscaler;
        bool ok=create_surface(scene);
        if(ok&&mode==2)ok=filter.init(upscale_bicubic_fs);
        if(ok&&mode==3)ok=create_surface(intermediate,false)&&
                          filter.init(upscale_easu_fs)&&sharpen.init(upscale_rcas_fs);
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        glUseProgram(0);
        const auto error=glGetError();
        if(!ok||error!=GL_NO_ERROR){
            log_line("Switch %s initialization failed (GL %x), using native",modes[mode],unsigned(error));
            release();
            prepared=true;
            return;
        }
        log_line("Switch %s camera %dx%d -> %dx%d, native HUD",modes[mode],
                 scene.pixel_w,scene.pixel_h,width,height);
    }
    static void fullscreen(){
        glBindBuffer(GL_ARRAY_BUFFER,0);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    }
    void before_hud(Target& target){
        const auto& options=nfs4::graphics::display;
        if(target.aa_resolved||!aa_program||!options.aa||!options.hd_ui)return;
        // FXAA sees the resolved 3D image only. Filtering the final page
        // turns small timing dots and speed units into forked strokes.
        flush_batch();
        fullscreen();
        glBindFramebuffer(GL_FRAMEBUFFER,target.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,aa_color,0);
        glViewport(0,0,width,height);
        glUseProgram(aa_program);
        glUniform1i(aa_mode,options.aa);
        bind(0,target.color);
        for(unsigned i=1;i<8;++i)glDisableVertexAttribArray(i);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,quad);
        glDrawArrays(GL_TRIANGLE_STRIP,0,4);
        std::swap(target.color,aa_color);
        target.aa_resolved=true;
        if(!aa_reported){
            if(const auto error=glGetError())unavailable("Switch pre-HUD FXAA",error);
            log_line("Switch FXAA mode %u before native HD HUD",options.aa);
            aa_reported=true;
        }
    }
    Target* select(Target* target,bool camera){
        if(page){
            if(camera&&target==page)return &scene;
            finish();
        }
        if(!camera||!awaiting_camera)return target;
        awaiting_camera=false;
        flush_batch();
        allocate(*target);
        page=target;
        scene.view=page->view;
        scene.wide=true;
        scene.valid=page->valid&&page->wide;
        if(scene.valid){
            // Partial views can leave part of the old page intact. Preserve
            // the correct back buffer, never the previous camera's scratch.
            fullscreen();
            glBindFramebuffer(GL_FRAMEBUFFER,scene.fbo);
            glViewport(0,0,scene.pixel_w,scene.pixel_h);
            blit(page->color,{0,0,width,height},width,height,false);
        }
        return &scene;
    }
    void finish(){
        if(!page)return;
        flush_batch();
        fullscreen();
        if(mode==1){
            glBindFramebuffer(GL_FRAMEBUFFER,page->fbo);
            glViewport(0,0,width,height);
            blit(scene.color,{0,0,scene.pixel_w,scene.pixel_h},scene.pixel_w,scene.pixel_h,false);
        }else{
            for(unsigned i=1;i<8;++i)glDisableVertexAttribArray(i);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,quad);
            if(mode==3){
                filter.draw(scene,intermediate);
                sharpen.draw(intermediate,*page);
            }else filter.draw(scene,*page);
        }
        page->scene=scene.scene;
        page->aa_resolved=false;
        page->valid=page->wide=page->changed=true;
        page=nullptr;
    }
} race_scale;
