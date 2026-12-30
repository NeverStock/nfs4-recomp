# Shared release verification

The two console builds include the verification-only code from `update.hpp` in one translation unit. The desktop uses the platform cryptography APIs. Keep the version header in sync by following [the release guide](../../packaging/RELEASE.md).

Vendored dependencies are [micro-ecc v1.2](https://github.com/kmackay/micro-ecc/tree/541b3a78026420a3e369c4c9281c396b5e531113) under its included BSD license, and [Brad Conte's public domain SHA-256](https://github.com/B-Con/crypto-algorithms/tree/cfbde48414baacf51fc7c74f275190881f037d32). The portable C path is configured for secp256r1. Console builds only contain the public key. All signing happens outside the game.
