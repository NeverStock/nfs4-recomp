// Clip in homogeneous space to preserve perspective and leave stencil available
// for the original car's layer order. Coordinates are left, right, bottom, top.
void append_clipped(std::vector<Vertex>& output,const Vertex* triangle,const float bounds[4]){
    auto outcode=[&](const Vertex& p){
        return int(p.x<bounds[0]*p.w)|int(p.x>bounds[1]*p.w)<<1|
               int(p.y<bounds[2]*p.w)<<2|int(p.y>bounds[3]*p.w)<<3;
    };
    const int ca=outcode(triangle[0]),cb=outcode(triangle[1]),cc=outcode(triangle[2]);
    if(ca&cb&cc)return;
    if(!(ca|cb|cc)){
        output.insert(output.end(),triangle,triangle+3);return;
    }
    Vertex a[8],b[8];
    std::copy_n(triangle,3,a);
    Vertex *in=a,*out=b;int count=3;
    for(int plane=0;plane<4;++plane){
        auto distance=[&](const Vertex& p){
            float d=(plane<2?p.x:p.y)-bounds[plane]*p.w;
            return plane&1?-d:d;
        };
        int n=0;
        auto prev=in[count-1];float last=distance(prev);
        for(int i=0;i<count;++i){
            auto curr=in[i];float next=distance(curr);
            if((last<0)!=(next<0)){
                float t=last/(last-next);
                auto mix=[&](float u,float v){return u+(v-u)*t;};
                uint32_t color=0;
                for(int k=0;k<32;k+=8)
                    color|=uint32_t(mix((prev.color>>k)&255,(curr.color>>k)&255)+.5f)<<k;
                out[n++]={mix(prev.x,curr.x),mix(prev.y,curr.y),mix(prev.z,curr.z),
                          mix(prev.w,curr.w),mix(prev.u,curr.u),mix(prev.v,curr.v),color};
            }
            if(next>=0)out[n++]=curr;
            prev=curr;last=next;
        }
        if(n<3)return;
        count=n;std::swap(in,out);
    }
    for(int i=2;i<count;++i){
        output.push_back(in[0]);output.push_back(in[i-1]);output.push_back(in[i]);
    }
}
