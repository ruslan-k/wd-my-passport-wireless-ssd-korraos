#!/usr/bin/env bash
# Extract required vendor kernel modules for 3.10.24-rtk-nas from a legally
# obtained stock WD My Passport Wireless SSD firmware (rootfs.tar.gz or live device).
# KorraOS does not redistribute proprietary vendor binaries in git.
set -euo pipefail

usage() {
    echo "Usage: $0 <path-to-stock-rootfs.tar.gz> <output-modules-dir>"
    echo "Example: $0 /path/to/rootfs.tar.gz build/vendor-modules"
    exit 1
}

[ $# -eq 2 ] || usage
SRC_TAR="$1"
OUT_DIR="$2"

[ -f "$SRC_TAR" ] || { echo "ERROR: file not found: $SRC_TAR" >&2; exit 1; }

KVER="3.10.24-rtk-nas"
DEST="${OUT_DIR}/lib/modules/${KVER}/extra"
mkdir -p "$DEST"

TMPDIR="$(mktemp -d)"
trap 'rm -rf "$TMPDIR"' EXIT

echo "[vendor-mods] Extracting 3.10.24-rtk-nas kernel modules from $(basename "$SRC_TAR")..."
tar -xzf "$SRC_TAR" -C "$TMPDIR" "./lib/modules/${KVER}"

# Essential hardware drivers only (Wi-Fi 2.4G/5G, SD reader, USB host, UTF-8, optional exFAT/ufsd)
WANT=(
    "8189es.ko"
    "8811au.ko"
    "rtksd_mod.ko"
    "ehci-hcd.ko"
    "ohci-hcd.ko"
    "sha1_generic.ko"
    "ufsd.ko"
    "jnl.ko"
)

FOUND=0
for mod in "${WANT[@]}"; do
    src="$(find "${TMPDIR}/lib/modules/${KVER}" -name "$mod" -print -quit)"
    if [ -n "$src" ]; then
        cp -a "$src" "${DEST}/${mod}"
        FOUND=$((FOUND + 1))
        echo "  + ${mod} ($(stat -c%s "${DEST}/${mod}") bytes)"
    else
        echo "  ! WARN: ${mod} not found in stock archive"
    fi
done

# Verify vermagic matches 3.10.24-rtk-nas
for ko in "${DEST}"/*.ko; do
    if ! grep -qa "vermagic=3.10.24-rtk-nas" "$ko"; then
        echo "ERROR: vermagic mismatch in $(basename "$ko")" >&2
        exit 1
    fi
done

echo "[vendor-mods] Extracted ${FOUND} verified modules into ${DEST}"
sha256sum "${DEST}"/*.ko > "${OUT_DIR}/vendor-modules.sha256"
