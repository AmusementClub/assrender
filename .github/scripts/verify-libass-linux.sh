#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
so=$1
symbols=$2
[[ -f $so && ! -L $so ]] || { echo 'Expected a regular file' >&2; exit 1; }
header=$(readelf -Wh "$so")
grep -E 'Class: +ELF64' <<< "$header"
grep -E 'Data: .*little endian' <<< "$header"
grep -E 'Type: +DYN ' <<< "$header"
grep -E 'Machine: +Advanced Micro Devices X86-64' <<< "$header"
dynamic=$(readelf -Wd "$so")
if grep -E 'RPATH|RUNPATH|TEXTREL' <<< "$dynamic"; then
    echo 'Forbidden dynamic tags' >&2
    exit 1
fi
needed=$(awk '/\(NEEDED\)/ {gsub(/[][]/, "", $NF); print $NF}' <<< "$dynamic")
grep -Fxq libc.so.6 <<< "$needed"
for lib in $needed; do
    case $lib in
        libc.so.6|libm.so.6|libmvec.so.1|libpthread.so.0|libdl.so.2|librt.so.1|ld-linux-x86-64.so.2) ;;
        *) echo "Unexpected dependency: $lib" >&2; exit 1 ;;
    esac
done
versions=$(readelf -WV "$so" | awk '/Name: / { print $3 }' | sort -Vu)
if grep -Ev '^GLIBC_[0-9]+([.][0-9]+)+$' <<< "$versions"; then
    echo 'Unexpected symbol version' >&2
    exit 1
fi
highest=$(tail -1 <<< "$versions")
if ! printf '%s\n' "$highest" GLIBC_2.17 | sort -VC; then
    echo "Unsupported glibc requirement: $highest" >&2
    exit 1
fi
exports=$(nm -D --defined-only --format=posix "$so" | cut -d' ' -f1 | sort)
diff -u <(sort "$symbols") - <<< "$exports"
echo "needed=$(paste -sd, <<< "$needed")"
echo "max_glibc=$highest"
echo "public_symbols=$(wc -l <<< "$exports")"
