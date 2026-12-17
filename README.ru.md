# KorraOS — Сверхлёгкая кастомная прошивка для WD My Passport Wireless SSD

> **Языки:** [English](README.md) | **Русский**

**KorraOS** — самостоятельная сверхлёгкая Linux-прошивка на базе Buildroot для **WD My Passport Wireless SSD** (плата `KORRA`, Realtek RTD1195PN, 2 ядра ARMv7 Cortex-A7, 512 МиБ RAM).

> **Актуальный релиз**: **[`v1.5.0`](https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos/releases/tag/v1.5.0)** — проверена на физическом WD My Passport Wireless SSD с разблокированным **Samsung 870 QVO 8 ТБ** (`Thumb-2` + `zlib-ng` NEON, `~24 МиБ` RAM в простое, двухдиапазонный Wi-Fi AP+STA, `korraos.local` mDNS, нативный HTTPS TLS 1.3, Samba 4.22.11 SMB3, RFC 4918 WebDAV, Zero-Knowledge KeePass Vault с историей версий, Syncthing, Soulseek, Debrid со встроенным поиском по индексаторам, проигрыватели Music, Audiobooks + Audiobookshelf API, Books + OPDS-PSE + Komga API + KOReader Sync, офлайн-библиотека Knowledge с ZIM и картами, аппаратная защита батареи STM32F0 и отказоустойчивый A/B OTA с подписью Ed25519). Подробности в [`CHANGELOG.md`](CHANGELOG.md), [`STATUS.md`](STATUS.md) и [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Основные возможности (`v1.5.0`)

- **Оптимизация под Cortex-A7 и ресурс SSD:** полная сборка в **`Thumb-2`** + `-flto=auto` и SIMD-библиотека **`zlib-ng`** (`+82%` сжатие / `+50%` распаковка на реальном RTD1195PN), демоны с `0.0 Hz` в простое, `256 МиБ` ZRAM (`lzo`, swap на SSD отключён), `noatime,nodiratime,commit=60` на `/` и `/mnt/data`, график батареи за 12 ч и почасовая RAM-история SMART (запись за 24 ч, температура/износ за 6 ч), еженедельный безопасный `fstrim` и автопроверка EXT4 (`fsck`) после нештатного отключения.
- **Полная поддержка железа (`korra-hwd`):** событийный C-демон (`~556 КиБ` RSS) для телеметрии STM32F0 MCU (заряд, напряжение, 4 датчика температуры), **аппаратная защита батареи** (патч STM32F0 NVDC — ограничение заряда до 80%/75% или 50–95% при работе от USB), отложенный старт новых загрузок при заряде ≤20% от батареи, автовыключение при простое на батарее, физические кнопки Power и SD Copy (`/dev/gpio`), светодиоды, дедуплицированный импорт с exFAT/FAT32 SDXC и USB-A, горячий переход в USB 3.0 DAS.
- **Сеть, доступ и безопасность:** двухдиапазонный Wi-Fi (`hostapd 2.12` 5 + 2.4 ГГц) + подключение к домашнему Wi-Fi с отказоустойчивым автоотключением AP, нативный mDNS (`korraos.local`), нативный **GnuTLS TLS 1.2/1.3 HTTPS** (автосертификат ECDSA P-256), фаервол **`iptables` default-deny**, отзываемые **пароли приложений** с областями доступа (`webdav`, `opds`, `audiobookshelf`, `komga`), быстрый Dropbear SSH/SFTP (`-W 262144`, до `14 MB/s`), **Samba 4.22.11 SMB2/SMB3** (SMB1 и анонимный доступ заблокированы, можно включать/отключать), **RFC 4918 WebDAV (`/dav/`)**, sysctl-укрепление ядра 3.10, синхронизация времени `SNTPv4` + часовые пояса `TZif2` и **A/B OTA-обновления с подписью Ed25519**.
- **Встроенный оффлайн Web UI (RU/EN, тёмная и светлая темы, без CDN и фреймворков):**
  - **Files:** файловый менеджер с хлебными крошками, серверной сортировкой каталогов (`имя`/`размер`/`дата`/`скрытые`), пагинацией по 200 записей для больших папок, рекурсивным поиском, быстрыми EXIF-превью, мультивыделением (`Копировать`/`Вырезать`/`Вставить`/`Переместить в папку` с Tab-автодополнением), сохранением прав группы в общих библиотеках, текстовым редактором и прямым просмотром видео/аудио/фото/PDF в браузере (`.mp4`, `.mkv`, `.webm`, `.mov`, `.ogv` и др.) с запоминанием позиции видео в `.korraos/video/state.conf`.
  - **Syncthing:** P2P-синхронизация (`v2.2.0`, индекс SQLite на SSD, секреты `0600`, скорости обмена, прогресс сканирования, сопряжение по QR-коду, редактор `.stignore`, `ignorePerms` и кнопка `Revert Local Changes`).
  - **Passwords (Zero-Knowledge KeePass Vault):** клиентское шифрование KDBX 3.1/4.x (`Argon2id`/`Argon2d`/`AES-KDF` в Web Worker, ChaCha20/AES-256, 2FA TOTP, генератор паролей) с атомарной синхронизацией через `/dav/` (совместим с KeePassium, Strongbox, KeePassDX, KeePassXC). **Версии** показывают текущую зашифрованную базу и до 30 предыдущих копий прямо рядом с базами в `<папка>/.korra-vaults/<база>/<версия>.kdbx` (скрыты от WebDAV и Files, в общих папках доступны Syncthing с правами `0750`/`0640`). Заблокируйте базу, выберите версию и нажмите **Восстановить** — заменённая копия останется в истории, перед записью сверяется SHA-256. Внешние изменения в папках обнаруженных баз отслеживаются, пока работает веб-сервис.
  - **Music:** инкрементальный `mmap` + `inotify`-сканер (`Music` + `Downloads/Soulseek`), `Range`-стриминг, перемешивание треков и альбомов, редактор тегов ID3v2.4/FLAC, онлайн-поиск метаданных и обложек по 6 источникам и переименование по шаблону.
  - **Audiobooks и Audiobookshelf API:** проигрыватель аудиокниг из `/mnt/data/Audiobooks/` с естественной очередью по папкам и подпапкам, сохранением последней книги и точной секунды на сервере, кнопкой **`↻1 Повтор трека`**, перемоткой `−15s`/`+30s`, скоростью `0.75×`–`2.0×`, обложками и удалением с подтверждением.
    - **Клиенты Audiobookshelf (например, Tome):** в разделе «Аудиокниги» нажмите **Audiobookshelf**, создайте пароль приложения и введите выданные логин и пароль в клиенте. Сервер — `https://korraos.local` без `/api`. Для самоподписанного сертификата сначала сверьте его отпечаток с указанным в настройках TLS. Поддерживаются каталог, обложки, прямое воспроизведение, скачивание отдельных файлов, закладки и прогресс. Позиция общая с веб-плеером. Это подмножество REST API без транскодирования и OpenID. Отзыв пароля отключает и выданные токены.
  - **Books, OPDS-PSE и Komga API:** инкрементальный `mmap` + `inotify`-каталог EPUB/FB2/PDF/CBZ/CBR с обложками (до 8 МиБ), полноэкранной веб-читалкой, каталогом **OPDS 1.2 + OPDS-PSE** (`/opds`), подмножеством **Komga REST API** (`/api/v1/*`, `/api/v2/*` для Mihon, Koharia, CDisplayEx, Komelia и Lagrange Reader — комиксы со стримингом `?zero_based=true` + PDF) и синхронизацией прогресса **KOReader** (`/koreader/*`). Пароль приложения с областью **Komga** («Система → Безопасность и TLS → Пароли приложений») работает через Basic Auth и `X-API-Key: логин:пароль`, синхронизируя прогресс между Komga-клиентами, OPDS-PSE, KOReader Sync (`partialMD5`) и встроенной читалкой.
  - **Debrid (`korra-debridd`):** нативный C-клиент (~1.8 МиБ RSS) для TorBox, Real-Debrid, AllDebrid, Premiumize, Debrid-Link, Offcloud, PikPak и Mega-Debrid (magnet, `.torrent`, загрузка `.nzb`, WebDL + докачка `.incomplete`) со **встроенным поиском по индексаторам** (Torznab, Newznab, Apibay, YTS, Nyaa, RuTor, офлайн-база RuTracker SQLite FTS5 ~2.87M раздач и ежедневный снимок JacRed FileDB) через приватный Unix-сокет `0600`, мгновенной фильтрацией/сортировкой и автоповторами при сбоях сети.
  - **Knowledge (Офлайн-база знаний):** автономный справочный центр без интернета — нативный ZIM-ридер для Википедии / MDWiki / iFixit, векторная офлайн-карта мира PMTiles (MapLibre), архив PDF Post-Disaster и устойчивая очередь загрузок с отдельным супервизором (`transfer.lock`), переживающая перезапуск `korra-webd` и докачивающая `.part` после перезагрузки.
  - **Soulseek (`korra-slskd`):** нативный C-демон (~1.5 МиБ RSS) для P2P-поиска музыки, скачивания папок, вишлиста, просмотра шар, раздачи 20K+ файлов, UPnP IGD и автопереподключения.
  - **Консоль:** Midnight Commander (`mc 4.8.33`), собранный с родным бэкендом **`S-Lang 2.3.3`** и локалью **`C.UTF-8`** — ровные UTF-8 рамки, мышь и кириллица по SSH.

## Скриншоты веб-интерфейса (`v1.5.0`, синтетические демо-данные)

| Панель (тёмная, EN) | Панель (светлая, EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/01-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/02-dashboard-light.png) |

| Панель (русская локализация) | Файлы (сортировка, пагинация, видео) |
|---|---|
| ![Dashboard RU](docs/screenshots/03-dashboard-ru.png) | ![Files](docs/screenshots/04-files.png) |

| Syncthing (P2P-синхронизация) | Пароли (KeePass Vault и версии) |
|---|---|
| ![Syncthing](docs/screenshots/05-syncthing.png) | ![Passwords](docs/screenshots/06-passwords.png) |

| Музыка и редактор тегов | Аудиокниги и Audiobookshelf API |
|---|---|
| ![Music](docs/screenshots/07-music.png) | ![Audiobooks](docs/screenshots/08-audiobooks.png) |

| Книги (OPDS-PSE, Komga и KOReader) | Debrid (встроенный поиск и очередь) |
|---|---|
| ![Books](docs/screenshots/09-books.png) | ![Debrid](docs/screenshots/10-debrid.png) |

| База знаний (ZIM, карты и загрузки) | Soulseek (нативный P2P-поиск) |
|---|---|
| ![Knowledge](docs/screenshots/11-knowledge.png) | ![Soulseek](docs/screenshots/12-soulseek.png) |

| Накопитель (8 ТБ EXT4, SMART 24ч, Fsck) | Система (защита батареи MCU, время, службы) |
|---|---|
| ![Storage](docs/screenshots/13-storage.png) | ![System](docs/screenshots/14-system.png) |

## Измеренное сравнение: сток WD 1.04.17 vs KorraOS `v1.5.0` (8 ТБ SSD)

| Показатель | Сток WD 1.04.17 | KorraOS `v1.5.0` (Slot B `/dev/sdd2`) |
|---|---|---|
| Время загрузки до Wi-Fi + SSH | ~75 с | **<35 с** |
| Размер образа (`rootfs.tar.gz`) | 329 МиБ на диске | **`41.9 МиБ`** сжатый (`Thumb-2` + `zlib-ng` + Samba4 + GnuTLS + Syncthing + ZIM/MapLibre + SQLite + MC) |
| Память в простое (базовый NAS) | >120 МиБ (systemd, 7x Apache2, Twonky, wdmcserver) | **`~24 МиБ` занято / `~453 МиБ` свободно** (`~51 МиБ` с активным Syncthing и 19K-индексом музыки) |
| Swap и ресурс SSD | 534 МиБ swap-раздел на SSD | **`256 МиБ` ZRAM в RAM**, SSD swap **ВЫКЛ**, `noatime,nodiratime,commit=60`, еженедельный `fstrim` |
| Файловая система данных | exFAT (`ufsd.ko`) | **EXT4** (`7.2 ТБ`, проверена до `6.53 ТБ` LBA, история SMART 24ч + TRIM + авто-fsck) |
| SMB и WebDAV | Устаревший SMB1/SMB2 | **Samba 4.22.11 только SMB2/SMB3** (`2.1 МиБ` RSS) + нативный **RFC 4918 WebDAV** |
| Веб-интерфейс и HTTPS | Apache2 + PHP (>40 МиБ RSS, только HTTP) | **`korra-webd` `~3.0 МиБ` RSS** (GnuTLS TLS 1.3, OPDS-PSE/Komga/ABS/ZIM, RAM `gzip -9`, `sendfile`, `0.0 Hz` idle) |
| Сжатие `zlib` на Cortex-A7 | Скалярный `libzlib` (`9.6 МиБ/с` deflate `-1`) | **`zlib-ng` NEON (`17.5 МиБ/с`, `+82%` сжатие / `+50%` распаковка)** |
| Скорость SSH / SFTP | Dropbear small-code | **Полный `Thumb-2` Dropbear `-W 262144` (до `14.0 MB/s` SCP)** |

## Документация

- [English README](README.md)
- [`CHANGELOG.md`](CHANGELOG.md) — полная история релизов (`v1.0.0` – `v1.5.0`)
- [`STATUS.md`](STATUS.md) — статус проекта и замеры производительности
- [`HARDWARE.md`](HARDWARE.md) — аппаратная спецификация, multi-LUN разметка и матрица функций
- [`docs/INSTALL_AND_BUILD.md`](docs/INSTALL_AND_BUILD.md) — установка, OTA и сборка Buildroot
- [`docs/SECURITY_AUDIT.md`](docs/SECURITY_AUDIT.md) — аудит и меры безопасности
- [`docs/MCU_PROTOCOL.md`](docs/MCU_PROTOCOL.md) — протокол STM32F0 UART и защита батареи
- [`docs/SSD_8TB_GUIDE.md`](docs/SSD_8TB_GUIDE.md) — разблокировка 8 ТБ SSD и настройка EXT4
- [`docs/UART_AND_RECOVERY.md`](docs/UART_AND_RECOVERY.md) — UART-консоль и восстановление
- [`TEST_RESULTS.md`](TEST_RESULTS.md) — подтверждённые результаты тестов на железе и в CI

## Лицензия и отказ от ответственности

- **Оригинальный код KorraOS** (`src/korra-*`, `webui/`, `scripts/`, `buildroot-external/`) распространяется под лицензией **MIT** ([`LICENSE`](LICENSE)).
- **Сторонние open-source компоненты** в релизных образах `rootfs.tar.gz` сохраняют свои исходные лицензии (GPL-2.0/3.0, LGPL-2.1, MPL-2.0, Apache-2.0, BSD, MIT). Полный список пакетов и ссылки на исходный код приведены в [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
- **Проприетарные файлы WD не распространяются:** стоковые образы, прошивки STM32F0 MCU и закрытые модули ядра (`8811au.ko`, `8189es.ko`, `ufsd.ko`, `jnl.ko`) отсутствуют в репозитории и релизах — вспомогательные скрипты работают локально с файлами, легально полученными владельцем со своего устройства.
- **Товарные знаки:** KorraOS — независимый неофициальный проект сообщества, не связанный с Western Digital Corporation и не поддерживаемый ею. *Western Digital*, *WD* и *My Passport* являются зарегистрированными товарными знаками Western Digital Corporation и упоминаются исключительно для указания совместимости оборудования. Установка кастомной прошивки выполняется на ваш страх и риск.
