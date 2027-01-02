#pragma once
#include "renderer.hpp"

namespace nfs4vita::direct {
struct Material {
    u16 TPage=0, Clut=0;
    bool SemiTrans=false,RawTexture=false;
    explicit Material(bool semi=false):SemiTrans(semi){}
};
struct SliderTile {
    int l=0,t=0,r=0,b=0;
    SliderTile()=default;
    SliderTile(int x,int y,int right,int bottom):l(x),t(y),r(right),b(bottom){}
};
void SetColor(Vertex&,u32);
void SetNativeAnchor(int);
void MenuShape(Memory&,Vertex*,Material,u32 shape=0);
bool ControllerHeader(Cpu&,Memory&);
bool ControllerDiagram(Cpu&,Memory&);
bool ControllerKey(Cpu&,Memory&);
namespace prompts {
bool enabled();
bool driving_guide();
bool modern_guide(Memory&,u32 screen);
bool step_preset(Memory&,u32 iterator,bool forward);
void Restore(Memory&);
u32 FrontSlider(Memory&,u32 item);
void FrontChanged(Memory&,u32 previous);
void RaceChanged(Memory&,u32 address);
void PauseChoice(Memory&,u32 item,u32 scratch);
bool Step(Memory&,u32 iterator,bool forward);
void caption(Memory&,u32 item,u32 screen,u32 index);
void caption_end(u32 x,u32 width);
}
void MemoryCardIcon(Cpu&,Memory&);
void MenuQuad(Cpu&,Memory&,bool,bool);
void MenuSliderTile(Memory&,SliderTile,u32);
void TvBar(Cpu&,Memory&,int);
void HudShape(Cpu&,Memory&,bool);
void TexturePage(Memory&,u16);
void DefinePanel(Cpu&,Memory&,bool);
bool TryDefineSprite(Cpu&,Memory&);
void Sprite(Cpu&,Memory&,u32);
void Panel(Cpu&,Memory&,u32,bool,bool);
bool OwnsView(Memory&,u32);
bool TryRenderMap(Cpu&,Memory&);
bool TryRenderTach(Cpu&,Memory&);
extern bool Capturing,DrawingSpikeBelt;
extern bool horizon;
void build_world(Cpu&,Memory&);
void build_cars(Cpu&,Memory&);
void BeginFrame();
void BeginNativeFrame();
void CheckFrameBackend();
void PrepareNativePass(u32,u32,u32);
void PrepareNativeSubpass(u32,u32);
void DiscardNativeDraws(u32,u32);
void submit_view(u32,Memory&,bool);
void put_environment(Memory&,u32);
void watch_arena(u32,u32);
void end_frame();
void report();
void RenderRacePart(Cpu&,Memory&,u32);
bool TryDrawFace(Cpu&,Memory&);
bool load_preview_halo(Cpu&,Memory&);
void batch_menu_faces(Cpu&,Memory&);
Vertex CaptureSkidStart();
// The list worker owns the projected endpoints until a new strip is
// requested. Consume the two immutable pairs before leaving this iteration.
// Draw_kCtrlSkidmark uses 1/16384 positions. The road mesh uses
// 1/1024 positions. The original AVSZ4 >> 5 already applies this ratio
// to the ordering bucket, but not to the projected vertex Z.
inline constexpr float tyre_scale=1.f/16.f;
struct TyreVertex {
    float x,y,q,depth;
    Vertex make()const{
        Vertex v;
        v.x=x;v.y=y;v.q=q;v.inv_depth=depth;v.decal=q!=1;
        return v;
    }
};
struct TyreSegment {const TyreVertex *first=nullptr,*second=nullptr;};
void prepared_tyre(Memory&,u32 segment,u32 tint,int raw,const TyreSegment&);
bool Skidmark(Cpu&,Memory&,Vertex,const TyreSegment&);
void FlareBlend(Memory&);
void WeatherBlend(Memory&);
void FlareMode(Memory&,u16,u32);
void FlareFan(Cpu&,Memory&,u32,u32,u32);
void TrackLight(Cpu&,Memory&,GameFunction);
void HaloMode(Cpu&,Memory&,bool);
void SpotlightMode(Cpu&,Memory&,bool);
void SouffleRibbon(Cpu&,Memory&,u32,u32,u32,int);
void BeginHud(Cpu&,Memory&);
void DrawMarker(Cpu&,Memory&);
void TachNeedle(Cpu&,Memory&);
void QueueViewSetup(Cpu&,Memory&);
void MenuBlend(Cpu&,Memory&);
void MenuDropShadow(Cpu&,Memory&);
void MenuRectEdges(Cpu&,Memory&);
void MenuClip(Cpu&,Memory&);
void MenuSubtractiveBox(Cpu&,Memory&);
void TrackVideo(Cpu&,Memory&);
void HudPanel(Cpu&,Memory&);
void HudWingmanPanel(Cpu&,Memory&);
void HudSpeedDigit(Cpu&,Memory&);
void HudClockDigit(Cpu&,Memory&);
void HudPauseArrow(Cpu&,Memory&);
void HudTexturePage(Cpu&,Memory&);
void HudSprite(Cpu&,Memory&);
void FontGlyph(Cpu&,Memory&);
void ReflectedFontGlyph(Cpu&,Memory&);
void Render(Cpu&,Memory&);
void KeepMaterialState(Cpu&,Memory&);
void SubmitGroup(Cpu&,Memory&);
void AdditiveEffect(Cpu&,Memory&);
void BuildSpikeBelt(Cpu&,Memory&);
void ShadowCorner(Cpu&,Memory&);
void CarShadow(Cpu&,Memory&);
void DepthOfFieldBlend(Cpu&,Memory&);
void DividedShadow(Cpu&,Memory&);
void DrawDomePanel(Cpu&,Memory&);
void DrawHorizonPanel(Cpu&,Memory&);
void DrawStar(Cpu&,Memory&);
void FlareBeam(Cpu&,Memory&);
void FlareOctagonSpikes(Cpu&,Memory&);
void FlareOpaqueQuad(Cpu&,Memory&);
void FlareQuad(Cpu&,Memory&);
void FlareRay(Cpu&,Memory&);
void FlareRingQuad(Cpu&,Memory&);
void FlareSolidQuad(Cpu&,Memory&);
void FlareSpike(Cpu&,Memory&);
void FlareTriangle(Cpu&,Memory&);
void LightningGlow(Cpu&,Memory&);
void Rain(Cpu&,Memory&);
void RainSplash(Cpu&,Memory&);
void SetSunBlend(Cpu&,Memory&);
void ShowroomQuad(Cpu&,Memory&);
void SkyDither(Cpu&,Memory&);
void Snow(Cpu&,Memory&);
void SouffleQuad(Cpu&,Memory&);
void SpikeBeltQuad(Cpu&,Memory&);
void Spotlight(Cpu&,Memory&);
void StampImage(Cpu&,Memory&);
}
