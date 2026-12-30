#pragma once
#include "../shared/graphics/atlas_layout.hpp"

namespace nfs4vita {
#ifdef __SWITCH__
// Keep individual RGBA pages below 1.5 MiB in the fragmented applet heap.
// Two 256px environment tiles plus their gutters still fit on each axis.
using AtlasLayout=nfs4::graphics::SquareAtlasLayout<608>;
#else
using nfs4::graphics::AtlasLayout;
#endif
}
