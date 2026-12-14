#!/bin/sh
# korra-install.sh — Safe, preflight-checked, reversible KorraOS installer for
# WD My Passport Wireless SSD (KORRA) using native Slot B (/dev/sdd2).
#
# Safety guarantees:
# - Never touches SPI NOR (/dev/mtd0), U-Boot, ASM1151W bridge firmware, or STM32F0 MCU
# - Never formats or modifies user data volume (/dev/sda)
# - Preserves stock WD OS intact on /dev/sdd1 (Slot A)
# - Installs KorraOS cleanly onto /dev/sdd2 (Slot B)
# - Uses a fail-safe one-shot boot selector on /dev/sdd1 with automatic fallback
#   to stock WD OS if KorraOS does not confirm boot health on /config/korraos/boot-ok
# - Supports --dry-run, --install <bundle.tar.gz>, --enable-korra, --revert-stock
set -eu

DRY_RUN=0
ACTION=""
BUNDLE=""
VENDOR_MODS=""
SSH_PUBKEY=""

usage() {
    cat <<EOF
KorraOS Safe A/B Installer (WD My Passport Wireless SSD)
Usage:
  $0 --preflight
  $0 --install <korraos-rootfs.tar.gz> [--vendor-mods <dir>] [--ssh-pubkey <file>] [--dry-run]
  $0 --enable-korra [--dry-run]
  $0 --revert-stock [--dry-run]
EOF
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
      --dry-run) DRY_RUN=1; shift ;;
      --preflight) ACTION="preflight"; shift ;;
      --install) ACTION="install"; BUNDLE="${2:-}"; shift 2 ;;
      --vendor-mods) VENDOR_MODS="${2:-}"; shift 2 ;;
      --ssh-pubkey) SSH_PUBKEY="${2:-}"; shift 2 ;;
      --enable-korra) ACTION="enable"; shift ;;
      --revert-stock) ACTION="revert"; shift ;;
      *) usage ;;
    esac
done
[ -n "$ACTION" ] || usage

log() { echo "[korra-install] $*"; }
die() { echo "[korra-install] ERROR: $*" >&2; exit 1; }

preflight() {
    log "Running preflight hardware & safety checks..."
    KVER="$(uname -r)"
    case "$KVER" in
      3.10.24-rtk-nas*) log "  OK kernel: ${KVER}" ;;
      *) die "Unexpected kernel '${KVER}' (expected 3.10.24-rtk-nas on KORRA hardware)" ;;
    esac
    for dev in /dev/sda /dev/sdb1 /dev/sdc1 /dev/sdd1 /dev/sdd2; do
        [ -b "$dev" ] || die "Missing expected multi-LUN block device: ${dev}"
    done
    ROOT_SRC="$(awk '$2 == "/" {print $1}' /proc/mounts | tail -1)"
    log "  OK active root: ${ROOT_SRC}"
    SDD2_SZ="$(cat /sys/block/sdd/sdd2/size 2>/dev/null || echo 0)"
    [ "$SDD2_SZ" -ge 1048576 ] || die "/dev/sdd2 too small (${SDD2_SZ} sectors)"
    log "  OK /dev/sdd2 Slot B size: $((SDD2_SZ / 2048)) MiB"
    SDA_SZ="$(cat /sys/block/sda/size 2>/dev/null || echo 0)"
    log "  OK /dev/sda UserV size: ${SDA_SZ} sectors (untouched)"
    log "Preflight PASSED."
}

