#!/bin/sh
# build.sh OUT: Wi-Fi for the live stick (KST-184), from these sources:
#   wpa_supplicant 2.11 (BSD, w1.fi): scanning, WPA2/WPA-Personal and
#     WPA2-Enterprise (PEAP, TTLS) handshakes, remembered networks
#   libnl 3.11 (LGPL-2.1): its netlink library for the kernel's nl80211
#   hostapd 2.11 (BSD, w1.fi): only for the test VM, a pretend access point
# Release signatures checked when pinned: wpa_supplicant and hostapd by
# Jouni Malinen (EC4AA0A9 91A5F246 4582D52D 2B6EF432 EFC895FA), libnl by
# Thomas Haller (49EA7C67 0E0850E7 419514F6 29C2366E 4DFC5728).
#
# Both are linked statically with their own crypto (no OpenSSL): the stick
# has no Linux userland. They are system parts like the kernel and its
# firmware, started by the runtime (runtime/net/wifi.c); programs reach
# Wi-Fi only through the runtime's API.
# Output: OUT/wpa_supplicant, OUT/hostapd
set -eu
OUT=$(realpath -m "$1")
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W=$ROOT/build/ports/wifi
FETCH=$ROOT/tools/ports/fetch.sh
mkdir -p "$W" "$OUT"
sh "$FETCH" https://w1.fi/releases/wpa_supplicant-2.11.tar.gz \
    sha256:912ea06f74e30a8e36fbb68064d6cdff218d8d591db0fc5d75dee6c81ac7fc0a "$W"
sh "$FETCH" https://w1.fi/releases/hostapd-2.11.tar.gz \
    sha256:2b3facb632fd4f65e32f4bf82a76b4b72c501f995a4f62e330219fe7aed1747a "$W"
sh "$FETCH" https://github.com/thom311/libnl/releases/download/libnl3_11_0/libnl-3.11.0.tar.gz \
    sha256:2a56e1edefa3e68a7c00879496736fdbf62fc94ed3232c0baba127ecfa76874d "$W"

P=$W/prefix
if [ ! -f "$P/lib/libnl-genl-3.a" ]; then
    (cd "$W/libnl-3.11.0" && ./configure -q --prefix="$P" --disable-shared --enable-static --disable-cli \
        --disable-debug >"$W/libnl.log" 2>&1 && make -s -j8 >>"$W/libnl.log" 2>&1 && make -s install >>"$W/libnl.log" 2>&1) \
        || { tail -20 "$W/libnl.log"; exit 1; }
fi

common() { # the settings both share
    cat <<CFG
CONFIG_DRIVER_NL80211=y
CONFIG_LIBNL32=y
CONFIG_TLS=internal
CONFIG_INTERNAL_LIBTOMMATH=y
CONFIG_INTERNAL_LIBTOMMATH_FAST=y
CONFIG_CRYPTO=internal
CONFIG_CTRL_IFACE=y
CONFIG_IEEE80211W=y
CONFIG_NO_RANDOM_POOL=y
CFLAGS += -I$P/include/libnl3 -Os
LDFLAGS += -static -L$P/lib
LIBS += -lnl-genl-3 -lnl-3 -lpthread -lm
CFG
}

S=$W/wpa_supplicant-2.11/wpa_supplicant
{ common; cat <<CFG
CONFIG_EAP_PEAP=y
CONFIG_EAP_TTLS=y
CONFIG_EAP_MSCHAPV2=y
CONFIG_EAP_GTC=y
CONFIG_EAP_MD5=y
CONFIG_IEEE8021X_EAPOL=y
CONFIG_BACKEND=file
CFG
} > "$S/.config"
make -s -C "$S" -j8 wpa_supplicant >"$W/wpa.log" 2>&1 || { grep -m20 -i "error" "$W/wpa.log"; exit 1; }
cp "$S/wpa_supplicant" "$OUT/wpa_supplicant"
strip "$OUT/wpa_supplicant"

H=$W/hostapd-2.11/hostapd
{ common; echo "CONFIG_NO_RADIUS=y"; echo "CONFIG_NO_ACCOUNTING=y"; } > "$H/.config"
make -s -C "$H" -j8 hostapd >"$W/hostapd.log" 2>&1 || { grep -m20 -i "error" "$W/hostapd.log"; exit 1; }
cp "$H/hostapd" "$OUT/hostapd"
strip "$OUT/hostapd"
echo "wifi: $OUT/wpa_supplicant $OUT/hostapd"
