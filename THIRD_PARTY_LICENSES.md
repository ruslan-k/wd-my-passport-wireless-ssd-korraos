# Third-Party Licenses

KorraOS original sources (`src/korra-hwd`, `src/korra-webd`, `webui/`, `scripts/`, `buildroot-external/`) are licensed under the MIT License (`LICENSE`).

KorraOS is built using Buildroot 2025.02.20 LTS and incorporates the following open-source userspace components, each governed by its respective upstream license:

| Component | Version | License |
|---|---|---|
| Buildroot | 2025.02.20 LTS | GPL-2.0-or-later |
| GNU C Library (glibc) | 2.41 | LGPL-2.1-or-later |
| BusyBox | 1.37.0 | GPL-2.0-only |
| Dropbear SSH | 2026.93 | MIT |
| gesftpserver | upstream | GPL-2.0-or-later |
| Samba | 4.22.11 | GPL-3.0-or-later |
| hostapd / wpa_supplicant | 2.12 | BSD-3-Clause |
| dnsmasq | 2.90 | GPL-2.0-only or GPL-3.0-only |
| e2fsprogs | 1.47.2 | GPL-2.0-or-later / LGPL-2.1-or-later |
| exfatprogs | 1.2.5 | GPL-2.0-only |
| dosfstools | 4.2 | GPL-3.0-or-later |
| smartmontools | 7.4 | GPL-2.0-or-later |
| hdparm | 9.65 | BSD-style |
| parted | 3.8 | GPL-3.0-or-later |
| iproute2 | 6.14.0 | GPL-2.0-only |
| rsync | 3.5.2 | GPL-3.0-or-later |
| curl / libcurl | 8.23.0 | curl (MIT-like) |
| OpenSSL | 3.x | Apache-2.0 |

## Vendor Kernel & Modules

The device's vendor Linux `3.10.24-rtk-nas` kernel (GPL-2.0, WD My Passport Wireless SSD GPL source release) and proprietary vendor modules (`8811au.ko`, `8189es.ko`, `ufsd.ko`, `jnl.ko`) are **not** distributed inside this repository. Out-of-tree modules built by `scripts/build-zram-module.sh` (`zsmalloc.ko`, `zram.ko`, `squashfs.ko`) are compiled from the Linux 3.10.24 GPL-2.0 kernel source tree.
