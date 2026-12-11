# UART Connection & Recovery Guide (WD My Passport Wireless SSD)

## 1. UART Pinout & Serial Parameters

The KORRA board exposes a 3.3V TTL UART console (`/dev/ttyS0`) on the PCB header:

- **Voltage level**: **3.3V TTL ONLY** (never connect 5V or RS-232 directly!)
- **Baud rate**: `115200`
- **Framing**: `8N1` (8 data bits, no parity, 1 stop bit), hardware/software flow control **OFF**
- **Signals**: `GND`, `TX` (connect to adapter RX), `RX` (connect to adapter TX). Do **not** connect VCC unless intentionally powering the adapter from the board.

Example Linux connection:
```bash
picocom -b 115200 /dev/ttyUSB0
```

Healthy U-Boot boot banner (`ubv=KD3_02`):
```
Load bootcode2
Start bootcode2 at 0x01400000
U-Boot 2012.07 (Dec 15 2017)
[PMX] : Boot root filesystem sdd1
```

## 2. Automatic A/B Rollback (Zero-SPI-Write Trial Mode)

When installed with `scripts/korra-install.sh --enable-korra`, KorraOS uses a fail-safe PID 1 boot selector on Slot A (`/dev/sdd1`) that chain-boots KorraOS on Slot B (`/dev/sdd2`) without modifying SPI NOR:

1. Before reboot, `/config/korraos/boot-mode` is set to `try` and `boot-ok` is cleared.
2. On boot, the selector marks `boot-tried` and switches root to `/dev/sdd2`.
3. Only after KorraOS finishes booting (`S99korra-ready`) does it create `/config/korraos/boot-ok`.
4. If KorraOS crashes, hangs, or loses power before `S99korra-ready`, the **very next reboot** sees `boot-tried` without `boot-ok` and **automatically reverts** to stock WD OS (`/sbin/init.korra-stock-backup`).

## 3. Manual Revert to Stock WD Firmware

### From a running KorraOS or Stock SSH/UART shell:
```sh
/usr/sbin/korra-install.sh --revert-stock
reboot
```

### Offline recovery (by attaching the internal SSD to a Linux PC via SATA/USB adapter):
Because the ASM1151W bridge maps `HiddenV1..3` starting at `LBA = total_sectors - 8,454,832` (for 8 TB Samsung 870 QVO: `LBA 15,619,598,336`), you can mount `/dev/sdb1` (offset `+0` MiB from hidden start, partition 1) or `/dev/sdd1` (offset `+2048` MiB from hidden start, partition 1) using `losetup -o ... -P` and:
1. Write `stock` into `/korraos/boot-mode` on HiddenV1 p1, OR
2. Restore `/sbin/init` from `/sbin/init.korra-stock-backup` on HiddenV3 p1.

## 4. Full Disaster Recovery from Private Backups

Before installing KorraOS, keep private offline backups (outside git) of:
- `spi-mtd0-backup.bin` (8 MiB SPI NOR dump)
- `x600-hidden-4gib.img` (4.00 GiB HiddenV1..3 image)
- `sdc1-boot-files.tar.gz` (`normal.knl`, `normal.dtb`, `rescue.knl`, `rescue.dtb`, `bluecore.audio`)

Never flash official WD `.bin` update bundles onto an 8 TB-upgraded unit without stripping `asmfw/`, because stock updates include ASM1151W firmware `1006` which enforces the original SED/vendor drive lock.
