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

## 5. Password & Network Recovery Without Data Loss

User files on `/mnt/data` (`/dev/sda2`) are completely separate from system configuration on `/config` (`/dev/sdb1`) and are **never deleted** when resetting the password or network settings.

### Option A — Hardware Button Combo (No SSH or Disassembly Required)

Matches the stock WD My Passport Wireless SSD recovery combo: while the device is powered **ON**, press and hold both **Power** and **SD Copy** buttons together for ~10 seconds. The STM32F0 MCU emits event `0x07` (`factory_reset_combo`) to `korra-hwd`, which runs `/usr/sbin/korra-net-reset` (serialized with a lock in `/run/korra-net-reset.lock`).

| Reset | Preserved (Untouched) |
|---|---|
| Web UI admin password → back to default **`korra`** (`/config/korraos/auth.hash` and `.auth.hash.tmp` removed, `korra-webd` restarted to clear `g_auth_ever_configured`, active sessions, Basic Auth cache, and HTTP `429` rate-limits); **Telegram 2FA (`2fa.conf`, `2fa_trusted.conf`) cleared** and **internet tunnels (Tailscale, Cloudflare/Pinggy) stopped & disabled** before restoring the default password | All user files & media libraries on `/mnt/data` (Photos, Music, Audiobooks, Books, Knowledge, Imports, Syncthing folders) |
| Firewall STA access rules → `enabled=1`, HTTP/HTTPS/SSH/SMB allowed (default-deny remains active) | SSH authorized keys (`/config/korraos/ssh/authorized_keys`) |
| Wi-Fi AP → `KorraOS` / `korraos1234` at `192.168.60.1` (`5g`, saved upstream STA credentials cleared) | App Passwords (`app_tokens.conf`), Samba DB, TLS cert/key, Syncthing/Soulseek/Debrid/ListenBrainz configs, and power/battery-protection settings |

After the reset completes, connect to the `KorraOS` Wi-Fi network, open `https://192.168.60.1/` (or `https://korraos.local/`), sign in with **`korra`**, and immediately set a new admin password and Wi-Fi AP passphrase (the Web UI shows a default-credential warning banner until changed).

> **Note:** On units without an `auth.hash` file, `korra-webd` only accepts the default password `korra` after a clean daemon start (`g_auth_ever_configured == false`). Deleting `auth.hash` at runtime without restarting `korra-webd` intentionally fails closed.

### Option B — Via SSH (Keeps Wi-Fi Settings Intact)

If you still have SSH key access and only want to reset the Web UI password without resetting Wi-Fi:
```sh
rm -f /config/korraos/auth.hash /config/korraos/.auth.hash.tmp && sync && /etc/init.d/S50korra-webd restart
```
Samba passwords can be updated over SSH via `smbpasswd -a korra`, and scoped App Passwords (WebDAV, OPDS, Audiobookshelf, Komga, OpenSubsonic) can be regenerated in **System → Security**.

### Option C — USB 3.0 DAS Mode (Read Files Only)

Plugging the device into a computer over the USB 3.0 Micro-B port switches it into DAS (external drive) mode, exposing `/mnt/data` directly with no KorraOS login required. The hidden `/config` partition containing `auth.hash` is not exposed by the ASM1151W bridge over USB.
