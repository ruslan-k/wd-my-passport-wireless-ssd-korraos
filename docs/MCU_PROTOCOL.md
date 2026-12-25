# STM32F0 MCU UART Protocol (WD My Passport Wireless SSD / KORRA)

Documented from binary analysis of the stock `mcu_daemon` and live device verification on `/dev/ttyS1`.
KorraOS uses **only** verified commands documented below — never blind command brute-forcing.

## Serial Interface
- Device: `/dev/ttyS1`
- Parameters: `115200 8N1`, raw mode (`B115200 | CS8 | CREAD | CLOCAL`), no flow control.

## Startup Handshake (SoC -> MCU)
1. Send 1-byte initial ACK: `0xEE`
2. Sleep `100 ms`
3. Disable verbose MCU debug spam: `0xB0 0x0F 0x00`

## Framing
- **SoC -> MCU (TX)**: fixed 3-byte frame `[0xB0, cmd, arg]`
- **MCU -> SoC (RX)**: `[0xA0, cmd, payload...]` (NAK from MCU starts with `0xEA`).
  Upon receiving each valid RX packet, SoC replies with 1-byte ACK `0xEE`.

## Verified RX Events (MCU -> SoC)

| Cmd | Payload | Meaning |
|---|---|---|
| `0x01`, `0x10` | 0 bytes | Power button OFF notice -> sync & safe shutdown |
| `0x02` | 1 byte | MCU state report |
| `0x04` | 3 bytes (`maj, min, chr`) | MCU firmware version (`"%d.%02d%c"`) |
| `0x05` | 1 byte (`b0`) | Battery: `charging = (b0 & 0x80) != 0`, `percent = b0 & 0x7F`; critical shutdown if `!charging && percent <= 5` |
| `0x06` | 1 byte | MCU debug byte |
| `0x07` | 0 bytes | Factory reset button combo (**Power + SD Copy** ~10 s) → runs `/usr/sbin/korra-net-reset` (resets Web UI password to `korra`, unlocks STA firewall & restores default Wi-Fi AP; preserves `/mnt/data`, SSH keys, and App Passwords) |
| `0x08` | 0 bytes | NAS mode only event |
| `0x09` | 0 bytes | WPS button press |
| `0x0A` | 0 bytes | USB host connected (switch to DAS mode) -> sync & poweroff |
| `0x0C` | 1 byte | DAS mode lock status |
| `0x0D` | 2 bytes (BE) | Battery cycle count (`(b0 << 8) \| b1`) |
| `0x0E` | 1 byte | GasGauge update report |
| `0x0F` | 4 bytes (`t0..t3`) | Temperature sensors in °C (4 channels: SoC/SSD/PCB/Battery) |
| `0x11` | 2 bytes (`b0, b1`) | Battery voltage: `ac_on = (b0 & 0x80) != 0`, `mV = ((b0 & 0x7F) << 8) \| b1` |
| `0x12` | 0 bytes | Battery overheat emergency -> immediate sync & shutdown |
| `0x14` | 2 bytes | Battery Chemical ID |
| `0x15` | 1 byte | SD Copy button event -> trigger SD/USB import |
| `0x20` | 0 bytes | External USB eject event |
| `0x21` | 2 bytes (`mode, paused`) | KorraOS MCU Battery Protection status (`0`=Off, `1`=Basic 95–100%, `2`=Max 75–80%, `50..99`=Custom; `paused`: `0/1` BQ2419x NVDC charge-pause state) |

## Verified TX Commands (SoC -> MCU, `[0xB0, cmd, arg]`)

| Cmd | Arg | Meaning |
|---|---|---|
| `0x01` | `0x00` | Query MCU firmware version |
| `0x0A` | `0x00` | Firmware update start LED / power-off lock |
| `0x0B` | `0x00` | Firmware update stop |
| `0x0C` | `0x00` | Query battery level |
| `0x0F` | `0x00`/`0x01` | MCU debug messages OFF/ON |
| `0x12` | `0/1` | SD card R/W LED notice |
| `0x15` | `0x00` | Acknowledge NAS mode |
| `0x18` | `0..N` | Network status LED |
| `0x19` | `0x00` | SoC software power-off (cut main rail after Linux halt) |
| `0x1D` | `0/1` | DAS mode ON/OFF (USB mass storage lock) |
| `0x1E` | `0x00` | Query DAS mode status |
| `0x1F` | `0x00` | SoC reset notice |
| `0x20` | `0x00` | Query battery cycle count |
| `0x25`/`0x26` | `0x00` | Enter / Exit standby mode |
| `0x27` | `arg` | Recovery mode LED notice |
| `0x28` | `0x00` | Query battery chemical ID |
| `0x29` | `arg` | USB host port notice |
| `0x2A` | `0,25,50,75,100,124,125` | SD/USB sync progress LED (`0x7C`=error, `0x7D`=done) |
| `0x2C` | `0x00` | Query button status from suspend |
| `0x2E` | `0,1,2,50..99` | KorraOS patched MCU: Set Battery Protection mode (stops charging via TI BQ2419x `REG01[4]=0` keeping NVDC USB power active) |
| `0x2F` | `0x00` | KorraOS patched MCU: Query Battery Protection state (replies with RX `0x21`) |

Commands `0x1B`/`0x1C` (MCU flash update) and `0x22`–`0x24` (factory test mode) are intentionally **excluded** from `korra-hwd` for safety.

## Physical GPIO Buttons (`/dev/gpio`)

During normal awake operation (outside suspend), physical button interrupts are delivered by the Realtek `/dev/gpio` character device rather than MCU UART:
- **`gpio-78`** (`rtk_iso_gpio`, active-low `lo`): **SD Copy (`WD_BTN`)** physical button — `korra-hwd` registers `SIGUSR2` via `ioctl(fd, 1, &req)` and launches `korra-import --button` on press.
- **`gpio-77`** (`rtk_iso_gpio`, active-low `lo`): **Power** physical button — `korra-hwd` registers `SIGUSR1` for button telemetry; long-press power-off is coordinated by the STM32F0 MCU via RX `0x01`/`0x10` and `MCU_CMD_SW_POWEROFF` (`0x19`) on halt.
