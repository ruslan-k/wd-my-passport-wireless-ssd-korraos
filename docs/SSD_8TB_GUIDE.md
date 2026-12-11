# 8 TB SATA SSD Support & Storage Architecture (KorraOS)

## 1. Multi-LUN Bridge Layout (ASMedia ASM1151W)

The internal `1058:2601` (ASM1151W) bridge exposes a single physical 2.5" SATA SSD as 4 SCSI LUNs:

- **LUN 0 (`/dev/sda`, UserV)**: `0 .. (total_sectors - 8,454,832 - 1)`
  - On Samsung 870 QVO 8 TB (`15,628,053,168` total 512B sectors via SATA):
  - UserV = **`15,619,598,336`** sectors = **7.27 TiB / 8.00 TB**.
- **LUN 1 (`/dev/sdb`, HiddenV1)**: `2,097,152` sectors (1.00 GiB) starting at `LBA 15,619,598,336`
  - `sdb1`: 512 MiB ext4 (persistent `/config/korraos` + stock cache)
  - `sdb2`: 511 MiB ext4 (hwcollect)
- **LUN 2 (`/dev/sdc`, HiddenV2)**: `2,097,152` sectors (1.00 GiB) starting at `LBA 15,621,695,488`
  - `sdc1`: 489 MiB FAT16 (boot images / logs)
  - `sdc2`: 534.7 MiB Linux swap
- **LUN 3 (`/dev/sdd`, HiddenV3)**: `4,194,304` sectors (2.00 GiB) starting at `LBA 15,623,792,640`
  - `sdd1`: 1.00 GiB ext4 (Slot A — Stock WD OS)
  - `sdd2`: 1023 MiB ext4 (Slot B — KorraOS)

## 2. Critical Partitioning Rule for 8 TB Drives

When partitioning the SSD directly over SATA on a host PC, the drive exposes all `15,628,053,168` sectors. Writing a GPT directly to `/dev/sdX` places the backup GPT header at the very end of the disk, **corrupting HiddenV3**.

Always partition UserV through a size-limited loop device matching the bridge's exact UserV limit (`15,619,598,336 * 512 = 7,997,234,348,032` bytes):

```bash
LOOP=$(losetup --find --show -P --sizelimit $((15619598336 * 512)) /dev/sdX)
parted -s "$LOOP" mklabel gpt
parted -s "$LOOP" mkpart "EFI System Partition" fat32 1MiB 201MiB
parted -s "$LOOP" set 1 boot on
parted -s "$LOOP" mkpart "KorraData" ext4 201MiB 100%
# Verify HiddenV1..3 SHA-256 unchanged after partitioning!
losetup -d "$LOOP"
```

## 3. Linux 3.10.24-Compatible EXT4 Formatting

Modern `e2fsprogs` enables features (`metadata_csum`, `orphan_file`) that Linux `3.10.24-rtk-nas` refuses to mount. When formatting `/dev/sda2` for KorraOS (only after explicit owner confirmation and backup!), always use verified Linux 3.10-compatible EXT4 flags:

```bash
mkfs.ext4 -L "KorraData" -m 0 -O extent,flex_bg,uninit_bg,dir_index,sparse_super,large_file,huge_file,extra_isize,^metadata_csum,^64bit,^orphan_file /dev/sda2
```

Notes:
- With 4 KiB blocks, 32-bit block addressing covers up to **16 TiB**, cleanly accommodating the full **7.27 TiB** Samsung 870 QVO 8 TB without requiring the `64bit` feature flag (while `huge_file` + `large_file` provide full >4 GiB and >2 TiB file/offset support).
- Mount options: `noatime,nodiratime,discard` (TRIM is verified supported through the ASM1151W bridge).
- SMART monitoring: `smartctl -d sat -H -A /dev/sda`.

## 4. Safety & Licensing Note on ASM1151W Bridge Firmware

Stock ASM1151W firmware `1006` restricts third-party SATA SSDs via a vendor/SED check. KorraOS does **not** redistribute proprietary ASMedia firmware binaries and its installer **never** flashes the USB–SATA bridge. Users who have independently unlocked their bridge keep that configuration completely untouched across all KorraOS installs and updates.
