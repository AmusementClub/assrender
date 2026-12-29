#!/usr/bin/env bash
# Run from the relink directory. Replace libfribidi.a with a compatible PIC build as needed.
set -euo pipefail
{
    echo '{ global:'
    sed 's/$/;/' libass.sym
    echo 'local: *; };'
} > libass.map
"${XCLANG_ROOT:?Set XCLANG_ROOT to the recorded xclang installation}/bin/clang" -fuse-ld=lld \
    -O3 -march=x86-64 -flto -fPIC -shared -static-libgcc -Wl,-z,defs,-z,text,-s \
    -Wl,-soname,libass.so.9,--version-script=libass.map \
    -Wl,--whole-archive libass.a -Wl,--no-whole-archive \
    libfribidi.a libharfbuzz.a libfontconfig.a libexpat.a libfreetype.a libpng16.a libz.a \
    -lm -pthread -o libass.so
