#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
SDK=../ATC_RTL_BLE_OEPL_8762ESL/sdk
incs=(-I src -I config -I ../common)
for d in bluetooth app bluetooth/gap bluetooth/gap/gap_lib bluetooth/profile bluetooth/profile/server bluetooth/profile/client os peripheral platform; do
  incs+=("-I$SDK/inc/$d")
done
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
gcc -std=c99 -Wall -Wextra -I src -I config tests/check_geometry.c -o "$tmp/geometry"
"$tmp/geometry"
# The compressed cases need zlib on the host to produce the test input; the
# RAW cases do not, and they are the ones that check the software rotation.
zlib=()
if echo '#include <zlib.h>' | gcc -E -x c - >/dev/null 2>&1; then
  zlib=(-DHAVE_ZLIB -lz)
else
  echo "NOTE: no host zlib headers, the compressed cases will be skipped"
fi
gcc -std=c99 -Wall -Wno-attributes -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast \
  -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -D SUPPORT_ALONE_UPPERSTACK_IMG -include src/app_flags.h \
  "${incs[@]}" tests/check_draw_banks.c src/drawing.c src/zlib/uzlib.c "${zlib[@]}" -o "$tmp/draw"
"$tmp/draw"
