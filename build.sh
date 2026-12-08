#!/usr/bin/env bash
# Build PlayNav: the QNX daemon (playnav-qnx), the HMI screen plugin (libPlayNav.so -> PlayNav), stage the plugin
# folder with hudsend (apps/hudsend) for the installer. Host builds for tests: build/playnav-host, build/core_host.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
HOSTCC=(cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -I vendor/nbte/c -I src)
"${HOSTCC[@]}" src/playnav.c src/pn_iap2.c src/pn_nav.c src/pn_list.c -o build/playnav-host
"${HOSTCC[@]}" tests/core_host.c src/pn_iap2.c src/pn_nav.c src/pn_list.c -o build/core_host
echo "built build/playnav-host, build/core_host (host test builds)"
[[ ${1:-} == --host-only ]] && exit 0
source vendor/nbte/c/qnx-build.sh
qnx_exe build/playnav-qnx src/playnav.c src/pn_iap2.c src/pn_nav.c src/pn_list.c
qnx_plugin build/PlayNav libPlayNav.so src/playnav_app.cpp
vendor/hudsend/build.sh > /dev/null
OUT=${1:-../../packages/PlayNav}
mkdir -p "$OUT"
cp build/PlayNav build/playnav-qnx vendor/hudsend/build/hudsend res/PlayNav.xml res/PlayNav.manifest res/nbtapp.ini "$OUT/"
sed -n 's/^#define PN_APP_VERSION "\(.*\)"/\1/p' src/playnav_app.cpp > "$OUT/version.txt"
chmod 755 "$OUT/PlayNav" "$OUT/playnav-qnx" "$OUT/hudsend"
echo "staged in $OUT"
