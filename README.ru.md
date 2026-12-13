# KorraOS — Сверхлёгкая кастомная прошивка для WD My Passport Wireless SSD

**KorraOS** — самостоятельная сверхлёгкая Linux-прошивка на базе Buildroot для **WD My Passport Wireless SSD** (плата `KORRA`, Realtek RTD1195PN, 2 ядра ARMv7 Cortex-A7, 512 МБ RAM).

> **Статус проекта**: **v1.0.0 проверена на живом железе** — физическом WD My Passport Wireless SSD с разблокированным **Samsung 870 QVO 8 ТБ** (EXT4 проверена до 6.53 ТБ физического LBA, `21 МиБ` RAM в простое, двухдиапазонный Wi-Fi AP+STA, Samba 4.22.11 SMB3, SFTP, живая телеметрия STM32F0 MCU и физические кнопки `/dev/gpio`, импорт с exFAT SDXC и USB-A, горячее переключение в USB 3.0 DAS, проверенный авто-откат и 10/10 тёплых + 10/10 физических холодных циклов питания). Подробности в [`STATUS.md`](STATUS.md) и [`TEST_RESULTS.md`](TEST_RESULTS.md).

## Скриншоты реально работающего веб-интерфейса (с физического WD)

| Панель (тёмная, EN) | Панель (светлая, EN) |
|---|---|
| ![Dashboard Dark](docs/screenshots/02-dashboard-dark.png) | ![Dashboard Light](docs/screenshots/08-dashboard-light.png) |

| Панель (русская локализация) | Файловый менеджер (7.2 ТБ EXT4) |
|---|---|
| ![Dashboard RU](docs/screenshots/09-dashboard-ru.png) | ![Files](docs/screenshots/03-files.png) |

| Сеть (AP + подключение к Wi-Fi) | Система, ZRAM и доступ по SSH/SFTP |
|---|---|
| ![Network](docs/screenshots/05-network.png) | ![System](docs/screenshots/07-system.png) |

| Хранилище (8 ТБ EXT4, SMART и TRIM) | Импорт с SD / USB |
|---|---|
| ![Storage](docs/screenshots/04-storage.png) | ![Import](docs/screenshots/06-import.png) |

## Измеренное сравнение: сток WD 1.04.17 vs живая KorraOS (8 ТБ SSD)

| Показатель | Сток WD 1.04.17 | Живая KorraOS (Slot B `/dev/sdd2`) |
|---|---|---|
| Время загрузки до Wi-Fi + SSH | ~75 с | **<35 с** |
| Размер rootfs на диске | 329 МиБ | **66 МиБ** (`23 МиБ` сжатый архив) |
| Память в простое | 342 МиБ свободно (systemd, 7x Apache2, Twonky, wdmcserver) | **`21 МиБ` занято / `456 МиБ` свободно** |
| Swap и ресурс SSD | 534 МиБ swap-раздел на SSD | **`256 МиБ` ZRAM в RAM**, SSD swap **ВЫКЛ**, `swappiness=20`, `commit=60` |
| Файловая система данных | exFAT (`ufsd.ko`) | **EXT4** (`7.2 ТБ`, TRIM + SMART проверены) |
| SMB | Устаревший SMB1/SMB2 | **Samba 4.22.11 только SMB2/SMB3** (SMB1 и анонимный доступ отклоняются) |
| Веб-интерфейс | Apache2 + PHP (>40 МиБ RSS) | **`korra-webd` `480 КиБ` RSS**, `28 КиБ` локальная статика |

## Цели проекта

- Заменить тяжёлую штатную систему WD (systemd + Apache2 + Twonky + wdmcserver) на минимальную систему на базе BusyBox + Buildroot (целевой idle RAM до 96 МиБ, CPU до 2–3%, сжатый rootfs до 64 МиБ).
- Полноценная поддержка крупных SSD, включая **8 ТБ** (проверено на Samsung 870 QVO 8 ТБ), с основной ФС **EXT4** (совместимые с Linux 3.10.24 параметры), SMART (`-d sat`) и TRIM.
- Сохранение всех штатных аппаратных функций через единый событийный C-демон (`korra-hwd`): кнопки питания и SD Copy, телеметрия STM32F0 MCU (заряд, напряжение, 4 датчика температуры, защита от перегрева и критического разряда), светодиоды, двухдиапазонный Wi-Fi (2.4 + 5 ГГц), импорт с SD/USB и режим USB DAS.
- Управляемый **ZRAM** + опциональный swap на SSD с защитой от небезопасного `swapoff`.
- Современный локальный веб-интерфейс в стиле ZimaOS/CasaOS (HTML5/CSS/JS, без CDN и тяжёлых фреймворков, RU/EN, светлая/тёмная темы) на компактном C-бэкенде (`korra-webd`).
- Безопасная A/B-установка на штатные разделы `/dev/sdd1` + `/dev/sdd2` с откатом на оригинал, без перезаписи загрузчика и прошивки USB–SATA моста.

## Документация

- [English README](README.md)
- [`STATUS.md`](STATUS.md) — статус этапов и замеры штатной прошивки
- [`HARDWARE.md`](HARDWARE.md) — аппаратная спецификация, multi-LUN разметка и матрица функций
- [`DECISIONS.md`](DECISIONS.md) — архитектурные решения (ADR)
- [`TASKS.md`](TASKS.md) — список задач по этапам
- [`TEST_RESULTS.md`](TEST_RESULTS.md) — подтверждённые результаты тестов на железе

## Лицензия и отказ от ответственности

- **Оригинальный код KorraOS** (`src/korra-*`, `webui/`, `scripts/`, `buildroot-external/`) распространяется под лицензией **MIT** ([`LICENSE`](LICENSE)).
- **Сторонние open-source компоненты** в релизных образах `rootfs.tar.gz` сохраняют свои исходные лицензии (GPL-2.0/3.0, LGPL-2.1, MPL-2.0, Apache-2.0, BSD, MIT). Полный список пакетов и ссылки на исходный код приведены в [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
- **Проприетарные файлы WD не распространяются:** стоковые образы, прошивки STM32F0 MCU и закрытые модули ядра (`8811au.ko`, `8189es.ko`, `ufsd.ko`, `jnl.ko`) отсутствуют в репозитории и релизах — вспомогательные скрипты работают локально с файлами, легально полученными владельцем со своего устройства.
- **Товарные знаки:** KorraOS — независимый неофициальный проект сообщества, не связанный с Western Digital Corporation и не поддерживаемый ею. *Western Digital*, *WD* и *My Passport* являются зарегистрированными товарными знаками Western Digital Corporation и упоминаются исключительно для указания совместимости оборудования. Установка кастомной прошивки выполняется на ваш страх и риск.
