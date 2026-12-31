using System.Numerics;
using RecompOne.Runtime.Hle;
using static System.MathF;

namespace Nfs4Port;

// Static front views for the two built-in pads. All coordinates are in the
// same 3:2 window as ControllerArt. The control labels use the live prompt art.
internal static class Handheld
{
    public static GlyphAtlas Picture(bool nx, GlyphAtlas[] keys) =>
        new(1, 1, 760, () => Rasterize(nx,keys));

    private static byte[] Rasterize(bool nx, GlyphAtlas[] keys)
    {
        const int cell = 760;
        var image = new byte[cell*cell*4];
        var caps = keys.Select(k => k.Rasterize()).ToArray();
        for (int j = 0; j < 756; j++)
        for (int i = 0; i < 756; i++)
        {
            float x = (i+.5f)/2-189, y = (j+.5f)/3-126, u=Abs(x);
            Vector3 ink = default;
            bool solid = false;
            void Paint(Vector3 color) { ink=color; solid=true; }
            static Vector3 Steel(float v) => new(v*.89f,v*.96f,v);
            bool Box(float cx,float cy,float w,float h,float r)
            {
                float dx = Max(0,Abs(x-cx)-w+r), dy=Max(0,Abs(y-cy)-h+r);
                return dx*dx+dy*dy<=r*r;
            }
            void Stick(float cx,float cy)
            {
                float dx=x-cx,dy=y-cy,d=Sqrt(dx*dx+dy*dy);
                if(d<19)Paint(Steel(6));
                if(d<17)Paint(Steel(52-dy*2));
                if(d<15.5f)Paint(Steel(20-dy*.75f));
                if(d<13)Paint(Steel(45+dy));
                if(d<11.8f)Paint(Steel(32+dy*.72f));
            }
            void Cap(int k,float cx,float cy,float size)
            {
                float dx=(x-cx)/size,dy=(y-cy)/size;
                if(dx*dx+dy*dy<1.22f)Paint(Steel(7));
                if(dx*dx+dy*dy>1)return;
                if(nx && k>=12){
                    Paint(Steel(44-dy*12));
                    dx*=1.03f;dy*=1.03f;
                }
                if(Abs(dx)>=1||Abs(dy)>=1)return;
                int n=keys[k].CellSize;
                int index=4*((int)((dy+1)*n/2)*n+(int)((dx+1)*n/2));
                var rgba=caps[k];
                if(rgba[index+3]<100)return;
                var rgb=new Vector3(rgba[index],rgba[index+1],rgba[index+2]);
                if(nx && k>=12)Paint(rgb.X<95?Steel(224):Steel(42-dy*14));
                else Paint(rgb);
            }
            float r=nx?36:67;
            if(u>127&&Box(CopySign(145,x),-68,31,12,10))Paint(Steel(y<-77?136:55));
            if(Box(0,0,185,75,r))Paint(Steel(120-y*.6f));
            if(Box(0,0,184,73,r-1))Paint(Steel(12));
            float sheen=Max(0,1-Abs(y+54+x*.075f)/42);
            if(Box(0,0,182,71,r-2)){
                if(nx&&u>126)
                    Paint((x<0?new Vector3(0,163,203):new Vector3(239,60,53))*(.88f+.12f*sheen-y*.0014f));
                else Paint(Steel(21+sheen*27-y*.09f));
            }
            if(nx && Abs(u-126)<1 && Abs(y)<74)Paint(Steel(6));
            float sw=nx?104:106, sh=sw*9/16;
            if(Box(0,0,sw+9,sh+7,5))Paint(Steel(7));
            if(Box(0,0,sw,sh,1)){
                // A cool blue horizon and two lane markers keep the display
                // legible without duplicating any game imagery.
                float t=y/sh, a=u/sw;
                var sky=Vector3.Lerp(new(8,19,48),new(16,120,180),Pow(Max(0,t+.97f),2));
                float hill=-.08f-.085f*Sin(x*.055f)-.05f*Sin(x*.18f)-a*.16f;
                if(t>hill)sky=new(7,28,53);
                if(t>-.03f)sky=new(4,16,32);
                if(t>0 && a<t*1.45f){
                    sky=Steel(18+32*t)+new Vector3(0,4,11);
                    if(Abs(a-t*1.35f)<.023f*t)sky=new(25,177,221);
                    if(Abs(a-t*.44f)<.023f*t && t%(.09f+t*.17f)<.052f)sky=new(220,222,210);
                }
                Paint(sky+Steel(sheen*12));
            }
            if(nx){
                Stick(-153,-33); Stick(153,24);
                if(Abs(y+59)<1.6f&&Abs(u-136)<6||x>0&&Abs(y+59)<6&&Abs(u-136)<1.6f)Paint(Steel(18));
                if(Abs(u-138)<5&&Abs(y-53)<5)Paint(Steel(28));
            }else{
                Stick(-134,28);Stick(134,28);
                if(Abs(u-151)<9&&Abs(y-51)<2)Paint(Steel(119));
                if(Abs(u-118)<1&&Abs(y-7)<7)Paint(Steel(7));
            }
            float ax=nx?153:140, ay=nx?-25:-23, by=nx?24:-23;
            // The serial input table ends in B, X, A, Y on Switch.
            // Place X at the top, A on the right, B below and Y on the left.
            Cap(nx?13:12,ax,ay-17,9);Cap(nx?14:13,ax+17,ay,9);
            Cap(nx?12:14,ax,ay+17,9);Cap(15,ax-17,ay,9);
            if(nx){
                Cap(4,-ax,by-15,7);Cap(5,-ax+15,by,7);
                Cap(6,-ax,by+15,7);Cap(7,-ax-15,by,7);
            }else{
                if(Box(-ax,by,7,22,3)||Box(-ax,by,22,7,3))Paint(Steel(62-(y-by)));
                if(Box(-ax,by,6,21,2)||Box(-ax,by,21,6,2))Paint(Steel(23-(y-by)*.55f));
            }
            if(!solid)continue;
            int p=((j+2)*cell+i+2)*4;
            for(int c=0;c<3;c++)image[p+c]=(byte)Math.Clamp(ink[c],0,255);
            image[p+3]=255;
        }
        return image;
    }
}
