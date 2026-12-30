// update.hpp is copied verbatim next to a disposable public release.hpp.
#define NFS4_UPDATE_IMPLEMENTATION
#include "update.hpp"

int main(int argc, char** argv) {
    using namespace nfs4_update;
    if (argc != 2) return 2;
    auto* f = fopen("nfs4-updates.txt", "rb");
    if (!f) return 3;
    unsigned char data[MaxManifest + 1];
    size_t n = fread(data, 1, sizeof(data), f);
    if (ferror(f) || fclose(f)) return 4;
    Offer offer{};
    const Status result = inspect(data, n, argv[1], offer);
    Offer second{};
    if (parse(data, n, argv[1], second) != (result == Newer)) return 5;
    if (result == Invalid) {
        puts("Invalid");
        return 0;
    }
    char expected[256];
    snprintf(expected, sizeof(expected),
        "https://github.com/NeverStock/nfs4-recomp/releases/download/v%s/%s",
        offer.version, !strcmp(argv[1],"switch") ? "nfs4.nro" : "nfs4.self");
    if (strcmp(offer.url, expected)) return 6;
    printf("%s %s %u ", result == Newer ? "Newer" : "Current", offer.version, offer.size);
    for (auto x : offer.sha256) printf("%02x", unsigned(x));
    printf(" %d\n", int(verify("package.zip", offer)));
}
