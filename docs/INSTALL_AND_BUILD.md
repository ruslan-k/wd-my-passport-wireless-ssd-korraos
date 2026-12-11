# Building, Installing, and Updating KorraOS

## 1. Reproducible Build (Linux x86_64 host)

Prerequisites: `gcc`, `g++`, `make`, `patch`, `perl`, `python3`, `bc`, `cpio`, `unzip`, `rsync`, `curl`, `openssl` development headers.

```sh
git clone https://github.com/ruslan-k/wd-my-passport-wireless-ssd-custom-fw.git
cd wd-my-passport-wireless-ssd-custom-fw

# Optional: build out-of-tree Linux 3.10.24 ZRAM + SquashFS kernel modules
./scripts/build-zram-module.sh

# Build full KorraOS Buildroot 2025.02.20 LTS ARMv7 rootfs (~23 MiB compressed)
./scripts/build.sh
```

Output: `rootfs.tar.gz` and SHA-256 checksum. Proprietary vendor kernel modules (`8811au.ko`, `8189es.ko`, `ehci-*.ko`, `ohci-hcd.ko`, `rtksd_mod.ko`, `ufsd.ko`, `jnl.ko`) are **not** bundled in the public repository; `korra-install.sh` copies them automatically from the device's running stock Slot A (`/dev/sdd1`) during installation, or they can be extracted from a legally obtained WD GPL/firmware archive with `scripts/extract-vendor-modules.sh`.

## 2. Safe Installation onto WD My Passport Wireless SSD (Slot B `/dev/sdd2`)

KorraOS installs exclusively into the inactive Slot B (`/dev/sdd2`, 1023 MiB). Stock WD OS on `/dev/sdd1`, SPI NOR (`/dev/mtd0`), USB–SATA bridge firmware, and STM32F0 MCU firmware are **not** modified.

```sh
# 1. Copy rootfs.tar.gz, scripts/korra-install.sh, and your SSH public key to the stock WD device
scp -O rootfs.tar.gz scripts/korra-install.sh ~/.ssh/id_ed25519.pub root@192.168.60.1:/tmp/

# 2. Run preflight + dry-run
ssh root@192.168.60.1 "sh /tmp/korra-install.sh --preflight"
ssh root@192.168.60.1 "sh /tmp/korra-install.sh --install /tmp/rootfs.tar.gz --dry-run"

# 3. Install to Slot B and arm fail-safe one-shot selector
ssh root@192.168.60.1 "sh /tmp/korra-install.sh --install /tmp/rootfs.tar.gz --ssh-pubkey /tmp/id_ed25519.pub"
ssh root@192.168.60.1 "sh /tmp/korra-install.sh --enable-korra && sync && reboot"
```

After ~35 seconds, connect to Wi-Fi **`KorraOS-5G`** (or **`KorraOS-2G`**), default passphrase `korraos1234`, Web UI at `http://192.168.60.1/` (default admin password `korra` — change after first login), SSH as `root@192.168.60.1` using your ED25519 key.

If the first trial boot fails to reach `S99korra-ready`, the next reboot automatically reverts to stock WD OS.

## 3. Transactional OTA Update (From Running KorraOS)

```sh
scp -O rootfs.tar.gz root@192.168.60.1:/tmp/
ssh root@192.168.60.1 "korra-ota /tmp/rootfs.tar.gz <EXPECTED_SHA256> && reboot"
```

On reboot, `/sbin/init.korra-selector` verifies SHA-256, preserves vendor `.ko` modules, formats and extracts the new image into `/dev/sdd2`, leaves `/config` and `/mnt/data` untouched, and boots in fail-safe `try` mode.

## 4. Instant Revert to Stock WD OS

```sh
ssh root@192.168.60.1 "echo stock > /config/korraos/boot-mode && sync && reboot"
```

To completely remove the selector from stock WD OS: `sh korra-install.sh --revert-stock`.

## 5. Known Limitations

- Uses the vendor Linux `3.10.24-rtk-nas` kernel (mainline kernel is out of scope for v1.x). Do not expose KorraOS administrative interfaces directly to the public internet.
- Initial `mkfs.ext4` on an 8 TB drive must omit post-3.10 EXT4 features (`-O ^metadata_csum,^metadata_csum_seed,^orphan_file,^64bit`).
- Stock WD OS 1.04.17 only auto-mounts exFAT on `/DataVolume`; once `/dev/sda2` is formatted as EXT4 for KorraOS, stock OS still boots cleanly for recovery, while `/mnt/data` is accessed via KorraOS or manual `mount -t ext4 /dev/sda2`.
- Never run an official WD 1.04.17/1.04.18 firmware update package on an 8 TB SSD unless `asmfw` is stripped, because stock `asmfw` 1006 re-enables SED locking on non-WD SSDs.
