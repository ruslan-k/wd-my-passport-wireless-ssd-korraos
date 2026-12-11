#!/bin/sh
# korra-8tb-smoke.sh — Safe, non-destructive verification of 8 TB SSD on KorraOS / stock WD
# Verifies: capacity, SMART (-d sat), TRIM capability, and SHA-256 integrity of a test file
# on the mounted data volume (default 64 MiB; pass --large for >4 GiB file test).
set -eu

DATA_MNT="${KORRA_DATA_MNT:-/mnt/data}"
SIZE_MB=64
[ "${1:-}" = "--large" ] && SIZE_MB=4200

echo "=== 1. Block device geometry (/dev/sda) ==="
SZ="$(cat /sys/block/sda/size 2>/dev/null || echo 0)"
echo "  /dev/sda sectors: ${SZ} ($((SZ / 2048 / 1024)) GiB)"
[ "$SZ" -gt 4294967296 ] && echo "  PASS: >2 TiB LBA48 capacity exposed" || echo "  INFO: <=2 TiB drive"

echo "=== 2. SMART health (-d sat) ==="
if command -v smartctl >/dev/null 2>&1; then
    smartctl -d sat -H /dev/sda | grep -iE "SMART overall|PASSED|FAILED" || true
else
    echo "  SKIP: smartctl not installed"
fi

echo "=== 3. TRIM support ==="
if command -v hdparm >/dev/null 2>&1; then
    hdparm -I /dev/sda 2>/dev/null | grep -iE "Model Number|LBA48|TRIM" || true
fi

echo "=== 4. Non-destructive ${SIZE_MB} MiB R/W SHA-256 test on ${DATA_MNT} ==="
if ! mountpoint -q "$DATA_MNT" 2>/dev/null; then
    echo "  SKIP: ${DATA_MNT} is not mounted"
    exit 0
fi

TEST_FILE="${DATA_MNT}/.korra_smoke_$$.bin"
trap 'rm -f "$TEST_FILE"' EXIT
# Write patterned blocks fast without exhausting entropy pool
dd if=/dev/urandom of="/tmp/korra_seed_$$.bin" bs=1M count=1 status=none
i=0
: > "$TEST_FILE"
while [ "$i" -lt "$SIZE_MB" ]; do
    cat "/tmp/korra_seed_$$.bin" >> "$TEST_FILE"
    i=$((i + 1))
done
sync
H1="$(sha256sum "$TEST_FILE" | awk '{print $1}')"
# Drop page cache to force real disk read-back
echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true
H2="$(sha256sum "$TEST_FILE" | awk '{print $1}')"
rm -f "/tmp/korra_seed_$$.bin" "$TEST_FILE"
echo "  SHA-256 pass1=${H1}"
echo "  SHA-256 pass2=${H2}"
[ "$H1" = "$H2" ] && echo "  PASS: ${SIZE_MB} MiB read-back integrity verified!" || { echo "  FAIL: SHA-256 mismatch!"; exit 1; }
