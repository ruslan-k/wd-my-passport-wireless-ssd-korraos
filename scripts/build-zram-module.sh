#!/usr/bin/env bash
# Build out-of-tree loadable kernel modules (zsmalloc.ko, zram.ko, squashfs.ko)
# matching exact stock vendor kernel 3.10.24-rtk-nas without flashing SPI NOR.
set -euo pipefail

usage() {
    echo "Usage: $0 <path-to-linux-kernel.tgz> <path-to-linux-spi.config> <cross-compile-prefix> <output-dir>"
    exit 1
}
[ $# -eq 4 ] || usage

KTAR="$1"
KCFG="$2"
CROSS="$3"
OUTDIR="$4"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "[kmod] Extracting vendor 3.10.24 kernel sources..."
tar -xzf "$KTAR" -C "$WORK"
KSRC="$(find "$WORK" -maxdepth 2 -name Makefile -exec dirname {} \; | head -1)"
[ -n "$KSRC" ] || { echo "ERROR: kernel Makefile not found in $KTAR" >&2; exit 1; }

cp "$KCFG" "${KSRC}/.config"

# Add compatibility header for GCC >= 5 (kernel 3.10 only ships compiler-gcc3/4.h)
for v in 5 6 7 8 9 10 11 12 13 14 15; do
    if [ ! -f "${KSRC}/include/linux/compiler-gcc${v}.h" ]; then
        cp "${KSRC}/include/linux/compiler-gcc4.h" "${KSRC}/include/linux/compiler-gcc${v}.h"
    fi
done

# Enable ZSMALLOC, ZRAM, and SQUASHFS as clean loadable modules
# Note: in Linux 3.10.24 zsmalloc-main.c already has module_init/exit + EXPORT_SYMBOL_GPL,
# only its Kconfig entry used 'bool' instead of 'tristate'.
sed -i 's/bool "Memory allocator/tristate "Memory allocator/' "${KSRC}/drivers/staging/zsmalloc/Kconfig"
sed -i '/CONFIG_ZSMALLOC/d; /CONFIG_ZRAM/d; /CONFIG_SQUASHFS/d' "${KSRC}/.config"
cat >> "${KSRC}/.config" <<'EOF'
CONFIG_STAGING=y
CONFIG_ZSMALLOC=m
CONFIG_ZRAM=m
# CONFIG_ZRAM_DEBUG is not set
CONFIG_SQUASHFS=m
# CONFIG_SQUASHFS_XATTR is not set
CONFIG_SQUASHFS_ZLIB=y
CONFIG_SQUASHFS_LZO=y
# CONFIG_SQUASHFS_XZ is not set
EOF

export ARCH=arm
export CROSS_COMPILE="$CROSS"
export PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:$(dirname "$CROSS")"

echo "[kmod] Running olddefconfig / modules_prepare..."
yes "" | make -C "$KSRC" HOSTCFLAGS="-fcommon -std=gnu11" oldconfig >/dev/null 2>&1 || true
make -C "$KSRC" HOSTCFLAGS="-fcommon -std=gnu11" KCFLAGS="-std=gnu89 -Wno-error" -j"$(nproc)" modules_prepare

echo "[kmod] Building zsmalloc.ko, zram.ko, and squashfs.ko..."
make -C "$KSRC" HOSTCFLAGS="-fcommon -std=gnu11" KCFLAGS="-std=gnu89 -Wno-error" -j"$(nproc)" M=drivers/staging/zsmalloc modules
make -C "$KSRC" HOSTCFLAGS="-fcommon -std=gnu11" KCFLAGS="-std=gnu89 -Wno-error" -j"$(nproc)" \
     KBUILD_EXTRA_SYMBOLS="${KSRC}/drivers/staging/zsmalloc/Module.symvers" M=drivers/staging/zram modules
make -C "$KSRC" HOSTCFLAGS="-fcommon -std=gnu11" KCFLAGS="-std=gnu89 -Wno-error" -j"$(nproc)" M=fs/squashfs modules || true

mkdir -p "$OUTDIR"
for ko in \
    "${KSRC}/drivers/staging/zsmalloc/zsmalloc.ko" \
    "${KSRC}/drivers/staging/zram/zram.ko" \
    "${KSRC}/fs/squashfs/squashfs.ko"; do
    if [ -f "$ko" ]; then
        "${CROSS}strip" --strip-debug "$ko" || true
        cp -a "$ko" "$OUTDIR/"
        echo "  BUILT: $(basename "$ko") ($(stat -c%s "$ko") bytes)"
        strings "$ko" | grep "vermagic=" | head -1
    fi
done
sha256sum "$OUTDIR"/*.ko > "${OUTDIR}/korra-kmods.sha256"
