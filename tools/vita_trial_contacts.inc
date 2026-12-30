    if(trial::mode==2){
#if defined(__ARM_NEON)
        // Lane 3 is discarded. All loads are inside the validated object
        // span. Keep the signed shifts and wrapping products from the game.
        const auto load4=[&](unsigned off){
            int32x4_t v;std::memcpy(&v,obj+off,sizeof(v));return v;
        };
        const auto scaled=[&](unsigned off,u32 extent){
            return vmulq_n_u32(vreinterpretq_u32_s32(vshrq_n_s32(load4(off),8)),extent);
        };
        auto f=scaled(0x108,longitudinal),r=scaled(0xf0,lateral),d=scaled(0xfc,vertical);
        auto o=vaddq_u32(vreinterpretq_u32_s32(load4(0xa0)),d);
        const auto store3=[](u32* p,uint32x4_t v){std::memcpy(p,&v,12);};
        store3(up,vreinterpretq_u32_s32(load4(0xfc)));
        store3(along,f);store3(across,r);store3(drop,d);store3(center,o);
        store3(corners[0],vsubq_u32(vaddq_u32(o,f),r));
        store3(corners[1],vaddq_u32(vaddq_u32(o,f),r));
        store3(corners[2],vsubq_u32(vsubq_u32(o,f),r));
        store3(corners[3],vaddq_u32(vsubq_u32(o,f),r));
        // In a full-race test audit the first 2048 real contact sets.
        if(trial::hits<2048)for(unsigned i=0;i<3;++i){
            u32 a=longitudinal*u32(int32_t(read(obj,0x108+i*4))>>8);
            u32 b=lateral*u32(int32_t(read(obj,0xf0+i*4))>>8);
            u32 h=vertical*u32(int32_t(read(obj,0xfc+i*4))>>8);
            u32 x=read(obj,0xa0+i*4)+h;
            if(a!=along[i]||b!=across[i]||d[i]!=h||up[i]!=read(obj,0xfc+i*4)||
               center[i]!=x||corners[0][i]!=x+a-b||corners[1][i]!=x+a+b||
               corners[2][i]!=x-a-b||corners[3][i]!=x-a+b)
                unavailable("Trial NEON contact mismatch",i);
        }
#else
        for(unsigned i=0;i<3;++i){
            up[i]=read(obj,0xfc+i*4);
            along[i]=longitudinal*u32(int32_t(read(obj,0x108+i*4))>>8);
            across[i]=lateral*u32(int32_t(read(obj,0xf0+i*4))>>8);
            drop[i]=vertical*u32(int32_t(up[i])>>8);
            center[i]=read(obj,0xa0+i*4)+drop[i];
            for(unsigned j=0;j<4;++j)
                corners[j][i]=center[i]+(j<2?along[i]:0-along[i])+((j&1)?across[i]:0-across[i]);
        }
#endif
        ++trial::hits;
    }else
