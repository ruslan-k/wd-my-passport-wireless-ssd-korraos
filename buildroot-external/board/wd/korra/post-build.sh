#!/bin/sh
set -eu
TARGET_DIR="$1"

mkdir -p "${TARGET_DIR}/config" "${TARGET_DIR}/mnt/data" "${TARGET_DIR}/mnt/sd" "${TARGET_DIR}/mnt/usb" "${TARGET_DIR}/oldroot"
chmod +x "${TARGET_DIR}/etc/init.d/"S*korra-* 2>/dev/null || true

# Ensure Dropbear can find gesftpserver at /usr/libexec/sftp-server
if [ -x "${TARGET_DIR}/usr/libexec/gesftpserver" ]; then
    ln -sf gesftpserver "${TARGET_DIR}/usr/libexec/sftp-server"
fi

# Remove stock Buildroot daemon init scripts that conflict with KorraOS scripts
rm -f "${TARGET_DIR}/etc/init.d/S80dnsmasq" "${TARGET_DIR}/etc/init.d/S91smb" "${TARGET_DIR}/etc/init.d/S50dropbear" "${TARGET_DIR}/etc/init.d/S35iptables" "${TARGET_DIR}/etc/iptables.conf"
chmod +x "${TARGET_DIR}"/etc/init.d/S* "${TARGET_DIR}"/usr/sbin/korra-* 2>/dev/null || true

# Limit syslogd ring buffer / file rotation and skip kern.debug PMIC spam to preserve daemon history in RAM
if [ -f "${TARGET_DIR}/etc/init.d/S01syslogd" ]; then
    sed -i 's/SYSLOGD_ARGS=.*/SYSLOGD_ARGS="-s 256 -b 2 -l 7"/' "${TARGET_DIR}/etc/init.d/S01syslogd" || true
fi

# Minify and pre-compress static Web UI assets at gzip -9 so korra-webd caches them in RAM with zero runtime deflate CPU
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
if [ -d "${TARGET_DIR}/usr/share/korraos/webui" ]; then
    if command -v python3 >/dev/null 2>&1 && [ -f "${SCRIPT_DIR}/minify-webui.py" ]; then
        python3 "${SCRIPT_DIR}/minify-webui.py" "${TARGET_DIR}/usr/share/korraos/webui"
    fi
    for f in "${TARGET_DIR}/usr/share/korraos/webui"/*.html \
             "${TARGET_DIR}/usr/share/korraos/webui"/*.js \
             "${TARGET_DIR}/usr/share/korraos/webui"/*.css \
             "${TARGET_DIR}/usr/share/korraos/webui"/*.svg; do
        [ -f "$f" ] || continue
        gzip -9 -c -n "$f" > "${f}.gz"
        touch -r "$f" "${f}.gz"
    done
fi

# Bundle out-of-tree 3.10.24-rtk-nas modules (zsmalloc/zram/squashfs) and optional vendor modules if provided
MOD_DST="${TARGET_DIR}/lib/modules/3.10.24-rtk-nas/extra"
if [ -n "${KORRA_KMODS_DIR:-}" ] && [ -d "${KORRA_KMODS_DIR}" ]; then
    mkdir -p "${MOD_DST}"
    cp -a "${KORRA_KMODS_DIR}"/*.ko "${MOD_DST}/" 2>/dev/null || true
fi
if [ -n "${KORRA_VENDOR_MODS_DIR:-}" ] && [ -d "${KORRA_VENDOR_MODS_DIR}" ]; then
    mkdir -p "${MOD_DST}"
    cp -a "${KORRA_VENDOR_MODS_DIR}"/*.ko "${MOD_DST}/" 2>/dev/null || true
fi