install_slot_b() {
    preflight
    [ -f "$BUNDLE" ] || die "Bundle not found: ${BUNDLE}"
    if [ -f "${BUNDLE}.sha256" ]; then
        log "Verifying bundle SHA-256..."
        (cd "$(dirname "$BUNDLE")" && sha256sum -c "$(basename "$BUNDLE").sha256") || die "SHA-256 check failed!"
    fi
    if [ "$DRY_RUN" = "1" ]; then
        log "[DRY-RUN] Would format/populate /dev/sdd2 with ${BUNDLE}, copy 3.10.24-rtk-nas modules, and prepare /dev/sdb1 config."
        return 0
    fi

    MNT="/tmp/korra_slotb"
    mkdir -p "$MNT"
    mountpoint -q "$MNT" && umount "$MNT" || true

    # Ensure /dev/sdd2 is not currently mounted as / (check device major:minor + cmdline)
    ROOT_HEX="$(stat -c '%D' / 2>/dev/null || echo '')"
    SDD2_HEX="$(stat -c '%t%02x' /dev/sdd2 2>/dev/null || echo '')"
    if [ -n "$ROOT_HEX" ] && [ "$ROOT_HEX" = "$SDD2_HEX" ]; then
        die "Refusing to overwrite active root /dev/sdd2 (dev=${ROOT_HEX}); boot Slot A (/dev/sdd1) first."
    fi
    if grep -q "root=/dev/sdd2" /proc/cmdline 2>/dev/null; then
        die "Refusing to overwrite /dev/sdd2 (kernel cmdline root=/dev/sdd2)."
    fi

    log "Formatting /dev/sdd2 with Linux 3.10-compatible ext4..."
    mkfs.ext4 -F -L KORRAOS -O ^metadata_csum,^64bit /dev/sdd2 >/dev/null 2>&1 || \
        mkfs.ext4 -F -L KORRAOS /dev/sdd2 >/dev/null
    mount -t ext4 /dev/sdd2 "$MNT"

    log "Extracting KorraOS rootfs into /dev/sdd2..."
    tar -xzf "$BUNDLE" -C "$MNT"

    # Copy verified vendor kernel modules from running stock OS (or provided dir)
    MOD_DST="${MNT}/lib/modules/3.10.24-rtk-nas/extra"
    mkdir -p "$MOD_DST"
    if [ -n "$VENDOR_MODS" ] && [ -d "$VENDOR_MODS" ]; then
        cp -a "${VENDOR_MODS}"/*.ko "$MOD_DST/" 2>/dev/null || true
    else
        for ko in 8189es.ko 8811au.ko rtksd_mod.ko ehci-hcd.ko ehci-rtk.ko ehci-platform.ko ohci-hcd.ko sha1_generic.ko ufsd.ko jnl.ko; do
            src="$(find /lib/modules/3.10.24-rtk-nas -name "$ko" 2>/dev/null | head -1)"
            [ -n "$src" ] && cp -a "$src" "${MOD_DST}/${ko}"
        done
    fi

    # Install authorized SSH public key into persistent /dev/sdb1 config if supplied
    if [ -n "$SSH_PUBKEY" ] && [ -f "$SSH_PUBKEY" ]; then
        CFG_MNT="/tmp/korra_cfg"
        mkdir -p "$CFG_MNT"
        mount -t ext4 /dev/sdb1 "$CFG_MNT" 2>/dev/null || true
        if mountpoint -q "$CFG_MNT"; then
            mkdir -p "${CFG_MNT}/korraos/ssh"
            cp "$SSH_PUBKEY" "${CFG_MNT}/korraos/ssh/authorized_keys"
            chmod 600 "${CFG_MNT}/korraos/ssh/authorized_keys"
            umount "$CFG_MNT"
        fi
        rmdir "$CFG_MNT" 2>/dev/null || true
    fi

    sync
    df -h "$MNT"
    umount "$MNT"
    rmdir "$MNT"
    log "Slot B (/dev/sdd2) installed cleanly! Stock Slot A (/dev/sdd1) is untouched."
}

enable_korra_selector() {
    preflight
    if [ "$DRY_RUN" = "1" ]; then
        log "[DRY-RUN] Would install fail-safe one-shot KorraOS boot wrapper at /sbin/init (backing up stock init to /sbin/init.stock) with automatic fallback to stock WD OS."
        return 0
    fi

    # Back up original /sbin/init once (stock WD uses /lib/systemd/systemd symlink)
    if [ ! -e /sbin/init.korra-stock-backup ]; then
        cp -a /sbin/init /sbin/init.korra-stock-backup
        log "Backed up stock /sbin/init -> /sbin/init.korra-stock-backup"
    fi

    # Arm one-shot trial flag on /dev/sdb1
    CFG_MNT="/tmp/korra_cfg"
    mkdir -p "$CFG_MNT"
    mount -t ext4 /dev/sdb1 "$CFG_MNT" 2>/dev/null || true
    if mountpoint -q "$CFG_MNT"; then
        mkdir -p "${CFG_MNT}/korraos"
        echo "try" > "${CFG_MNT}/korraos/boot-mode"
        touch "${CFG_MNT}/korraos/boot-pending"
        rm -f "${CFG_MNT}/korraos/boot-ok" "${CFG_MNT}/korraos/boot-tried"
        sync
        umount "$CFG_MNT"
    fi
    rmdir "$CFG_MNT" 2>/dev/null || true

    # Pre-create mountpoints on Slot A while rootfs is writable
    mkdir -p /mnt/korra_cfg /mnt/korra_newroot

    # Write minimal fail-safe PID 1 chain-boot selector (zero SPI writes!)
    cat > /sbin/init.korra-selector <<'EOF'
#!/bin/sh
# KorraOS fail-safe PID 1 slot selector (no SPI NOR changes).
# If KorraOS on /dev/sdd2 fails to confirm /config/korraos/boot-ok,
# the next boot automatically falls back to stock /sbin/init.korra-stock-backup!
export PATH="/sbin:/usr/sbin:/bin:/usr/bin"
mount -t proc proc /proc 2>/dev/null || true
mount -t sysfs sysfs /sys 2>/dev/null || true
[ -e /dev/null ] || mount -t devtmpfs devtmpfs /dev 2>/dev/null || true

# Wait up to 8s for USB-SATA LUNs (/dev/sdb1, /dev/sdd2) to enumerate
i=0
while [ $i -lt 8 ]; do
    [ -b /dev/sdb1 ] && [ -b /dev/sdd2 ] && break
    sleep 1
    i=$((i + 1))
done

BOOT_KORRA=0
if [ -b /dev/sdb1 ] && mount -t ext4 /dev/sdb1 /mnt/korra_cfg 2>/dev/null; then
    # Transactional OTA update staged by korra-ota (Slot B /dev/sdd2 is unmounted here!)
    if [ -f /mnt/korra_cfg/korraos/ota-pending ] && [ -f /mnt/korra_cfg/korraos/ota/rootfs.tar.gz ] && [ -b /dev/sdd2 ]; then
        OTA_TAR="/mnt/korra_cfg/korraos/ota/rootfs.tar.gz"
        OTA_SHA_F="/mnt/korra_cfg/korraos/ota/rootfs.tar.gz.sha256"
        OTA_MAN="/mnt/korra_cfg/korraos/ota/rootfs.tar.gz.manifest"
        OTA_VER=""
        if [ -x /sbin/korra-ota-verify ]; then OTA_VER="/sbin/korra-ota-verify";
        elif [ -x /mnt/korra_cfg/korraos/ota/korra-ota-verify ]; then OTA_VER="/mnt/korra_cfg/korraos/ota/korra-ota-verify"; fi
        SIG_OK=1
        if [ -f "$OTA_MAN" ] && [ -n "$OTA_VER" ]; then
            if ! "$OTA_VER" "$OTA_TAR" "$OTA_MAN" >/dev/null 2>&1; then
                echo "[korra-boot] OTA Ed25519 signature verification FAILED -> rejecting OTA!"
                SIG_OK=0
            fi
        elif [ -f /mnt/korra_cfg/korraos/ota-require-sig ]; then
            echo "[korra-boot] OTA missing required signature or verifier -> rejecting OTA!"
            SIG_OK=0
        fi
        WANT_SHA="$(awk '{print $1}' "$OTA_SHA_F" 2>/dev/null || true)"
        GOT_SHA="$(sha256sum "$OTA_TAR" 2>/dev/null | awk '{print $1}' || true)"
        if [ "$SIG_OK" = "1" ] && [ -n "$WANT_SHA" ] && [ "$WANT_SHA" = "$GOT_SHA" ]; then
            echo "[korra-boot] Applying verified OTA update to /dev/sdd2..."
            mount -t tmpfs tmpfs /tmp 2>/dev/null || true
            mkdir -p /tmp/vmods
            if mount -t ext4 -o ro /dev/sdd2 /mnt/korra_newroot 2>/dev/null; then
                cp -a /mnt/korra_newroot/lib/modules/3.10.24-rtk-nas/extra/*.ko /tmp/vmods/ 2>/dev/null || true
                mkdir -p /tmp/preserve
                cp -a /mnt/korra_newroot/root/.ssh /tmp/preserve/dot_ssh 2>/dev/null || true
                cp -a /mnt/korra_newroot/etc/dropbear /tmp/preserve/dropbear 2>/dev/null || true
                cp -a /mnt/korra_newroot/var/lib/samba/private /tmp/preserve/samba_priv 2>/dev/null || true
                umount /mnt/korra_newroot 2>/dev/null || true
            fi
            if mke2fs -F -t ext4 -L korraos /dev/sdd2 >/dev/null 2>&1 && mount -t ext4 /dev/sdd2 /mnt/korra_newroot 2>/dev/null; then
                if ! gzip -dc "$OTA_TAR" 2>/dev/null | tar -tf - 2>/dev/null | grep -qE '^/|(^|/)\.\.(/|$)' && \
                   gzip -dc "$OTA_TAR" 2>/dev/null | tar -xf - -C /mnt/korra_newroot 2>/dev/null; then
                    mkdir -p /mnt/korra_newroot/lib/modules/3.10.24-rtk-nas/extra /mnt/korra_newroot/oldroot
                    for ko in /tmp/vmods/*.ko; do
                        [ -f "$ko" ] || continue
                        b="$(basename "$ko")"
                        [ -f "/mnt/korra_newroot/lib/modules/3.10.24-rtk-nas/extra/$b" ] || cp -a "$ko" "/mnt/korra_newroot/lib/modules/3.10.24-rtk-nas/extra/$b"
                    done
                    [ -d /tmp/preserve/dot_ssh ] && cp -a /tmp/preserve/dot_ssh /mnt/korra_newroot/root/.ssh 2>/dev/null || true
                    [ -d /tmp/preserve/dropbear ] && rm -rf /mnt/korra_newroot/etc/dropbear && cp -a /tmp/preserve/dropbear /mnt/korra_newroot/etc/dropbear 2>/dev/null || true
                    [ -d /tmp/preserve/samba_priv ] && mkdir -p /mnt/korra_newroot/var/lib/samba && rm -rf /mnt/korra_newroot/var/lib/samba/private && cp -a /tmp/preserve/samba_priv /mnt/korra_newroot/var/lib/samba/private 2>/dev/null || true
                    echo "try" > /mnt/korra_cfg/korraos/boot-mode
                    rm -f /mnt/korra_cfg/korraos/boot-ok /mnt/korra_cfg/korraos/boot-tried /mnt/korra_cfg/korraos/ota-pending "$OTA_TAR" "$OTA_SHA_F"
                    echo "[korra-boot] OTA applied cleanly; booting in fail-safe try mode."
                fi
                sync
                umount /mnt/korra_newroot 2>/dev/null || true
            fi
            umount /tmp 2>/dev/null || true
        else
            echo "[korra-boot] OTA SHA-256 mismatch -> skipping OTA."
            rm -f /mnt/korra_cfg/korraos/ota-pending
            sync
        fi
    fi

    MODE="$(cat /mnt/korra_cfg/korraos/boot-mode 2>/dev/null || echo stock)"
    if [ "$MODE" = "korra" ] || [ "$MODE" = "try" ]; then
        if [ "$MODE" = "try" ]; then
            if [ -f /mnt/korra_cfg/korraos/boot-tried ] && [ ! -f /mnt/korra_cfg/korraos/boot-ok ]; then
                echo "[korra-boot] Previous trial did not complete boot-ok -> AUTO-ROLLBACK to stock!"
                echo "stock" > /mnt/korra_cfg/korraos/boot-mode
                sync
            else
                touch /mnt/korra_cfg/korraos/boot-tried
                sync
                BOOT_KORRA=1
            fi
        else
            BOOT_KORRA=1
        fi
    fi
    umount /mnt/korra_cfg 2>/dev/null || true
fi

if [ "$BOOT_KORRA" = "1" ] && [ -b /dev/sdd2 ] && mount -t ext4 /dev/sdd2 /mnt/korra_newroot 2>/dev/null; then
    if [ -x /mnt/korra_newroot/sbin/init ]; then
        echo "[korra-boot] Switching root to KorraOS (/dev/sdd2)..."
        mount --move /proc /mnt/korra_newroot/proc 2>/dev/null || umount /proc 2>/dev/null || true
        mount --move /sys /mnt/korra_newroot/sys 2>/dev/null || umount /sys 2>/dev/null || true
        mount --move /dev /mnt/korra_newroot/dev 2>/dev/null || true
        cd /mnt/korra_newroot
        if /sbin/pivot_root . oldroot 2>/dev/null; then
            exec /usr/sbin/chroot . /sbin/init </dev/console >/dev/console 2>&1
        fi
    fi
    umount /mnt/korra_newroot 2>/dev/null || true
fi

echo "[korra-boot] Booting stock WD OS (/sbin/init.korra-stock-backup)..."
umount /sys 2>/dev/null || true
umount /proc 2>/dev/null || true
exec /sbin/init.korra-stock-backup "$@"
EOF
    chmod 0755 /sbin/init.korra-selector
    ln -sf init.korra-selector /sbin/init
    sync
    log "KorraOS fail-safe trial boot armed! Next reboot boots /dev/sdd2 with automatic stock fallback."
}

revert_stock() {
    if [ "$DRY_RUN" = "1" ]; then
        log "[DRY-RUN] Would restore /sbin/init from /sbin/init.korra-stock-backup and set boot-mode=stock."
        return 0
    fi
    if [ -e /sbin/init.korra-stock-backup ]; then
        rm -f /sbin/init
        cp -a /sbin/init.korra-stock-backup /sbin/init
        log "Restored stock /sbin/init."
    fi
    CFG_MNT="/tmp/korra_cfg"
    mkdir -p "$CFG_MNT"
    mount -t ext4 /dev/sdb1 "$CFG_MNT" 2>/dev/null || true
    if mountpoint -q "$CFG_MNT"; then
        mkdir -p "${CFG_MNT}/korraos"
        echo "stock" > "${CFG_MNT}/korraos/boot-mode"
        sync
        umount "$CFG_MNT"
    fi
    rmdir "$CFG_MNT" 2>/dev/null || true
    sync
    log "Stock WD OS restored as default."
}

case "$ACTION" in
  preflight) preflight ;;
  install)   install_slot_b ;;
  enable)    enable_korra_selector ;;
  revert)    revert_stock ;;
esac
