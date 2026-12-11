#!/bin/sh
set -eu
TARGET_DIR="$1"

mkdir -p "${TARGET_DIR}/config" "${TARGET_DIR}/mnt/data" "${TARGET_DIR}/mnt/sd" "${TARGET_DIR}/mnt/usb"
chmod +x "${TARGET_DIR}/etc/init.d/"S*korra-* 2>/dev/null || true

# Ensure Dropbear can find gesftpserver at /usr/libexec/sftp-server
if [ -x "${TARGET_DIR}/usr/libexec/gesftpserver" ]; then
    ln -sf gesftpserver "${TARGET_DIR}/usr/libexec/sftp-server"
fi

# Limit syslogd ring buffer / file rotation to prevent RAM/flash growth
if [ -f "${TARGET_DIR}/etc/init.d/S01syslogd" ]; then
    sed -i 's/SYSLOGD_ARGS=.*/SYSLOGD_ARGS="-s 256 -b 2"/' "${TARGET_DIR}/etc/init.d/S01syslogd" || true
fi
