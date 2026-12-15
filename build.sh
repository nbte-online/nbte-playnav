#!/usr/bin/env bash
# Build PlayNav: the QNX daemon (playnav-qnx), the iAP2 hook for mm-ipod (libpnhook.so), the HMI screen plugin
# (libPlayNav.so -> PlayNav), stage the plugin folder with hudsend (sdk/native/hudsend) for the installer.
# Host builds for tests: build/playnav-host, build/core_host, build/hook_host, build/waze_host.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
HOSTCC=(cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -I vendor/nbte/c -I src)
"${HOSTCC[@]}" src/playnav.c src/pn_iap2.c src/pn_nav.c src/pn_layout.c src/pn_list.c src/pn_waze.c src/pn_screen.c -o build/playnav-host
"${HOSTCC[@]}" tests/core_host.c src/pn_iap2.c src/pn_nav.c src/pn_layout.c src/pn_list.c -o build/core_host
"${HOSTCC[@]}" -DPN_HOOK_TEST tests/hook_host.c src/pn_hook.c -o build/hook_host
"${HOSTCC[@]}" tests/waze_host.c src/pn_waze.c -o build/waze_host
echo "built build/playnav-host, build/core_host, build/hook_host, build/waze_host (host test builds)"
[[ ${1:-} == --host-only ]] && exit 0
source vendor/nbte/c/qnx-build.sh
qnx_exe build/playnav-qnx src/playnav.c src/pn_iap2.c src/pn_nav.c src/pn_layout.c src/pn_list.c src/pn_waze.c \
    src/pn_screen.c
qnx_plugin build/PlayNav libPlayNav.so src/playnav_app.cpp src/pn_layout.c

# A library for LD_PRELOAD: only the listed functions are visible to the process it is loaded into (the compiler
# helpers of aeabi.c must not replace the C library's), everything it calls comes from libc.so.3.
qnx_preload() {    # OUT SONAME EXPORTS SRC...
    local out=$1 soname=$2 exports=$3; shift 3
    local tmp; tmp="$(mktemp -d "${TMPDIR:-/tmp}/qnxpre.XXXXXX")"
    local objs=() i=0 undef
    for s in "$@" "$SDK_DIR/aeabi.c"; do i=$((i+1)); _qnx_compile "$tmp/o$i.o" "$s"; objs+=("$tmp/o$i.o"); done
    "$QNX_LLD" -m armelf -r -o "$tmp/all.o" "${objs[@]}"
    undef=$("$QNX_LLVM_BIN/llvm-nm" -u "$tmp/all.o" | awk '{print $NF}' | sort -u)
    _qnx_stub "$tmp/libc.so.3" libc.so.3 $undef
    echo "{ global: ${exports// /; }; local: *; };" > "$tmp/exports"
    "$QNX_LLD" -m armelf -shared -soname "$soname" --hash-style=sysv -z max-page-size=0x1000 -z defs \
        --version-script="$tmp/exports" -o "$out" "$tmp/all.o" "$tmp/libc.so.3"
    rm -rf "${tmp:?}"
    echo "built $out (QNX ARM preload library, exports: $exports)"
}
qnx_preload build/libpnhook.so libpnhook.so "read write" src/pn_hook.c
vendor/hudsend/build.sh > /dev/null
OUT=${1:-../../packages/PlayNav}
mkdir -p "$OUT"
python3 res/make_db.py build >/dev/null   # the main-menu tile pictures and pad texts
cp build/PlayNav_ALL_Texts.zip build/PlayNav_ALL_Images.zip build/PlayNav build/playnav-qnx build/libpnhook.so vendor/hudsend/build/hudsend res/PlayNav.xml res/PlayNav.manifest res/nbtapp.ini "$OUT/"
sed -n 's/^#define PN_APP_VERSION "\(.*\)"/\1/p' src/playnav_app.cpp > "$OUT/version.txt"
chmod 755 "$OUT/PlayNav" "$OUT/playnav-qnx" "$OUT/hudsend"
echo "staged in $OUT"
