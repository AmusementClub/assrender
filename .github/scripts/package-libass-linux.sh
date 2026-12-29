#!/usr/bin/env bash
set -euo pipefail
work=$1
name=$2
output=$3
repo=$4
cd "$work"
prefix=$work/prefix
pkg=$work/$name
licenses=$XCLANG_ROOT/share/licenses
for runtime in compiler-rt libunwind; do
    cp "$licenses/llvm-project/$runtime/LICENSE.TXT" "$pkg/LICENSES/$runtime.txt"
done
for file in COPYING COPYING.LIB LICENSES; do
    cp "$licenses/glibc/$file" "$pkg/LICENSES/glibc-$file.txt"
done
# Copy-Item preserves upstream modes, including group-writable license files.
chmod 0644 "$pkg"/LICENSES/*.txt

# Preserve the public ABI listed in the same upstream file as the Windows .def.
mkdir relink
cp "$prefix"/lib/lib{ass,fribidi,harfbuzz,fontconfig,expat,freetype,png16,z}.a relink/
cp src/libass/libass/libass.sym relink/
install -m644 "$repo/.github/scripts/relink-libass-linux.sh" relink/
(cd relink && bash relink-libass-linux.sh)

mkdir "$pkg/runtimes"
mv relink/libass.so "$pkg/runtimes/"
so=$pkg/runtimes/libass.so
bash "$repo/.github/scripts/verify-libass-linux.sh" "$so" relink/libass.sym | tee elf.txt
if grep -aFq "$work/" "$so"; then
    echo 'Library embeds the temporary build path' >&2
    exit 1
fi
clang -std=gnu11 -Wall -Wextra -Werror -I"$pkg/include" "$repo/tests/test_libass_linux.c" -ldl -o test_libass
(
    cd /
    unset LD_LIBRARY_PATH LD_PRELOAD
    test_args=("$work/test_libass" "$so" /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf)
    "${test_args[@]}"
    # Exercise the oldest supported libc as well as the build host's runtime.
    runtime=$XCLANG_ROOT/x86_64-unknown-linux-gnu/lib64
    "$runtime/ld-linux-x86-64.so.2" --library-path "$runtime" "${test_args[@]}"
)

cat > "$pkg/NOTICE.txt" <<EOF
Portions of this software are copyright (c) $(date -u -d "@$SOURCE_DATE_EPOCH" +%Y) The FreeType Project
(www.freetype.org). All rights reserved.
This library includes FriBidi $FRIBIDI_VERSION under LGPL 2.1 or later. See LICENSES/.
Keep the matching $name-sources.tar.gz with the release. It contains the
sources and static PIC inputs. To relink with a modified FriBidi, replace
relink/libfribidi.a with a compatible PIC archive, then run
bash relink-libass-linux.sh in relink/ with XCLANG_ROOT pointing to the
xclang distribution recorded in VERSIONS.txt.
EOF
{
    cat versions
    xclang --version | sed -n '1s/^xclang /xclang=/p'
    echo "compiler=$(clang --version | head -1)"
    echo "linker=$(ld.lld --version | head -1)"
    echo "target=linux-x86_64,march=x86-64"
    echo 'configuration=release,libass-lto,static-pic-dependencies,nasm,fontconfig,iconv,png,zlib,no-large-tiles,no-libunibreak'
    grep -E '^(needed|max_glibc|public_symbols)=' elf.txt
} > "$pkg/VERSIONS.txt"
(cd "$pkg" && sha256sum runtimes/libass.so include/ass/*.h LICENSES/*.txt NOTICE.txt VERSIONS.txt > SHA256SUMS)

# Distribute the exact sources and the relinkable static objects separately from the runtime.
mkdir -p recipe/.github/scripts recipe/tests
install -m644 "$repo/.github/scripts/"*-libass-linux.sh recipe/.github/scripts/
for file in .github/dependency-versions.env .github/scripts/build-libass.ps1 tests/test_libass_linux.c; do
    tr -d '\r' < "$repo/$file" > "recipe/$file"
done
cp "$pkg/"{NOTICE,VERSIONS}.txt .
tar_flags=(--sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner)
tar "${tar_flags[@]}" -czf "$name.tar.gz" "$name"
tar "${tar_flags[@]}" --exclude=.git --exclude=__pycache__ --exclude=.wraplock -czf "$name-sources.tar.gz" \
    src recipe relink NOTICE.txt VERSIONS.txt
sha256sum "$name.tar.gz" "$name-sources.tar.gz" > "$name.sha256"
mv "$name.tar.gz" "$name-sources.tar.gz" "$name.sha256" "$output/"
echo "Packages written to $output"