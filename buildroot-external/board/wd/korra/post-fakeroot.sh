#!/bin/sh
set -eu
TARGET_DIR="$1"

# Strip unnecessary setuid-root bit from /bin/busybox (runs inside fakeroot after package permission tables)
if [ -f "${TARGET_DIR}/bin/busybox" ]; then
    chmod 0755 "${TARGET_DIR}/bin/busybox"
fi
