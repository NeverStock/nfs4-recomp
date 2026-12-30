#pragma once
#include "runtime.hpp"

namespace nfs4vita {
bool stream_seek(int lba);
void stream_stop();
void xa_sector(const u8 *raw, bool muted);
void xa_reset();
bool cd_muted();
unsigned cd_sector_rate();
}
