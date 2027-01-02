# KorraOS — Сверхлёгкая кастомная прошивка для WD My Passport Wireless SSD

> **Языки:** [English](README.md) | **Русский**

**KorraOS** — самостоятельная сверхлёгкая Linux-прошивка на базе Buildroot для **WD My Passport Wireless SSD** (плата `KORRA`, Realtek RTD1195PN, 2 ядра ARMv7 Cortex-A7, 512 МиБ RAM).

> **Актуальный релиз**: **[`v1.10.0`](https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos/releases/tag/v1.10.0)** — проверена на физическом WD My Passport Wireless SSD с разблокированным **8 ТБ SATA SSD** (`Thumb-2` + `zlib-ng` NEON, `~24 МиБ` RAM в простое, двухдиапазонный Wi-Fi AP+STA, `korraos.local` mDNS, нативный HTTPS TLS 1.3, **рекомендации Debrid на базе IMDb + AI-консенсуса**, **лёгкий видеоплеер Videos с CMAF-ремуксом без перекодирования и офлайн-шрифтами субтитров**, **удалённый доступ без внешнего IP через Tailscale + Tailscale Funnel + Cloudflare/Pinggy Quick Tunnel**, **нативный Telegram-бот оповещений, ChatOps и Telegram 2FA**, Samba 4.22.11 SMB3, RFC 4918 WebDAV, Zero-Knowledge KeePass Vault с историей версий, Syncthing, Soulseek, Debrid со встроенным поиском по индексаторам, нативная галерея Photos с просмотром камерных RAW, Music + OpenSubsonic 1.16.1 + офлайн-движок Radio + обогащение метаданных с защитой от омонимов + скробблинг ListenBrainz, read-only просмотр SD-карты в Files и Photos с авто-отмонтированием, Audiobooks + Audiobookshelf API, Books + OPDS-PSE + Komga API + KOReader Sync, офлайн-библиотека Knowledge и Lastbook с ZIM и картами, анализатор диска, 24-часовая телеметрия, аппаратная защита батареи STM32F0 и отказоустойчивый A/B OTA с подписью Ed25519). Подробности в [`CHANGELOG.md`](CHANGELOG.md), [`STATUS.md`](STATUS.md) и [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Основные возможности (`v1.10.0`)

- **Оптимизация под Cortex-A7 и ресурс SSD:** полная сборка в **`Thumb-2`** + `-flto=auto` и SIMD-библиотека **`zlib-ng`** (`+82%` сжатие / `+50%` распаковка на реальном RTD1195PN), демоны с `0.0 Hz` в простое, `256 МиБ` ZRAM (`lzo`, swap на SSD отключён), `noatime,nodiratime,commit=60` на `/` и `/mnt/data`, график батареи за 12 ч, 24-часовая RAM-телеметрия температур/сети/SMART, **анализатор занятого места** (Sunburst и Treemap), еженедельный безопасный `fstrim` и автопроверка EXT4 (`fsck`) после нештатного отключения.
- **Полная поддержка железа (`korra-hwd` и `korra-import`):** событийный C-демон (`~556 КиБ` RSS) для телеметрии STM32F0 MCU (заряд, напряжение, 4 датчика температуры), **аппаратная защита батареи** (патч STM32F0 NVDC — ограничение заряда до 80%/75% или 50–95% при работе от USB), отложенный старт новых загрузок при заряде ≤20% от батареи, автовыключение при простое на батарее, физические кнопки Power и SD Copy (`/dev/gpio`), светодиоды, дедуплицированный импорт с exFAT/FAT32 SDXC и USB-A с проверкой размера и SHA-256 (автоматический RAM-патч `rtksd_mod` **UHS-I `SDR50` 100 МГц + `400 мс` антидребезг** в `S05korra-modules`, тюнинг очереди, проверка сектора 0, авто-перемонтирование при сбросе карты и гарантированное авто-отмонтирование после импорта), горячий переход в USB 3.0 DAS.
- **Сеть, доступ и безопасность:** двухдиапазонный Wi-Fi (`hostapd 2.12` 5 + 2.4 ГГц) + подключение к домашнему Wi-Fi с отказоустойчивым автоотключением AP, смена пароля резервной AP в `Network → Wi-Fi & AP` (предупреждение о дефолтном пароле скрывается при подключённом STA или выключенном локальном `hostapd`), нативный mDNS (`korraos.local`), нативный **GnuTLS TLS 1.2/1.3 HTTPS** (автосертификат ECDSA P-256), защита от DNS rebinding, фаервол **`iptables` default-deny**, отзываемые **пароли приложений** с областями доступа (`webdav`, `opds`, `audiobookshelf`, `komga`, `subsonic`), быстрый Dropbear SSH/SFTP (`-W 262144`, до `14 MB/s`), **Samba 4.22.11 SMB2/SMB3** (SMB1 и анонимный доступ заблокированы, можно включать/отключать), **RFC 4918 WebDAV (`/dav/`)**, sysctl-укрепление ядра 3.10, синхронизация времени `SNTPv4` + часовые пояса `TZif2`, **A/B OTA-обновления с подписью Ed25519** (`korra-ota-verify` с защитой от даунгрейда) и **аппаратное восстановление пароля и сети без потери файлов** (удерживать **Power + SD Copy** ~10 с → останавливает интернет-туннели, сбрасывает Telegram 2FA, пароль Web UI на `korra`, правила файрвола и AP по умолчанию без удаления данных на `/mnt/data` и SSH-ключей; см. [`docs/UART_AND_RECOVERY.md`](docs/UART_AND_RECOVERY.md#5-password--network-recovery-without-data-loss)).
- **Удалённый доступ без внешнего IP, Telegram-бот и 2FA (`v1.8.0`):**
  - **Tailscale `1.106.6` (`userspace-networking`, без `TUN` в ядре) и Tailscale Funnel:** приватный HTTPS Serve (`unix:/run/korra-webd-tunnel.sock`) и публичная ссылка **Tailscale Funnel** (`https://<node>.<tailnet>.ts.net`, Let's Encrypt HTTPS, без таймаута по умолчанию, без лимитов 429/размера и без своего домена).
  - **Временные туннели (`Cloudflare 2026.12.2` + авто-fallback на `Pinggy Free`):** временные HTTPS-ссылки со строгим allowlist `Host:`, авто-отключением по таймеру и автоматическим переключением на Pinggy Free (SSH/443) при HTTP `429` от `trycloudflare.com`.
  - **Нативный Telegram-бот (`korra-tgd`) и двухфакторная авторизация (2FA):** непривилегированный C-демон (`libcurl`) для оповещений о питании/температурах/SMART/безопасности/импорте (с опциональным каналом алертов), интерактивные команды владельца (`/status`, `/funnel on|off`, `/cf on|off`, `/ts on|off`, `/logout`, `/alerts`) и **Telegram 2FA** (push-кнопки **Approve / Deny & Block** + 6-значный код + 8 офлайн резервных кодов + доверенные браузеры + запрет системных админ-операций через туннель по умолчанию).
- **Встроенный оффлайн Web UI (RU/EN, тёмная и светлая темы, без CDN и фреймворков):**
  - **Files:** файловый менеджер с **двухпанельным режимом Dual Panel** в стиле Solid Explorer (`Alt+2`, ленивая загрузка), хлебными крошками, серверной сортировкой каталогов (`имя`/`размер`/`дата`/`скрытые`), пагинацией по 200 записей для больших папок, рекурсивным поиском, быстрыми EXIF-превью, **переключателем SSD / SD-карта (только чтение) и безопасным ⏏ извлечением SD** (`?root=sd`), мультивыделением (`Копировать`/`Вырезать`/`Вставить`/`Переместить в папку` с Tab-автодополнением), сохранением прав группы в общих библиотеках, текстовым редактором и прямым просмотром видео/аудио/фото/PDF в браузере (`.mp4`, `.mkv`, `.webm`, `.mov`, `.ogv` и др.) с запоминанием позиции видео в `.korraos/video/state.conf`.
  - **Videos (Видеоплеер CMAF + WASM, онлайн-субтитры и автосинк, `v1.9.0`):** изолированная папка `~/Videos` с постерами, натуральной сортировкой, «Продолжить просмотр», главами, открытием во внешних плеерах (`M3U`/`VLC`/`IINA`/`Infuse`), Direct Play + живым fMP4/CMAF-ремуксом (`-threads 2`, GOP-фрагменты `2 с`, проактивная очистка MSE, LGPL-only **FFmpeg `6.1.5`** с патчем пропуска шрифтов Matroska), **браузерным LGPL FFmpeg WASM-декодером старых кодеков** (`mpeg4`/XviD/DivX, `mpeg2video`, `mpeg1video`, `h263`, `mjpeg`, `vc1`, `wmv3` с WebGL-рендерингом, фоновым воспроизведением и PTS-синхронизацией звука), **онлайн-субтитрами** (OpenSubtitles.com REST API v1 + Stremio v3 fallback, дедупликация, выбор омонимов), **многоточечным автосинком субтитров** (нативный C 8 кГц `FC`/mid-side VAD + 7-шкальный 50 Гц FFT и опциональные браузерные пакеты TinyASR WASM `EN/RU/UK`), настройкой субтитров в стиле Stremio (`Aa`, горячие клавиши `G`/`H`, сохранение дорожек/сдвига на видео и глобального стиля), автоскрытием нижней панели через 5 с, паузой по клику и **7 встроенными офлайн-шрифтами WOFF2** (кириллица + латиница, SIL OFL 1.1, ленивая загрузка).
  - **Photos (Галерея и просмотр RAW без копирования):** галерея с SQLite-индексом, лентой/папками, лайтбоксом с EXIF/гистограммой/зеброй, поворотом JPEG без потерь на ±90°, быстрым извлечением встроенных превью из RAW (`.RAF`, `.CR2`/`.CR3`, `.NEF`, `.ARW`, `.DNG`, `.ORF`, `.RW2`) и **read-only просмотром SD-карты** (`?source=sd`) через временный RAM-индекс (`/run/korra-sd-photos.sqlite` — 0 записей на SSD/SD).
  - **Syncthing:** P2P-синхронизация (`v2.2.0`, индекс SQLite на SSD, секреты `0600`, скорости обмена, прогресс сканирования, сопряжение по QR-коду, редактор `.stignore`, `ignorePerms` и кнопка `Revert Local Changes`).
  - **Passwords (Zero-Knowledge KeePass Vault):** клиентское шифрование KDBX 3.1/4.x (`Argon2id`/`Argon2d`/`AES-KDF` в Web Worker, ChaCha20/AES-256, 2FA TOTP, генератор паролей) с атомарной синхронизацией через `/dav/` (совместим с KeePassium, Strongbox, KeePassDX, KeePassXC). **Версии** хранят до 30 предыдущих зашифрованных копий рядом с базами в `<папка>/.korra-vaults/<база>/<версия>.kdbx` с проверкой SHA-256 при восстановлении.
  - **Music, OpenSubsonic 1.16.1, офлайн-радио и ListenBrainz:**
    - Инкрементальный `mmap` + `inotify`-сканер (`Music` + `Downloads/Soulseek`, без обрезания длинных >128-байтных имён файлов), `Range`-стриминг, перемешивание треков и альбомов, редактор тегов ID3v2.4/FLAC, онлайн-поиск метаданных/обложек и переименование по шаблону.
    - **Нативный OpenSubsonic 1.16.1 REST API (`/rest/*`, 0 лишних демонов):** работает строго в пределах основной папки `Music` (`root_idx == 0`) по отзываемым паролям приложений `subsonic` (`apiKeyAuthentication`), поддерживает стриминг, обложки, быстрый инкрементальный манифест синхронизации (`GET /rest/korraSyncManifest.view`) и выгрузку каталога тегов/похожих артистов (`GET /rest/korraRadioCatalog.view`) для плееров вроде [`fiio-m6-gabagoolOS`](https://github.com/ruslan-k/fiio-m6-gabagoolOS), Symfonium, Feishin, Tempo и Amperfy.
    - **Движок офлайн-радио и обогащение метаданных по альбомам:** Artist Radio (TF-IDF сходство стилей, Jaccard по настроениям, близость эпохи/BPM и чередование артистов), Mood Radio (строго mood-теги) и алфавитный Top-100 Genre/Style Radio с мгновенной загрузкой (`< 1 мс` из RAM-кеша). Фоновое обогащение использует бесплатные источники без ключей (Deezer, MusicBrainz, ListenBrainz, Bandcamp, TheAudioDB + опционально Discogs), не меняет аудиофайлы, разделяет артистов-омонимов по MusicBrainz UUID и автоматически возобновляется после перезагрузок.
    - **Нативный скробблинг ListenBrainz (только папка `Music`):** прямой GnuTLS-клиент API v1 с локальной офлайн-очередью (до 2 000 прослушиваний) и опциональной пересылкой скробблов из OpenSubsonic.
  - **Audiobooks и Audiobookshelf API:** проигрыватель аудиокниг из `/mnt/data/Audiobooks/` с естественной очередью по папкам и подпапкам, сохранением последней книги и точной секунды на сервере, кнопкой **`↻1 Повтор трека`**, перемоткой `−15s`/`+30s`, скоростью `0.75×`–`2.0×`, обложками и совместимостью с клиентами Audiobookshelf (`https://korraos.local`).
  - **Books, OPDS-PSE и Komga API:** инкрементальный `mmap` + `inotify`-каталог EPUB/FB2/PDF/CBZ/CBR с обложками (до 8 МиБ), полноэкранной веб-читалкой, каталогом **OPDS 1.2 + OPDS-PSE** (`/opds`), подмножеством **Komga REST API** (`/api/v1/*`, `/api/v2/*` для Mihon, Koharia, CDisplayEx, Komelia и Lagrange Reader) и синхронизацией прогресса **KOReader** (`/koreader/*`).
  - **Debrid (`korra-debridd`):** нативный C-клиент (~1.8 МиБ RSS) для TorBox, Real-Debrid, AllDebrid, Premiumize, Debrid-Link, Offcloud, PikPak и Mega-Debrid со **встроенным поиском по индексаторам** (Torznab, Newznab, Apibay, YTS, Nyaa, RuTor, **Knaben**, **Torrents-CSV**, **TheRARBG**, офлайн-база RuTracker SQLite FTS5 и ежедневный снимок JacRed FileDB) через приватный Unix-сокет `0600`, прямой вкладкой **IMDb Watchlist** (`ur...`/`ls...`, настройка в Settings, автосинк раз в месяц, поиск в 1 клик) и **рекомендациями IMDb + опциональный AI-консенсус** (`v1.10.0`: авто-профиль вкуса по оценкам IMDb `userRatings`, IMDb Similar и Discovery, 3-позиционные чипы поджанров, 11 AI-провайдеров вкл. OpenCode Go/Zen и локальный Ollama с верификацией через IMDb GraphQL и переранжированием, уровни консенсуса `3/3 → 2/3 → 1/3`, фильтр `Hide already downloaded`).
  - **Knowledge (Офлайн-база знаний):** автономный справочный центр без интернета — нативный ZIM-ридер с ограниченным LRU-кешем для Википедии / MDWiki / iFixit, векторная офлайн-карта мира PMTiles (MapLibre), библиотека Lastbook (ZIP64) и архив PDF Post-Disaster с устойчивой очередью загрузок (`transfer.lock`).
  - **Soulseek (`korra-slskd`):** нативный C-демон (~1.5 МиБ RSS) для P2P-поиска музыки, скачивания папок с сохранением статуса очереди и живым прогрессом, рекомендаций альбомов из Last.fm с умной дедупликацией по локальной библиотеке, вишлиста, просмотра шар, раздачи 20K+ файлов, UPnP IGD и автопереподключения.
  - **Консоль:** Midnight Commander (`mc 4.8.33`), собранный с родным бэкендом **`S-Lang 2.3.3`** и локалью **`C.UTF-8`** — ровные UTF-8 рамки, мышь и кириллица по SSH.

> [!WARNING]
> **Совместимость встроенного слота SD-карт:** устаревший SD-контроллер Realtek RTD1195 и стоковый драйвер ядра `3.10.24` (`rtksd_mod.ko`) часто сбоят или не читают современные/ёмкие UHS-I SDXC карты в стоковом режиме `SDR104` (~189–208 МГц) и имеют баг антидребезга (`1 мс` при втыкании). **KorraOS автоматически применяет проверенный 4-инструкционный RAM-патч (`S05korra-modules`, 0 записей на SSD, проприетарный бинарь в репе не хранится)**, переводя слот в **`1.8 В UHS-I SDR50` (100 МГц, `PAD_DRIVE=0x3f`, полная калибровка фаз `CMD19`, ~28–36 МБ/с)** с антидребезгом **`400 мс`** (откат на стоковый `SDR104`: `touch /etc/korraos-sd-sdr104`). Аппаратные лимиты контроллера при этом сохраняются: **SDUC (>2 ТБ)** не поддерживаются, карты **UHS-II** работают в режиме обратной совместимости UHS-I, а если конкретная карта всё равно несовместима электрически со встроенным слотом, используйте внешний **USB-картридер** в порту USB-A (поддерживается в `korra-import`).

## Скриншоты веб-интерфейса (`v1.7.0`, синтетические демо-данные)

| Панель (тёмная, EN — графики сети и температур за 24 ч) | Панель (светлая, EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/01-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/02-dashboard-light.png) |

| Панель (русская локализация) | Файлы (переключатель SSD / SD-карта и извлечение) |
|---|---|
| ![Dashboard RU](docs/screenshots/03-dashboard-ru.png) | ![Files](docs/screenshots/04-files.png) |

| Фото (галерея, камерные RAW и просмотр SD-карты) | Музыка (альбомы, папки и OpenSubsonic) |
|---|---|
| ![Photos](docs/screenshots/05-photos.png) | ![Music](docs/screenshots/06-music.png) |

| Музыка → Радио (Mood, Style и Artist Radio + обогащение) | Аудиокниги и Audiobookshelf API |
|---|---|
| ![Music Radio](docs/screenshots/07-music-radio.png) | ![Audiobooks](docs/screenshots/08-audiobooks.png) |

| Книги (OPDS-PSE, Komga и KOReader) | Пароли (KeePass Vault и версии) |
|---|---|
| ![Books](docs/screenshots/09-books.png) | ![Passwords](docs/screenshots/10-passwords.png) |

| Syncthing (P2P-синхронизация) | Debrid (встроенный поиск и очередь) |
|---|---|
| ![Syncthing](docs/screenshots/11-syncthing.png) | ![Debrid](docs/screenshots/12-debrid.png) |

| Soulseek (нативный P2P-поиск и шары) | База знаний (ZIM, карты и Lastbook) |
|---|---|
| ![Soulseek](docs/screenshots/13-soulseek.png) | ![Knowledge](docs/screenshots/14-knowledge.png) |

| Накопитель (8 ТБ EXT4, анализатор диска Sunburst и SMART) | Сеть (двухдиапазонный AP+STA, mDNS и PHY) |
|---|---|
| ![Storage](docs/screenshots/15-storage.png) | ![Network](docs/screenshots/16-network.png) |

| Импорт с SD / USB (SHA-256 и авто-извлечение) | Система (защита батареи MCU, SNTP и службы) |
|---|---|
| ![SD Import](docs/screenshots/17-import.png) | ![System](docs/screenshots/18-system.png) |

## Измеренное сравнение: сток WD 1.04.17 vs KorraOS `v1.10.0` (8 ТБ SSD)

| Показатель | Сток WD 1.04.17 | KorraOS `v1.10.0` (Slot B `/dev/sdd2`) |
|---|---|---|
| Время загрузки до Wi-Fi + SSH | ~75 с | **<35 с** |
| Размер образа (`rootfs.tar.gz`) | 329 МиБ на диске | **`69.79 МиБ`** сжатый (`Thumb-2` + `zlib-ng` + FFmpeg 6.1.5 LGPL + WASM-декодер + Samba4 + GnuTLS + Syncthing + Tailscale + cloudflared + ZIM/MapLibre + SQLite + MC + офлайн-шрифты) |
| Память в простое (базовый NAS) | >120 МиБ (systemd, 7x Apache2, Twonky, wdmcserver) | **`~24 МиБ` занято / `~453 МиБ` свободно** (`~51 МиБ` с активным Syncthing и демо-индексом ~20K треков) |
| Swap и ресурс SSD | 534 МиБ swap-раздел на SSD | **`256 МиБ` ZRAM в RAM**, SSD swap **ВЫКЛ**, `noatime,nodiratime,commit=60`, еженедельный `fstrim` |
| Файловая система данных | exFAT (`ufsd.ko`) | **EXT4** (`7.2 ТБ`, проверена выше 4 ТБ LBA, история SMART 24ч + TRIM + авто-fsck) |
| SMB и WebDAV | Устаревший SMB1/SMB2 | **Samba 4.22.11 только SMB2/SMB3** (`2.1 МиБ` RSS) + нативный **RFC 4918 WebDAV** |
| Веб-интерфейс и HTTPS | Apache2 + PHP (>40 МиБ RSS, только HTTP) | **`korra-webd` `~3.2 МиБ` RSS** (GnuTLS TLS 1.3, OpenSubsonic/Radio/Photos/OPDS-PSE/Komga/ABS/ZIM, RAM `gzip -9`, `sendfile`, `0.0 Hz` idle) |
| Сжатие `zlib` на Cortex-A7 | Скалярный `libzlib` (`9.6 МиБ/с` deflate `-1`) | **`zlib-ng` NEON (`17.5 МиБ/с`, `+82%` сжатие / `+50%` распаковка)** |
| Скорость SSH / SFTP | Dropbear small-code | **Полный `Thumb-2` Dropbear `-W 262144` (до `14.0 MB/s` SCP)** |

## Документация

- [English README](README.md)
- [`CHANGELOG.md`](CHANGELOG.md) — полная история релизов (`v1.0.0` – `v1.10.0`)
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
