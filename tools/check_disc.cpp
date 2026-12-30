// Host harness for the exact release-disc reader used on Vita and Switch.
#define NFS4_UPDATE_IMPLEMENTATION
#include "../shared/update/update.hpp"
#include "../shared/disc_check.hpp"

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    unsigned steps = 0;
    auto* error = nfs4_disc::check(argv[1], [&](unsigned percent) {
        return percent == steps++;
    });
    if (error) {
        std::fprintf(stderr,"%s\n",error);
        return 1;
    }
    std::puts(steps == 0 ? "Cached" : "Verified");
    return steps == 0 || steps == 100 ? 0 : 2;
}
