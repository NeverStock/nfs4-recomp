#pragma once
// The provider runs on the menu thread. Transfers must be asynchronous.
// action: 0 poll, 1 toggle, 2 check, 3 install, 4 cancel, 5 automatic check.
// Result: state in bits 0..7, automatic checks in bit 8, percent in bits 16..23.
// version points to a zeroed 32 byte buffer. Only return numeric version strings.
using Nfs4UpdateProvider = unsigned (*)(int action, char* version);
#if defined(NFS4_DESKTOP_MESH) && defined(_WIN32)
#define NFS4_UPDATE_EXPORT extern "C" __declspec(dllexport)
#else
#define NFS4_UPDATE_EXPORT extern "C" __attribute__((visibility("default")))
#endif
NFS4_UPDATE_EXPORT void nfs4_set_update_provider(Nfs4UpdateProvider provider);
