#pragma once
namespace nfs4vita {
bool opaque_page_region(unsigned page,unsigned clut,int l,int t,int r,int b);
void invalidate_page_regions(int x,int y,int w,int h);
}
