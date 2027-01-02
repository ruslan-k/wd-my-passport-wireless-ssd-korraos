(() => {
  const I18N = {
    ru: {
      login_sub: 'Портативный NAS · WD My Passport Wireless SSD', sign_in: 'Войти',
      nav_dashboard: 'Панель', nav_files: 'Файлы', nav_sync: 'Syncthing', nav_cloud: 'Облачный бэкап', nav_vault: 'Пароли', nav_storage: 'Накопитель',
      vault_save: 'Сохранить базу', vault_lock: 'Заблокировать', vault_tab_vault: 'Хранилище KeePass', vault_tab_gen: 'Генератор', vault_tab_sync: 'WebDAV и клиенты',
      vault_files_title: 'Базы KeePass (.kdbx)', vault_new: '+ Новая база', vault_unlock_title: 'Открыть базу (Zero-Knowledge)',
      vault_zk_hint: 'KDBX 3.1 и 4.x (Argon2id / Argon2d / AES-KDF) расшифровываются на 100% локально в браузере. Мастер-пароль никогда не отправляется на WD.',
      vault_path_lbl: 'Путь к базе (/mnt/data/...)', vault_pass_lbl: 'Мастер-пароль', vault_pass2_lbl: 'Подтвердите мастер-пароль',
      vault_keyfile_lbl: 'Ключевой файл (опционально .keyx / .key)', vault_unlock_btn: 'Открыть', vault_groups: 'Группы', vault_add_entry: '+ Запись',
      vault_gen_title: 'Генератор паролей', vault_regen: 'Сгенерировать', vault_noamb: 'Без похожих символов (0O1lI)',
      vault_dav_title: 'Адрес WebDAV для синхронизации (HTTPS)', vault_dav_hint: 'Встроен прямо в korra-webd (0 лишней RAM) с атомарной записью и защитой конфликтов по ETag. Логин и пароль — от KorraOS (admin).',
      vault_copy_url: 'Скопировать URL WebDAV', vault_apps_title: 'Рекомендуемые клиенты KeePass',
      vault_group_lbl: 'Группа', vault_entry_title: 'Название', vault_entry_user: 'Логин / Email', vault_entry_pass: 'Пароль',
      vault_entry_url: 'Сайт (URL)', vault_entry_totp: 'Секрет 2FA TOTP или otpauth:// (опционально)', vault_entry_notes: 'Заметки',
      vault_name_lbl: 'Название базы', vault_create_btn: 'Создать базу',
      dav_title: 'WebDAV Сервер (/dav/)', dav_hint: 'RFC 4918 WebDAV поверх HTTPS для KeePassium, Strongbox, macOS Finder и FolderSync (0 лишней RAM, атомарная запись).',
      dav_enable_lbl: 'Включить WebDAV (/dav/)', btn_dav_save: 'Сохранить настройки WebDAV',
      sync_tab_folders: 'Папки', sync_tab_devices: 'Устройства и QR',
      sync_enable: 'Включить и запустить', sync_dev_id: 'ID этого устройства (отсканируйте или скопируйте на телефон / ПК)',
      sync_copy: 'Копировать', sync_qr: 'QR-код', sync_pending_title: 'Входящие запросы на подключение',
      sync_folders_title: 'Синхронизируемые папки', sync_add_folder: '+ Добавить папку',
      sync_devices_title: 'Удалённые устройства', sync_add_device: '+ Добавить устройство',
      sync_cfg_title: 'Производительность и защита диска',
      sync_ssd_note: 'База SQLite хранится строго на /mnt/data/.korra-syncthing, а логи — в RAM, поэтому внутренняя флешка не изнашивается.',
      sync_lan_only: 'Только локальная сеть (отключить Global Discovery и Internet Relays)',
      sync_mem_lim: 'Лимит RAM (GOMEMLIMIT)', sync_cpu_procs: 'Потоки CPU (GOMAXPROCS)',
      sync_rescan: 'Интервал полного скана', sync_watch_delay: 'Задержка Watcher (группировка)',
      sync_max_recv: 'Лимит скачивания (КиБ/с, 0=без лимита)', sync_max_send: 'Лимит отдачи (КиБ/с, 0=без лимита)',
      sync_logs_title: 'Логи Syncthing (RAM)', sync_fld_label: 'Название', sync_fld_id: 'ID папки (должен совпадать на удалённом устройстве)',
      sync_fld_path: 'Путь на SSD (/mnt/data/...)', sync_fld_type: 'Режим синхронизации',
      sync_scan_progress: 'Прогресс хеширования (требует больше ОЗУ)', sync_ignore_perms: 'Игнорировать изменения прав доступа', sync_fld_watch: 'Отслеживать изменения (inotify)', sync_fld_share: 'Общий доступ с устройствами',
      sync_dev_id_lbl: 'ID удалённого устройства', sync_dev_name: 'Имя устройства',
      sync_dev_auto: 'Автоматически принимать папки от этого устройства', btn_cancel: 'Отмена',
      nav_network: 'Сеть', nav_import: 'Импорт SD / USB', nav_slsk: 'Soulseek', nav_debrid: 'Debrid', nav_music: 'Музыка', nav_audiobooks: 'Аудиокниги', nav_books: 'Книги', nav_photos: 'Фото', nav_video: 'Видео', nav_knowledge: 'База знаний', nav_system: 'Система',
      vid_cont: 'Продолжить просмотр', vid_empty_t: 'В ~/Videos пока нет видео', vid_empty_h: 'Положите MP4, MKV, WebM, MOV, AVI или BDMV-папки в /mnt/data/Videos.', vid_ext: 'Внешний', vid_try: 'Всё равно открыть', vid_sub_t: 'Субтитры', vid_sub_sync: 'Подгон', vid_sub_sz: 'Размер', vid_sub_pos: 'Отступ снизу', vid_sub_col: 'Цвет текста', vid_sub_out: 'Обводка', vid_sub_bg: 'Фон / поля', vid_sub_pad: 'Размер полей', vid_sub_bold: 'Жирный шрифт', vid_sub_rst: 'Сброс', vid_sub_fn: 'Шрифт', vid_fn_sans: 'Стандартный (система)', vid_fn_rubik: 'Rubik (Кино)', vid_fn_golos: 'Golos Text (Чёткий)', vid_fn_os: 'Open Sans (Для чтения)', vid_fn_nunito: 'Nunito (Мягкий округлый)', vid_fn_cond: 'Roboto Condensed (Узкий)', vid_fn_serif: 'Literata (Книжный)', vid_fn_mono: 'JetBrains Mono (Моно)',
      ph_tab_timeline: 'Лента', ph_tab_folders: 'Папки',
      ph_rescan: 'Пересканировать', ph_cfg_title: 'Настройки фототеки',
      ph_cfg_roots: 'Папки с фото (через запятую)', ph_filter_title: 'Поиск и фильтр',
      ph_search_lbl: 'Поиск (имя файла, папка, камера, объектив)', ph_camera_lbl: 'Камера',
      ph_empty_title: 'Фотографии ещё не проиндексированы', ph_empty_hint: 'Положите JPEG, PNG, WebP, HEIC или RAW (.ARW, .NEF, .CR2, .CR3, .RAF, .DNG, .ORF, .RW2) в /mnt/data/Photos или импортируйте с SD-карты.',
      ph_load_more: 'Загрузить ещё',
      col_type: 'Формат', debrid_dest_lbl: 'Папка загрузки',
      fw_title: 'Файрвол (iptables Default-Deny)',
      fw_hint: 'Блокирует все неожиданные входящие порты. Локальная точка доступа (br0) остаётся доступной; ниже настраивается доступ со стороны STA/LAN.',
      fw_en_lbl: 'Включить файрвол (Default-Deny)',
      fw_sta_http_lbl: 'Разрешить HTTP (80) на STA/LAN', fw_sta_https_lbl: 'Разрешить HTTPS (443) на STA/LAN',
      fw_sta_ssh_lbl: 'Разрешить SSH (22) на STA/LAN', fw_sta_smb_lbl: 'Разрешить SMB (445) на STA/LAN',
      ota_manifest: 'Подписанный манифест (.manifest, Ed25519)',
      vault_add_grp: 'Новая группа', vault_grp_parent: 'Родительская группа', vault_grp_name: 'Название группы', vault_create_grp: 'Создать',
      sys_ui_title: 'Интерфейс и язык',
      sys_ui_hint: 'Выбор языка веб-интерфейса и Telegram-бота (сохраняется на устройстве) и цветовой темы (в браузере).',
      sys_lang_lbl: 'Язык', sys_theme_lbl: 'Тема',
      theme_dark: 'Тёмная', theme_light: 'Светлая',
      kn_tab_wiki: 'Вики (ZIM)', kn_tab_map: 'Карта мира', kn_tab_lastbook: 'Выживание / Lastbook', kn_tab_packs: 'Паки и загрузки',
      kn_cfg_title: 'Папки офлайн-базы знаний', kn_cfg_kdir: 'Папка базы знаний (ZIM/ и Maps/)', kn_cfg_ldir: 'Папка Lastbook (LastbookData)',
      kn_random: 'Случайная', kn_map_none_title: 'Офлайн-карта мира ещё не установлена',
      kn_map_none_hint: 'Скачайте полную векторную карту всего мира Protomaps (.pmtiles, 130.8 GiB, zoom 0–15) или положите свой .pmtiles в /mnt/data/Knowledge/Maps/.',
      kn_dl_world_btn: 'Скачать карту всего мира (130.8 GiB)', kn_open_packs: 'Открыть каталог паков',
      kn_pin: 'Метка', kn_saved_pins: 'Сохранённые метки', kn_lb_title: 'Библиотека выживания Lastbook (SQLite FTS5)', kn_search: 'Поиск',
      kn_cat_all: 'Все паки', kn_cat_maps: 'Карты мира', kn_cat_zim: 'Википедия и ZIM', kn_cat_lastbook: 'Lastbook',
      kn_custom_dl_title: 'Загрузка своего пака по HTTPS (.zim / .pmtiles / .zip)', kn_c_target: 'Категория', kn_c_fname: 'Имя файла',
      kn_q_resume: 'Продолжить очередь', kn_q_clear: 'Очистить очередь',
      ab_nothing: 'Выберите папку аудиокниги для воспроизведения', ab_repeat_one: 'Повтор трека', ab_btn_back: '← Все аудиокниги', ab_btn_play: '▶ Слушать', ab_btn_restart: '↺ Сначала', ab_col_track: 'Трек / Глава',
      apw_title: 'Пароли приложений', apw_hint: 'Создайте отдельный пароль для каждого приложения. В клиентах Audiobookshelf укажите HTTPS-адрес этого сервера без /api.', apw_create: 'Создать',
      sys_tab_general: 'Питание и время', sys_tab_interface: 'Интерфейс', sys_tab_memory: 'Память и ZRAM', sys_tab_services: 'SSH, SMB и WebDAV', sys_tab_security: 'Безопасность и TLS', sys_tab_telegram: 'Telegram и 2FA', sys_tab_ota: 'Бэкап и OTA', sys_tab_logs: 'Логи',
      btn_back: 'Назад', btn_verify_2fa: 'Подтвердить код',
      net_tab_wifi: 'Wi-Fi и AP', net_tab_remote: 'Удалённый доступ (Tailscale и Cloudflare)',
      remote_defpw_msg: '⚠ Сначала смените стандартный пароль администратора («korra») в Система → Безопасность, чтобы включить интернет-туннели.',
      btn_open_security: 'Открыть Безопасность',
      ts_title: 'Tailscale (приватная сеть VPN)',
      ts_hint: 'Приватный доступ без проброса портов и без TUN в ядре (userspace WireGuard + HTTPS Serve). Управление в Telegram: /ts on|off.',
      ts_auth_prompt: 'Авторизуйте устройство в Tailscale:',
      ts_btn_login: 'Включить и войти', ts_btn_stop: 'Остановить', ts_btn_logout: 'Выйти из аккаунта', ts_btn_key: 'Войти по ключу',
      ts_funnel_title: 'Публичная ссылка (Tailscale Funnel)',
      ts_funnel_hint: 'Открывает бесплатную публичную HTTPS-ссылку (*.ts.net) без таймаута, лимитов 429, ограничения размера и без своего домена. В Telegram: /funnel on|off.',
      ts_funnel_auth_prompt: 'Разрешите Funnel для этого устройства один раз в Tailscale:',
      ts_funnel_btn_on: 'Открыть публичную ссылку', ts_funnel_btn_off: 'Закрыть ссылку',
      ts_hostname: 'Имя устройства в Tailnet',
      cf_title: 'Временный туннель (Cloudflare / Pinggy Free)',
      cf_hint: 'Создаёт временную публичную HTTPS-ссылку (*.trycloudflare.com) без аккаунта и домена. При HTTP 429 от Cloudflare автоматически переключается на Pinggy Free (лимит 60 мин). В Telegram: /cf on 60 · /cf off.',
      cf_send_tg: 'Отправить в Telegram', cf_btn_start: 'Создать временную ссылку', cf_btn_stop: 'Остановить туннель',
      cf_provider_lbl: 'Провайдер туннеля',
      cf_proto_lbl: 'Протокол транспорта',
      remote_pause_bat: 'Приостанавливать туннель при работе от батареи',
      remote_allow_dav: 'Разрешить WebDAV (/dav/) через туннель',
      remote_allow_media: 'Разрешить медиа-клиенты (ABS / Subsonic / OPDS / Komga)',
      remote_allow_admin: 'Разрешить системные операции (OTA, SSH, Firewall, питание)',
      tg_title: 'Уведомления и бот Telegram',
      tg_hint: 'Создайте бота у @BotFather, вставьте токен, отправьте боту /start и нажмите «Определить Chat ID». Поддерживает алерты и команды (/status, /cf on, /cf off, /ts on|off, /logout).',
      tg_enable: 'Включить уведомления Telegram', tg_token_lbl: 'Токен бота (от @BotFather)', tg_chat_lbl: 'Chat ID владельца (2FA и команды)', tg_channel_lbl: 'ID канала для алертов (опционально, -100...)',
      tg_btn_detect: 'Определить Chat ID', tg_btn_test: 'Тест',
      tg_cmds_lbl: 'Интерактивные команды бота (/status, /cf, /ts, /logout)',
      tg_poll_bat: 'Опрашивать команды бота при работе от батареи',
      tg_a_power: 'Питание и батарея', tg_a_thermal: 'Перегрев / Температуры', tg_a_storage: 'SSD / SMART / Место',
      tg_a_security: 'Безопасность и входы', tg_a_services: 'Сервисы и Syncthing', tg_a_import: 'Импорт SD / USB',
      tg_th_ssd: 'SSD °C', tg_th_cpu: 'CPU °C', tg_th_disk: 'Свободно %', tg_th_bat: 'Батарея %', tg_recent_lbl: 'Последние уведомления',
      tfa_title: 'Двухфакторная авторизация (Telegram 2FA)',
      tfa_hint: 'Требует подтверждения кнопкой в Telegram или 6-значного кода при входе. Офлайн резервные коды и аппаратный сброс (Power + SD Copy 10с) защищают от блокировки.',
      tfa_pol_lbl: 'Требовать 2FA для',
      tfa_pol_remote: 'Только интернет-туннели (Tailscale и Cloudflare) — Рекомендуется',
      tfa_pol_always: 'Всегда (Интернет + домашний LAN / Wi-Fi AP)',
      tfa_trust_lbl: 'Запоминать доверенный браузер',
      tfa_trust_0: 'Выкл (спрашивать каждый вход)', tfa_trust_7: '7 дней', tfa_trust_30: '30 дней',
      tfa_btn_enable: 'Включить Telegram 2FA', tfa_btn_confirm: 'Подтвердить и активировать',
      tfa_codes_hdr: 'Сохраните эти одноразовые офлайн резервные коды сейчас (показываются 1 раз!):',
      tfa_copy_codes: 'Скопировать коды', tfa_trusted_hdr: 'Доверенные браузеры', tfa_revoke_all: 'Отозвать все',
      tfa_btn_regen: 'Новые резервные коды', tfa_btn_disable: 'Отключить 2FA',
      sys_logs_title: 'Системные логи и ядро', sys_logs_noise: 'Скрыть шум DVFS/I2C', sys_logs_auto: 'Авто (5с)', sys_logs_dl: 'Скачать',
      card_cpu: 'Процессор и нагрузка', card_ram: 'Оперативная память',
      card_storage: 'SSD Накопитель', card_power: 'Батарея и температура', card_zram: 'ZRAM и Swap',
      card_net_24h: 'Скорость сети · 24 ч', card_temps_24h: 'Температуры · 24 ч', btn_mkdir: 'Новая папка', btn_upload: 'Загрузить', fm_show_hidden: 'Скрытые', btn_cut: 'Вырезать', btn_copy: 'Копировать', btn_paste: 'Вставить', btn_rename: 'Переименовать', btn_info: 'Инфо', btn_download: 'Скачать', btn_delete: 'Удалить', btn_open_tab: 'Открыть',
      fm_t_all: 'Все типы', fm_t_dir: 'Папки', fm_t_img: 'Фото', fm_t_aud: 'Аудио', fm_t_vid: 'Видео', fm_t_doc: 'Документы', fm_t_arc: 'Архивы',
      fm_root_ssd: 'SSD', fm_root_sd: 'SD-карта', sd_read_only: 'Только чтение', btn_sd_mount: 'Подключить SD', btn_sd_unmount: '⏏ Извлечь SD',
      fm_recursive: 'Подпапки', fm_exit_search: 'Назад в папку', fm_drop_hint: 'Перетащите файлы сюда для загрузки', col_mtime: 'Изменён',
      fm_trash_back: 'К файлам', fm_trash_empty: 'Очистить корзину', btn_restore: 'Восстановить',
      col_name: 'Имя', col_size: 'Размер', col_actions: 'Действия',
      storage_title: 'Внутренний SSD и ФС', smart_title: 'Здоровье SMART и ресурс SSD',
      du_title: 'Анализ занятости диска', du_rescan: 'Пересканировать', du_col_folder: 'Папка', du_col_items: 'Элементов',
      disks_title: 'Блочные устройства и Multi-LUN', col_dev: 'Устройство', col_role: 'Назначение', col_model: 'Модель', col_sectors: 'Секторы',
      fsck_title: 'Проверка файловой системы и восстановление (EXT4)',
      fsck_hint: 'Автоматически проверяет и восстанавливает EXT4 перед монтированием после нештатного выключения. Ручная проверка на время останавливает Samba, Soulseek и Debrid для безопасного отмонтирования /mnt/data.',
      fsck_auto_lbl: 'Автопроверка /mnt/data и /config при загрузке после нештатного выключения',
      btn_fsck_quick: 'Быстрая проверка сейчас',
      btn_fsck_full: 'Полная глубокая проверка',
      btn_fsck_sched: 'Проверить при следующей перезагрузке',
      btn_refresh: 'Обновить', btn_scan: 'Сканировать Wi-Fi', btn_import_now: 'Запустить импорт', btn_import_stop: 'Остановить импорт', btn_import_eject: '⏏ Извлечь карту',
      services_title: 'Системные службы', pw_title: 'Пароль администратора',
      pw_cur: 'Текущий пароль', pw_new: 'Новый пароль (мин. 6)', pw_new2: 'Подтвердите новый пароль', btn_save: 'Сохранить', btn_save_pw: 'Сохранить пароль',
      network_title: 'Wi-Fi и интерфейсы',
      network_hint: 'Двухдиапазонный Wi-Fi 5 ГГц (8811au) + 2.4 ГГц (8189es). Конфигурация в /config/korraos/network/.',
      wifi_join_title: 'Подключение к Wi-Fi сети',
      wifi_join_hint: 'Подключает один диапазон к роутеру, оставляя второй как резервную точку доступа (192.168.60.1).',
      wifi_ssid: 'Имя сети (SSID)', wifi_pass: 'Пароль Wi-Fi', wifi_band: 'Диапазон',
      btn_connect: 'Подключиться', btn_disconnect: 'Отключиться',
      net_ap_auto_off: 'Отключать точку доступа при подключении к домашней сети',
      net_ap_auto_off_hint: 'Автоматически выключает собственную Wi-Fi точку доступа KorraOS, пока есть подключение к домашней сети, и снова включает резервную AP (192.168.60.1) при потере связи.',
      import_title: 'Импорт с SD / USB', import_hint: 'Кнопка SD Copy или ручной импорт в /mnt/data/Imports.',
      zram_title: 'Настройки ZRAM и Swap', zram_enable: 'Включить ZRAM', zram_size: 'Размер ZRAM (МиБ)',
      dswap_enable: 'Включить swap-файл на SSD', dswap_size: 'Размер swap-файла (МиБ)', btn_apply: 'Применить',
      ssh_title: 'Доступ по SSH и SFTP',
      ssh_hint: 'Подключение: ssh root@192.168.60.1 (порт 22). Ключи хранятся на /config.',
      ssh_enable: 'Включить SSH и SFTP (порт 22)', ssh_pw_auth: 'Разрешить вход по паролю',
      btn_ssh_save: 'Сохранить SSH', ssh_add_key: 'Добавить публичный ключ (ssh-ed25519 / ssh-rsa)', btn_add_key: 'Добавить ключ',
      tls_title: 'Шифрование HTTPS / TLS',
      tls_hint: 'Нативный GnuTLS TLS 1.2/1.3 на порту 443. Поддержка своего сертификата в /config/korraos/tls/.',
      tls_force_lbl: 'Перенаправлять HTTP (80) → HTTPS (443)', btn_tls_save: 'Сохранить TLS',
      smb_title: 'Файловый сервер SMB3 (Samba)',
      smb_hint: 'Только SMB2/SMB3 на порту 445 (SMB1 и гостевой вход отключены). Можно отключить при работе через SFTP/Web UI.',
      batp_title: 'Защита батареи (аппаратный MCU)',
      batp_hint: 'Останавливает заряд Li-Ion через TI BQ2419x NVDC Power Path, оставляя питание от USB-блока, чтобы продлить ресурс аккумулятора.',
      batp_mode_lbl: 'Режим защиты',
      batp_off: 'Выкл — Заряд до 100%',
      batp_basic: 'Базовый — Стоп на 100%, возобновление на 95%',
      batp_max: 'Максимальный — Стоп на 80%, возобновление на 75% (для работы 24/7)',
      batp_custom: 'Свой предел (50–99%)',
      batp_custom_lbl: 'Остановить заряд на (%) — возобновление на −5%',
      smb_enable_lbl: 'Включить файловый сервер SMB3 (порт 445)', smb_encrypt_lbl: 'Шифрование SMB3 (отключите в домашнем Wi-Fi для ускорения в 2–3×)', btn_smb_save: 'Сохранить SMB',
      slsk_status_title: 'Статус Soulseek и шара',
      slsk_hint: 'Сверхлёгкий нативный C-демон (~2 МиБ RAM) с дисковым индексом для библиотек 250–500 ГБ.',
      btn_slsk_rescan: 'Пересканировать', btn_slsk_portchk: 'Проверить порт', slsk_cfg_title: 'Подключение и настройки Soulseek',
      slsk_enable: 'Включить демон Soulseek (korra-slskd)', slsk_user: 'Логин Soulseek', slsk_pass: 'Пароль',
      slsk_srv: 'Сервер', slsk_srv_port: 'Порт',
      slsk_share: 'Папка для раздачи (Share)', slsk_dl: 'Папка загрузок', slsk_inc: 'Папка незавершённых (.incomplete)', slsk_port: 'Порт прослушивания (пробросьте на роутере)', slsk_upnp: 'Автопроброс порта на роутере (UPnP)',
      slsk_slots: 'Слоты отдачи (0–8)', slsk_pause_bat: 'Паузить раздачу от батареи', btn_slsk_save: 'Сохранить и применить',
      slsk_search_title: 'Поиск в сети Soulseek', btn_slsk_search: 'Искать',
      slsk_col_user: 'Пир', slsk_col_qual: 'Качество',
      btn_slsk_clear: 'Очистить скачанные', btn_slsk_clear_fail: 'Очистить ошибки', slsk_col_prog: 'Прогресс',
      slsk_tab_search: 'Поиск', slsk_tab_recs: 'Рекомендации', slsk_tab_dl: 'Загрузки', slsk_tab_ul: 'Раздачи',
      slsk_rec_title: 'Рекомендации Last.fm', slsk_rec_all: 'Все', slsk_rec_fam: 'Мои артисты', slsk_rec_sim: 'Похожие', slsk_rec_ref: 'Обновить', slsk_rec_clr: 'Вернуть скрытые',
      slsk_tab_browse: 'Шары', slsk_tab_wish: 'Wishlist', slsk_tab_pm: 'Сообщения', slsk_tab_logs: 'Логи', slsk_tab_cfg: 'Настройки',
      slsk_logs_title: 'Логи демона (korra-slskd)', btn_slsk_logs_clr: 'Очистить',
      slsk_dl_title: 'Загрузки', slsk_ul_title: 'Раздачи',
      slsk_wish_title: 'Список желаний (Wishlist Search)', btn_slsk_wish_add: 'Добавить в Wishlist',
      slsk_browse_title: 'Просмотр шары пользователя', btn_slsk_browse: 'Открыть шару',
      slsk_pm_title: 'Личные сообщения (между пользователями)', slsk_pm_user: 'Получатель (логин)', btn_send: 'Отправить',
      debrid_tab_dl: 'Загрузки', debrid_tab_cfg: 'Настройки', debrid_tab_logs: 'Логи',
      debrid_add_title: 'Добавить загрузку', debrid_service: 'Сервис Debrid',
      debrid_dest_dir: 'Папка сохранения', debrid_magnet_lbl: 'Ссылка (Magnet, файлообменник, прямая ссылка, NZB)',
      debrid_file_lbl: 'Или прикрепите файл (.torrent / .nzb)', btn_debrid_add: 'Скачать через Debrid',
      sf_all: 'Все', sf_protocol: 'Протокол', sf_indexer: 'Индексер',
      sf_category: 'Категория', sf_quality: 'Разрешение в названии', sf_minsize: 'Размер от, ГиБ',
      sf_maxsize: 'Размер до, ГиБ', sf_seeds: 'Мин. сидов', sf_sort: 'Сортировка',
      sf_reset: 'Сбросить фильтры', sf_movie: 'Фильмы', sf_tv: 'Сериалы',
      sf_audio: 'Аудио', sf_book: 'Книги', sf_default: 'По умолчанию',
      sf_small: 'Сначала маленькие', sf_large: 'Сначала большие', sf_most: 'Больше сидов',
      sf_title: 'По названию', sf_name: 'Название или тип', sf_connection: 'Подключение',
      sf_direct: 'Напрямую', sf_noix: 'Нет подходящих индексеров',
      debrid_search_title: 'Поиск по индексаторам', debrid_search_lbl: 'Запрос (фильмы, сериалы, музыка, книги)', btn_debrid_search: 'Искать',
      debrid_ix_hdr: 'Индексеры поиска', debrid_pick_add: '+ Добавить', btn_debrid_ix_add: '+ Добавить индексер', ix_test: 'Проверить',
      debrid_ix_name: 'Название', debrid_ix_url: 'Адрес API', debrid_ix_key: 'API-ключ',
      debrid_queue_title: 'Загрузки Debrid', debrid_col_svc: 'Сервис',
      debrid_cfg_title: 'Сервисы Debrid и папки загрузок',
      debrid_cfg_hint: 'API-ключи хранятся с правами 0600 в /config/korraos/debrid/ и не попадают в бэкапы. Незавершённые файлы скачиваются в .incomplete и переносятся после завершения.',
      debrid_default_prov: 'Основной сервис Debrid', debrid_default_dl: 'Папка загрузок по умолчанию',
      debrid_inc_dir: 'Папка незавершённых (.incomplete)', debrid_pause_bat: 'Паузить загрузки при низком заряде',
      debrid_provs_hdr: 'Поддерживаемые сервисы Debrid',
      debrid_logs_title: 'Логи демона (korra-debridd)',
      btn_books_upload: 'Загрузить книгу', btn_books_rescan: 'Пересканировать', btn_books_settings: 'OPDS и настройки',
      btn_move_to: 'Переместить в папку', fm_move_lbl: 'Целевая папка',
      music_nothing: 'Выберите трек или включите шафл по библиотеке', btn_music_edit_tags: 'Теги', btn_music_artist_radio: 'Радио артиста',
      music_tab_folders: 'Папки и альбомы', music_tab_tracks: 'Все треки', music_tab_radio: 'Радио', music_tab_tags: 'Теги и переименование',
      music_radio_mood_hdr: 'Радио по настроению (Mood Radio)', music_radio_mix: 'Микс библиотеки',
      music_radio_artist_hdr: 'Радио артиста (Artist Radio)', music_radio_similar: 'Похожие исполнители', music_radio_style_hdr: 'Радио по стилю / жанру и эпохе',
      btn_radio_start: '▶ Включить радио', btn_radio_reroll: '↻ Новый микс',
      music_sub_title: 'OpenSubsonic API (DAP, GabagoolOS, Symfonium, Feishin)',
      music_sub_hint: 'Стриминг и офлайн-кэш основной папки Music (без Downloads/Soulseek) через OpenSubsonic 1.16.1 (/rest/*) с отдельным паролем приложения (Система → Безопасность → Пароли приложений → OpenSubsonic).',
      music_lb_title: 'Скробблинг ListenBrainz',
      music_lb_hint: 'Скробблит только треки из основной папки Music (без Downloads/Soulseek) напрямую в ListenBrainz с офлайн-очередью.',
      music_lb_token_lbl: 'Токен пользователя ListenBrainz (0600, не попадает в бэкап — listenbrainz.org/settings/)',
      music_lb_enable_lbl: 'Включить скробблинг ListenBrainz (только папка Music)',
      music_lb_subfwd_lbl: 'Также пересылать скробблы OpenSubsonic (оставьте выкл., если плеер скробблит сам)',
      btn_lb_save: 'Сохранить и проверить', btn_lb_flush: 'Отправить очередь', btn_lb_clear: 'Удалить токен',
      music_lfm_title: 'Скробблинг Last.fm',
      music_lfm_hint: 'Скробблит только треки из основной папки Music (без Downloads/Soulseek) напрямую в Last.fm с офлайн-очередью.',
      music_lfm_key_lbl: 'Last.fm API Key (0600, не попадает в бэкап)',
      music_lfm_sec_lbl: 'Shared Secret',
      music_lfm_enable_lbl: 'Включить скробблинг Last.fm (только папка Music)',
      btn_lfm_connect: 'Подключить Last.fm', btn_lfm_clear: 'Отключить',
      music_enrich_hdr: 'Обогащение метаданных радио по альбомам (защита от однофамильцев)',
      music_enrich_hint: 'Собирает стили, настроения, BPM и похожих артистов для папки Music из бесплатных источников без ключа (Deezer · MusicBrainz · ListenBrainz · Bandcamp · TheAudioDB) и опционально Discogs — аудиофайлы не изменяются.',
      btn_radio_enrich: 'Обогатить метаданные', btn_radio_enrich_force: 'Обновить всё',
      btn_back: '← Назад', btn_play_folder: '▶ Играть папку', btn_tag_album: '✎ Теги / Переименовать альбом',
      music_col_dur: 'Время', music_col_album: 'Альбом / Папка', music_src_all: 'Все (Music + Soulseek)',
      music_lookup_title: 'Подбор тегов онлайн (Bandcamp · Deezer · iTunes · MusicBrainz · FreeDB · Discogs)',
      music_mode_album: 'Альбом',
      music_mode_track: 'Трек',
      music_tag_pick: 'Нажмите ✎ у любого трека или папки альбома, чтобы редактировать теги и переименовать файлы.',
      btn_music_lookup: 'Найти теги', music_tag_edit_hdr: 'Аудиотеги (MP3 ID3v2.4 / FLAC Vorbis Comments)',
      music_f_title: 'Название', music_f_artist: 'Исполнитель', music_f_aa: 'Исполнитель альбома', music_f_album: 'Альбом',
      music_f_genre: 'Жанр', music_f_year: 'Год', music_f_track: 'Трек №', music_f_disc: 'Диск №',
      music_f_cover: 'URL обложки (опционально — скачает и вошьёт в файл)', btn_music_save_tags: 'Сохранить теги',
      music_ren_hdr: 'Переименование файлов и папок по тегам', music_dir_fmt: 'Формат папок', music_file_fmt: 'Формат файла',
      btn_music_preview: 'Предпросмотр', btn_music_rename: 'Переименовать',
      music_cfg_title: 'Папки музыкальной библиотеки и шаблон имён',
      music_cfg_hint: 'Скрытые файлы и папки (.*) всегда исключаются. Плейсхолдеры: {artist}, {album_artist}, {album}, {title}, {year}, {track}, {track:02d}, {disc}, {genre}.',
      music_dir_lbl: 'Основная папка музыки', music_slsk_lbl: 'Папка загрузок Soulseek',
      music_discogs_lbl: 'Персональный токен Discogs (бесплатный, опционально, права 0600, не попадает в бэкап)',
      books_cfg_title: 'Каталог OPDS 1.2 и синхронизация KOReader', books_dir_lbl: 'Папка с книгами',
      books_opds_lbl: 'Включить OPDS-PSE (/opds) и Komga API',
      books_ks_lbl: 'Включить сервер синхронизации KOReader (/koreader)',
      ota_title: 'Бэкап и обновление прошивки (OTA)',
      ota_hint: 'Скачайте бэкап /config/korraos или загрузите rootfs.tar.gz для транзакционного обновления слота B.',
      btn_backup: 'Скачать бэкап конфига (.tar.gz)', ota_file: 'Образ прошивки (rootfs.tar.gz)',
      ota_sha: 'Ожидаемый SHA-256 (опционально)', btn_ota_stage: 'Загрузить и подготовить OTA',
      power_title: 'Управление питанием', power_hint: 'Безопасная синхронизация и управление питанием MCU.',
      idle_po_title: 'Автовыключение по простою на батарее',
      idle_po_hint: 'Безопасно отмонтирует SSD и выключает устройство при работе от батареи без активных сессий (SMB, SSH, Web, музыка, Debrid, Soulseek). Не срабатывает при питании от USB.',
      idle_po_off: 'Выключено', idle_po_15: '15 минут', idle_po_30: '30 минут', idle_po_60: '60 минут', idle_po_120: '2 часа',
      time_title: 'Дата, время и часовой пояс',
      time_hint: 'Синхронизируется по SNTP (UDP 123) с резервным HTTP каждые 6 часов, либо задаётся из браузера при работе офлайн.',
      time_tz_lbl: 'Часовой пояс', time_ntp_lbl: 'NTP-сервер', time_ntp_en_lbl: 'Автосинхронизация времени по NTP / HTTP (каждые 6 ч)',
      btn_time_save: 'Сохранить время', btn_time_sync: 'Синхронизировать (NTP)', btn_time_browser: 'Взять из браузера',
      cl_stop: 'Стоп', cl_tab_jobs: 'Задания и синк', cl_tab_snaps: 'Снимки и восстановление', cl_tab_accs: 'Провайдеры и аккаунты',
      cl_jobs_title: 'Задания бэкапа', cl_new_job: '+ Новое задание', cl_rebuild: 'Пересобрать индекс', cl_prune: 'Очистить старые',
      cl_restore_all: 'Восстановить папку', cl_col_name: 'Имя', cl_col_size: 'Размер', cl_col_mod: 'Изменён', cl_col_act: 'Действия',
      cl_accs_title: 'Подключённые аккаунты', cl_dev_hint: 'Откройте ссылку на телефоне/ПК или сканируйте QR и введите код:',
      cl_open_oauth: 'Открыть страницу входа', cl_connect: 'Подключить', cl_add_acc: 'Добавить / изменить аккаунт',
      cl_provider: 'Провайдер', cl_acc_name: 'Название', cl_csec: 'OAuth Client Secret (пусто — оставить)',
      cl_setup_sum: 'Как получить Google Drive OAuth Client ID (бесплатно, 2 мин)',
      cl_setup_txt: 'Google Cloud Console → включить Google Drive API → OAuth consent screen (External, добавьте Test User или нажмите Publish App, чтобы токен не сбрасывался через 7 дней) → Credentials → Create OAuth client ID: Web application (вставьте Callback URL выше для автовхода), TV/Limited Input (QR) или Desktop app (PKCE). Право: drive.file.',
      cl_cb_lbl: 'OAuth Callback URL:', cl_oauth_creds: 'OAuth Client ID / Secret', cl_save_def: 'Сохранить как OAuth-клиент по умолчанию (вход в 1 клик)',
      cl_acc_lbl: 'Аккаунт', cl_lpath: 'Папка на SSD (/mnt/data/...)', cl_browse: 'Обзор', cl_pick_here: 'Выбрать',
      cl_rpref: 'Префикс в облаке', cl_sched: 'Расписание', cl_shour: 'Час запуска (0-23)',
      cl_rdays: 'Хранить старые версии (дней, 0=всегда)', cl_maxs: 'Макс. снимков версий (0=без лимита)', cl_bw: 'Лимит скорости (КиБ/с, 0=без)',
      cl_ssids: 'Доверенные Wi-Fi SSID (через запятую)', cl_ex_pat: 'Доп. исключения (glob через запятую)',
      cl_ex_hid: 'Исключать скрытые файлы и папки (.*)', cl_pguard: 'Пауза на низкой батарее', cl_enabled: 'Включено',
      cl_enc: 'Шифрование', cl_cpw: 'Пароль шифрования (пусто — оставить)', cl_csalt: 'Соль (password2, опционально)',
      btn_reboot: 'Перезагрузить', btn_poweroff: 'Выключить'
    }
  };

  let lang = localStorage.getItem('korra_lang') || (navigator.language.startsWith('ru') ? 'ru' : 'en');
  let curPath = '/';
  let timer = null;

  const $ = (id) => document.getElementById(id);
  const fmtBytes = (b) => {
    if (!b || b < 0) return '0 B';
    const u = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
    let i = 0; while (b >= 1024 && i < u.length - 1) { b /= 1024; i++; }
    return `${b.toFixed(i >= 3 ? 2 : 1)} ${u[i]}`;
  };
  const fmtUptime = (s) => {
    const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
    return h > 0 ? `${h}h ${m}m` : `${m}m`;
  };

  function applyI18n() {
    const isRu = lang === 'ru';
    const d = I18N.ru;
    document.querySelectorAll('[data-i18n]').forEach((el) => {
      if (el._en === undefined) el._en = el.textContent;
      const k = el.getAttribute('data-i18n');
      if (isRu && d[k]) el.textContent = d[k];
      else if (!isRu) el.textContent = el._en;
    });
  }

  const apiAborts = new Map();
  function abortableSignal(key) {
    const prev = apiAborts.get(key);
    if (prev) { try { prev.abort(); } catch (_) {} }
    const ac = new AbortController();
    apiAborts.set(key, ac);
    return ac.signal;
  }

  async function api(url, opts = {}) {
    if (typeof opts.body === 'string') {
      const hdrs = new Headers(opts.headers || {});
      if (!hdrs.has('Content-Type')) hdrs.set('Content-Type', 'application/json');
      opts = { ...opts, headers: hdrs };
    }
    const r = await fetch(url, opts);
    if (r.status === 401) { showLogin(); throw new Error('auth'); }
    const txt = await r.text();
    try {
      return txt ? JSON.parse(txt) : { ok: r.ok, status: r.status };
    } catch (_) {
      return { ok: false, status: r.status, error: (txt || r.statusText || 'http_error').slice(0, 160).trim() };
    }
  }

  let slskAutoTimer = null;
  let slskAutoTick = 0;
  let slskHasActiveTransfers = false;
  let slskPollCount = 0;
  let browsePollCount = 0;
  let overviewInFlight = false;
  let lastOverviewHw = null;

  function stopSlskAuto() {
    if (slskAutoTimer) { clearInterval(slskAutoTimer); slskAutoTimer = null; }
    if (slskPollTimer) { clearInterval(slskPollTimer); slskPollTimer = null; }
    if (browseTimer) { clearInterval(browseTimer); browseTimer = null; }
  }
  function startSlskAuto() {
    if (slskAutoTimer) return;
    slskAutoTick = 0;
    slskAutoTimer = setInterval(() => {
      if (document.hidden || !$('tab-slsk').classList.contains('active')) return;
      slskAutoTick++;
      if (slskHasActiveTransfers || slskAutoTick % 5 === 0) refreshSlskTransfers();
      if ($('slsk-pane-logs').classList.contains('active')) refreshSlskLogs();
      if (slskAutoTick % 5 === 0) refreshSlsk();
    }, 2000);
  }

  function showLogin() {
    if (timer) { clearInterval(timer); timer = null; }
    stopSlskAuto();
    stopDebridAuto();
    stopSyncAuto();
    stopCloudAuto();
    stopSysLogsAuto();
    stopImportPoll();
    duStopPoll();
    stopKnowledgeDlPoll();
    if (musicEnrichTimer) { clearTimeout(musicEnrichTimer); musicEnrichTimer = null; }
    if (musicScanTimer) { clearTimeout(musicScanTimer); musicScanTimer = null; }
    if (fsckTimer) { clearInterval(fsckTimer); fsckTimer = null; }
    if (booksScanPoll) { clearInterval(booksScanPoll); booksScanPoll = null; }
    if (typeof stopLogin2faPoll === 'function') showLoginPasswordStep();
    if (typeof stopTfaSetupPoll === 'function') stopTfaSetupPoll();
    if (typeof cfCountdownTimer !== 'undefined' && cfCountdownTimer) { clearInterval(cfCountdownTimer); cfCountdownTimer = null; }
    if (vaultState && vaultState.open) lockVault();
    $('app').classList.add('hidden');
    $('login-screen').classList.remove('hidden');
  }

  let secBannerDismissed = false;
  function updateDefaultCredBanner(st) {
    const el = $('sec-default-banner');
    const msg = $('sec-default-msg');
    const rp = $('pill-remote');
    if (rp) {
      if (st && st.remote) {
        rp.textContent = st.remote_kind === 'cloudflare' ? '🌐 Quick Tunnel'
          : st.remote_kind === 'tailscale_funnel' ? '🌐 Tailscale Funnel'
          : '🔒 Tailscale';
        rp.classList.remove('hidden');
      } else {
        rp.classList.add('hidden');
      }
    }
    if (!el || !msg) return;
    if (secBannerDismissed || !st || (!st.default_password && !st.default_ap_pass)) {
      el.classList.add('hidden');
      return;
    }
    const parts = [];
    if (st.default_password) parts.push(tr('Admin password is still default ("korra") — change it in System', 'Пароль администратора всё ещё стандартный («korra») — смените его в Системе'));
    if (st.default_ap_pass) parts.push(tr('Wi-Fi AP passphrase is still default ("korraos1234") — change it in Network', 'Пароль Wi-Fi AP всё ещё стандартный («korraos1234») — смените его в Сети'));
    msg.textContent = '⚠ ' + parts.join(' · ');
    el.classList.remove('hidden');
  }
  function checkDefaultCredStatus() {
    fetch('/api/auth/status').then((r) => r.json()).then(updateDefaultCredBanner).catch(() => {});
  }

  function syncServerLang() {
    api('/api/system/lang').then((ld) => {
      if (!ld || !ld.ok) return;
      if (!ld.saved) {
        api('/api/system/lang', { method: 'POST', body: JSON.stringify({ lang }) }).catch(() => {});
      } else if ((ld.lang === 'ru' || ld.lang === 'en') && ld.lang !== lang) {
        lang = ld.lang;
        localStorage.setItem('korra_lang', lang);
        if ($('sys-lang')) $('sys-lang').value = lang;
        applyI18n();
        sbPlayerRender();
      }
    }).catch(() => {});
  }

  function showApp(initAuthStatus) {
    $('login-screen').classList.add('hidden');
    $('app').classList.remove('hidden');
    if (initAuthStatus) updateDefaultCredBanner(initAuthStatus);
    else checkDefaultCredStatus();
    syncServerLang();
    refreshOverview(true);
    refreshMemory();
    sbPlayerRestore();
    if (timer) clearInterval(timer);
    timer = setInterval(() => refreshOverview(false), 5000);
  }

  document.addEventListener('visibilitychange', () => {
    if (document.hidden) {
      if (typeof br !== 'undefined' && br.open && (br.dirty || br.saveTimer)) brSaveProgress(true);
      return;
    }
    if ($('app').classList.contains('hidden')) return;
    refreshOverview(true);
    if ($('tab-debrid') && $('tab-debrid').classList.contains('active')) {
      if (debridTab === 'downloads') refreshDebridTasks();
      else if (debridTab === 'logs') refreshDebridLogs();
    }
    if ($('tab-slsk') && $('tab-slsk').classList.contains('active')) refreshSlskTransfers();
    if ($('tab-sync') && $('tab-sync').classList.contains('active')) refreshSyncStatus(false);
    if ($('tab-import') && $('tab-import').classList.contains('active')) refreshImport(false);
  });
  window.addEventListener('pagehide', () => {
    if (typeof br !== 'undefined' && br.open && (br.dirty || br.saveTimer)) brSaveProgress(true);
  });

  async function refreshOverview(force = false) {
    if ((!force && document.hidden) || overviewInFlight) return;
    overviewInFlight = true;
    try {
      const d = await api('/api/system/overview');
      $('val-load').textContent = d.load.map((v) => v.toFixed(2)).join(' / ');
      $('sub-cpu').textContent = `${Math.round((d.cpu_khz || 0) / 1000)} MHz · ${d.hostname}`;

      const ramUsedMb = (d.mem.used_kb / 1024).toFixed(1);
      const ramTotMb = (d.mem.total_kb / 1024).toFixed(0);
      const ramPct = d.mem.total_kb ? Math.min(100, Math.round((d.mem.used_kb / d.mem.total_kb) * 100)) : 0;
      $('val-ram').textContent = `${ramUsedMb} / ${ramTotMb} MiB`;
      $('bar-ram').style.width = `${ramPct}%`;
      $('sub-ram').textContent = `Cache ${(d.mem.cached_kb / 1024).toFixed(0)} MiB · Free ${(d.mem.free_kb / 1024).toFixed(0)} MiB`;

      const ssdPct = d.storage.total_bytes ? Math.min(100, Math.round((d.storage.used_bytes / d.storage.total_bytes) * 100)) : 0;
      $('val-ssd').textContent = d.storage.mounted ? `${fmtBytes(d.storage.free_bytes)} free` : 'Unmounted';
      $('bar-ssd').style.width = `${ssdPct}%`;
      $('sub-ssd').textContent = `${fmtBytes(d.storage.used_bytes)} / ${fmtBytes(d.storage.total_bytes)}`;
      lastStorageVol = d.storage;
      if ($('tab-storage') && $('tab-storage').classList.contains('active')) renderStorageVol(d.storage);

      const hw = d.hardware || {};
      lastOverviewHw = hw;
      const bat = hw.battery_percent >= 0 ? `${hw.battery_percent}%` : 'n/a';
      const onUsb = !!(hw.charging || hw.ac_present);
      const chg = onUsb
        ? (hw.bat_protect_paused ? tr('Protected · USB', 'Защита · USB') : tr('Charging', 'Зарядка'))
        : tr('Battery', 'Батарея');
      $('val-bat').textContent = `${bat} (${chg})`;
      const temps = (hw.temp_c || []).join(' / ');
      const bpLabel = hw.bat_protect_mode === 1 ? ' · Basic 95–100%'
        : (hw.bat_protect_mode === 2 ? ' · Max 80%'
        : (hw.bat_protect_mode >= 50 ? ` · Limit ${hw.bat_protect_mode}%` : ''));
      $('sub-bat').textContent = `${hw.battery_mv || 0} mV · Temps: ${temps} °C · MCU ${hw.mcu_version || 'n/a'}${bpLabel}`;
      $('pill-bat').textContent = `BAT ${bat}`;
      if ($('tab-system') && $('tab-system').classList.contains('active')) renderBatProtect(hw);
      $('pill-temp').textContent = `${(hw.temp_c && hw.temp_c[0]) || '--'}°C`;
      $('pill-up').textContent = `up ${fmtUptime(d.uptime_s || 0)}`;

      $('val-swap').textContent = `${(d.mem.swap_used_kb / 1024).toFixed(1)} / ${(d.mem.swap_total_kb / 1024).toFixed(0)} MiB`;
      updateNetOverviewSample(d.network);
      if ($('val-net')) $('val-net').textContent = `↓ ${fmtBytes(d.network.rx_bytes)}`;
      if ($('sub-net')) $('sub-net').textContent = `↑ ${fmtBytes(d.network.tx_bytes)}`;
      if ($('tab-dashboard').classList.contains('active') || $('tab-system').classList.contains('active')) await refreshResources(hw);
      if ($('net-detail')) $('net-detail').textContent = `RX: ${fmtBytes(d.network.rx_bytes)}   TX: ${fmtBytes(d.network.tx_bytes)}`;
    } catch (_) {
    } finally {
      overviewInFlight = false;
    }
  }

  let lastSample, lastProcRows = [], batterySamples = [];
  const procDetails = $('process-list') ? $('process-list').closest('details') : null;
  if (procDetails) {
    procDetails.addEventListener('toggle', () => {
      if (procDetails.open && lastProcRows.length) {
        fillKv($('process-list'), lastProcRows.map(p => [`${p.name} · ${p.pid}`, `${p.cpu == null ? '—' : p.cpu.toFixed(1)+'%'} / ${fmtBytes(p.rss*1024)}`]));
      }
    });
  }
  $('pause-low').onchange = async () => {
    const box = $('pause-low');
    box.disabled = true;
    try {
      const r = await api('/api/system/resources', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({pause_low:Number(box.checked)})});
      if (!r.ok) throw Error(r.error);
      $('pause-note').textContent = tr('Saved. Applies at the next power check.', 'Сохранено. Применится при следующей проверке питания.');
    } catch (e) { box.checked = !box.checked; $('pause-note').textContent = String(e.message); }
    finally { box.disabled = false; }
  };
  async function refreshResources(hw) {
    const r = await api('/api/system/resources');
    if (!r.ok) return;
    const prev = lastSample, dt = prev ? r.uptime - prev.uptime : 0;
    lastSample = r;
    const rate = k => dt > 0 && r[k] >= prev[k] ? fmtBytes((r[k]-prev[k])/dt) + '/s' : '—';
    const rows = r.processes.map(p => {
      const old = prev?.processes.find(q => q.pid === p.pid && q.start === p.start);
      const cpu = dt > 0 && old && p.ticks >= old.ticks ? 100*(p.ticks-old.ticks)/r.hz/dt : null;
      return {...p, cpu};
    }).sort((a,b) => b.cpu-a.cpu || b.rss-a.rss);
    lastProcRows = rows;
    $('process-title').textContent = tr('Processes · CPU per core / RSS', 'Процессы · CPU на ядро / RSS');
    const onDash = $('tab-dashboard') && $('tab-dashboard').classList.contains('active');
    if (onDash && (!procDetails || procDetails.open)) {
      fillKv($('process-list'), rows.map(p => [`${p.name} · ${p.pid}`, `${p.cpu == null ? '—' : p.cpu.toFixed(1)+'%'} / ${fmtBytes(p.rss*1024)}`]));
    }
    const box = $('pause-low');
    if (!box.disabled || !prev) { box.checked = r.pause_low; box.disabled = false; }
    $('pause-label').textContent = tr('Hold new Debrid downloads and Soulseek requests at ≤20% on battery', 'При заряде ≤20% отложить новые загрузки Debrid и запросы Soulseek');
    if (!onDash) return;
    const level = hw.battery_percent;
    if (Array.isArray(r.battery_history) && r.battery_history.length > 0) {
      batterySamples = r.battery_history.map(([t, v, mv]) => ({ t, v, mv, power: r.battery }));
      const tail = batterySamples.at(-1);
      if (level >= 0 && tail && (tail.v !== level || r.uptime - tail.t >= 60)) {
        batterySamples.push({ t: r.uptime, v: level, power: r.battery });
      }
    } else {
      if (dt < 0 || batterySamples.at(-1)?.power !== r.battery) batterySamples = [];
      if (level >= 0 && (!batterySamples.length || r.uptime-batterySamples.at(-1).t >= 60)) {
        batterySamples.push({t:r.uptime,v:level,power:r.battery});
        if (batterySamples.length > 720) batterySamples.shift();
      }
    }
    const first = batterySamples[0];
    const graph = $('battery-trend'), ctx = graph.getContext('2d');
    graph.hidden = batterySamples.length < 2;
    ctx.clearRect(0, 0, 640, 28);
    if (batterySamples.length >= 2) {
      const denom = Math.max(1, batterySamples.length - 1);
      const pts = batterySamples.map((p, i) => [i * 640 / denom, 26 - p.v * 0.22]);
      const grad = ctx.createLinearGradient(0, 0, 0, 28);
      grad.addColorStop(0, 'rgba(57,191,153,0.22)');
      grad.addColorStop(1, 'rgba(57,191,153,0.02)');
      ctx.beginPath();
      ctx.moveTo(0, 28);
      pts.forEach(([x, y]) => ctx.lineTo(x, y));
      ctx.lineTo(640, 28);
      ctx.closePath();
      ctx.fillStyle = grad;
      ctx.fill();
      ctx.beginPath();
      ctx.lineWidth = 2.5;
      ctx.strokeStyle = '#39bf99';
      pts.forEach(([x, y], i) => (i ? ctx.lineTo(x, y) : ctx.moveTo(x, y)));
      ctx.stroke();
    }
    const drop = first ? (first.v - level) : 0;
    const span = first ? (r.uptime - first.t) : 0;
    const etaSec = r.battery && level >= 0 && ((drop >= 2 && span >= 180) || (drop >= 1 && span >= 600))
      ? Math.round(span * level / drop) : 0;
    const etaTxt = etaSec > 0 ? `~${fmtUptime(etaSec)}` : (r.battery ? tr('Estimating...', 'Оценка...') : '—');
    const profile = r.battery ? tr('Battery saver','Экономия') : tr('USB / normal','USB / обычный');
    $('resource-title').textContent = `${profile}${r.paused ? tr(' · downloads held',' · загрузки отложены') : ''}`;
    fillKv($('resource-summary'), [
      ['CPU',r.temp_mc ? `${(r.temp_mc/1000).toFixed(1)} °C` : '—'],
      [tr('SSD read / write','SSD чтение / запись'),`${rate('read')} / ${rate('written')}`],
      [tr('Written since boot','Записано с загрузки'),fmtBytes(r.written)],
      [tr('Battery remaining','Осталось от батареи'),etaTxt]
    ]);
    renderNet24h(r);
    renderThermal24h(r, hw);
  }

  let netHidden = {};
  let netLiveTail = [];
  let netHoverX = null;
  let netLastPts = [];
  let netLastNow = 0;
  let netLastTotals = { rx_bytes: 0, tx_bytes: 0, ts_ms: 0, rx_bps: null, tx_bps: null };

  function updateNetOverviewSample(net) {
    if (!net) return;
    const nowMs = Date.now();
    if (netLastTotals.ts_ms > 0 && nowMs > netLastTotals.ts_ms) {
      const dt = (nowMs - netLastTotals.ts_ms) / 1000;
      if (dt >= 0.5 && net.rx_bytes >= netLastTotals.rx_bytes && net.tx_bytes >= netLastTotals.tx_bytes) {
        netLastTotals.rx_bps = Math.round((net.rx_bytes - netLastTotals.rx_bytes) / dt);
        netLastTotals.tx_bps = Math.round((net.tx_bytes - netLastTotals.tx_bytes) / dt);
      }
    }
    netLastTotals.rx_bytes = net.rx_bytes || 0;
    netLastTotals.tx_bytes = net.tx_bytes || 0;
    netLastTotals.ts_ms = nowMs;
  }

  function fmtRateShort(bps) {
    const v = Math.max(0, Number(bps) || 0);
    if (v < 1024) return `${Math.round(v)} B/s`;
    if (v < 1048576) return `${(v / 1024).toFixed(v >= 102400 ? 0 : 1)} KiB/s`;
    if (v < 1073741824) return `${(v / 1048576).toFixed(v >= 104857600 ? 0 : 1)} MiB/s`;
    return `${(v / 1073741824).toFixed(1)} GiB/s`;
  }

  function fmtAxisRate(bps) {
    const v = Math.max(0, Number(bps) || 0);
    if (v === 0) return '0';
    if (v < 1024) return `${Math.round(v)}B`;
    if (v < 1048576) return `${Math.round(v / 1024)}K`;
    return `${(v / 1048576).toFixed(v >= 10485760 ? 0 : 1)}M`;
  }

  function drawNetSvg() {
    const svg = $('net-svg');
    if (!svg) return;
    const NS = 'http://www.w3.org/2000/svg';
    svg.textContent = '';
    const pts = netLastPts;
    const nowTs = netLastNow || Math.floor(Date.now() / 1000);
    const tMin = nowTs - 86400, tMax = nowTs;
    const W = 520, H = 96;
    const padL = 34, padR = 8, padT = 8, padB = 17;
    const pw = W - padL - padR, ph = H - padT - padB;
    const series = [
      { key: 'rx', idx: 1, color: '#3b82f6', fill: 'rgba(59,130,246,0.16)', label: '↓' },
      { key: 'tx', idx: 2, color: '#10b981', fill: 'rgba(16,185,129,0.14)', label: '↑' },
    ];

    let vMax = 0;
    pts.forEach((p) => {
      series.forEach((s) => {
        if (netHidden[s.key]) return;
        const v = Number(p[s.idx]) || 0;
        if (v > vMax) vMax = v;
      });
    });
    /* Round vMax up to a clean binary rate step (min 64 KiB/s) */
    const steps = [65536, 131072, 262144, 524288, 1048576, 2097152, 5242880, 10485760, 20971520, 52428800, 104857600];
    let ceilMax = steps.find((st) => st >= vMax * 1.1) || Math.ceil((vMax * 1.1) / 10485760) * 10485760 || 65536;

    const xOf = (ts) => padL + Math.max(0, Math.min(1, (ts - tMin) / (tMax - tMin))) * pw;
    const yOf = (v) => padT + (1 - Math.min(1, Math.max(0, v) / ceilMax)) * ph;

    [0, ceilMax / 2, ceilMax].forEach((gv) => {
      const y = yOf(gv);
      const ln = document.createElementNS(NS, 'line');
      ln.setAttribute('x1', String(padL));
      ln.setAttribute('x2', String(W - padR));
      ln.setAttribute('y1', y.toFixed(1));
      ln.setAttribute('y2', y.toFixed(1));
      ln.setAttribute('stroke', 'var(--border)');
      ln.setAttribute('stroke-dasharray', '3,3');
      ln.setAttribute('stroke-width', '1');
      svg.appendChild(ln);

      const tx = document.createElementNS(NS, 'text');
      tx.setAttribute('x', String(padL - 4));
      tx.setAttribute('y', (y + 3.5).toFixed(1));
      tx.setAttribute('text-anchor', 'end');
      tx.setAttribute('fill', 'var(--muted)');
      tx.setAttribute('font-size', '9.5');
      tx.textContent = fmtAxisRate(gv);
      svg.appendChild(tx);
    });

    [-24, -18, -12, -6, 0].forEach((dh) => {
      const ts = nowTs + dh * 3600;
      const x = xOf(ts);
      const tx = document.createElementNS(NS, 'text');
      tx.setAttribute('x', x.toFixed(1));
      tx.setAttribute('y', String(H - 2));
      tx.setAttribute('text-anchor', dh === -24 ? 'start' : (dh === 0 ? 'end' : 'middle'));
      tx.setAttribute('fill', 'var(--muted)');
      tx.setAttribute('font-size', '9.5');
      if (dh === 0) {
        tx.textContent = tr('now', 'сейчас');
      } else {
        const d = new Date(ts * 1000);
        tx.textContent = `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
      }
      svg.appendChild(tx);
    });

    const baseY = yOf(0);
    series.forEach((s) => {
      if (netHidden[s.key]) return;
      const coords = pts.map((p) => [xOf(p[0]), yOf(Number(p[s.idx]) || 0)]);
      if (coords.length >= 2) {
        const area = document.createElementNS(NS, 'polygon');
        const firstX = coords[0][0].toFixed(1), lastX = coords[coords.length - 1][0].toFixed(1);
        area.setAttribute('fill', s.fill);
        area.setAttribute('points', `${firstX},${baseY.toFixed(1)} ` + coords.map(([x, y]) => `${x.toFixed(1)},${y.toFixed(1)}`).join(' ') + ` ${lastX},${baseY.toFixed(1)}`);
        svg.appendChild(area);

        const poly = document.createElementNS(NS, 'polyline');
        poly.setAttribute('fill', 'none');
        poly.setAttribute('stroke', s.color);
        poly.setAttribute('stroke-width', '1.9');
        poly.setAttribute('stroke-linejoin', 'round');
        poly.setAttribute('stroke-linecap', 'round');
        poly.setAttribute('points', coords.map(([x, y]) => `${x.toFixed(1)},${y.toFixed(1)}`).join(' '));
        svg.appendChild(poly);
      }
      if (coords.length >= 1) {
        const [lx, ly] = coords[coords.length - 1];
        const dot = document.createElementNS(NS, 'circle');
        dot.setAttribute('cx', lx.toFixed(1));
        dot.setAttribute('cy', ly.toFixed(1));
        dot.setAttribute('r', '2.6');
        dot.setAttribute('fill', s.color);
        svg.appendChild(dot);
      }
    });

    const vline = document.createElementNS(NS, 'line');
    vline.setAttribute('y1', String(padT));
    vline.setAttribute('y2', String(padT + ph));
    vline.setAttribute('stroke', 'var(--text)');
    vline.setAttribute('stroke-opacity', '0.45');
    vline.setAttribute('stroke-width', '1');
    vline.style.display = 'none';
    svg.appendChild(vline);
    svg._vline = vline;
    updateNetHover();
  }

  let netHoverRaf = 0;
  function updateNetHover() {
    netHoverRaf = 0;
    const svg = $('net-svg');
    const tip = $('net-tip');
    const vline = svg && svg._vline;
    const pts = netLastPts;
    if (!svg || !vline || netHoverX === null || !pts.length) {
      if (vline) vline.style.display = 'none';
      if (tip) tip.textContent = '';
      return;
    }
    const nowTs = netLastNow || Math.floor(Date.now() / 1000);
    const tMin = nowTs - 86400, tMax = nowTs;
    const W = 520, padL = 34, padR = 8, pw = W - padL - padR;
    const clampedX = Math.max(padL, Math.min(W - padR, netHoverX));
    const targetTs = tMin + ((clampedX - padL) / pw) * (tMax - tMin);
    let best = pts[0], bestDist = Math.abs(pts[0][0] - targetTs);
    for (let i = 1; i < pts.length; i++) {
      const dist = Math.abs(pts[i][0] - targetTs);
      if (dist < bestDist) { best = pts[i]; bestDist = dist; }
    }
    const bx = (padL + Math.max(0, Math.min(1, (best[0] - tMin) / (tMax - tMin))) * pw).toFixed(1);
    vline.setAttribute('x1', bx);
    vline.setAttribute('x2', bx);
    vline.style.display = '';
    const dtStr = new Date(best[0] * 1000).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    const parts = [];
    if (!netHidden.rx) parts.push(`↓ ${fmtRateShort(best[1])}`);
    if (!netHidden.tx) parts.push(`↑ ${fmtRateShort(best[2])}`);
    if (tip) tip.textContent = `${dtStr} · ${parts.join(' · ')}`;
  }

  function renderNet24h(r) {
    const leg = $('net-legend');
    const svg = $('net-svg');
    if (!leg || !svg) return;

    const nowTs = r.now || Math.floor(Date.now() / 1000);
    const tMin = nowTs - 86400;
    const hist = Array.isArray(r.net_history) ? r.net_history : [];
    const liveRx = netLastTotals.rx_bps != null ? netLastTotals.rx_bps : (Number(r.net_rx_bps) || 0);
    const liveTx = netLastTotals.tx_bps != null ? netLastTotals.tx_bps : (Number(r.net_tx_bps) || 0);
    const livePt = [nowTs, liveRx, liveTx];

    if (!netLiveTail.length || nowTs - netLiveTail[netLiveTail.length - 1][0] >= 15) {
      netLiveTail.push(livePt);
      if (netLiveTail.length > 360) netLiveTail.shift();
    }

    const merged = [];
    hist.forEach((p) => { if (p[0] >= tMin) merged.push(p); });
    const lastHistTs = merged.length ? merged[merged.length - 1][0] : 0;
    netLiveTail.forEach((p) => { if (p[0] > lastHistTs && p[0] >= tMin) merged.push(p); });
    if (!merged.length || merged[merged.length - 1][0] < nowTs) merged.push(livePt);

    netLastPts = merged;
    netLastNow = nowTs;

    const defs = [
      { key: 'rx', color: '#3b82f6', txt: `↓ ${fmtRateShort(liveRx)} (${fmtBytes(netLastTotals.rx_bytes)})` },
      { key: 'tx', color: '#10b981', txt: `↑ ${fmtRateShort(liveTx)} (${fmtBytes(netLastTotals.tx_bytes)})` },
    ];
    leg.textContent = '';
    defs.forEach((s) => {
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'th-chip' + (netHidden[s.key] ? ' off' : '');
      const dot = document.createElement('span');
      dot.className = 'th-chip-dot';
      dot.style.background = s.color;
      const sp = document.createElement('span');
      sp.textContent = s.txt;
      chip.appendChild(dot);
      chip.appendChild(sp);
      chip.onclick = () => {
        netHidden[s.key] = !netHidden[s.key];
        chip.classList.toggle('off', !!netHidden[s.key]);
        drawNetSvg();
      };
      leg.appendChild(chip);
    });

    if (!svg._netBound) {
      svg._netBound = true;
      svg.addEventListener('mousemove', (ev) => {
        const rect = svg.getBoundingClientRect();
        if (rect.width > 0) {
          netHoverX = ((ev.clientX - rect.left) / rect.width) * 520;
          if (!netHoverRaf) netHoverRaf = requestAnimationFrame(updateNetHover);
        }
      });
      svg.addEventListener('mouseleave', () => {
        netHoverX = null;
        if (!netHoverRaf) netHoverRaf = requestAnimationFrame(updateNetHover);
      });
    }

    drawNetSvg();
  }

  let thHidden = {};
  let thLiveTail = [];
  let thHoverX = null;
  let thLastPts = [];
  let thLastNow = 0;

  function getThermalSeriesMeta() {
    return [
      { key: 'cpu', idx: 1, scale: 0.001, dec: 1, color: '#ef4444', label: 'CPU' },
      { key: 'ssd', idx: 2, scale: 1,     dec: 0, color: '#3b82f6', label: 'SSD' },
      { key: 'soc', idx: 3, scale: 1,     dec: 0, color: '#f59e0b', label: 'SoC' },
      { key: 'brg', idx: 4, scale: 1,     dec: 0, color: '#a855f7', label: tr('Bridge', 'Мост') },
      { key: 'bat', idx: 6, scale: 1,     dec: 0, color: '#10b981', label: tr('Bat', 'Бат') },
      { key: 'pcb', idx: 5, scale: 1,     dec: 0, color: '#06b6d4', label: 'PCB' },
    ];
  }

  function drawThermalSvg() {
    const svg = $('th-svg');
    if (!svg) return;
    const NS = 'http://www.w3.org/2000/svg';
    svg.textContent = '';
    const pts = thLastPts;
    const nowTs = thLastNow || Math.floor(Date.now() / 1000);
    const tMin = nowTs - 86400, tMax = nowTs;
    const W = 520, H = 96;
    const padL = 30, padR = 8, padT = 8, padB = 17;
    const pw = W - padL - padR, ph = H - padT - padB;
    const series = getThermalSeriesMeta();

    let vMin = Infinity, vMax = -Infinity;
    pts.forEach((p) => {
      series.forEach((s) => {
        if (thHidden[s.key]) return;
        const raw = p[s.idx];
        if (raw != null && raw > 0) {
          const v = raw * s.scale;
          if (v > 5 && v < 120) {
            if (v < vMin) vMin = v;
            if (v > vMax) vMax = v;
          }
        }
      });
    });
    if (!isFinite(vMin) || !isFinite(vMax)) { vMin = 25; vMax = 55; }
    vMin = Math.floor((vMin - 3) / 5) * 5;
    vMax = Math.ceil((vMax + 3) / 5) * 5;
    if (vMax - vMin < 15) vMax = vMin + 15;

    const xOf = (ts) => padL + Math.max(0, Math.min(1, (ts - tMin) / (tMax - tMin))) * pw;
    const yOf = (v) => padT + (1 - (v - vMin) / (vMax - vMin)) * ph;

    [vMin, Math.round((vMin + vMax) / 2), vMax].forEach((gv) => {
      const y = yOf(gv);
      const ln = document.createElementNS(NS, 'line');
      ln.setAttribute('x1', String(padL));
      ln.setAttribute('x2', String(W - padR));
      ln.setAttribute('y1', y.toFixed(1));
      ln.setAttribute('y2', y.toFixed(1));
      ln.setAttribute('stroke', 'var(--border)');
      ln.setAttribute('stroke-dasharray', '3,3');
      ln.setAttribute('stroke-width', '1');
      svg.appendChild(ln);

      const tx = document.createElementNS(NS, 'text');
      tx.setAttribute('x', String(padL - 4));
      tx.setAttribute('y', (y + 3.5).toFixed(1));
      tx.setAttribute('text-anchor', 'end');
      tx.setAttribute('fill', 'var(--muted)');
      tx.setAttribute('font-size', '9.5');
      tx.textContent = `${gv}°`;
      svg.appendChild(tx);
    });

    [-24, -18, -12, -6, 0].forEach((dh) => {
      const ts = nowTs + dh * 3600;
      const x = xOf(ts);
      const tx = document.createElementNS(NS, 'text');
      tx.setAttribute('x', x.toFixed(1));
      tx.setAttribute('y', String(H - 2));
      tx.setAttribute('text-anchor', dh === -24 ? 'start' : (dh === 0 ? 'end' : 'middle'));
      tx.setAttribute('fill', 'var(--muted)');
      tx.setAttribute('font-size', '9.5');
      if (dh === 0) {
        tx.textContent = tr('now', 'сейчас');
      } else {
        const d = new Date(ts * 1000);
        tx.textContent = `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
      }
      svg.appendChild(tx);
    });

    series.forEach((s) => {
      if (thHidden[s.key]) return;
      const coords = [];
      pts.forEach((p) => {
        const raw = p[s.idx];
        if (raw != null && raw > 0) {
          const v = raw * s.scale;
          if (v > 5 && v < 120) coords.push([xOf(p[0]), yOf(v), v, p[0]]);
        }
      });
      if (coords.length >= 2) {
        const poly = document.createElementNS(NS, 'polyline');
        poly.setAttribute('fill', 'none');
        poly.setAttribute('stroke', s.color);
        poly.setAttribute('stroke-width', s.key === 'cpu' || s.key === 'ssd' ? '2' : '1.45');
        poly.setAttribute('stroke-linejoin', 'round');
        poly.setAttribute('stroke-linecap', 'round');
        poly.setAttribute('points', coords.map(([x, y]) => `${x.toFixed(1)},${y.toFixed(1)}`).join(' '));
        svg.appendChild(poly);
      }
      if (coords.length >= 1) {
        const [lx, ly] = coords[coords.length - 1];
        const dot = document.createElementNS(NS, 'circle');
        dot.setAttribute('cx', lx.toFixed(1));
        dot.setAttribute('cy', ly.toFixed(1));
        dot.setAttribute('r', s.key === 'cpu' || s.key === 'ssd' ? '2.8' : '2.2');
        dot.setAttribute('fill', s.color);
        svg.appendChild(dot);
      }
    });

    const vline = document.createElementNS(NS, 'line');
    vline.setAttribute('y1', String(padT));
    vline.setAttribute('y2', String(padT + ph));
    vline.setAttribute('stroke', 'var(--text)');
    vline.setAttribute('stroke-opacity', '0.45');
    vline.setAttribute('stroke-width', '1');
    vline.style.display = 'none';
    svg.appendChild(vline);
    svg._vline = vline;
    updateThermalHover();
  }

  let thHoverRaf = 0;
  function updateThermalHover() {
    thHoverRaf = 0;
    const svg = $('th-svg');
    const tip = $('th-tip');
    const vline = svg && svg._vline;
    const pts = thLastPts;
    if (!svg || !vline || thHoverX === null || !pts.length) {
      if (vline) vline.style.display = 'none';
      if (tip) tip.textContent = '';
      return;
    }
    const nowTs = thLastNow || Math.floor(Date.now() / 1000);
    const tMin = nowTs - 86400, tMax = nowTs;
    const W = 520, padL = 30, padR = 8, pw = W - padL - padR;
    const clampedX = Math.max(padL, Math.min(W - padR, thHoverX));
    const targetTs = tMin + ((clampedX - padL) / pw) * (tMax - tMin);
    let best = pts[0], bestDist = Math.abs(pts[0][0] - targetTs);
    for (let i = 1; i < pts.length; i++) {
      const dist = Math.abs(pts[i][0] - targetTs);
      if (dist < bestDist) { best = pts[i]; bestDist = dist; }
    }
    const bx = (padL + Math.max(0, Math.min(1, (best[0] - tMin) / (tMax - tMin))) * pw).toFixed(1);
    vline.setAttribute('x1', bx);
    vline.setAttribute('x2', bx);
    vline.style.display = '';
    const dtStr = new Date(best[0] * 1000).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    const parts = [];
    getThermalSeriesMeta().forEach((s) => {
      if (thHidden[s.key]) return;
      const raw = best[s.idx];
      if (raw != null && raw > 0) {
        const v = raw * s.scale;
        if (v > 5 && v < 120) parts.push(`${s.label} ${v.toFixed(s.dec)}°`);
      }
    });
    if (tip) tip.textContent = `${dtStr} · ${parts.join(' · ')}`;
  }

  function renderThermal24h(r, hw) {
    const leg = $('th-legend');
    const svg = $('th-svg');
    if (!leg || !svg) return;

    const nowTs = r.now || Math.floor(Date.now() / 1000);
    const tMin = nowTs - 86400;
    const hist = Array.isArray(r.thermal_history) ? r.thermal_history : [];
    const lastSsdFromHist = (() => {
      for (let i = hist.length - 1; i >= 0; i--) {
        if (hist[i][2] > 0) return hist[i][2];
      }
      return (lastStorageInfo && lastStorageInfo.smart && lastStorageInfo.smart.temp_c) || -1;
    })();

    const tc = Array.isArray(hw && hw.temp_c) ? hw.temp_c : [];
    const livePt = [
      nowTs,
      r.temp_mc > 0 ? r.temp_mc : -1,
      lastSsdFromHist > 0 ? lastSsdFromHist : -1,
      tc[0] > 0 ? tc[0] : -1,
      tc[1] > 0 ? tc[1] : -1,
      tc[2] > 0 ? tc[2] : -1,
      tc[3] > 0 ? tc[3] : -1,
    ];

    if (!thLiveTail.length || nowTs - thLiveTail[thLiveTail.length - 1][0] >= 60) {
      thLiveTail.push(livePt);
      if (thLiveTail.length > 300) thLiveTail.shift();
    }

    const merged = [];
    hist.forEach((p) => { if (p[0] >= tMin) merged.push(p); });
    const lastHistTs = merged.length ? merged[merged.length - 1][0] : 0;
    thLiveTail.forEach((p) => { if (p[0] > lastHistTs && p[0] >= tMin) merged.push(p); });
    if (!merged.length || merged[merged.length - 1][0] < nowTs) merged.push(livePt);

    thLastPts = merged;
    thLastNow = nowTs;

    const series = getThermalSeriesMeta();
    leg.textContent = '';
    series.forEach((s) => {
      const raw = livePt[s.idx];
      const valTxt = (raw != null && raw > 0) ? `${(raw * s.scale).toFixed(s.dec)}°` : '—';
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'th-chip' + (thHidden[s.key] ? ' off' : '');
      const dot = document.createElement('span');
      dot.className = 'th-chip-dot';
      dot.style.background = s.color;
      const txt = document.createElement('span');
      txt.textContent = `${s.label} ${valTxt}`;
      chip.appendChild(dot);
      chip.appendChild(txt);
      chip.onclick = () => {
        thHidden[s.key] = !thHidden[s.key];
        chip.classList.toggle('off', !!thHidden[s.key]);
        drawThermalSvg();
      };
      leg.appendChild(chip);
    });

    if (!svg._thBound) {
      svg._thBound = true;
      svg.addEventListener('mousemove', (ev) => {
        const rect = svg.getBoundingClientRect();
        if (rect.width > 0) {
          thHoverX = ((ev.clientX - rect.left) / rect.width) * 520;
          if (!thHoverRaf) thHoverRaf = requestAnimationFrame(updateThermalHover);
        }
      });
      svg.addEventListener('mouseleave', () => {
        thHoverX = null;
        if (!thHoverRaf) thHoverRaf = requestAnimationFrame(updateThermalHover);
      });
    }

    drawThermalSvg();
  }

  async function refreshMemory() {
    try {
      const m = await api('/api/memory/status');
      $('z-en').checked = !!m.zram_config_enabled;
      if (m.zram_size_mb !== undefined) $('z-mb').value = m.zram_size_mb;
      if (m.swappiness !== undefined) $('z-swap').value = m.swappiness;
      $('d-en').checked = !!m.disk_swap_enabled;
      if (m.disk_swap_size_mb !== undefined) $('d-mb').value = m.disk_swap_size_mb;
      $('sub-swap').textContent = `ZRAM: ${m.zram_active ? 'active' : 'off'} (${m.zram_algo || 'lzo'}) · swappiness ${m.swappiness}`;
    } catch (_) {}
  }

  let showHiddenFiles = localStorage.getItem('korra_show_hidden') === '1';
  if ($('fm-hidden')) $('fm-hidden').checked = showHiddenFiles;
  let fmView = localStorage.getItem('korra_fm_view') || 'list'; // list | grid
  let fmSortKey = localStorage.getItem('korra_fm_sort') || 'name'; // name | size | mtime
  let fmSortDir = localStorage.getItem('korra_fm_sdir') || 'asc';  // asc | desc
  let fmClip = null; // { op: 'cut'|'copy', items: [{ path, name, type }] }
  let fmSelected = new Set(); // full paths
  let fmLastClickedIdx = -1;
  let fmLastEntries = [];
  let fmRendered = [];
  const FM_PAGE_SIZE = 200;
  let fmOffset = 0;
  let fmTotal = 0;
  let fmInSearch = false;
  let fmScrollMap = {};
  let fmPreviewList = [];
  let fmPreviewIdx = -1;
  let fmEditorPath = null;
  let fmSearchTimer = null;
  let fmActiveVidSave = null;
  let fmRoot = 'ssd'; // 'ssd' | 'sd'
  let fmInTrash = false, fmTrashItems = [], fmTrashCount = 0, fmTrashBytes = 0;
  let phSource = 'ssd'; // 'ssd' | 'sd'
  let sdState = { present: false, mounted: false, importing: false, device: '', label: '', size_bytes: 0, used_bytes: 0, avail_bytes: 0, usb_present: false, usb_mounted: false, usb_device: '' };
  let sdBusy = false;
  let sdNotice = '';
  let sdNoticeTimer = null;
  function fmRootQs(prefix) { return fmRoot === 'sd' ? `${prefix}root=sd` : ''; }

  function renderSdBars() {
    const bar = $('fm-sd-bar');
    if (bar) {
      const showBar = !!(sdState.present || sdState.mounted || fmRoot === 'sd' || sdNotice);
      bar.classList.toggle('hidden', !showBar);
      if ($('fm-root-ssd')) $('fm-root-ssd').classList.toggle('active-toggle', fmRoot === 'ssd');
      if ($('fm-root-sd')) {
        $('fm-root-sd').classList.toggle('active-toggle', fmRoot === 'sd');
        $('fm-root-sd').disabled = sdBusy || (!sdState.present && !sdState.mounted);
      }
      if ($('fm-sd-ro')) $('fm-sd-ro').classList.toggle('hidden', fmRoot !== 'sd');
      if ($('fm-sd-mount')) {
        $('fm-sd-mount').classList.toggle('hidden', !(sdState.present && !sdState.mounted));
        $('fm-sd-mount').disabled = sdBusy;
      }
      if ($('fm-sd-unmount')) {
        $('fm-sd-unmount').classList.toggle('hidden', !sdState.mounted);
        $('fm-sd-unmount').disabled = sdBusy || !!sdState.importing;
      }
      if ($('fm-sd-info')) {
        const lbl = sdState.label || 'SD';
        if (sdNotice) {
          $('fm-sd-info').textContent = sdNotice;
        } else if (sdState.importing) {
          $('fm-sd-info').textContent = `${lbl} · ${tr('Import running (auto-unmount when done)', 'Идёт импорт (отмонтируется автоматически)')}`;
        } else if (sdState.mounted) {
          $('fm-sd-info').textContent = sdState.size_bytes
            ? `${lbl} · ${fmtBytes(sdState.used_bytes || 0)} / ${fmtBytes(sdState.size_bytes)}`
            : lbl;
        } else if (sdState.present) {
          $('fm-sd-info').textContent = `${lbl}${sdState.size_bytes ? ` · ${fmtBytes(sdState.size_bytes)}` : ''} · ${tr('Not mounted', 'Не смонтирована')}`;
        } else {
          $('fm-sd-info').textContent = '';
        }
      }
    }
    if ($('fm-mkdir')) $('fm-mkdir').classList.toggle('hidden', fmRoot === 'sd' || fmInTrash);
    if ($('fm-upload-lbl')) $('fm-upload-lbl').classList.toggle('hidden', fmRoot === 'sd' || fmInTrash);
    if ($('fm-trash-btn')) $('fm-trash-btn').classList.toggle('hidden', fmRoot === 'sd');

    const phWrap = $('ph-src-wrap');
    if (phWrap) {
      const showPh = !!(sdState.present || sdState.mounted || phSource === 'sd');
      phWrap.classList.toggle('hidden', !showPh);
      if ($('ph-src-ssd')) $('ph-src-ssd').classList.toggle('active-toggle', phSource === 'ssd');
      if ($('ph-src-sd')) {
        $('ph-src-sd').classList.toggle('active-toggle', phSource === 'sd');
        $('ph-src-sd').disabled = sdBusy || (!sdState.present && !sdState.mounted);
      }
    }
    if ($('btn-ph-sd-unmount')) {
      $('btn-ph-sd-unmount').classList.toggle('hidden', !sdState.mounted);
      $('btn-ph-sd-unmount').disabled = sdBusy || !!sdState.importing;
    }
    if ($('btn-ph-cfg')) $('btn-ph-cfg').classList.toggle('hidden', phSource === 'sd');
    if (phSource === 'sd' && $('ph-cfg-card')) $('ph-cfg-card').classList.add('hidden');
  }

  async function refreshSdStatus() {
    try {
      const r = await api('/api/sd/status');
      if (r && r.ok !== undefined) {
        sdState = {
          present: !!r.present,
          mounted: !!r.mounted,
          importing: !!r.importing,
          device: r.device || '',
          label: r.label || '',
          size_bytes: Number(r.size_bytes || 0),
          used_bytes: Number(r.used_bytes || 0),
          avail_bytes: Number(r.avail_bytes || 0),
          usb_present: !!r.usb_present,
          usb_mounted: !!r.usb_mounted,
          usb_device: r.usb_device || '',
        };
      }
    } catch (_) {}
    if (!sdState.mounted && fmRoot === 'sd') {
      closeFmModal();
      fmRoot = 'ssd';
      curPath = '/';
      fmSelected.clear();
      exitFmSearch(false);
      if ($('tab-files') && $('tab-files').classList.contains('active')) loadFiles('/');
    }
    if (!sdState.mounted && phSource === 'sd') {
      if ($('ph-lb')) $('ph-lb').classList.add('hidden');
      switchPhotosSource('ssd');
      return;
    }
    renderSdBars();
  }

  async function mountSdCard() {
    if (sdBusy) return false;
    sdBusy = true;
    sdNotice = '';
    renderSdBars();
    try {
      const r = await api('/api/sd/mount', { method: 'POST', body: '{}' });
      if (r && r.ok !== undefined) {
        sdState = {
          present: !!r.present,
          mounted: !!r.mounted,
          importing: !!r.importing,
          device: r.device || '',
          label: r.label || '',
          size_bytes: Number(r.size_bytes || 0),
          used_bytes: Number(r.used_bytes || 0),
          avail_bytes: Number(r.avail_bytes || 0),
          usb_present: !!r.usb_present,
          usb_mounted: !!r.usb_mounted,
          usb_device: r.usb_device || '',
        };
      }
      if (!r || !r.ok || !sdState.mounted) {
        const err = (r && r.error) || 'mount_failed';
        const msg = err === 'sd_io_error'
          ? tr('SD card read error (incompatible or unreadable card on RTD1195 SD controller).', 'Ошибка чтения SD-карты (карта несовместима или не читается контроллером SD).')
          : err === 'sd_timeout'
            ? tr('SD card timed out while mounting. Try re-inserting or another card.', 'Таймаут при монтировании SD-карты. Попробуйте перевставить карту или проверить другую.')
            : tr('Could not mount SD card: ', 'Не удалось подключить SD-карту: ') + err;
        alert(msg);
        return false;
      }
      return true;
    } catch (_) {
      alert(tr('Could not mount SD card.', 'Не удалось подключить SD-карту.'));
      return false;
    } finally {
      sdBusy = false;
      renderSdBars();
    }
  }

  async function unmountSdCard() {
    if (sdBusy) return;
    if (sdState.importing) {
      alert(tr('Import is currently running. The SD card will unmount automatically when import finishes.', 'Сейчас идёт импорт. SD-карта отмонтируется автоматически после его завершения.'));
      return;
    }
    sdBusy = true;
    renderSdBars();
    try {
      const r = await api('/api/sd/unmount', { method: 'POST', body: '{}' });
      if (r && r.ok && !r.mounted) {
        sdState = {
          present: !!r.present,
          mounted: false,
          importing: false,
          device: r.device || '',
          label: r.label || '',
          size_bytes: Number(r.size_bytes || 0),
          used_bytes: 0,
          avail_bytes: 0,
        };
        sdNotice = tr('SD card unmounted — safe to remove.', 'SD-карта отмонтирована — можно безопасно извлечь.');
        if (sdNoticeTimer) clearTimeout(sdNoticeTimer);
        sdNoticeTimer = setTimeout(() => { sdNotice = ''; renderSdBars(); }, 8000);
        if (fmRoot === 'sd') {
          closeFmModal();
          fmRoot = 'ssd';
          curPath = '/';
          fmSelected.clear();
          exitFmSearch(false);
          if ($('tab-files') && $('tab-files').classList.contains('active')) loadFiles('/');
        }
        if (phSource === 'sd') {
          if ($('ph-lb')) $('ph-lb').classList.add('hidden');
          switchPhotosSource('ssd');
        }
      } else {
        const err = (r && r.error) || 'unmount_failed';
        alert(err === 'import_running'
          ? tr('Import is currently running. The SD card will unmount automatically when import finishes.', 'Сейчас идёт импорт. SD-карта отмонтируется автоматически после его завершения.')
          : `${tr('Could not unmount SD card: ', 'Не удалось отмонтировать SD-карту: ')}${err}`);
      }
    } finally {
      sdBusy = false;
      renderSdBars();
    }
  }

  async function switchFmRoot(nextRoot) {
    if (nextRoot === 'sd' && !sdState.mounted) {
      const ok = await mountSdCard();
      if (!ok) return;
    }
    if (fmInTrash) setFmTrashMode(false, false);
    sdNotice = '';
    fmRoot = nextRoot;
    curPath = '/';
    fmOffset = 0;
    fmSelected.clear();
    fmClip = null;
    exitFmSearch(false);
    renderSdBars();
    loadFiles('/');
  }

  const FM_IMG_EXT = /\.(jpe?g|png|gif|webp|avif|bmp)$/i;
  const FM_VID_EXT = /\.(mp4|m4v|mkv|webm|mov|ogv|3gp|3g2|avi|m?2?ts|mpe?g)$/i;
  const FM_AUD_EXT = /\.(mp3|flac|ogg|oga|opus|m4a|m4b|aac|weba|wav)$/i;
  const FM_PDF_EXT = /\.pdf$/i;
  const FM_TXT_EXT = /\.(txt|md|json|log|conf|cfg|ini|nfo|m3u8?|csv|xml|ya?ml|sh|py|c|h|js|css|html?|svg)$/i;
  const FM_ARC_EXT = /\.(zip|tar|gz|tgz|xz|7z|rar)$/i;

  function fmIcon(e) {
    if (e.type === 'dir') return '📁';
    if (FM_IMG_EXT.test(e.name)) return '🖼';
    if (FM_AUD_EXT.test(e.name)) return '🎵';
    if (FM_VID_EXT.test(e.name)) return '🎬';
    if (FM_PDF_EXT.test(e.name)) return '📕';
    if (FM_ARC_EXT.test(e.name)) return '📦';
    if (FM_TXT_EXT.test(e.name)) return '📝';
    return '📄';
  }
  function fmFmtDate(ts) {
    if (!ts) return '—';
    const d = new Date(ts * 1000);
    const p = (n) => String(n).padStart(2, '0');
    return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`;
  }
  function fmEntryPath(e) { return fmInTrash ? e.id : (e.path || (curPath === '/' ? `/${e.name}` : `${curPath}/${e.name}`)); }
  function updFmTrashBadge() {
    const b = $('fm-trash-btn'); if (!b) return;
    b.textContent = fmTrashCount ? `🗑 ${fmTrashCount}` : '🗑'; b.title = tr('Trash', 'Корзина');
    b.classList.toggle('active-toggle', fmInTrash); b.classList.toggle('hidden', fmRoot === 'sd');
    if ($('fm-trash-msg')) $('fm-trash-msg').textContent = `${tr('Trash', 'Корзина')} · ${fmTrashCount} · ${fmtBytes(fmTrashBytes)}`;
    if ($('fm-trash-empty')) $('fm-trash-empty').disabled = !fmTrashCount;
  }
  async function refreshFmTrash(render) {
    const d = await api('/api/files/trash/list'); if (!d || !d.ok) return;
    fmTrashItems = d.items || []; fmTrashCount = d.count || 0; fmTrashBytes = d.total_bytes || 0;
    updFmTrashBadge(); if (render && fmInTrash) renderFilesTable();
  }
  function setFmTrashMode(on, load = true) {
    fmInTrash = !!on && fmRoot !== 'sd'; fmSelected.clear(); fmLastClickedIdx = -1;
    if (fmInTrash) exitFmSearch(false);
    $('fm-trash-bar')?.classList.toggle('hidden', !fmInTrash);
    document.querySelectorAll('.fm-search-mid,#fm-mkdir,#fm-upload-lbl,#fm-up,.fm-seg').forEach((el) => {
      if (!el.closest('#fm-sd-bar')) el.classList.toggle('hidden', fmInTrash || (fmRoot === 'sd' && /mkdir|upload/.test(el.id)));
    });
    $('fm-hidden')?.closest('label')?.classList.toggle('hidden', fmInTrash);
    updFmTrashBadge(); if (load) fmInTrash ? refreshFmTrash(true) : loadFiles(curPath);
  }
  async function restoreFmTrash(ids) {
    if (!ids.length) return;
    const errs = [], url = '/api/files/trash/restore';
    for (const id of ids) {
      let r = await api(url, { method: 'POST', body: JSON.stringify({ id }) });
      if (r && r.error === 'target_exists' && confirm(tr('Target exists. Restore with a new name?', 'Файл уже существует. Восстановить с новым именем?')))
        r = await api(url, { method: 'POST', body: JSON.stringify({ id, auto_rename: 1 }) });
      if (!r || !r.ok) errs.push((r && r.error) || 'error');
      fmSelected.delete(id);
    }
    if (errs.length) alert(`${tr('Restore failed', 'Ошибка')}: ${errs.join(', ')}`);
    refreshFmTrash(true);
  }
  async function purgeFmTrash(ids) {
    if (!ids.length || !confirm(tr(`Permanently delete ${ids.length} item(s)?`, `Удалить навсегда (${ids.length})?`))) return;
    for (const id of ids) { await api('/api/files/trash/delete', { method: 'POST', body: JSON.stringify({ id }) }); fmSelected.delete(id); }
    refreshFmTrash(true);
  }
  async function emptyFmTrash() {
    if (!fmTrashCount || !confirm(tr(`Permanently delete all ${fmTrashCount} items?`, `Очистить корзину навсегда (${fmTrashCount})?`))) return;
    await api('/api/files/trash/empty', { method: 'POST', body: '{}' }); fmSelected.clear(); refreshFmTrash(true);
  }
  function fmCanPasteInto(dstDir) {
    if (!fmClip || !fmClip.items.length) return false;
    return fmClip.items.every((it) => !(it.type === 'dir' && (dstDir === it.path || dstDir.startsWith(it.path + '/'))));
  }

  function renderFmCrumbs() {
    const box = $('fm-crumb');
    if (!box) return;
    box.textContent = '';
    const rootBtn = document.createElement('button');
    rootBtn.type = 'button'; rootBtn.className = 'fm-crumb-btn'; rootBtn.textContent = fmRoot === 'sd' ? '💾 SD' : '🏠';
    rootBtn.title = '/';
    rootBtn.onclick = () => { exitFmSearch(false); loadFiles('/'); };
    box.appendChild(rootBtn);
    const parts = curPath.split('/').filter(Boolean);
    let acc = '';
    parts.forEach((seg) => {
      acc += `/${seg}`;
      const target = acc;
      const sep = document.createElement('span');
      sep.className = 'fm-crumb-sep'; sep.textContent = '/';
      const b = document.createElement('button');
      b.type = 'button'; b.className = 'fm-crumb-btn'; b.textContent = seg;
      b.onclick = () => { exitFmSearch(false); loadFiles(target); };
      box.append(sep, b);
    });
    if ($('fm-up')) $('fm-up').disabled = (curPath === '/' && !fmInSearch);
  }

  function updateFmCtxBar() {
    const bar = $('fm-ctxbar');
    const pBtn = $('fm-paste');
    const cBtn = $('fm-paste-cancel');
    if (!bar) return;
    const isSd = fmRoot === 'sd';
    const selItems = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e)));
    const selCount = selItems.length;
    const hasClip = !isSd && !fmInTrash && !!(fmClip && fmClip.items.length);

    if (selCount === 0 && !hasClip) {
      bar.classList.add('hidden');
      return;
    }
    bar.classList.remove('hidden');
    $('fm-sel-cnt').textContent = selCount > 0
      ? `${selCount} ${tr('selected', 'выбрано')}`
      : (fmClip.op === 'copy' ? tr('Clipboard (Copy)', 'Буфер (Копировать)') : tr('Clipboard (Cut)', 'Буфер (Вырезать)'));
    $('fm-sel-clr').classList.toggle('hidden', selCount === 0);
    const hideStd = isSd || fmInTrash;
    $('fm-act-rename').classList.toggle('hidden', hideStd || selCount !== 1);
    $('fm-act-move').classList.toggle('hidden', hideStd || selCount === 0);
    $('fm-act-copy').classList.toggle('hidden', hideStd || selCount === 0);
    $('fm-act-cut').classList.toggle('hidden', hideStd || selCount === 0);
    $('fm-act-info').classList.toggle('hidden', fmInTrash || selCount !== 1);
    $('fm-act-dl').classList.toggle('hidden', fmInTrash || !(selCount === 1 && selItems[0].type !== 'dir'));
    $('fm-act-restore').classList.toggle('hidden', !fmInTrash || selCount === 0);
    $('fm-act-del').classList.toggle('hidden', isSd || selCount === 0);
    $('fm-act-del').textContent = fmInTrash ? tr('Delete Permanently', 'Удалить навсегда') : tr('Delete', 'Удалить');

    if (hasClip) {
      const lbl = fmClip.items.length === 1
        ? (fmClip.items[0].name.length > 22 ? `${fmClip.items[0].name.slice(0, 19)}...` : fmClip.items[0].name)
        : `${fmClip.items.length} ${tr('items', 'шт.')}`;
      const verb = fmClip.op === 'copy' ? tr('Paste Copy', 'Вставить копию') : tr('Paste', 'Вставить');
      pBtn.textContent = `📋 ${verb}: ${lbl}`;
      pBtn.disabled = !fmCanPasteInto(curPath) || fmInSearch;
      pBtn.classList.remove('hidden');
      cBtn.classList.remove('hidden');
    } else {
      pBtn.classList.add('hidden');
      cBtn.classList.add('hidden');
    }
    if ($('fm-sel-all')) {
      $('fm-sel-all').checked = fmRendered.length > 0 && selCount === fmRendered.length;
    }
  }

  async function pasteFmInto(dstDir) {
    if (!fmClip || !fmClip.items.length) return;
    if (!fmCanPasteInto(dstDir)) {
      alert(tr('Cannot move/copy a folder into itself.', 'Нельзя перенести/скопировать папку саму в себя.'));
      return;
    }
    const isCopy = fmClip.op === 'copy';
    const summary = fmClip.items.length === 1 ? `"${fmClip.items[0].name}"` : `${fmClip.items.length} ${tr('items', 'объект(ов)')}`;
    const q = isCopy
      ? `${tr('Copy', 'Копировать')} ${summary} ${tr('to', 'в')} ${dstDir}?`
      : `${tr('Move', 'Переместить')} ${summary} ${tr('to', 'в')} ${dstDir}?`;
    if (!confirm(q)) return;

    const endpoint = isCopy ? '/api/files/copy' : '/api/files/move';
    const errs = [];
    for (const it of fmClip.items) {
      const dstPath = dstDir === '/' ? `/${it.name}` : `${dstDir}/${it.name}`;
      if (!isCopy && dstPath === it.path) continue;
      const r = await api(endpoint, { method: 'POST', body: JSON.stringify({ from: it.path, to: dstPath }) });
      if (!r || !r.ok) {
        const msg = (r && r.error) === 'target_exists'
          ? tr('already exists', 'уже существует')
          : ((r && r.error) || 'error');
        errs.push(`${it.name}: ${msg}`);
      }
    }
    if (!isCopy && errs.length === 0) fmClip = null;
    if (isCopy && errs.length === 0) fmClip = null;
    if (errs.length) alert(`${tr('Some items failed', 'Ошибки при операции')}:\n${errs.join('\n')}`);
    fmSelected.clear();
    loadFiles(curPath);
  }

  async function deleteFmItems(items) {
    if (!items.length) return;
    if (fmInTrash) { purgeFmTrash(items.map((x) => x.id)); return; }
    const summary = items.length === 1 ? `"${items[0].name}"` : `${items.length} ${tr('items', 'объект(ов)')}`;
    const hasDir = items.some((x) => x.type === 'dir');
    const warn = hasDir ? tr(' (including folder contents)', ' (включая содержимое папок)') : '';
    if (!confirm(`${tr('Move to Trash', 'Переместить в корзину')}: ${summary}${warn}?`)) return;
    for (const it of items) {
      await api('/api/files/delete', {
        method: 'POST',
        body: JSON.stringify({ path: it.path, recursive: it.type === 'dir' ? 1 : 0 }),
      });
      if (fmClip) {
        fmClip.items = fmClip.items.filter((c) => c.path !== it.path && !c.path.startsWith(it.path + '/'));
        if (!fmClip.items.length) fmClip = null;
      }
      fmSelected.delete(it.path);
    }
    refreshFmTrash(false);
    if (fmInSearch) runFmSearch();
    else loadFiles(curPath);
  }

  async function renameFmItem(it) {
    const nn = prompt(tr('New name:', 'Новое имя:'), it.name);
    if (!nn || nn === it.name || nn.includes('/')) return;
    const parent = it.path.replace(/\/[^/]+$/, '') || '/';
    const to = parent === '/' ? `/${nn}` : `${parent}/${nn}`;
    const r = await api('/api/files/move', { method: 'POST', body: JSON.stringify({ from: it.path, to }) });
    if (!r || !r.ok) {
      alert((r && r.error) === 'target_exists' ? tr('Target already exists.', 'Такое имя уже существует.') : `${tr('Rename failed', 'Ошибка')}: ${(r && r.error) || 'error'}`);
      return;
    }
    fmSelected.clear();
    if (fmInSearch) runFmSearch();
    else loadFiles(curPath);
  }

  function closeFmModal() {
    if (fmActiveVidSave) {
      try { fmActiveVidSave(true, false); } catch (_) {}
      fmActiveVidSave = null;
    }
    const body = $('fm-m-body');
    const media = body && body.querySelector('video, audio');
    if (media) { try { media.pause(); media.src = ''; } catch (_) {} }
    if (body) body.textContent = '';
    $('fm-modal').classList.add('hidden');
    fmEditorPath = null;
    fmPreviewList = [];
    fmPreviewIdx = -1;
  }
  document.addEventListener('visibilitychange', () => {
    if (document.hidden && fmActiveVidSave) { try { fmActiveVidSave(true, true); } catch (_) {} }
  });
  window.addEventListener('pagehide', () => {
    if (fmActiveVidSave) { try { fmActiveVidSave(true, true); } catch (_) {} }
  });

  async function showFmInfo(it) {
    $('fm-m-title').textContent = `${fmIcon(it)} ${it.name}`;
    $('fm-m-sub').textContent = it.path;
    $('fm-m-msg').textContent = '';
    ['fm-m-prev', 'fm-m-next', 'fm-m-save', 'fm-m-open'].forEach((id) => $(id).classList.add('hidden'));
    $('fm-m-dl').classList.toggle('hidden', it.type === 'dir');
    if (it.type !== 'dir') $('fm-m-dl').href = `/api/files/download?path=${encodeURIComponent(it.path)}${fmRootQs('&')}`;
    const body = $('fm-m-body');
    body.textContent = tr('Calculating size & metadata...', 'Подсчёт размера и метаданных...');
    $('fm-modal').classList.remove('hidden');
    const r = await api(`/api/files/stat?path=${encodeURIComponent(it.path)}${fmRootQs('&')}`);
    body.textContent = '';
    const kv = document.createElement('div');
    kv.className = 'kv';
    kv.style.width = '100%';
    if (!r || !r.ok) {
      kv.textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'stat_failed'}`;
    } else {
      const rows = [
        [tr('Path', 'Путь'), r.path, ''],
        [tr('Type', 'Тип'), r.type === 'dir' ? tr('Folder', 'Папка') : tr('File', 'Файл'), ''],
        [tr('Total Size', 'Размер'), `${fmtBytes(r.size)} (${r.size.toLocaleString()} B)${r.truncated ? ' +' : ''}`, 'ok-txt'],
        [tr('Modified', 'Изменён'), fmFmtDate(r.mtime), ''],
        [tr('Permissions', 'Права'), r.mode || '—', ''],
      ];
      if (r.type === 'dir') {
        rows.splice(3, 0, [tr('Contents', 'Содержимое'), `${r.files} ${tr('files', 'файлов')}, ${r.dirs} ${tr('folders', 'папок')}${r.truncated ? ' (partial)' : ''}`, '']);
      }
      fillKv(kv, rows);
    }
    body.appendChild(kv);
  }

  async function openFmPreview(e) {
    const path = fmEntryPath(e);
    const isSd = fmRoot === 'sd';
    if (!isSd && /\.kdbx$/i.test(e.name)) {
      const btn = document.querySelector('#nav button[data-tab="vault"]');
      if (btn) btn.click();
      if ($('vault-path')) $('vault-path').value = path;
      if ($('vault-pass')) $('vault-pass').focus();
      return;
    }
    const rawUrl = `/api/files/raw?path=${encodeURIComponent(path)}${fmRootQs('&')}`;
    const dlUrl = `/api/files/download?path=${encodeURIComponent(path)}${fmRootQs('&')}`;
    const isImg = FM_IMG_EXT.test(e.name);
    const isVid = FM_VID_EXT.test(e.name);
    const isAud = FM_AUD_EXT.test(e.name);
    const isPdf = FM_PDF_EXT.test(e.name);
    const isTxt = FM_TXT_EXT.test(e.name);

    if (!isImg && !isVid && !isAud && !isPdf && !isTxt) {
      window.location = dlUrl;
      return;
    }

    if (isImg) {
      fmPreviewList = fmRendered.filter((x) => x.type !== 'dir' && FM_IMG_EXT.test(x.name));
      fmPreviewIdx = fmPreviewList.findIndex((x) => fmEntryPath(x) === path);
    } else {
      fmPreviewList = [];
      fmPreviewIdx = -1;
    }

    $('fm-m-title').textContent = `${fmIcon(e)} ${e.name}`;
    $('fm-m-sub').textContent = `${path} · ${fmtBytes(e.size)} · ${fmFmtDate(e.mtime)}`;
    $('fm-m-msg').textContent = '';
    $('fm-m-prev').classList.toggle('hidden', fmPreviewList.length <= 1);
    $('fm-m-next').classList.toggle('hidden', fmPreviewList.length <= 1);
    $('fm-m-save').classList.add('hidden');
    $('fm-m-open').classList.toggle('hidden', !isPdf);
    if (isPdf) $('fm-m-open').href = rawUrl;
    $('fm-m-dl').classList.remove('hidden');
    $('fm-m-dl').href = dlUrl;
    fmEditorPath = null;

    const body = $('fm-m-body');
    body.textContent = '';
    $('fm-modal').classList.remove('hidden');

    if (isImg) {
      const img = document.createElement('img');
      img.src = rawUrl;
      img.alt = e.name;
      body.appendChild(img);
    } else if (isVid) {
      if (fmActiveVidSave) { try { fmActiveVidSave(true, false); } catch (_) {} fmActiveVidSave = null; }
      const v = document.createElement('video');
      v.controls = true; v.autoplay = true; v.playsInline = true; v.preload = 'metadata';
      const vPath = String(e.path || '').replace(/^\/+/, '');
      let vPendingSeek = null;
      let vLastSave = 0;
      let vMetaReady = false;
      const fmtVidT = (s) => {
        s = Math.max(0, Math.floor(s || 0));
        const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
        return h > 0 ? `${h}:${String(m).padStart(2, '0')}:${String(sec).padStart(2, '0')}` : `${m}:${String(sec).padStart(2, '0')}`;
      };
      const saveVidPos = (immediate, useKeepalive, forceZero) => {
        if (isSd || !vPath || (!forceZero && vPendingSeek !== null)) return;
        const now = Date.now();
        if (!immediate && now - vLastSave < 5000) return;
        const cur = forceZero ? 0 : (isFinite(v.currentTime) ? v.currentTime : 0);
        const dur = isFinite(v.duration) && v.duration > 0 ? v.duration : 0;
        if (!forceZero && !vMetaReady && cur <= 0) return;
        const pos = (dur > 60 && cur >= dur - 5) ? 0 : Math.round(cur * 100) / 100;
        vLastSave = now;
        try {
          const map = JSON.parse(localStorage.getItem('korra_vid_pos') || '{}');
          if (pos > 0.5) map[vPath] = { pos, dur: Math.round(dur * 100) / 100 };
          else delete map[vPath];
          localStorage.setItem('korra_vid_pos', JSON.stringify(map));
        } catch (_) {}
        const bodyStr = JSON.stringify({ path: vPath, pos, dur: Math.round(dur * 100) / 100 });
        if (useKeepalive) {
          try { fetch('/api/files/video-state', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: bodyStr, keepalive: true }).catch(() => {}); } catch (_) {}
        } else {
          api('/api/files/video-state', { method: 'POST', body: bodyStr }).catch(() => {});
        }
      };
      fmActiveVidSave = (imm, ka) => saveVidPos(imm, ka, false);

      const applyPendingSeek = () => {
        if (vPendingSeek === null || !vMetaReady) return;
        const dur = isFinite(v.duration) && v.duration > 0 ? v.duration : 0;
        const target = dur > 5 ? Math.min(vPendingSeek, dur - 2) : vPendingSeek;
        vPendingSeek = null;
        if (target > 3) {
          try { v.currentTime = target; } catch (_) {}
          const msgEl = $('fm-m-msg');
          msgEl.textContent = `${tr('Resumed at', 'Продолжено с')} ${fmtVidT(target)} `;
          const rst = document.createElement('button');
          rst.type = 'button';
          rst.className = 'btn ghost sm';
          rst.style.marginLeft = '6px';
          rst.textContent = tr('↺ From start', '↺ Сначала');
          rst.onclick = () => {
            v.currentTime = 0;
            saveVidPos(true, false, true);
            msgEl.textContent = '';
          };
          msgEl.appendChild(rst);
        }
      };
      v.addEventListener('loadedmetadata', () => { vMetaReady = true; applyPendingSeek(); });
      v.addEventListener('timeupdate', () => { if (!v.paused) saveVidPos(false, false, false); });
      v.addEventListener('pause', () => saveVidPos(true, false, false));
      v.addEventListener('seeked', () => saveVidPos(true, false, false));
      v.addEventListener('ended', () => saveVidPos(true, false, true));
      v.onerror = () => {
        fmActiveVidSave = null;
        body.innerHTML = `<div class="muted">${tr('Browser cannot play this video container or codec directly. Use Download or an external player (VLC/mpv).', 'Браузер не поддерживает контейнер или кодек этого видео. Нажмите Скачать или откройте через VLC/mpv.')}</div>`;
      };
      v.src = rawUrl;
      body.appendChild(v);

      if (!isSd) api(`/api/files/video-state?path=${encodeURIComponent(vPath)}`).then((st) => {
        let savedPos = (st && st.ok && Number(st.pos) > 3) ? Number(st.pos) : 0;
        if (!savedPos) {
          try {
            const map = JSON.parse(localStorage.getItem('korra_vid_pos') || '{}');
            if (map[vPath] && Number(map[vPath].pos) > 3) savedPos = Number(map[vPath].pos);
          } catch (_) {}
        }
        if (savedPos > 3 && body.contains(v)) {
          vPendingSeek = savedPos;
          applyPendingSeek();
        }
      }).catch(() => {});
    } else if (isAud) {
      const a = document.createElement('audio');
      a.controls = true; a.autoplay = true; a.preload = 'metadata';
      a.src = rawUrl;
      body.appendChild(a);
    } else if (isPdf) {
      const fr = document.createElement('iframe');
      fr.src = rawUrl;
      body.appendChild(fr);
    } else if (isTxt) {
      if (e.size > 524288) {
        body.innerHTML = `<div class="muted">${tr('File exceeds 512 KiB editor limit. Use Download.', 'Файл больше 512 KiB (лимит редактора). Используйте Скачать.')}</div>`;
        return;
      }
      body.textContent = tr('Loading file...', 'Загрузка файла...');
      try {
        const resp = await fetch(rawUrl);
        const text = await resp.text();
        body.textContent = '';
        const ta = document.createElement('textarea');
        ta.id = 'fm-editor-ta';
        ta.className = 'fm-editor';
        ta.value = text;
        ta.spellcheck = false;
        if (isSd) {
          ta.readOnly = true;
          fmEditorPath = null;
          $('fm-m-msg').textContent = tr('Read-only (SD card)', 'Только чтение (SD-карта)');
        } else {
          fmEditorPath = path;
          $('fm-m-save').classList.remove('hidden');
        }
        body.appendChild(ta);
      } catch (_) {
        body.textContent = tr('Failed to load file.', 'Не удалось загрузить файл.');
      }
    }
  }

  async function saveFmEditor() {
    if (!fmEditorPath || !$('fm-editor-ta')) return;
    $('fm-m-msg').textContent = tr('Saving...', 'Сохранение...');
    const r = await api(`/api/files/write?path=${encodeURIComponent(fmEditorPath)}`, {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain; charset=utf-8' },
      body: $('fm-editor-ta').value,
    });
    if (r && r.ok) {
      $('fm-m-msg').textContent = `${tr('Saved', 'Сохранено')} (${fmtBytes(r.bytes)}).`;
      if (fmInSearch) runFmSearch(); else loadFiles(curPath);
    } else {
      $('fm-m-msg').textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'save_failed'}`;
    }
  }

  function stepFmPreview(delta) {
    if (fmPreviewList.length <= 1 || fmPreviewIdx < 0) return;
    const next = (fmPreviewIdx + delta + fmPreviewList.length) % fmPreviewList.length;
    openFmPreview(fmPreviewList[next]);
  }

  function syncFmSelectionDom() {
    const container = fmView === 'list' ? $('fm-body') : $('fm-grid');
    container.querySelectorAll('[data-fm-path]').forEach((el) => {
      const sel = fmSelected.has(el.dataset.fmPath);
      el.classList.toggle('fm-row-sel', sel);
      const c = el.querySelector('input[type="checkbox"]');
      if (c) c.checked = sel;
    });
    updateFmCtxBar();
  }

  function toggleFmSelect(idx, checked, shiftKey) {
    if (shiftKey && fmLastClickedIdx >= 0 && fmLastClickedIdx < fmRendered.length) {
      const a = Math.min(fmLastClickedIdx, idx), b = Math.max(fmLastClickedIdx, idx);
      for (let i = a; i <= b; i++) {
        const p = fmEntryPath(fmRendered[i]);
        if (checked) fmSelected.add(p); else fmSelected.delete(p);
      }
    } else {
      const p = fmEntryPath(fmRendered[idx]);
      if (checked) fmSelected.add(p); else fmSelected.delete(p);
    }
    fmLastClickedIdx = idx;
    syncFmSelectionDom();
  }

  function renderFilesTable() {
    if (fmInTrash) {
      const box = $('fm-crumb');
      if (box) box.innerHTML = `<span class="fm-crumb-btn">🗑 ${tr('Trash', 'Корзина')}</span>`;
      $('fm-table-wrap').classList.remove('hidden'); $('fm-grid').classList.add('hidden');
      fmRendered = fmTrashItems.slice(); updateFmCtxBar();
      if ($('fm-pager')) $('fm-pager').textContent = '';
      const tb = $('fm-body'); tb.textContent = '';
      if (!fmRendered.length) { tb.innerHTML = `<tr><td colspan="5" class="muted" style="text-align:center;padding:18px">${tr('Trash is empty', 'Корзина пуста')}</td></tr>`; return; }
      const frag = document.createDocumentFragment();
      const mk = (t, c, txt) => { const x = document.createElement(t); if (c) x.className = c; if (txt != null) x.textContent = txt; return x; };
      fmRendered.forEach((e, idx) => {
        const r = mk('tr', fmSelected.has(e.id) ? 'fm-row-sel' : ''); r.dataset.fmPath = e.id;
        const c = mk('td'), chk = mk('input'); chk.type = 'checkbox'; chk.checked = fmSelected.has(e.id);
        chk.onclick = (ev) => { ev.stopPropagation(); toggleFmSelect(idx, chk.checked, ev.shiftKey); }; c.appendChild(chk);
        const n = mk('td'); n.append(mk('div', '', `${fmIcon(e)} ${e.name}`), mk('div', 't-sub', e.path));
        const s = mk('td', 'muted', `${fmtBytes(e.size || 0)}${e.partial ? '+' : ''}`);
        const m = mk('td', 'muted', fmFmtDate(e.deleted_at)); m.style.fontSize = '12px';
        const a = mk('td'), ac = mk('div', 'fm-row-acts'); a.style.whiteSpace = 'nowrap';
        const rb = mk('button', 'btn ghost sm', '↩'); rb.type = 'button'; rb.title = tr('Restore', 'Восстановить'); rb.onclick = () => restoreFmTrash([e.id]);
        const db = mk('button', 'btn ghost sm', '×'); db.type = 'button'; db.title = tr('Delete Permanently', 'Удалить навсегда'); db.onclick = () => purgeFmTrash([e.id]);
        ac.append(rb, db); a.appendChild(ac); r.append(c, n, s, m, a); frag.appendChild(r);
      });
      tb.appendChild(frag); return;
    }
    renderFmCrumbs();
    $('fm-view-list').classList.toggle('active-toggle', fmView === 'list');
    $('fm-view-grid').classList.toggle('active-toggle', fmView === 'grid');
    $('fm-table-wrap').classList.toggle('hidden', fmView !== 'list');
    $('fm-grid').classList.toggle('hidden', fmView !== 'grid');

    document.querySelectorAll('[data-sort-arr]').forEach((sp) => {
      sp.textContent = sp.dataset.sortArr === fmSortKey ? (fmSortDir === 'asc' ? '▲' : '▼') : '';
    });

    const entries = fmInSearch
      ? fmLastEntries.filter((e) => showHiddenFiles || !e.name.startsWith('.'))
      : fmLastEntries.slice();
    if (fmInSearch) {
      const dirMul = fmSortDir === 'asc' ? 1 : -1;
      entries.sort((a, b) => {
        if (a.type !== b.type) return a.type === 'dir' ? -1 : 1;
        if (fmSortKey === 'size') return ((a.size || 0) - (b.size || 0)) * dirMul;
        if (fmSortKey === 'mtime') return ((a.mtime || 0) - (b.mtime || 0)) * dirMul;
        return a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' }) * dirMul;
      });
    }
    fmRendered = entries;
    updateFmCtxBar();
    renderFmPager();

    const clipCutSet = new Set((fmClip && fmClip.op === 'cut') ? fmClip.items.map((x) => x.path) : []);

    if (fmView === 'list') {
      const tb = $('fm-body');
      tb.textContent = '';
      if (!entries.length) {
        tb.innerHTML = `<tr><td colspan="5" class="muted" style="text-align:center;padding:18px">${tr('Empty folder', 'Папка пуста')}</td></tr>`;
        return;
      }
      const frag = document.createDocumentFragment();
      entries.forEach((e, idx) => {
        const trEl = document.createElement('tr');
        const full = fmEntryPath(e);
        trEl.dataset.fmPath = full;
        const isSel = fmSelected.has(full);
        const isCut = clipCutSet.has(full);
        if (isSel) trEl.classList.add('fm-row-sel');
        if (isCut) trEl.classList.add('fm-row-cut');

        const tdC = document.createElement('td');
        const chk = document.createElement('input');
        chk.type = 'checkbox'; chk.checked = isSel;
        chk.onclick = (ev) => { ev.stopPropagation(); toggleFmSelect(idx, chk.checked, ev.shiftKey); };
        tdC.appendChild(chk);

        const tdN = document.createElement('td');
        const a = document.createElement('a');
        a.style.cursor = 'pointer';
        a.textContent = `${fmIcon(e)} ${e.name}`;
        a.onclick = () => {
          if (e.type === 'dir') { exitFmSearch(false); loadFiles(full); }
          else openFmPreview(e);
        };
        tdN.appendChild(a);
        if (fmInSearch && e.dir) {
          const sub = document.createElement('div');
          sub.className = 't-sub';
          sub.textContent = e.dir;
          tdN.appendChild(sub);
        }

        const tdS = document.createElement('td');
        tdS.className = 'muted';
        tdS.textContent = e.type === 'dir' ? '—' : fmtBytes(e.size);

        const tdM = document.createElement('td');
        tdM.className = 'muted';
        tdM.style.fontSize = '12px';
        tdM.textContent = fmFmtDate(e.mtime);

        const tdA = document.createElement('td');
        tdA.style.whiteSpace = 'nowrap';
        const acts = document.createElement('div');
        acts.className = 'fm-row-acts';

        const infoBtn = document.createElement('button');
        infoBtn.type = 'button'; infoBtn.className = 'btn ghost sm'; infoBtn.textContent = 'ℹ';
        infoBtn.title = tr('Info / Folder size', 'Инфо / Размер папки');
        infoBtn.onclick = () => showFmInfo({ path: full, name: e.name, type: e.type });

        if (fmRoot === 'sd') {
          acts.append(infoBtn);
          if (e.type !== 'dir') {
            const dlBtn = document.createElement('a');
            dlBtn.className = 'btn ghost sm';
            dlBtn.textContent = '↓';
            dlBtn.title = tr('Download', 'Скачать');
            dlBtn.href = `/api/files/download?path=${encodeURIComponent(full)}&root=sd`;
            acts.append(dlBtn);
          }
        } else {
          const moveBtn = document.createElement('button');
          moveBtn.type = 'button'; moveBtn.className = 'btn ghost sm'; moveBtn.textContent = '📁';
          moveBtn.title = tr('Move to folder', 'Переместить в папку');
          moveBtn.onclick = () => openFmMoveModal([{ path: full, name: e.name, type: e.type }]);

          const cutBtn = document.createElement('button');
          cutBtn.type = 'button';
          cutBtn.className = 'btn ghost sm' + (isCut ? ' active-toggle' : '');
          cutBtn.textContent = '✂';
          cutBtn.title = isCut ? tr('Cancel cut', 'Отменить вырезание') : tr('Cut', 'Вырезать');
          cutBtn.onclick = () => {
            fmClip = isCut ? null : { op: 'cut', items: [{ path: full, name: e.name, type: e.type }] };
            renderFilesTable();
          };

          const del = document.createElement('button');
          del.type = 'button'; del.className = 'btn ghost sm'; del.textContent = '×';
          del.title = tr('Delete', 'Удалить');
          del.onclick = () => deleteFmItems([{ path: full, name: e.name, type: e.type }]);

          acts.append(infoBtn, moveBtn, cutBtn, del);
        }
        tdA.appendChild(acts);
        trEl.append(tdC, tdN, tdS, tdM, tdA);
        frag.appendChild(trEl);
      });
      tb.appendChild(frag);
    } else {
      const grid = $('fm-grid');
      grid.textContent = '';
      if (!entries.length) {
        grid.innerHTML = `<div class="muted" style="padding:18px">${tr('Empty folder', 'Папка пуста')}</div>`;
        return;
      }
      const frag = document.createDocumentFragment();
      entries.forEach((e, idx) => {
        const full = fmEntryPath(e);
        const isSel = fmSelected.has(full);
        const isCut = clipCutSet.has(full);
        const card = document.createElement('div');
        card.dataset.fmPath = full;
        card.className = 'fm-card' + (isSel ? ' fm-row-sel' : '') + (isCut ? ' fm-row-cut' : '');
        card.onclick = () => {
          if (e.type === 'dir') { exitFmSearch(false); loadFiles(full); }
          else openFmPreview(e);
        };

        const chk = document.createElement('input');
        chk.type = 'checkbox'; chk.className = 'fm-card-chk'; chk.checked = isSel;
        chk.onclick = (ev) => { ev.stopPropagation(); toggleFmSelect(idx, chk.checked, ev.shiftKey); };

        const thumb = document.createElement('div');
        thumb.className = 'fm-card-thumb';
        if (e.type !== 'dir' && FM_IMG_EXT.test(e.name)) {
          const img = document.createElement('img');
          img.loading = 'lazy';
          img.decoding = 'async';
          img.alt = '';
          img.src = `/api/files/thumb?path=${encodeURIComponent(full)}${fmRootQs('&')}`;
          img.onerror = () => { img.remove(); thumb.textContent = fmIcon(e); };
          thumb.appendChild(img);
        } else {
          thumb.textContent = fmIcon(e);
        }

        const nm = document.createElement('div');
        nm.className = 'fm-card-name'; nm.textContent = e.name; nm.title = full;
        const mt = document.createElement('div');
        mt.className = 'fm-card-meta';
        mt.innerHTML = `<span>${e.type === 'dir' ? tr('Folder', 'Папка') : fmtBytes(e.size)}</span>`;
        card.append(chk, thumb, nm, mt);
        frag.appendChild(card);
      });
      grid.appendChild(frag);
    }
  }

  function exitFmSearch(reload) {
    fmInSearch = false;
    if ($('fm-search')) $('fm-search').value = '';
    if ($('fm-type')) $('fm-type').value = 'all';
    if ($('fm-search-clr')) $('fm-search-clr').classList.add('hidden');
    if ($('fm-search-banner')) $('fm-search-banner').classList.add('hidden');
    if (reload) loadFiles(curPath);
  }

  async function runFmSearch() {
    const q = ($('fm-search').value || '').trim();
    const ftype = ($('fm-type') && $('fm-type').value) || 'all';
    const rec = $('fm-rec') && $('fm-rec').checked ? 1 : 0;
    $('fm-search-clr').classList.toggle('hidden', !q && ftype === 'all');
    if (!q && ftype === 'all') {
      if (fmInSearch) { fmInSearch = false; $('fm-search-banner').classList.add('hidden'); loadFiles(curPath); }
      return;
    }
    fmInSearch = true;
    fmSelected.clear();
    $('fm-search-banner').classList.remove('hidden');
    $('fm-search-msg').textContent = tr('Searching...', 'Поиск...');
    const d = await api(`/api/files/search?path=${encodeURIComponent(curPath)}&q=${encodeURIComponent(q)}&type=${encodeURIComponent(ftype)}&hidden=${showHiddenFiles ? 1 : 0}&recursive=${rec}&limit=200${fmRootQs('&')}`);
    if (!d || !d.ok) {
      if (d && d.error === 'sd_not_mounted' && fmRoot === 'sd') refreshSdStatus();
      return;
    }
    fmLastEntries = d.entries || [];
    $('fm-search-msg').textContent = `${tr('Found', 'Найдено')}: ${d.total || 0}${d.truncated ? '+' : ''} ${tr('in', 'в')} ${curPath}`;
    renderFilesTable();
  }

  function renderFmPager() {
    const pager = $('fm-pager');
    if (!pager) return;
    pager.textContent = '';
    if (fmInSearch || fmTotal <= FM_PAGE_SIZE) return;
    const pages = Math.max(1, Math.ceil(fmTotal / FM_PAGE_SIZE));
    const page = Math.floor(fmOffset / FM_PAGE_SIZE) + 1;
    const start = Math.max(1, page - 2);
    const end = Math.min(pages, page === 1 ? 6 : page + 2);
    const addBtn = (label, target, active, title) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = active ? 'btn sm primary' : 'btn sm';
      b.style.minWidth = '34px';
      b.textContent = label;
      if (title) b.title = title;
      if (active) b.setAttribute('aria-current', 'page');
      else b.onclick = () => { loadFiles(curPath, (target - 1) * FM_PAGE_SIZE); window.scrollTo(0, 0); };
      pager.appendChild(b);
    };
    if (page > 1) {
      addBtn('«', 1, false, tr('First page', 'Первая страница'));
      addBtn('‹', page - 1, false, tr('Prev', 'Назад'));
    }
    for (let p = start; p <= end; p++) addBtn(String(p), p, p === page);
    if (page < pages) {
      addBtn('›', page + 1, false, tr('Next', 'Вперёд'));
      addBtn('»', pages, false, tr('Last page', 'Последняя страница'));
    }
  }

  let fmLoadSeq = 0;
  async function loadFiles(path, offset) {
    if (curPath) fmScrollMap[curPath] = window.scrollY;
    const nextPath = path || '/';
    const samePath = nextPath === curPath;
    let nextOff = typeof offset === 'number' ? Math.max(0, offset) : (samePath ? fmOffset : 0);
    const mySeq = ++fmLoadSeq;
    const sig = abortableSignal('files-list');
    const fetchPage = (off) => api(`/api/files/list?path=${encodeURIComponent(nextPath)}&offset=${off}&limit=${FM_PAGE_SIZE}&sort=${encodeURIComponent(fmSortKey)}&dir=${encodeURIComponent(fmSortDir)}&hidden=${showHiddenFiles ? 1 : 0}${fmRootQs('&')}`, { signal: sig });
    let d;
    try { d = await fetchPage(nextOff); } catch (e) { if (e && e.name === 'AbortError') return; throw e; }
    if (mySeq !== fmLoadSeq) return;
    if (!d || !d.ok) {
      if (d && d.error === 'sd_not_mounted' && fmRoot === 'sd') refreshSdStatus();
      return;
    }
    let tot = d.total || 0;
    if (nextOff > 0 && nextOff >= tot) {
      nextOff = Math.max(0, Math.floor((Math.max(1, tot) - 1) / FM_PAGE_SIZE) * FM_PAGE_SIZE);
      try { d = await fetchPage(nextOff); } catch (e) { if (e && e.name === 'AbortError') return; throw e; }
      if (mySeq !== fmLoadSeq || !d || !d.ok) return;
      tot = d.total || 0;
    }
    curPath = nextPath;
    fmOffset = nextOff;
    fmTotal = tot;
    fmSelected.clear();
    fmLastClickedIdx = -1;
    fmLastEntries = ((d && d.entries) || []).map((e) => ({ ...e, path: nextPath === '/' ? `/${e.name}` : `${nextPath}/${e.name}` }));
    renderFilesTable();
    const savedY = (samePath || typeof offset === 'number') ? 0 : (fmScrollMap[nextPath] || 0);
    if (savedY > 0) requestAnimationFrame(() => window.scrollTo(0, savedY));
  }

  async function uploadFmFiles(fileList) {
    const files = Array.from(fileList || []);
    if (!files.length) return;
    $('fm-prog-wrap').classList.remove('hidden');
    for (let i = 0; i < files.length; i++) {
      const f = files[i];
      const full = curPath === '/' ? `/${f.name}` : `${curPath}/${f.name}`;
      $('fm-prog-lbl').textContent = `${tr('Uploading', 'Загрузка')} (${i + 1}/${files.length}): ${f.name}`;
      $('fm-prog-fill').style.width = '0%';
      await new Promise((resolve) => {
        const xhr = new XMLHttpRequest();
        xhr.upload.onprogress = (e) => {
          if (e.lengthComputable) $('fm-prog-fill').style.width = `${Math.round((e.loaded / e.total) * 100)}%`;
        };
        xhr.onload = () => resolve();
        xhr.onerror = () => resolve();
        xhr.open('POST', `/api/files/upload?path=${encodeURIComponent(full)}`);
        xhr.send(f);
      });
    }
    $('fm-prog-wrap').classList.add('hidden');
    $('fm-upload').value = '';
    loadFiles(curPath);
  }

  // Navigation & controls
  document.querySelectorAll('#nav button').forEach((btn) => {
    btn.onclick = () => {
      document.querySelectorAll('#nav button').forEach((b) => b.classList.remove('active'));
      document.querySelectorAll('.tab').forEach((t) => t.classList.remove('active'));
      btn.classList.add('active');
      const tab = btn.dataset.tab;
      $(`tab-${tab}`).classList.add('active');
      const pt = $('page-title');
      pt.dataset.i18n = btn.dataset.i18n || '';
      pt._en = btn._en !== undefined ? btn._en : btn.textContent;
      pt.textContent = btn.textContent;
      if (tab === 'dashboard' && lastOverviewHw) refreshResources(lastOverviewHw);
      if (tab === 'files') { refreshSdStatus(); refreshFmTrash(fmInTrash); if (!fmInTrash) loadFiles(curPath); }
      if (tab === 'sync') {
        refreshSyncStatus(true); refreshSyncLogs();
        startSyncAuto();
      } else {
        stopSyncAuto();
      }
      if (tab === 'cloud') {
        refreshCloudStatus();
      } else {
        stopCloudAuto();
      }
      if (tab === 'vault') {
        refreshVaultList();
        renderVaultDavInfo();
        const activeVSub = document.querySelector('#vault-subtabs .subtab.active');
        if (activeVSub && activeVSub.dataset.vaultTab === 'gen') runVaultGen();
      }
      if (tab === 'storage') { if (lastStorageVol) renderStorageVol(lastStorageVol); refreshStorage(); refreshFsck(); refreshDiskUsage(false); }
      else { duStopPoll(); }
      if (tab === 'network') {
        refreshNetwork();
        const activeNet = document.querySelector('#net-subtabs .subtab.active');
        if (activeNet && activeNet.dataset.netTab === 'remote') refreshRemoteAll();
      }
      if (tab === 'import') refreshImport(true); else stopImportPoll();
      if (tab === 'slsk') {
        refreshSlsk(); refreshSlskTransfers(); refreshSlskWishlist(); refreshSlskChat();
        startSlskAuto();
      } else {
        stopSlskAuto();
      }
      if (tab === 'debrid') {
        refreshDebridStatus(true); refreshDebridTasks();
        startDebridAuto();
      } else {
        stopDebridAuto();
      }
      if (tab === 'music') {
        refreshMusicStatus();
        if (musicTab === 'folders') loadMusicFolders(0);
        else if (musicTab === 'tracks') loadMusicTracks(0);
      }
      if (tab === 'audiobooks') loadAudiobooks();
      if (tab === 'books') { refreshBooksStatus(); loadBooks(0); }
      if (tab === 'photos') { initPhotosTab(); }
      if (tab === 'video') { initVideoTab(); } else { stopVideoPlayback(false); }
      if (tab === 'knowledge') { initKnowledgeTab(); } else { stopKnowledgeDlPoll(); cleanupKnowledgeMedia(); }
      if (tab === 'system') {
        if (lastOverviewHw) { renderBatProtect(lastOverviewHw); refreshResources(lastOverviewHw); }
        const activeSys = document.querySelector('#sys-subtabs .subtab.active');
        const k = (activeSys && activeSys.dataset.sysTab) || 'general';
        if (k === 'general') { refreshServices(); refreshTime(); }
        else if (k === 'memory') refreshMemory();
        else if (k === 'services') { refreshSsh(); refreshSmb(); refreshWebdav(); }
        else if (k === 'security') { refreshTls(); refreshFirewall(); refreshAppPasswords(); }
        else if (k === 'telegram') { refreshTelegram(); refresh2fa(); }
        else if (k === 'logs') { refreshSystemLogs(true); if ($('sys-logs-auto') && $('sys-logs-auto').checked) startSysLogsAuto(); }
      } else {
        stopSysLogsAuto();
      }
    };
  });

  let lastStorageVol = null;
  let lastStorageInfo = null;
  const tr = (en, ru) => (lang === 'ru' ? ru : en);
  function fillKv(el, rows) {
    el.textContent = '';
    rows.forEach(([k, v, cls]) => {
      const r = document.createElement('div'); r.className = 'kv-row';
      const dk = document.createElement('span'); dk.className = 'kv-k'; dk.textContent = k;
      const dv = document.createElement('span'); dv.className = 'kv-v' + (cls ? ' ' + cls : ''); dv.textContent = v;
      r.append(dk, dv); el.appendChild(r);
    });
  }
  function renderStorageVol(st) {
    if (!st) return;
    lastStorageVol = st;
    const pct = st.total_bytes ? ((st.used_bytes / st.total_bytes) * 100) : 0;
    const info = lastStorageInfo || {};
    $('st-vol-head').textContent = st.mounted
      ? `${fmtBytes(st.free_bytes)} ${tr('free of', 'свободно из')} ${fmtBytes(st.total_bytes)}`
      : tr('Not mounted', 'Не смонтирован');
    $('st-vol-bar').style.width = `${Math.min(100, Math.round(pct))}%`;
    fillKv($('storage-detail'), [
      [tr('Status', 'Статус'), st.mounted ? tr('Mounted (/mnt/data)', 'Подключён (/mnt/data)') : tr('Unmounted', 'Отключён'), st.mounted ? 'ok-txt' : 'err-txt'],
      [tr('Filesystem', 'Файловая система'), (info.data_fstype || 'ext4').toUpperCase(), ''],
      [tr('Used / Total', 'Занято / Всего'), `${fmtBytes(st.used_bytes)} / ${fmtBytes(st.total_bytes)} (${pct.toFixed(1)}%)`, ''],
      [tr('Available', 'Доступно'), fmtBytes(st.free_bytes), ''],
      [tr('Last successful TRIM','Последний успешный TRIM'),info.last_trim ? new Date(info.last_trim*1000).toLocaleString() : '—'],
      ['TRIM / Discard', info.trim_supported ? tr('Supported', 'Поддерживается') : (info.trim_supported === false ? tr('Not supported', 'Не поддерживается') : tr('Checking...', 'Проверка...')), info.trim_supported ? 'ok-txt' : ''],
    ]);
  }
  async function refreshStorage() {
    try {
      const info = await api('/api/storage/info');
      lastStorageInfo = info;
      if (lastStorageVol) renderStorageVol(lastStorageVol);
      const sm = info.smart || {};
      const badge = $('st-smart-badge');
      badge.textContent = sm.health === 'PASSED' ? tr('HEALTHY (PASSED)', 'ИСПРАВЕН (PASSED)') : (sm.health || 'UNKNOWN');
      badge.className = 'big ' + (sm.health === 'PASSED' ? 'ok-txt' : (sm.health === 'FAILED' ? 'err-txt' : ''));
      const poh = sm.power_on_hours != null ? `${sm.power_on_hours} ${tr('h', 'ч')} (${Math.floor(sm.power_on_hours / 24)} ${tr('d', 'д')})` : 'n/a';
      const hist = info.history || [], end = hist.at(-1);
      const day = end && hist.find(v => end[0]-v[0] >= 86400-900 && end[0]-v[0] <= 86400+900);
      fillKv($('smart-detail'), [
        [tr('Written in 24 h · hourly samples','Записано за сутки · почасовые замеры'), day && end[3]>=day[3] ? fmtBytes((end[3]-day[3])*512) : '—'],
        [tr('Overall Health', 'Общее состояние'), sm.health || 'unknown', sm.health === 'PASSED' ? 'ok-txt' : 'err-txt'],
        [tr('SSD Temperature', 'Температура SSD'), sm.temp_c != null ? `${sm.temp_c} °C` : 'n/a', ''],
        [tr('SSD Health Remaining', 'Остаток ресурса SSD'), sm.wear_level_pct != null ? `${sm.wear_level_pct}%` : 'n/a', ''],
        [tr('Power-On Time', 'Наработка'), poh, ''],
        [tr('Reallocated Sectors', 'Переназначенные сектора'), sm.reallocated_sectors != null ? String(sm.reallocated_sectors) : 'n/a', sm.reallocated_sectors === 0 ? 'ok-txt' : ''],
      ]);
      const roles = {
        sda: tr('User Data (UserV)', 'Данные пользователя (UserV)'),
        sdb: tr('Config (HiddenV1)', 'Конфигурация (HiddenV1)'),
        sdc: tr('Boot (HiddenV2)', 'Загрузка (HiddenV2)'),
        sdd: tr('Firmware A/B (HiddenV3)', 'Прошивка A/B (HiddenV3)'),
      };
      const tb = $('st-disks-body');
      tb.textContent = '';
      (info.disks || []).forEach((d) => {
        const trEl = document.createElement('tr');
        [ `/dev/${d.name}`, roles[d.name] || tr('External / Media', 'Внешний носитель'), d.model || '—', fmtBytes(d.bytes || 0), Number(d.sectors || 0).toLocaleString() ].forEach((val) => {
          const td = document.createElement('td'); td.textContent = val; trEl.appendChild(td);
        });
        tb.appendChild(trEl);
      });
    } catch (_) {}
    refreshDiskUsage(false);
  }

  /* ---- Baobab-style Disk Usage Analyzer (Sunburst + Treemap) ---- */
  let duData = null;
  let duPath = [];       /* array of child names from root */
  let duMode = 'sunburst';
  let duPollTimer = null;
  const DU_HUES = [355, 217, 152, 38, 272, 192, 14, 174, 326, 92, 240, 26];

  function duStopPoll() {
    if (duPollTimer) { clearTimeout(duPollTimer); duPollTimer = null; }
  }

  function duColor(hue, depth) {
    const light = document.documentElement.dataset.theme === 'light';
    const sat = Math.max(46, 74 - depth * 6);
    const lum = light ? Math.min(62, 44 + depth * 5) : Math.min(60, 48 + depth * 3.5);
    return `hsl(${hue}, ${sat}%, ${lum}%)`;
  }

  function duFmtAge(ts) {
    if (!ts) return tr('never', 'не сканировалось');
    const sec = Math.max(0, Math.floor(Date.now() / 1000) - ts);
    if (sec < 60) return tr('just now', 'только что');
    if (sec < 3600) return `${Math.floor(sec / 60)}${tr('m ago', ' мин назад')}`;
    if (sec < 86400) return `${Math.floor(sec / 3600)}${tr('h ago', ' ч назад')}`;
    return `${Math.floor(sec / 86400)}${tr('d ago', ' дн назад')}`;
  }

  function duCurrentNode() {
    if (!duData || !duData.tree) return null;
    let cur = duData.tree;
    const validPath = [];
    for (const seg of duPath) {
      const next = (cur.c || []).find((x) => x.n === seg);
      if (!next) break;
      cur = next;
      validPath.push(seg);
    }
    duPath = validPath;
    return cur;
  }

  function duUpdateStatusPill() {
    const pill = $('du-status-pill');
    const btn = $('btn-du-rescan');
    if (!pill || !duData) return;
    if (duData.scanning) {
      pill.textContent = tr('Scanning SSD…', 'Сканирование SSD…');
      pill.className = 'pill mono warn-txt';
      if (btn) btn.disabled = true;
    } else {
      if (btn) btn.disabled = false;
      const age = duFmtAge(duData.scanned_at);
      const ms = duData.scan_ms ? ` · ${(duData.scan_ms / 1000).toFixed(1)}s` : '';
      if (duData.reason === 'battery_hold') {
        pill.textContent = `${tr('Battery ≤20% · cached', 'Батарея ≤20% · кэш')} ${age}`;
        pill.className = 'pill mono warn-txt';
      } else {
        pill.textContent = `${tr('Up to date', 'Актуально')} · ${age}${ms}`;
        pill.className = 'pill mono ok-txt';
      }
    }
  }

  function duSetHighlight(topIdx, hoverInfo) {
    document.querySelectorAll('#du-tbody .du-row').forEach((r) => {
      r.classList.toggle('du-active', topIdx !== null && r.dataset.duTop === String(topIdx));
    });
    document.querySelectorAll('#du-svg .du-slice').forEach((el) => {
      el.classList.toggle('du-active', topIdx !== null && el.dataset.duTop === String(topIdx));
    });
    const h = $('du-hover');
    if (h) h.textContent = hoverInfo || '';
    const cName = $('du-c-name');
    const cSize = $('du-c-size');
    const cur = duCurrentNode();
    if (cName && cSize && cur) {
      if (hoverInfo && hoverInfo._name) {
        cName.textContent = hoverInfo._name.length > 15 ? hoverInfo._name.slice(0, 14) + '…' : hoverInfo._name;
        cSize.textContent = hoverInfo._size;
        if (h) h.textContent = hoverInfo._text;
      } else {
        const lbl = duPath.length ? duPath[duPath.length - 1] : '/mnt/data';
        cName.textContent = lbl.length > 15 ? lbl.slice(0, 14) + '…' : lbl;
        cSize.textContent = fmtBytes(cur.b || 0);
      }
    }
  }

  function duRenderCrumbs() {
    const wrap = $('du-crumbs');
    const up = $('btn-du-up');
    if (!wrap) return;
    if (up) up.disabled = duPath.length === 0;
    wrap.textContent = '';
    const parts = ['/mnt/data', ...duPath];
    parts.forEach((name, idx) => {
      if (idx > 0) {
        const sep = document.createElement('span');
        sep.className = 'muted';
        sep.textContent = '/';
        wrap.appendChild(sep);
      }
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'du-crumb' + (idx === parts.length - 1 ? ' cur' : '');
      b.textContent = name;
      if (idx < parts.length - 1) {
        b.onclick = () => { duPath = duPath.slice(0, idx); duRender(); };
      }
      wrap.appendChild(b);
    });
  }

  function duRenderTable(cur) {
    const tb = $('du-tbody');
    if (!tb) return;
    tb.textContent = '';
    const kids = cur.c || [];
    const total = cur.b || 1;
    if (!kids.length) {
      const trEl = document.createElement('tr');
      const td = document.createElement('td');
      td.colSpan = 4;
      td.className = 'muted';
      td.textContent = tr('No subdirectories', 'Нет подпапок');
      trEl.appendChild(td);
      tb.appendChild(trEl);
      return;
    }
    kids.forEach((k, idx) => {
      const hue = DU_HUES[idx % DU_HUES.length];
      const col = duColor(hue, 0);
      const pct = Math.min(100, (k.b / total) * 100);
      const canDrill = !!(k.d && k.c && k.c.length);

      const trEl = document.createElement('tr');
      trEl.className = 'du-row' + (canDrill ? '' : ' du-file');
      trEl.dataset.duTop = String(idx);

      const tdName = document.createElement('td');
      const nWrap = document.createElement('div');
      nWrap.className = 'du-name-cell';
      const dot = document.createElement('span');
      dot.className = 'du-dot';
      dot.style.background = col;
      const txt = document.createElement('span');
      txt.className = 'du-name-txt';
      txt.textContent = (k.d ? '▸ ' : '') + k.n;
      txt.title = k.n;
      nWrap.appendChild(dot);
      nWrap.appendChild(txt);
      if (k.d && !k.s) {
        const openBtn = document.createElement('button');
        openBtn.type = 'button';
        openBtn.className = 'du-open-btn';
        openBtn.textContent = '↗';
        openBtn.title = tr('Open in Files', 'Открыть в Файлах');
        openBtn.onclick = (ev) => {
          ev.stopPropagation();
          const rel = '/' + [...duPath, k.n].join('/');
          document.querySelector('#nav [data-tab="files"]').click();
          loadFiles(rel);
        };
        nWrap.appendChild(openBtn);
      }
      tdName.appendChild(nWrap);

      const tdPct = document.createElement('td');
      const pBar = document.createElement('div');
      pBar.className = 'du-pct-bar';
      const pFill = document.createElement('div');
      pFill.className = 'du-pct-fill';
      pFill.style.width = `${Math.max(pct > 0 ? 2 : 0, pct).toFixed(1)}%`;
      pFill.style.background = col;
      const pLbl = document.createElement('span');
      pLbl.className = 'du-pct-lbl mono';
      pLbl.textContent = pct >= 1 ? `${Math.round(pct)}%` : `${pct.toFixed(1)}%`;
      pBar.appendChild(pFill);
      pBar.appendChild(pLbl);
      tdPct.appendChild(pBar);

      const tdSz = document.createElement('td');
      tdSz.className = 'mono';
      tdSz.textContent = fmtBytes(k.b || 0);

      const tdIt = document.createElement('td');
      tdIt.className = 'mono muted';
      tdIt.textContent = (k.f || 0).toLocaleString();

      trEl.appendChild(tdName);
      trEl.appendChild(tdPct);
      trEl.appendChild(tdSz);
      trEl.appendChild(tdIt);

      trEl.onmouseenter = () => {
        duSetHighlight(idx, {
          _name: k.n,
          _size: fmtBytes(k.b || 0),
          _text: `${k.n} · ${fmtBytes(k.b || 0)} (${pct.toFixed(1)}%) · ${(k.f || 0).toLocaleString()} ${tr('items', 'эл.')}`
        });
      };
      trEl.onmouseleave = () => duSetHighlight(null, '');
      if (canDrill) {
        trEl.onclick = () => { duPath.push(k.n); duRender(); };
      }
      tb.appendChild(trEl);
    });
  }

  function duArcPath(cx, cy, r1, r2, a0, a1) {
    const span = a1 - a0;
    if (span >= Math.PI * 1.999) a1 = a0 + Math.PI * 1.999;
    const large = (a1 - a0) > Math.PI ? 1 : 0;
    const x0 = cx + r2 * Math.cos(a0), y0 = cy + r2 * Math.sin(a0);
    const x1 = cx + r2 * Math.cos(a1), y1 = cy + r2 * Math.sin(a1);
    const x2 = cx + r1 * Math.cos(a1), y2 = cy + r1 * Math.sin(a1);
    const x3 = cx + r1 * Math.cos(a0), y3 = cy + r1 * Math.sin(a0);
    return `M${x0.toFixed(2)},${y0.toFixed(2)} A${r2},${r2} 0 ${large},1 ${x1.toFixed(2)},${y1.toFixed(2)} ` +
           `L${x2.toFixed(2)},${y2.toFixed(2)} A${r1},${r1} 0 ${large},0 ${x3.toFixed(2)},${y3.toFixed(2)} Z`;
  }

  function duRenderSunburst(cur) {
    const svg = $('du-svg');
    if (!svg) return;
    svg.setAttribute('viewBox', '0 0 440 440');
    svg.textContent = '';
    const NS = 'http://www.w3.org/2000/svg';
    const cx = 220, cy = 220, innerR = 58, ringW = 36, maxRings = 4;
    const total = cur.b || 1;

    function drawLevel(node, depth, aStart, aEnd, topIdx, hue, relChain) {
      if (depth >= maxRings) return;
      const kids = node.c || [];
      if (!kids.length || !node.b) return;
      const r1 = innerR + depth * ringW;
      const r2 = r1 + ringW - 1.5;
      let a = aStart;
      const span = aEnd - aStart;
      kids.forEach((k, i) => {
        if (!k.b) return;
        const da = span * (k.b / node.b);
        const myTop = depth === 0 ? i : topIdx;
        const myHue = depth === 0 ? DU_HUES[i % DU_HUES.length] : hue;
        const myChain = [...relChain, k.n];
        if (da >= 0.012) {
          const path = document.createElementNS(NS, 'path');
          path.setAttribute('d', duArcPath(cx, cy, r1, r2, a, a + da));
          path.setAttribute('fill', duColor(myHue, depth));
          path.setAttribute('class', 'du-slice');
          path.dataset.duTop = String(myTop);
          const pct = (k.b / total) * 100;
          path.onmouseenter = () => {
            duSetHighlight(myTop, {
              _name: k.n,
              _size: fmtBytes(k.b || 0),
              _text: `${myChain.join(' / ')} · ${fmtBytes(k.b || 0)} (${pct.toFixed(1)}%) · ${(k.f || 0).toLocaleString()} ${tr('items', 'эл.')}`
            });
          };
          path.onmouseleave = () => duSetHighlight(null, '');
          if (k.d && k.c && k.c.length) {
            path.onclick = () => { duPath = [...duPath, ...myChain]; duRender(); };
          }
          svg.appendChild(path);
          if (k.d && k.c && k.c.length && da >= 0.04) {
            drawLevel(k, depth + 1, a, a + da, myTop, myHue, myChain);
          }
        }
        a += da;
      });
    }

    drawLevel(cur, 0, -Math.PI / 2, Math.PI * 1.5, 0, DU_HUES[0], []);

    /* Center circle (click to go up) */
    const g = document.createElementNS(NS, 'g');
    g.setAttribute('class', 'du-center');
    const c = document.createElementNS(NS, 'circle');
    c.setAttribute('cx', String(cx));
    c.setAttribute('cy', String(cy));
    c.setAttribute('r', String(innerR - 3));
    c.setAttribute('fill', 'var(--panel-2)');
    c.setAttribute('stroke', 'var(--border)');
    c.setAttribute('stroke-width', '1.5');
    g.appendChild(c);

    const t1 = document.createElementNS(NS, 'text');
    t1.setAttribute('id', 'du-c-size');
    t1.setAttribute('x', String(cx));
    t1.setAttribute('y', String(cy - 3));
    t1.setAttribute('text-anchor', 'middle');
    t1.setAttribute('fill', 'var(--text)');
    t1.setAttribute('font-size', '15');
    t1.setAttribute('font-weight', '700');
    t1.textContent = fmtBytes(cur.b || 0);
    g.appendChild(t1);

    const lbl = duPath.length ? duPath[duPath.length - 1] : '/mnt/data';
    const t2 = document.createElementNS(NS, 'text');
    t2.setAttribute('id', 'du-c-name');
    t2.setAttribute('x', String(cx));
    t2.setAttribute('y', String(cy + 15));
    t2.setAttribute('text-anchor', 'middle');
    t2.setAttribute('fill', 'var(--muted)');
    t2.setAttribute('font-size', '11');
    t2.textContent = lbl.length > 15 ? lbl.slice(0, 14) + '…' : lbl;
    g.appendChild(t2);

    if (duPath.length) {
      g.onclick = () => { duPath.pop(); duRender(); };
    }
    svg.appendChild(g);
  }

  function duRenderTreemap(cur) {
    const svg = $('du-svg');
    if (!svg) return;
    svg.setAttribute('viewBox', '0 0 440 380');
    svg.textContent = '';
    const NS = 'http://www.w3.org/2000/svg';
    const kids = (cur.c || []).filter((k) => k.b > 0);
    const total = cur.b || 1;
    if (!kids.length) return;

    /* Simple strip/slice-and-dice squarified layout */
    let x = 2, y = 2, w = 436, h = 376;
    let rem = kids.reduce((s, k) => s + k.b, 0) || 1;
    let i = 0;
    while (i < kids.length && w > 2 && h > 2) {
      const horiz = w >= h;
      const side = horiz ? h : w;
      let row = [], rowSum = 0, bestRatio = Infinity;
      while (i < kids.length) {
        const k = kids[i];
        const nextSum = rowSum + k.b;
        const thickness = (nextSum / rem) * (horiz ? w : h);
        const maxB = row.length ? row[0].b : k.b;
        const minB = k.b;
        const r1 = (thickness > 0 && side > 0) ? Math.max((thickness * nextSum) / (minB * side), (maxB * side) / (thickness * nextSum)) : Infinity;
        if (row.length && r1 > bestRatio) break;
        bestRatio = r1;
        row.push({ k, idx: i });
        rowSum = nextSum;
        i++;
      }
      const stripLen = (rowSum / rem) * (horiz ? w : h);
      let pos = horiz ? y : x;
      row.forEach(({ k, idx }) => {
        const seg = (k.b / rowSum) * side;
        const rx = horiz ? x : pos;
        const ry = horiz ? pos : y;
        const rw = Math.max(0, (horiz ? stripLen : seg) - 1.5);
        const rh = Math.max(0, (horiz ? seg : stripLen) - 1.5);
        const hue = DU_HUES[idx % DU_HUES.length];
        const pct = (k.b / total) * 100;

        const rect = document.createElementNS(NS, 'rect');
        rect.setAttribute('x', rx.toFixed(1));
        rect.setAttribute('y', ry.toFixed(1));
        rect.setAttribute('width', rw.toFixed(1));
        rect.setAttribute('height', rh.toFixed(1));
        rect.setAttribute('rx', '4');
        rect.setAttribute('fill', duColor(hue, 0));
        rect.setAttribute('class', 'du-slice');
        rect.dataset.duTop = String(idx);
        rect.onmouseenter = () => {
          duSetHighlight(idx, {
            _name: k.n,
            _size: fmtBytes(k.b || 0),
            _text: `${k.n} · ${fmtBytes(k.b || 0)} (${pct.toFixed(1)}%) · ${(k.f || 0).toLocaleString()} ${tr('items', 'эл.')}`
          });
        };
        rect.onmouseleave = () => duSetHighlight(null, '');
        if (k.d && k.c && k.c.length) {
          rect.onclick = () => { duPath.push(k.n); duRender(); };
        }
        svg.appendChild(rect);

        if (rw > 48 && rh > 24) {
          const txt = document.createElementNS(NS, 'text');
          txt.setAttribute('x', (rx + 6).toFixed(1));
          txt.setAttribute('y', (ry + 16).toFixed(1));
          txt.setAttribute('fill', '#fff');
          txt.setAttribute('font-size', '11.5');
          txt.setAttribute('font-weight', '600');
          txt.style.pointerEvents = 'none';
          const maxCh = Math.max(4, Math.floor((rw - 10) / 6.5));
          txt.textContent = k.n.length > maxCh ? k.n.slice(0, maxCh - 1) + '…' : k.n;
          svg.appendChild(txt);
          if (rh > 38) {
            const sub = document.createElementNS(NS, 'text');
            sub.setAttribute('x', (rx + 6).toFixed(1));
            sub.setAttribute('y', (ry + 30).toFixed(1));
            sub.setAttribute('fill', 'rgba(255,255,255,.85)');
            sub.setAttribute('font-size', '10.5');
            sub.style.pointerEvents = 'none';
            sub.textContent = `${fmtBytes(k.b)} (${pct.toFixed(0)}%)`;
            svg.appendChild(sub);
          }
        }
        pos += seg;
      });
      if (horiz) { x += stripLen; w -= stripLen; } else { y += stripLen; h -= stripLen; }
      rem -= rowSum;
    }
  }

  function duRender() {
    duUpdateStatusPill();
    duRenderCrumbs();
    const cur = duCurrentNode();
    if (!cur) {
      const tb = $('du-tbody');
      if (tb) tb.innerHTML = `<tr><td colspan="4" class="muted">${duData && duData.scanning ? tr('Scanning SSD…', 'Сканирование SSD…') : '—'}</td></tr>`;
      const svg = $('du-svg');
      if (svg) svg.textContent = '';
      return;
    }
    duRenderTable(cur);
    if (duMode === 'treemap') duRenderTreemap(cur);
    else duRenderSunburst(cur);
    const h = $('du-hover');
    if (h) h.textContent = '';
  }

  async function refreshDiskUsage(forceScan) {
    duStopPoll();
    try {
      const res = forceScan
        ? await api('/api/storage/usage/scan', { method: 'POST', body: '{}' })
        : await api('/api/storage/usage');
      if (!res || !res.ok) return;
      duData = res;
      duRender();
      if (res.scanning && $('tab-storage') && $('tab-storage').classList.contains('active')) {
        duPollTimer = setTimeout(() => {
          if (!document.hidden && $('tab-storage').classList.contains('active')) refreshDiskUsage(false);
        }, 1500);
      }
    } catch (_) {}
  }

  if ($('btn-du-rescan')) $('btn-du-rescan').onclick = () => refreshDiskUsage(true);
  if ($('btn-du-up')) $('btn-du-up').onclick = () => { if (duPath.length) { duPath.pop(); duRender(); } };
  if ($('du-mode-sunburst')) $('du-mode-sunburst').onclick = () => {
    duMode = 'sunburst';
    $('du-mode-sunburst').className = 'btn sm primary';
    $('du-mode-treemap').className = 'btn sm ghost';
    duRender();
  };
  if ($('du-mode-treemap')) $('du-mode-treemap').onclick = () => {
    duMode = 'treemap';
    $('du-mode-treemap').className = 'btn sm primary';
    $('du-mode-sunburst').className = 'btn sm ghost';
    duRender();
  };
  let lastNetStatus = null;
  function renderNetwork(d) {
    if (!d) return;
    lastNetStatus = d;
    const apActive = d.ap_active !== false;
    const modeLabel = d.mode === 'sta'
      ? tr('Client Only (AP Off)', 'Только клиент (AP выкл)')
      : (d.mode === 'ap+sta' ? tr('AP + Client Uplink', 'Точка доступа + клиент Wi-Fi') : tr('Dual-Band AP', 'Двухдиапазонная AP'));
    const staVal = d.sta_ssid
      ? `${d.sta_ssid} (${(d.sta_band || '5g').toUpperCase()})`
      : tr('Not configured', 'Не настроена');
    const staIp = d.sta_connected && d.sta_ip ? `${d.sta_ip} (${d.sta_iface || 'wlan0'})` : tr('Disconnected', 'Отключено');
    const apBand = (d.sta_ssid && d.sta_band === '5g') ? `${d.ap_ssid || 'KorraOS'}-2G (2.4 GHz)` : `${d.ap_ssid || 'KorraOS'}-5G / -2G`;
    const apStatus = apActive
      ? `${apBand} · ${d.ap_ip || '192.168.60.1'}`
      : tr('Disabled (home Wi-Fi connected)', 'Отключена (подключено к домашней сети)');
    fillKv($('net-status-detail'), [
      [tr('Mode', 'Режим'), modeLabel, d.mode === 'sta' ? 'ok-txt' : ''],
      [tr('mDNS / Bonjour', 'mDNS / Bonjour'), d.mdns_running ? `https://${d.mdns_host || 'korraos.local'}/` : tr('Stopped', 'Остановлен'), d.mdns_running ? 'ok-txt' : ''],
      [tr('Home Wi-Fi Uplink', 'Домашняя сеть Wi-Fi'), staVal, d.sta_connected ? 'ok-txt' : ''],
      ['RSSI / PHY', d.rssi != null ? `${d.rssi} dBm · ${d.phy ?? '—'} Mbit/s · ${d.width ?? '—'} MHz` : '—'],
      [tr('TCP retransmits · all interfaces since boot', 'Повторы TCP · все интерфейсы с загрузки'), String(d.tcp_retrans ?? '—')],
      [tr('Home Network IP', 'IP в домашней сети'), staIp, d.sta_connected ? 'ok-txt' : ''],
      [tr('Local Fallback AP', 'Резервная точка доступа'), apStatus, apActive ? '' : 'ok-txt'],
      [tr('AP DHCP Clients', 'Клиенты AP (DHCP)'), apActive ? String(d.clients ?? 0) : '—', ''],
    ]);
    if ($('net-ap-auto-off')) $('net-ap-auto-off').checked = !!d.ap_auto_off;
  }
  async function refreshNetwork() {
    try {
      const d = await api('/api/network/status');
      renderNetwork(d);
      if (d.sta_ssid && !$('sta-ssid').value) $('sta-ssid').value = d.sta_ssid;
      if (d.sta_band) $('sta-band').value = d.sta_band;
      if (d.sta_connected && d.sta_ip) {
        $('wifi-msg').textContent = `${tr('Connected to', 'Подключено к')} ${d.sta_ssid} — http://${d.sta_ip}/`;
      }
    } catch (_) {}
  }
  let importPollTimer = null;
  let importKickTicks = 0;
  let lastImportState = '';
  let importActionBusy = false;
  function stopImportPoll() {
    if (importPollTimer) { clearTimeout(importPollTimer); importPollTimer = null; }
  }
  function setImportMsg(text, cls) {
    const el = $('import-msg');
    if (!el) return;
    el.textContent = text || '';
    el.className = cls || 'muted';
  }
  async function refreshImport(withMedia) {
    stopImportPoll();
    try {
      const wantMedia = withMedia !== false && (withMedia === true || lastImportState !== 'running');
      const [d] = await Promise.all([
        api('/api/import/status'),
        wantMedia ? refreshSdStatus() : Promise.resolve(),
      ]);
      const rawSt = (d.state || 'idle').toLowerCase();
      if (lastImportState === 'running' && rawSt !== 'running') await refreshSdStatus();
      lastImportState = rawSt;
      const isRunning = (rawSt === 'running' || !!sdState.importing);
      const st = rawSt.toUpperCase();
      const pct = Math.max(0, Math.min(100, Number(d.percent ?? 0)));
      const tot = Number(d.total || 0);
      const copiedTxt = tot > 0 ? `${d.copied ?? 0} / ${tot}` : String(d.copied ?? 0);
      const stCls = (rawSt === 'done' || rawSt === 'idle') ? 'ok-txt'
        : ((rawSt === 'running' || rawSt === 'stopped') ? 'warn-txt' : 'err-txt');
      let mediaTxt = tr('Not inserted', 'Не вставлена');
      let mediaCls = 'muted';
      if (sdState.present || sdState.mounted) {
        const devTag = sdState.label && sdState.device && sdState.label !== sdState.device.split('/').pop()
          ? `${sdState.label} (${sdState.device})`
          : (sdState.device || sdState.label || 'SD');
        if (isRunning) {
          mediaTxt = `${devTag} · ${tr('Importing (mounted)', 'Идёт импорт (смонтирована)')}`;
          mediaCls = 'warn-txt';
        } else if (sdState.mounted) {
          mediaTxt = `${devTag} · ${tr('Mounted', 'Смонтирована')}`;
          mediaCls = 'ok-txt';
        } else {
          mediaTxt = `${devTag} · ${tr('Unmounted — safe to remove', 'Отмонтирована — можно безопасно извлечь')}`;
          mediaCls = 'muted';
        }
      } else if (sdState.usb_present || sdState.usb_mounted) {
        const uTag = sdState.usb_device || 'USB';
        mediaTxt = sdState.usb_mounted
          ? `${uTag} · ${tr('Mounted', 'Смонтирована')}`
          : `${uTag} · ${tr('Unmounted — safe to remove', 'Отмонтирована — можно безопасно извлечь')}`;
        mediaCls = sdState.usb_mounted ? 'ok-txt' : 'muted';
      }
      const rows = [
        [tr('Status', 'Статус'), st, stCls],
        [tr('Card / Media', 'Карта / носитель'), mediaTxt, mediaCls],
      ];
      if (d.source) rows.push([tr('Source', 'Источник'), d.source, '']);
      rows.push(
        [tr('Destination', 'Папка назначения'), d.dest || '/mnt/data/Imports', ''],
        [tr('Copied Files', 'Скопировано файлов'), copiedTxt, ''],
        [tr('Skipped (SHA-256 Duplicates)', 'Пропущено (дубликаты SHA-256)'), String(d.skipped ?? 0), ''],
        [tr('Failed', 'Ошибок'), String(d.failed ?? 0), (d.failed || 0) > 0 ? 'err-txt' : 'ok-txt'],
        [tr('Progress', 'Прогресс'), `${pct}%`, ''],
      );
      if (d.updated_at) {
        rows.push([tr('Updated', 'Обновлено'), new Date(d.updated_at * 1000).toLocaleString(), 'muted']);
      }
      fillKv($('import-detail'), rows);
      const bw = $('import-bar-wrap'), bf = $('import-bar');
      if (bw && bf) {
        bw.style.display = (rawSt === 'running' || rawSt === 'done' || rawSt === 'stopped') ? '' : 'none';
        bf.style.width = `${pct}%`;
      }
      const btnStart = $('btn-import-start');
      if (btnStart) btnStart.disabled = importActionBusy || isRunning;
      const btnStop = $('btn-import-stop');
      if (btnStop) {
        btnStop.classList.toggle('hidden', !isRunning);
        btnStop.disabled = importActionBusy;
      }
      const btnEject = $('btn-import-eject');
      if (btnEject) {
        const canEject = isRunning || !!sdState.mounted || !!sdState.usb_mounted;
        btnEject.disabled = importActionBusy || !canEject;
      }
      const onTab = $('tab-import') && $('tab-import').classList.contains('active') && !document.hidden;
      if (isRunning) {
        importKickTicks = 0;
        if (onTab) importPollTimer = setTimeout(() => refreshImport(false), 1000);
      } else if (importKickTicks > 0 && onTab) {
        importKickTicks--;
        importPollTimer = setTimeout(() => refreshImport(true), 800);
      }
    } catch (_) {}
  }
  const KORRA_TZS = [
    ['UTC', 'UTC0', 'UTC (+00:00)'],
    ['Europe/London', 'GMT0BST,M3.5.0/1,M10.5.0', 'Europe/London (GMT/BST)'],
    ['Europe/Berlin', 'CET-1CEST,M3.5.0,M10.5.0/3', 'Europe/Berlin, Paris, Warsaw (CET/CEST)'],
    ['Europe/Kyiv', 'EET-2EEST,M3.5.0/3,M10.5.0/4', 'Europe/Kyiv, Helsinki, Athens (EET/EEST)'],
    ['Europe/Moscow', 'MSK-3', 'Europe/Moscow (+03:00)'],
    ['Europe/Istanbul', 'TRT-3', 'Europe/Istanbul (+03:00)'],
    ['Asia/Dubai', 'GST-4', 'Asia/Dubai (+04:00)'],
    ['Asia/Tbilisi', 'GET-4', 'Asia/Tbilisi (+04:00)'],
    ['Asia/Yerevan', 'AMT-4', 'Asia/Yerevan (+04:00)'],
    ['Asia/Baku', 'AZT-4', 'Asia/Baku (+04:00)'],
    ['Europe/Samara', 'SAMT-4', 'Europe/Samara (+04:00)'],
    ['Asia/Tashkent', 'UZT-5', 'Asia/Tashkent, Yekaterinburg (+05:00)'],
    ['Asia/Almaty', 'ALMT-5', 'Asia/Almaty (+05:00)'],
    ['Asia/Kolkata', 'IST-5:30', 'Asia/Kolkata (+05:30)'],
    ['Asia/Bangkok', 'ICT-7', 'Asia/Bangkok, Novosibirsk (+07:00)'],
    ['Asia/Singapore', 'SGT-8', 'Asia/Singapore, Hong Kong (+08:00)'],
    ['Asia/Tokyo', 'JST-9', 'Asia/Tokyo, Seoul (+09:00)'],
    ['Australia/Sydney', 'AEST-10AEDT,M10.1.0,M4.1.0/3', 'Australia/Sydney (AEST/AEDT)'],
    ['America/New_York', 'EST5EDT,M3.2.0,M11.1.0', 'America/New_York (EST/EDT)'],
    ['America/Chicago', 'CST6CDT,M3.2.0,M11.1.0', 'America/Chicago (CST/CDT)'],
    ['America/Denver', 'MST7MDT,M3.2.0,M11.1.0', 'America/Denver (MST/MDT)'],
    ['America/Los_Angeles', 'PST8PDT,M3.2.0,M11.1.0', 'America/Los_Angeles (PST/PDT)'],
    ['UTC-11', '<-11>11', 'UTC-11:00'], ['UTC-10', '<-10>10', 'UTC-10:00'],
    ['UTC-8', '<-08>8', 'UTC-08:00'], ['UTC-5', '<-05>5', 'UTC-05:00'],
    ['UTC-3', '<-03>3', 'UTC-03:00'], ['UTC+1', '<+01>-1', 'UTC+01:00'],
    ['UTC+2', '<+02>-2', 'UTC+02:00'], ['UTC+3', '<+03>-3', 'UTC+03:00'],
    ['UTC+4', '<+04>-4', 'UTC+04:00'], ['UTC+5', '<+05>-5', 'UTC+05:00'],
    ['UTC+6', '<+06>-6', 'UTC+06:00'], ['UTC+7', '<+07>-7', 'UTC+07:00'],
    ['UTC+8', '<+08>-8', 'UTC+08:00'], ['UTC+9', '<+09>-9', 'UTC+09:00'],
    ['UTC+10', '<+10>-10', 'UTC+10:00'], ['UTC+12', '<+12>-12', 'UTC+12:00'],
  ];
  if ($('time-tz')) {
    KORRA_TZS.forEach(([name, posix, label]) => {
      const o = document.createElement('option');
      o.value = name;
      o.dataset.posix = posix;
      o.textContent = label;
      $('time-tz').appendChild(o);
    });
  }
  function browserTzPair() {
    let iana = '';
    try { iana = Intl.DateTimeFormat().resolvedOptions().timeZone || ''; } catch (_) {}
    const exact = KORRA_TZS.find((x) => x[0] === iana);
    if (exact) return { name: exact[0], posix: exact[1] };
    const offMin = new Date().getTimezoneOffset(); // west-positive, same sign as POSIX TZ!
    const sign = offMin >= 0 ? '+' : '-';
    const abs = Math.abs(offMin);
    const hh = Math.floor(abs / 60), mm = abs % 60;
    const dispSign = offMin <= 0 ? '+' : '-';
    const abbr = `<${dispSign}${String(hh).padStart(2, '0')}>`;
    const posix = mm ? `${abbr}${sign}${hh}:${String(mm).padStart(2, '0')}` : `${abbr}${sign}${hh}`;
    const name = iana || `UTC${dispSign}${hh}`;
    return { name, posix };
  }
  function renderTime(d) {
    if (!d || !$('time-detail')) return;
    const syncSrc = d.last_sync_src
      ? `${d.last_sync_src}${d.last_sync_ts ? ` (${new Date(d.last_sync_ts * 1000).toLocaleTimeString()})` : ''}`
      : tr('Not synced since boot', 'Не синхронизировалось после старта');
    fillKv($('time-detail'), [
      [tr('Device Local Time', 'Локальное время WD'), `${d.local_time || '—'} ${d.tz_abbr || ''}`.trim(), 'ok-txt'],
      [tr('UTC Time', 'Время UTC'), d.utc_time || '—', ''],
      [tr('Timezone', 'Часовой пояс'), `${d.tz_name || 'UTC'} (${d.tz_posix || 'UTC0'})`, ''],
      [tr('Last Sync', 'Последняя синхронизация'), syncSrc, d.last_sync_src ? 'ok-txt' : ''],
    ]);
    if ($('time-tz') && d.tz_name) {
      let found = false;
      for (const opt of $('time-tz').options) {
        if (opt.value === d.tz_name) { $('time-tz').value = d.tz_name; found = true; break; }
      }
      if (!found && d.tz_posix) {
        const o = document.createElement('option');
        o.value = d.tz_name; o.dataset.posix = d.tz_posix; o.textContent = `${d.tz_name} (${d.tz_posix})`;
        $('time-tz').appendChild(o);
        $('time-tz').value = d.tz_name;
      }
    }
    if ($('time-ntp') && d.ntp_server) $('time-ntp').value = d.ntp_server;
    if ($('time-ntp-en')) $('time-ntp-en').checked = d.ntp_enabled !== false;
  }
  async function refreshTime() {
    try { renderTime(await api('/api/system/time')); } catch (_) {}
  }

  async function refreshServices() {
    try {
      const d = await api('/api/system/services');
      const names = [
        [tr('Hardware Daemon (korra-hwd)', 'Демон оборудования (korra-hwd)'), d.korra_hwd],
        [tr('Web UI Server (korra-webd)', 'Веб-сервер (korra-webd)'), d.korra_webd],
        ['SSH & SFTP (dropbear)', d.dropbear],
        [tr('Wi-Fi Access Point (hostapd)', 'Точка доступа Wi-Fi (hostapd)'), d.hostapd],
        [tr('DHCP Server (dnsmasq)', 'DHCP-сервер (dnsmasq)'), d.dnsmasq],
        [tr('SMB3 File Server (smbd)', 'Файловый сервер SMB3 (smbd)'), d.smbd],
        ['Soulseek (korra-slskd)', d.korra_slskd],
        ['Syncthing', d.syncthing],
        ['mDNS / Bonjour (korra-mdnsd)', d.korra_mdnsd],
        ['Telegram Bot (korra-tgd)', d.korra_tgd],
        ['Tailscale (tailscaled)', d.tailscaled],
        ['Cloudflare Tunnel (cloudflared)', d.cloudflared],
      ];
      fillKv($('services-detail'), names.map(([label, ok]) => [label, ok ? tr('Running', 'Работает') : tr('Stopped', 'Остановлен'), ok ? 'ok-txt' : 'err-txt']));
    } catch (_) {}
}
function renderSsh(d) {
if (!d) return;
$('ssh-en').checked = !!d.enabled;
$('ssh-pw').checked = !!d.password_auth;
const box = $('ssh-keys-list');
box.textContent = '';
const keys = d.keys || [];
if (!keys.length) { box.textContent = 'No authorized keys configured.'; return; }
keys.forEach((k) => {
const row = document.createElement('div');
row.style.cssText = 'display:flex;justify-content:space-between;align-items:center;gap:8px;padding:3px 0';
const lbl = document.createElement('span');
lbl.textContent = `#${k.index} ${k.type} ${k.preview} ${k.comment || ''}`;
const rm = document.createElement('button');
rm.type = 'button'; rm.className = 'btn sm danger'; rm.textContent = '×';
rm.onclick = async () => {
if (!confirm(`Remove SSH key #${k.index}?`)) return;
renderSsh(await api('/api/system/ssh/keys/delete', { method: 'POST', body: JSON.stringify({ index: k.index }) }));
};
row.append(lbl, rm);
box.appendChild(row);
});
}
async function refreshSsh() {
try { renderSsh(await api('/api/system/ssh')); } catch (_) {}
}
function renderTls(d) {
if (!d) return;
$('tls-force').checked = !!d.force_https;
const fp = d.cert_fingerprint ? `${d.cert_fingerprint.slice(0, 29)}...` : 'n/a';
fillKv($('tls-detail'), [
[tr('HTTPS Status', 'Статус HTTPS'), d.tls_enabled ? `${tr('Active', 'Активен')} (:${d.tls_port})` : tr('Unavailable', 'Недоступен'), d.tls_enabled ? 'ok-txt' : 'err-txt'],
[tr('Current Connection', 'Текущее соединение'), d.is_https ? 'HTTPS (TLS)' : 'HTTP', d.is_https ? 'ok-txt' : ''],
[tr('Cert SHA-256', 'Отпечаток SHA-256'), fp, ''],
]);
}
async function refreshTls() {
try { renderTls(await api('/api/system/tls')); } catch (_) {}
}
function renderFirewall(d) {
if (!d || !$('fw-detail')) return;
$('fw-en').checked = !!d.enabled;
$('fw-sta-http').checked = d.sta_allow_http !== false;
$('fw-sta-https').checked = d.sta_allow_https !== false;
$('fw-sta-ssh').checked = d.sta_allow_ssh !== false;
$('fw-sta-smb').checked = d.sta_allow_smb !== false;
fillKv($('fw-detail'), [
[tr('Firewall Status', 'Статус фаервола'), d.active ? `${tr('Active', 'Активен')} (${d.policy})` : (d.available ? tr('Disabled', 'Отключён') : tr('Unavailable', 'Недоступен')), d.active ? 'ok-txt' : ''],
[tr('INPUT Rules', 'Правил INPUT'), String(d.rules || 0), ''],
]);
}
async function refreshFirewall() {
try { renderFirewall(await api('/api/system/firewall')); } catch (_) {}
}
async function refreshAppPasswords() {
const box = $('apw-list');
if (!box) return;
try {
const d = await api('/api/system/app-passwords');
const toks = (d && d.tokens) || [];
box.innerHTML = '';
if (!toks.length) {
box.textContent = tr('No app passwords created yet.', 'Пароли приложений пока не созданы.');
return;
}
toks.forEach((t) => {
const row = document.createElement('div');
row.style.cssText = 'display:flex;align-items:center;justify-content:space-between;gap:8px;padding:4px 0;border-bottom:1px solid var(--border)';
const info = document.createElement('span');
info.textContent = `${t.label} (${t.username}) · ${t.scope}`;
const btn = document.createElement('button');
btn.type = 'button';
btn.className = 'btn danger sm';
btn.textContent = tr('Revoke', 'Отозвать');
btn.onclick = async () => {
await api('/api/system/app-passwords/revoke', { method: 'POST', body: JSON.stringify({ id: t.id }) });
if ($('apw-created').textContent.includes(t.username)) $('apw-created').textContent = '';
refreshAppPasswords();
};
row.appendChild(info);
row.appendChild(btn);
box.appendChild(row);
});
} catch (_) {}
}
function renderSmb(d) {
if (!d) return;
$('smb-en').checked = !!d.enabled;
if ($('smb-enc')) $('smb-enc').checked = (d.encrypt !== false);
fillKv($('smb-detail'), [
[tr('SMB3 Service', 'Служба SMB3'), d.running ? `${tr('Running', 'Работает')} (:${d.port || 445})` : tr('Stopped', 'Остановлена'), d.running ? 'ok-txt' : ''],
[tr('Start at Boot', 'Автозапуск'), d.enabled ? tr('Enabled', 'Включён') : tr('Disabled', 'Отключён'), d.enabled ? 'ok-txt' : ''],
[tr('Transport Encryption', 'Шифрование SMB3'), d.encrypt !== false ? tr('Enabled (AES)', 'Включено (AES)') : tr('Off (Fast LAN)', 'Выкл (быстрый LAN)'), d.encrypt !== false ? 'ok-txt' : ''],
]);
}
async function refreshSmb() {
try { renderSmb(await api('/api/system/smb')); } catch (_) {}
}
function renderWebdav(d) {
if (!d) return;
if ($('dav-en')) $('dav-en').checked = !!d.enabled;
if ($('dav-detail')) {
const url = `${location.origin}/dav/`;
fillKv($('dav-detail'), [
[tr('Status', 'Статус'), d.enabled ? tr('Enabled', 'Включён') : tr('Disabled', 'Отключён'), d.enabled ? 'ok-txt' : ''],
[tr('Endpoint', 'Адрес'), url],
[tr('Auth', 'Авторизация'), 'HTTP Basic (admin + KorraOS password)'],
]);
}
}
async function refreshWebdav() {
try { renderWebdav(await api('/api/system/webdav')); } catch (_) {}
}

let slskSearchToken = 0;
let slskPollTimer = null;
let slskSubtabPicked = false;
function selectSlskTab(name) {
slskSubtabPicked = true;
document.querySelectorAll('#slsk-subtabs .subtab').forEach((b) => b.classList.toggle('active', b.dataset.slskTab === name));
document.querySelectorAll('#tab-slsk .subpanel').forEach((p) => p.classList.toggle('active', p.id === `slsk-pane-${name}`));
if (name === 'recs') refreshSlskRecs(0);
if (name === 'downloads' || name === 'uploads') refreshSlskTransfers();
if (name === 'wishlist') refreshSlskWishlist();
if (name === 'messages') refreshSlskChat();
if (name === 'logs') refreshSlskLogs();
if (name === 'settings') refreshSlsk();
}
document.querySelectorAll('#slsk-subtabs .subtab').forEach((btn) => {
btn.onclick = () => selectSlskTab(btn.dataset.slskTab);
});
function renderSlskStatus(d) {
if (!d) return;
$('slsk-en').checked = !!d.enabled;
if (d.username && !$('slsk-user').value) $('slsk-user').value = d.username;
$('slsk-pass').placeholder = d.has_password ? tr('(saved — leave blank to keep)', '(сохранён — оставьте пустым)') : tr('Soulseek password', 'Пароль Soulseek');
if (d.server) $('slsk-srv').value = d.server;
if (d.port) $('slsk-srv-port').value = d.port;
if (d.share_dir) $('slsk-share').value = d.share_dir;
if (d.download_dir) $('slsk-dl').value = d.download_dir;
if (d.incomplete_dir) $('slsk-inc').value = d.incomplete_dir;
if (d.listen_port) $('slsk-port').value = d.listen_port;
if ($('slsk-upnp')) $('slsk-upnp').checked = d.upnp !== false;
if (d.upload_slots !== undefined) $('slsk-slots').value = d.upload_slots;
$('slsk-bat').checked = d.pause_on_battery !== false;
const connTxt = d.logged_in
? `${tr('Logged in', 'В сети')} (${d.username}${d.own_ip ? ' · ' + d.own_ip : ''})`
: (d.enabled ? (d.last_error ? `${tr('Error', 'Ошибка')}: ${d.last_error}` : tr('Connecting...', 'Подключение...')) : tr('Disabled', 'Отключён'));
const idxTxt = d.scanning
? tr('Scanning library...', 'Сканирование библиотеки...')
: `${d.shared_files || 0} ${tr('files', 'файлов')} / ${d.shared_dirs || 0} ${tr('dirs', 'папок')} (${fmtBytes(d.shared_bytes || 0)})`;
$('slsk-pill-conn').textContent = d.logged_in ? `● ${d.username}` : (d.enabled ? `◌ ${d.last_error || tr('Connecting', 'Подключение')}` : `○ ${tr('Disabled', 'Выкл')}`);
$('slsk-pill-conn').className = 'pill ' + (d.logged_in ? 'ok-txt' : (d.last_error ? 'err-txt' : ''));
const lp = d.listen_port || 0;
const pOpen = !!d.listen_open;
const pst = d.port_status || 'unchecked';
const inb = d.inbound_peers || 0;
const fwdOk = pOpen && (pst === 'open' || inb > 0);
const portPill = $('slsk-pill-port');
if (portPill) {
if (!pOpen) {
portPill.textContent = tr('Port off', 'Порт выкл');
portPill.className = 'pill err-txt';
} else if (fwdOk) {
portPill.textContent = `:${lp} ✓ ${tr('Open', 'Открыт')}`;
portPill.className = 'pill ok-txt';
} else if (pst === 'checking') {
portPill.textContent = `:${lp} …`;
portPill.className = 'pill';
} else if (pst === 'closed') {
portPill.textContent = `:${lp} ✕ ${tr('Closed', 'Закрыт')}`;
portPill.className = 'pill err-txt';
} else {
portPill.textContent = `:${lp} (${tr('Check', 'Проверить')})`;
portPill.className = 'pill';
}
}
const listenTxt = pOpen
? `${tr('Listening on TCP', 'Слушает TCP')} :${lp}`
: tr('Not listening', 'Не слушает');
const fwdTxt = !pOpen
? tr('Port not listening', 'Порт не открыт локально')
: fwdOk
? `${tr('Open (port forwarding works)', 'Открыт (проброс работает)')}${inb ? ' · ' + inb + ' ' + tr('inbound', 'вход.') : ''}`
: pst === 'checking'
? tr('Checking external reachability...', 'Проверка доступности извне...')
: pst === 'closed'
? `${tr('Closed (forward TCP', 'Закрыт (пробросьте TCP')} ${lp} ${tr('on router)', 'на роутере)')}`
: tr('Not checked yet (click Check Port)', 'Не проверен (нажмите «Проверить порт»)');
$('slsk-pill-shares').textContent = `${d.shared_files || 0} ${tr('files', 'файлов')}`;
$('slsk-pill-ram').textContent = d.rss_kb ? `${(d.rss_kb / 1024).toFixed(1)} MiB` : '0 MiB';
$('slsk-badge-wish').textContent = d.wishlist_count ? String(d.wishlist_count) : '';
$('slsk-badge-pm').textContent = d.pm_count ? String(d.pm_count) : '';
if (!slskSubtabPicked && !d.enabled) selectSlskTab('settings');
const ust = d.upnp_status || (d.upnp === false ? 'disabled' : 'unavailable');
const upnpTxt = ust === 'mapped'
? `${tr('Mapped TCP', 'Проброшен TCP')} :${lp}${d.upnp_gw ? ' (' + d.upnp_gw + ')' : ''}`
: ust === 'mapping'
? tr('Discovering router...', 'Поиск роутера...')
: ust === 'disabled'
? tr('Disabled', 'Выключен')
: ust === 'failed'
? `${tr('Failed', 'Ошибка')}${d.upnp_gw ? ' (' + d.upnp_gw + ')' : ''}`
: tr('Router UPnP not found', 'UPnP-роутер не найден');
fillKv($('slsk-status-detail'), [
[tr('Connection', 'Подключение'), connTxt, d.logged_in ? 'ok-txt' : (d.last_error ? 'err-txt' : '')],
[tr('Listen Port', 'Порт прослушивания'), listenTxt, pOpen ? 'ok-txt' : 'err-txt'],
[tr('UPnP Router Mapping', 'Проброс через UPnP'), upnpTxt, ust === 'mapped' ? 'ok-txt' : (ust === 'failed' ? 'err-txt' : '')],
[tr('Port Forwarding', 'Доступность снаружи'), fwdTxt, fwdOk ? 'ok-txt' : (pst === 'closed' || !pOpen ? 'err-txt' : '')],
[tr('Peers / slots · connecting · timeouts', 'Пиры / слоты · подключаются · таймауты'), `${d.peers ?? '—'}/${d.peer_limit ?? '—'} · ${d.connecting_peers ?? '—'} · ${d.connect_timeouts ?? '—'}`],
[tr('Shared Index', 'Индекс шары'), idxTxt, ''],
[tr('Pre-compressed Shares', 'Сжатый список шар'), fmtBytes(d.shares_zlib_bytes || 0), ''],
[tr('Daemon RAM', 'Память демона'), d.rss_kb ? `${(d.rss_kb / 1024).toFixed(1)} MiB` : '0 MiB', ''],
[tr('Uploads on Battery', 'Раздача от батареи'), d.battery_paused ? tr('Paused (battery)', 'На паузе (батарея)') : tr('Active', 'Активна'), d.battery_paused ? '' : 'ok-txt'],
]);
}
async function refreshSlsk() {
try { renderSlskStatus(await api('/api/slsk/status')); } catch (_) {}
probeSlskRecsAuth();
}
let slskRecData = null, slskRecT = null, slskRecSeq = 0;
function slskRecShowTab(auth) {
const t = $('slsk-tab-recs');
if (!t) return;
t.classList.toggle('hidden', !auth);
if (!auth && $('slsk-pane-recs').classList.contains('active')) selectSlskTab('search');
}
async function probeSlskRecsAuth() {
try {
const d = await api('/api/slsk/recs?probe=1');
slskRecShowTab(!!(d && d.authorized));
} catch (_) { slskRecShowTab(false); }
}
function renderSlskRecs(d) {
if (!d) return;
slskRecData = d;
slskRecShowTab(!!d.authorized);
if (!d.authorized) return;
const mode = $('slsk-rec-mode').value, flt = ($('slsk-rec-flt').value || '').trim().toLowerCase();
const sfx = ($('slsk-rec-sfx').value || '').trim();
const all = d.items || [];
const list = all.filter((it) => (mode === 'all' || it.kind === mode) && (!flt || `${it.artist} ${it.album} ${it.reason}`.toLowerCase().includes(flt)));
$('slsk-badge-recs').textContent = all.length ? String(all.length) : '';
$('btn-slsk-rec-clr').classList.toggle('hidden', !(d.dismissed_count > 0));
$('btn-slsk-rec-ref').disabled = !!d.running;
const mp = [];
if (d.user) mp.push(`Last.fm: ${d.user}`);
if (d.running) mp.push(`${tr('Fetching', 'Загрузка')} ${d.done || 0}/${d.total || 0}…`);
else mp.push(`${list.length}/${all.length}`);
if (d.filtered_owned) mp.push(`${tr('owned skipped', 'уже есть')}: ${d.filtered_owned}`);
if (d.error) mp.push(`${tr('Error', 'Ошибка')}: ${d.error}`);
$('slsk-rec-meta').textContent = mp.join(' · ');
const box = $('slsk-rec-list');
box.textContent = '';
if (!list.length) { box.textContent = d.running ? tr('Loading recommendations from Last.fm…', 'Загрузка рекомендаций с Last.fm…') : tr('No recommendations to show.', 'Нет подходящих рекомендаций.'); return; }
list.forEach((it) => {
const rw = document.createElement('div'); rw.className = 'slsk-rec-row';
const mn = document.createElement('div'); mn.className = 'slsk-rec-m';
const ti = document.createElement('div'); ti.className = 'slsk-rec-t'; ti.textContent = `${it.artist} — ${it.album}`;
const rs = document.createElement('div'); rs.className = 'muted'; rs.style.fontSize = '12px';
rs.textContent = it.kind === 'similar' ? `${tr('Similar to', 'Похоже на')}: ${it.reason}` : `${tr('Artist you listen to', 'Вы слушали')}: ${it.reason}`;
mn.append(ti, rs);
const ac = document.createElement('div'); ac.className = 'slsk-rec-a';
const q = `${it.artist} ${it.album}${sfx ? ' ' + sfx : ''}`.trim();
const bs = document.createElement('button'); bs.type = 'button'; bs.className = 'btn sm primary'; bs.textContent = tr('Search', 'Искать');
bs.onclick = () => { $('slsk-query').value = q; selectSlskTab('search'); $('slsk-search-form').requestSubmit ? $('slsk-search-form').requestSubmit() : $('slsk-search-form').dispatchEvent(new Event('submit', { cancelable: true })); };
const bw = document.createElement('button'); bw.type = 'button'; bw.className = 'btn sm'; bw.textContent = '+ Wish';
bw.onclick = async () => { await api('/api/slsk/wishlist', { method: 'POST', body: JSON.stringify({ query: q }) }); bw.disabled = true; bw.textContent = '✓'; refreshSlskWishlist(); };
const bx = document.createElement('button'); bx.type = 'button'; bx.className = 'btn sm ghost'; bx.textContent = '×';
bx.onclick = async () => { const r = await api('/api/slsk/recs/dismiss', { method: 'POST', body: JSON.stringify({ artist: it.artist, album: it.album }) }); if (r && r.ok) { d.items = (d.items || []).filter((x) => !(x.artist === it.artist && x.album === it.album)); d.dismissed_count = r.dismissed_count; renderSlskRecs(d); } };
ac.append(bs, bw, bx); rw.append(mn, ac); box.appendChild(rw);
});
}
async function refreshSlskRecs(force, poll) {
clearTimeout(slskRecT);
const seq = ++slskRecSeq, per = $('slsk-rec-per') ? $('slsk-rec-per').value : '6month';
const refB = $('btn-slsk-rec-ref'), meta = $('slsk-rec-meta'), box = $('slsk-rec-list');
if (force || (!poll && (!slskRecData || slskRecData.period !== per))) {
if (refB) refB.disabled = true;
if (meta) meta.textContent = force ? tr('Refreshing from Last.fm…', 'Обновление с Last.fm…') : tr('Loading…', 'Загрузка…');
if (box) box.textContent = tr('Loading recommendations from Last.fm…', 'Загрузка рекомендаций с Last.fm…');
}
try {
if (force) {
const r = await api('/api/slsk/recs/refresh', { method: 'POST', body: JSON.stringify({ period: per }) });
if (seq !== slskRecSeq) return;
if (r && r.ok && r.running) { slskRecT = setTimeout(() => refreshSlskRecs(0, 1), 800); return; }
}
if (poll) {
const st = await api(`/api/slsk/recs?period=${encodeURIComponent(per)}&status=1`);
if (seq !== slskRecSeq) return;
if (st && st.running) {
if (refB) refB.disabled = true;
if (meta) meta.textContent = [st.user ? `Last.fm: ${st.user}` : '', `${tr('Fetching', 'Загрузка')} ${st.done || 0}/${st.total || 0}…`].filter(Boolean).join(' · ');
if (box && !box.querySelector('.slsk-rec-row')) box.textContent = tr('Loading recommendations from Last.fm…', 'Загрузка рекомендаций с Last.fm…');
if (!document.hidden && $('slsk-pane-recs').classList.contains('active')) slskRecT = setTimeout(() => refreshSlskRecs(0, 1), 1500);
return;
}
}
const d = await api(`/api/slsk/recs?period=${encodeURIComponent(per)}`);
if (seq !== slskRecSeq) return;
renderSlskRecs(d);
if (d && d.running && !document.hidden && $('slsk-pane-recs').classList.contains('active')) slskRecT = setTimeout(() => refreshSlskRecs(0, 1), 1500);
} catch (_) { if (seq === slskRecSeq && refB) refB.disabled = false; }
}
if ($('slsk-rec-sfx')) {
try { $('slsk-rec-sfx').value = localStorage.getItem('korra_slsk_rec_sfx') || ''; } catch (_) {}
$('slsk-rec-sfx').oninput = () => { try { localStorage.setItem('korra_slsk_rec_sfx', $('slsk-rec-sfx').value); } catch (_) {} if (slskRecData) renderSlskRecs(slskRecData); };
$('slsk-rec-per').onchange = () => refreshSlskRecs(0);
$('slsk-rec-mode').onchange = () => slskRecData && renderSlskRecs(slskRecData);
$('slsk-rec-flt').oninput = () => slskRecData && renderSlskRecs(slskRecData);
$('btn-slsk-rec-ref').onclick = () => refreshSlskRecs(1);
$('btn-slsk-rec-clr').onclick = async () => { await api('/api/slsk/recs/dismiss', { method: 'POST', body: JSON.stringify({ clear: true }) }); refreshSlskRecs(0); };
}
let slskLastResults = [], slskLastResSig = '';
const slskOpenGroups = new Set(), slskQueuedDirs = new Map(), slskQueuedFiles = new Map(), slskTransferMap = new Map();
function slskFileSt(fk) {
const q = slskQueuedFiles.get(fk);
if (q) return q;
const ts = slskTransferMap.get(fk);
if (ts === 'queued' || ts === 'connecting') return { s: 'd', t: '✓ ' + tr('In queue', 'В очереди') };
if (ts === 'active') return { s: 'd', t: '↓ ' + tr('Downloading', 'Качается') };
if (ts === 'completed') return { s: 'd', t: '✓ ' + tr('Downloaded', 'Скачано') };
return null;
}
function slskDirSt(g) {
const q = slskQueuedDirs.get(g.key);
if (q) return q;
if (g.files && g.files.length) {
let iq = 0, dc = 0;
g.files.forEach((f) => { const ts = slskTransferMap.get(`${f.user}\t${f.path}`); if (ts === 'completed') dc++; else if (ts === 'queued' || ts === 'connecting' || ts === 'active') iq++; });
if (iq + dc === g.files.length) return { s: 'd', t: dc === g.files.length ? `✓ ${tr('Downloaded', 'Скачано')} (${dc})` : `✓ ${tr('In queue', 'В очереди')} (${iq + dc})` };
}
return null;
}
function slskApplyBtn(b, st, dt, dc) {
b.disabled = !!(st && (st.s === 'p' || st.s === 'd'));
b.className = !st ? dc : st.s === 'p' ? 'btn sm slsk-busy' : st.s === 'd' ? 'btn sm slsk-done' : 'btn sm danger';
b.textContent = st ? st.t : dt;
}
function syncSlskBtns() {
document.querySelectorAll('#tab-slsk button[data-slsk-dir]').forEach((b) => slskApplyBtn(b, b._g ? slskDirSt(b._g) : slskQueuedDirs.get(b.dataset.slskDir), b._dt, b._dc));
document.querySelectorAll('#tab-slsk button[data-slsk-file]').forEach((b) => slskApplyBtn(b, slskFileSt(b.dataset.slskFile), b._dt, b._dc));
}
function slskClrQueued() {
for (const [k, v] of slskQueuedDirs) if (v.s !== 'p' && !v.ex) slskQueuedDirs.delete(k);
for (const [k, v] of slskQueuedFiles) if (v.s !== 'p' && !v.ex) slskQueuedFiles.delete(k);
}
async function slskPostDl(user, size, path) {
try { return await api('/api/slsk/download', { method: 'POST', body: JSON.stringify({ user, size, path }) }); }
catch (_) { return { ok: false, error: 'network' }; }
}
function slskMarkFile(fk, r) {
if (!r || !r.ok) { slskQueuedFiles.set(fk, { s: 'e', t: tr('Error — Retry', 'Ошибка — Повтор') }); return 'err'; }
if (r.skipped) {
const aq = r.reason === 'already_queued';
slskQueuedFiles.set(fk, { s: 'd', ex: !aq, t: aq ? '✓ ' + tr('In queue', 'В очереди') : '✓ ' + tr('Exists', 'Уже есть') });
return aq ? 'q' : 'ex';
}
slskQueuedFiles.set(fk, { s: 'd', t: '✓ ' + tr('Queued', 'В очереди') });
return 'ok';
}
function bindSlskFileBtn(b, u, sz, p, dc) {
const fk = `${u}\t${p}`;
b.dataset.slskFile = fk; b._dt = tr('Download', 'Скачать'); b._dc = dc;
slskApplyBtn(b, slskFileSt(fk), b._dt, b._dc);
b.onclick = async () => {
if (slskQueuedFiles.get(fk)?.s === 'p') return;
slskQueuedFiles.set(fk, { s: 'p', t: tr('Queuing…', 'В очередь…') });
syncSlskBtns();
slskMarkFile(fk, await slskPostDl(u, sz, p));
syncSlskBtns(); refreshSlskTransfers();
};
}
async function pollSlskResults() {
if (!slskSearchToken) return;
if (document.hidden || !$('tab-slsk').classList.contains('active')) return;
if (++slskPollCount > 20 && slskPollTimer) { clearInterval(slskPollTimer); slskPollTimer = null; return; }
try {
const d = await api(`/api/slsk/results?token=${slskSearchToken}`);
const res = d.results || [];
const sig = res.map((r) => `${r.user}\t${r.path}\t${r.slot_free ? 1 : 0}\t${r.queue || 0}`).join('\n');
if (sig === slskLastResSig && slskLastResults.length === res.length) return;
slskLastResSig = sig;
slskLastResults = res;
renderSlskResultRows($('slsk-res-body'), slskLastResults, $('slsk-search-filter').value);
} catch (_) {}
}
function formatTransferStatus(x, isDownload) {
const pct = x.size ? Math.min(100, Math.round((x.done / x.size) * 100)) : 0;
if (x.state === 'active') {
const verb = isDownload ? tr('Downloading', 'Качается') : tr('Uploading', 'Раздаётся');
const spd = x.speed ? ` · ${fmtBytes(x.speed)}/s` : '';
return { text: `${verb} · ${pct}% (${fmtBytes(x.done)} / ${fmtBytes(x.size)})${spd}`, cls: '', barPct: pct };
}
if (x.state === 'connecting') {
return { text: `${tr('Connecting...', 'Подключение...')} (${fmtBytes(x.size)})`, cls: 'muted', barPct: pct };
}
if (x.state === 'queued') {
let qtxt;
if (x.retry_in > 0) {
const why = x.error ? ` (${x.error})` : '';
qtxt = `${tr('Retry', 'Повтор')} ${x.retries || 1}/${x.max_retries || 3} ${tr('in', 'через')} ${x.retry_in}s${why}`;
} else if (x.place > 0) {
qtxt = `${tr('Queued', 'В очереди')} · #${x.place}`;
} else if (isDownload && x.queue_sent === false) {
qtxt = x.retries > 0
? `${tr('Retrying', 'Повтор')} ${x.retries}/${x.max_retries || 3}...`
: tr('Connecting to peer...', 'Подключение к пиру...');
} else {
qtxt = tr('Queued (waiting slot)', 'В очереди (ожидание слота)');
}
return { text: `${qtxt} · ${fmtBytes(x.size)}`, cls: x.retry_in > 0 ? 'err-txt' : 'muted', barPct: pct };
}
if (x.state === 'completed') {
return { text: `${isDownload ? tr('Completed', 'Скачано') : tr('Uploaded', 'Раздано')} · ${fmtBytes(x.size)}`, cls: 'ok-txt', barPct: 100 };
}
const label = x.state === 'denied' ? tr('Denied', 'Отклонено')
: x.state === 'cancelled' ? tr('Cancelled', 'Отменено')
: tr('Failed', 'Ошибка');
const rinfo = (isDownload && x.retries > 0 && x.state === 'failed') ? ` · ${x.retries}/${x.max_retries || 3}` : '';
return { text: `${label}${x.error ? ' (' + x.error + rinfo + ')' : ''} · ${pct}%`, cls: 'err-txt', barPct: 0 };
}
function updateTransferSummary(el, rows, isDownload) {
if (!el) return;
if (!rows.length) { el.textContent = ''; return; }
let active = 0, queued = 0, done = 0, failed = 0, spd = 0;
rows.forEach((x) => {
if (x.state === 'active' || x.state === 'connecting') { active++; spd += (x.speed || 0); }
else if (x.state === 'queued') queued++;
else if (x.state === 'completed') done++;
else failed++;
});
const parts = [];
if (active) parts.push(`${isDownload ? tr('Active', 'Качается') : tr('Active', 'Раздаётся')}: ${active}${spd ? ' (' + fmtBytes(spd) + '/s)' : ''}`);
if (queued) parts.push(`${tr('Queued', 'В очереди')}: ${queued}`);
if (done) parts.push(`${isDownload ? tr('Done', 'Скачано') : tr('Done', 'Готово')}: ${done}`);
if (failed) parts.push(`${tr('Failed', 'Ошибок')}: ${failed}`);
el.textContent = parts.join(' · ');
}
function renderTransferTable(tb, rows, emptyMsg, isDownload = false) {
tb.textContent = '';
if (!rows.length) {
const trEl = document.createElement('tr');
const td = document.createElement('td'); td.colSpan = 4; td.className = 'muted';
td.textContent = emptyMsg;
trEl.appendChild(td); tb.appendChild(trEl); return;
}
rows.forEach((x) => {
const trEl = document.createElement('tr');
const parts = (x.path || '').split('\\');
const fname = parts.pop() || x.path;
const folder = parts.slice(-1)[0] || '';
const tdF = document.createElement('td');
const fnDiv = document.createElement('div'); fnDiv.textContent = fname;
tdF.appendChild(fnDiv);
if (folder) {
const sub = document.createElement('div'); sub.className = 't-sub'; sub.textContent = `📁 ${folder}`;
tdF.appendChild(sub);
}
const tdU = document.createElement('td'); tdU.textContent = x.user;
const tdP = document.createElement('td');
const st = formatTransferStatus(x, isDownload);
const stDiv = document.createElement('div');
if (st.cls) stDiv.className = st.cls;
stDiv.textContent = st.text;
tdP.appendChild(stDiv);
if (x.state === 'active' || x.state === 'completed' || (x.state === 'connecting' && st.barPct > 0)) {
const bar = document.createElement('div'); bar.className = 't-bar';
const fill = document.createElement('div');
fill.className = 't-bar-fill' + (x.state === 'completed' ? ' done' : '');
fill.style.width = `${st.barPct}%`;
bar.appendChild(fill);
tdP.appendChild(bar);
}
trEl.append(tdF, tdU, tdP);
const tdA = document.createElement('td');
const act = document.createElement('div');
act.className = 'actions';
if (isDownload && (x.state === 'failed' || x.state === 'denied' || x.state === 'cancelled')) {
const retryBtn = document.createElement('button');
retryBtn.className = 'btn ghost sm'; retryBtn.textContent = '↻';
retryBtn.title = tr('Retry download', 'Повторить загрузку');
retryBtn.onclick = async () => {
retryBtn.disabled = true;
await api('/api/slsk/transfer/cancel', { method: 'POST', body: JSON.stringify({ id: x.id }) });
await api('/api/slsk/download', { method: 'POST', body: JSON.stringify({ user: x.user, size: x.size, path: x.path }) });
refreshSlskTransfers();
};
act.appendChild(retryBtn);
}
const btn = document.createElement('button');
btn.className = 'btn ghost sm'; btn.textContent = '×';
btn.title = (x.state === 'queued' || x.state === 'connecting' || x.state === 'active')
? tr('Cancel', 'Отменить') : tr('Remove', 'Убрать');
btn.onclick = async () => {
await api('/api/slsk/transfer/cancel', { method: 'POST', body: JSON.stringify({ id: x.id }) });
if (isDownload) {
slskQueuedFiles.delete(`${x.user}\t${x.path}`);
const pts = (x.path || '').split('\\'); pts.pop();
const dk = `${x.user}\t${pts.join('\\')}`;
if (slskQueuedDirs.get(dk)?.s !== 'p') slskQueuedDirs.delete(dk);
}
refreshSlskTransfers();
};
act.appendChild(btn);
tdA.appendChild(act);
trEl.appendChild(tdA); tb.appendChild(trEl);
});
}
async function refreshSlskTransfers() {
try {
const d = await api('/api/slsk/transfers');
const dls = d.downloads || [];
const uls = d.uploads || [];
slskTransferMap.clear();
dls.forEach((x) => slskTransferMap.set(`${x.user}\t${x.path}`, x.state));
slskHasActiveTransfers = dls.some((x) => x.state === 'active' || x.state === 'connecting' || x.state === 'queued')
|| uls.some((x) => x.state === 'active' || x.state === 'connecting' || x.state === 'queued');
$('slsk-badge-dl').textContent = dls.length ? String(dls.length) : '';
$('slsk-badge-ul').textContent = uls.length ? String(uls.length) : '';
updateTransferSummary($('slsk-dl-meta'), dls, true);
updateTransferSummary($('slsk-ul-meta'), uls, false);
renderTransferTable($('slsk-dl-body'), dls, tr('No downloads.', 'Нет загрузок.'), true);
renderTransferTable($('slsk-ul-body'), uls, tr('No uploads.', 'Нет раздач.'), false);
syncSlskBtns();
} catch (_) {}
}

let activeWishId = 0;
let browseTimer = null;
function startBrowseUser(user) {
if (!user) return;
$('slsk-browse-user').value = user;
$('slsk-browse-meta').textContent = `${tr('Requesting shares from', 'Запрос шары у')} ${user}...`;
$('slsk-browse-body').textContent = '';
api('/api/slsk/browse', { method: 'POST', body: JSON.stringify({ user }) }).then((res) => {
if (!res.ok) { $('slsk-browse-meta').textContent = `${tr('Error', 'Ошибка')}: ${res.error || 'offline'}`; return; }
if (browseTimer) clearInterval(browseTimer);
browsePollCount = 0;
setTimeout(refreshSlskBrowse, 800);
browseTimer = setInterval(() => {
if (document.hidden || !$('tab-slsk').classList.contains('active')) return;
if (++browsePollCount > 15) { clearInterval(browseTimer); browseTimer = null; return; }
refreshSlskBrowse();
}, 2000);
}).catch(() => {});
}
async function refreshSlskBrowse() {
try {
const flt = ($('slsk-browse-filter').value || '').trim();
const qs = flt ? `?filter=${encodeURIComponent(flt)}` : '';
const d = await api(`/api/slsk/browse${qs}`, { signal: abortableSignal('slsk-browse') });
if (!d || !d.user) return;
if (d.ready && browseTimer) { clearInterval(browseTimer); browseTimer = null; }
$('slsk-browse-meta').textContent = d.loading
? `${tr('Loading shares from', 'Загрузка шары')} ${d.user}...`
: `${d.user}: ${d.total_files || 0} ${tr('files', 'файлов')} / ${d.total_dirs || 0} ${tr('folders', 'папок')}`;
const tb = $('slsk-browse-body');
tb.textContent = '';
const allFiles = d.files || [];
let rendered = 0;
let lastDir = null;
const BATCH = 600;
const appendBatch = () => {
const frag = document.createDocumentFragment();
const end = Math.min(allFiles.length, rendered + BATCH);
for (; rendered < end; rendered++) {
const f = allFiles[rendered];
if (f.dir !== lastDir) {
lastDir = f.dir;
const dtr = document.createElement('tr');
const dtd = document.createElement('td'); dtd.colSpan = 3;
dtd.style.fontWeight = '600';
dtd.textContent = `📁 ${f.dir}`;
const dact = document.createElement('td');
const dkey = `${d.user}\t${f.dir}`, dlDir = document.createElement('button');
dlDir.dataset.slskDir = dkey; dlDir._dt = tr('Download Folder', 'Скачать папку'); dlDir._dc = 'btn sm';
slskApplyBtn(dlDir, slskQueuedDirs.get(dkey), dlDir._dt, dlDir._dc);
dlDir.onclick = async () => {
if (slskQueuedDirs.get(dkey)?.s === 'p') return;
slskQueuedDirs.set(dkey, { s: 'p', t: tr('Queuing…', 'В очередь…') }); syncSlskBtns();
let res;
try { res = await api('/api/slsk/download/dir', { method: 'POST', body: JSON.stringify({ user: d.user, dir: f.dir }) }); }
catch (_) { res = { ok: false }; }
if (res && res.ok) {
const q = res.queued || 0, sk = res.skipped || 0;
slskQueuedDirs.set(dkey, { s: 'd', ex: !q && sk > 0, t: (!q && sk) ? `✓ ${tr('Already exists', 'Уже скачано')} (${sk})` : sk ? `✓ ${tr('Queued', 'В очереди')} (${q}), ${tr('skip', 'проп.')} (${sk})` : `✓ ${tr('Queued', 'В очереди')} (${q})` });
} else slskQueuedDirs.set(dkey, { s: 'e', t: tr('Error — Retry', 'Ошибка — Повтор') });
syncSlskBtns(); refreshSlskTransfers();
};
dact.appendChild(dlDir); dtr.append(dtd, dact); frag.appendChild(dtr);
}
const trEl = document.createElement('tr');
const qual = [f.bitrate ? `${f.bitrate}k` : '', f.duration ? `${Math.floor(f.duration / 60)}:${String(f.duration % 60).padStart(2, '0')}` : ''].filter(Boolean).join(' · ');
[`  🎵 ${f.name}`, fmtBytes(f.size), qual].forEach((val) => {
const td = document.createElement('td'); td.textContent = val; trEl.appendChild(td);
});
const tdA = document.createElement('td'), btn = document.createElement('button');
bindSlskFileBtn(btn, d.user, f.size, f.path, 'btn primary sm');
tdA.appendChild(btn); trEl.appendChild(tdA); frag.appendChild(trEl);
}
if (rendered < allFiles.length) {
const mtr = document.createElement('tr');
const mtd = document.createElement('td'); mtd.colSpan = 4; mtd.style.textAlign = 'center';
const mbtn = document.createElement('button');
mbtn.type = 'button'; mbtn.className = 'btn sm';
mbtn.textContent = `${tr('Show more', 'Показать ещё')} (${allFiles.length - rendered})`;
mbtn.onclick = () => { mtr.remove(); appendBatch(); };
mtd.appendChild(mbtn); mtr.appendChild(mtd); frag.appendChild(mtr);
}
tb.appendChild(frag);
};
appendBatch();
} catch (_) {}
}
function renderSlskResultRows(box, list, filterText = '') {
box.textContent = '';
const flt = (filterText || '').trim().toLowerCase();
const groups = new Map();
(list || []).forEach((r) => {
if (flt && !(r.path || '').toLowerCase().includes(flt) && !(r.user || '').toLowerCase().includes(flt)) return;
const parts = (r.path || '').split('\\');
const fname = parts.pop() || r.path || '';
const fullDir = parts.join('\\');
const shortDir = parts.slice(-2).join(' / ') || fullDir || '/';
const key = `${r.user}\t${fullDir}`;
let g = groups.get(key);
if (!g) {
g = { key, user: r.user, fullDir, shortDir, files: [], totalBytes: 0, maxBr: 0, sr: 0, bd: 0, slot_free: !!r.slot_free, queue: r.queue || 0, speed: r.speed || 0 };
groups.set(key, g);
}
g.files.push({ ...r, fname });
g.totalBytes += (r.size || 0);
if ((r.bitrate || 0) > g.maxBr) g.maxBr = r.bitrate;
if (r.sample_rate && !g.sr) g.sr = r.sample_rate;
if (r.bit_depth && !g.bd) g.bd = r.bit_depth;
});

const sorted = Array.from(groups.values()).sort((a, b) =>
(b.slot_free - a.slot_free) || (b.files.length - a.files.length) || (b.maxBr - a.maxBr) || (b.speed - a.speed)
);
if (box.id === 'slsk-res-body') {
const totalFiles = sorted.reduce((acc, g) => acc + g.files.length, 0);
$('slsk-search-msg').textContent = `${sorted.length} ${tr('folders', 'папок')} · ${totalFiles} ${tr('files', 'файлов')}`;
}
if (!sorted.length) {
const emp = document.createElement('div');
emp.className = 'muted';
emp.textContent = tr('No matching folders.', 'Подходящих папок не найдено.');
box.appendChild(emp);
return;
}

const frag = document.createDocumentFragment();
sorted.forEach((g) => {
const card = document.createElement('div');
card.className = 'grp-box';
const isOpen = slskOpenGroups.has(g.key);

const head = document.createElement('div');
head.className = 'grp-head';
const left = document.createElement('div');
left.style.flex = '1';
const title = document.createElement('div');
title.className = 'grp-title';
title.textContent = `${isOpen ? '▾' : '▸'} 📁 ${g.shortDir}`;
const meta = document.createElement('div');
meta.className = 'grp-meta';
const qual = [g.maxBr ? `${g.maxBr}k` : '', g.sr ? `${(g.sr / 1000).toFixed(1)}kHz` : '', g.bd ? `${g.bd}b` : ''].filter(Boolean).join('/');
const slotTxt = g.slot_free ? tr('free slot', 'слот свободен') : `${tr('queue', 'очередь')}:${g.queue}`;
const spdTxt = g.speed ? `${fmtBytes(g.speed)}/s` : '';
[g.user, `${g.files.length} ${tr('files', 'файлов')}`, fmtBytes(g.totalBytes), qual, slotTxt, spdTxt].filter(Boolean).forEach((t, idx) => {
const sp = document.createElement('span');
if (idx === 4 && g.slot_free) sp.className = 'ok-txt';
sp.textContent = t;
meta.appendChild(sp);
});
left.append(title, meta);

const acts = document.createElement('div');
acts.className = 'actions';
const dlAll = document.createElement('button');
dlAll.type = 'button'; dlAll.dataset.slskDir = g.key; dlAll._g = g;
dlAll._dt = `${tr('Download Folder', 'Скачать папку')} (${g.files.length})`; dlAll._dc = 'btn primary sm';
slskApplyBtn(dlAll, slskDirSt(g), dlAll._dt, dlAll._dc);
dlAll.onclick = async (ev) => {
ev.stopPropagation();
if (slskQueuedDirs.get(g.key)?.s === 'p') return;
slskQueuedDirs.set(g.key, { s: 'p', t: `${tr('Queuing…', 'В очередь…')} 0/${g.files.length}` }); syncSlskBtns();
const c = { ok: 0, q: 0, ex: 0, err: 0 }; let em = '';
for (let i = 0; i < g.files.length; i++) {
const f = g.files[i], r = await slskPostDl(f.user, f.size, f.path);
const k = slskMarkFile(`${f.user}\t${f.path}`, r);
c[k]++; if (k === 'err') em = (r && r.error) || 'error';
slskQueuedDirs.set(g.key, { s: 'p', t: `${tr('Queuing…', 'В очередь…')} ${i + 1}/${g.files.length}` }); syncSlskBtns();
}
if (c.err && !c.ok && !c.q && !c.ex) slskQueuedDirs.set(g.key, { s: 'e', t: em === 'queue_full' ? tr('Queue full — Retry', 'Очередь полна — Повтор') : tr('Error — Retry', 'Ошибка — Повтор') });
else if (!c.ok && !c.q && c.ex) slskQueuedDirs.set(g.key, { s: 'd', ex: true, t: `✓ ${tr('Already exists', 'Уже скачано')} (${c.ex})` });
else {
let t = `✓ ${c.ok ? tr('Queued', 'В очереди') : tr('In queue', 'В очереди')} (${c.ok + c.q})`;
if (c.ex) t += `, ${tr('exists', 'есть')} (${c.ex})`;
if (c.err) t += `, ${tr('err', 'ош.')} (${c.err})`;
slskQueuedDirs.set(g.key, { s: 'd', t });
}
syncSlskBtns(); refreshSlskTransfers();
};
const brw = document.createElement('button');
brw.type = 'button'; brw.className = 'btn sm'; brw.textContent = tr('Shares', 'Шара');
brw.onclick = (ev) => {
ev.stopPropagation();
selectSlskTab('browse');
startBrowseUser(g.user);
};
const pm = document.createElement('button');
pm.type = 'button'; pm.className = 'btn ghost sm'; pm.textContent = tr('PM', 'Чат');
pm.onclick = (ev) => {
ev.stopPropagation();
selectSlskTab('messages');
$('slsk-pm-user').value = g.user;
$('slsk-pm-msg').focus();
};
acts.append(dlAll, brw, pm);
head.append(left, acts);

const fwrap = document.createElement('div');
fwrap.className = 'grp-files table-wrap' + (isOpen ? '' : ' hidden');
let built = false;
const populateFiles = () => {
if (built) return;
built = true;
const tbl = document.createElement('table');
tbl.className = 'tbl';
const tb = document.createElement('tbody');
g.files.sort((a, b) => a.fname.localeCompare(b.fname)).forEach((f) => {
const trEl = document.createElement('tr');
const fq = [f.bitrate ? `${f.bitrate}k` : '', f.duration ? `${Math.floor(f.duration / 60)}:${String(f.duration % 60).padStart(2, '0')}` : ''].filter(Boolean).join(' · ');
[`🎵 ${f.fname}`, fmtBytes(f.size), fq].forEach((val) => {
const td = document.createElement('td'); td.textContent = val; trEl.appendChild(td);
});
const tdA = document.createElement('td');
tdA.style.textAlign = 'right';
const btn = document.createElement('button');
btn.type = 'button'; bindSlskFileBtn(btn, f.user, f.size, f.path, 'btn sm');
tdA.appendChild(btn); trEl.appendChild(tdA); tb.appendChild(trEl);
});
tbl.appendChild(tb);
fwrap.appendChild(tbl);
};
if (isOpen) populateFiles();

head.onclick = () => {
const nowOpen = fwrap.classList.toggle('hidden') === false;
if (nowOpen) { populateFiles(); slskOpenGroups.add(g.key); }
else slskOpenGroups.delete(g.key);
title.textContent = `${nowOpen ? '▾' : '▸'} 📁 ${g.shortDir}`;
};

card.append(head, fwrap);
frag.appendChild(card);
});
box.appendChild(frag);
}
async function loadWishHits(id, query) {
activeWishId = id;
try {
const d = await api(`/api/slsk/wishlist/results?id=${id}`);
$('slsk-wish-hits-wrap').classList.remove('hidden');
$('slsk-wish-hits-hdr').textContent = `${tr('Wishlist hits for', 'Найдено по запросу')} "${query}" (${(d.results || []).length})`;
renderSlskResultRows($('slsk-wish-hits-body'), d.results || []);
} catch (_) {}
}
async function refreshSlskWishlist() {
try {
const d = await api('/api/slsk/wishlist');
$('slsk-wish-meta').textContent = `${tr('Interval', 'Интервал')}: ${Math.round((d.interval || 720) / 60)}m${d.next_in ? ` · ${tr('next in', 'след. через')} ${d.next_in}s` : ''}`;
const box = $('slsk-wish-list');
box.textContent = '';
const items = d.items || [];
$('slsk-badge-wish').textContent = items.length ? String(items.length) : '';
if (!items.length) { box.textContent = tr('No wishlist queries yet.', 'Список желаний пуст.'); return; }
items.forEach((it) => {
const row = document.createElement('div');
row.style.cssText = 'display:flex;justify-content:space-between;align-items:center;gap:8px;padding:4px 0';
const lbl = document.createElement('span');
lbl.textContent = `${it.query} — ${it.hits || 0} ${tr('hits', 'найдено')}`;
const acts = document.createElement('span');
acts.style.cssText = 'display:flex;gap:6px';
const view = document.createElement('button');
view.type = 'button'; view.className = 'btn sm'; view.textContent = tr('Results', 'Результаты');
view.onclick = () => loadWishHits(it.id, it.query);
const del = document.createElement('button');
del.type = 'button'; del.className = 'btn sm danger'; del.textContent = '×';
del.onclick = async () => {
await api('/api/slsk/wishlist', { method: 'POST', body: JSON.stringify({ delete_id: it.id }) });
if (activeWishId === it.id) { activeWishId = 0; $('slsk-wish-hits-wrap').classList.add('hidden'); }
refreshSlskWishlist();
};
acts.append(view, del); row.append(lbl, acts); box.appendChild(row);
});
} catch (_) {}
}
async function refreshSlskChat() {
try {
const d = await api('/api/slsk/chat');
const pmBox = $('slsk-pm-log');
pmBox.textContent = '';
const pms = d.pm || [];
$('slsk-badge-pm').textContent = pms.length ? String(pms.length) : '';
if (!pms.length) {
pmBox.textContent = tr('No private messages yet.', 'Личных сообщений пока нет.');
} else {
pms.forEach((m) => {
const row = document.createElement('div');
row.style.cssText = 'padding:3px 0;border-bottom:1px solid var(--border)';
const who = m.from_me ? `${tr('You', 'Вы')} → ${m.peer}` : m.peer;
row.textContent = `[${who}] ${m.text}`;
if (!m.from_me) {
row.style.cursor = 'pointer';
row.onclick = () => { $('slsk-pm-user').value = m.peer; $('slsk-pm-msg').focus(); };
}
pmBox.appendChild(row);
});
pmBox.scrollTop = pmBox.scrollHeight;
}
} catch (_) {}
}

$('btn-storage-refresh').onclick = () => { refreshStorage(); refreshFsck(); };

let fsckTimer = null;
let lastFsckScheduled = false;
function renderFsck(d) {
if (!d || !d.ok) return;
lastFsckScheduled = !!d.scheduled_on_boot;
$('fsck-auto-en').checked = d.auto_enabled !== false;
$('btn-fsck-quick').disabled = !!d.running;
$('btn-fsck-full').disabled = !!d.running;
$('btn-fsck-sched').textContent = lastFsckScheduled
? tr('Cancel Scheduled Boot Check', 'Отменить проверку при перезагрузке')
: tr('Schedule Check on Next Reboot', 'Проверить при следующей перезагрузке');
const ban = $('fsck-banner');
if (d.running) {
ban.textContent = tr('⏳ Filesystem check is running on /mnt/data (data services paused)...', '⏳ Идёт проверка /mnt/data (сервисы данных на паузе)...');
ban.className = 'warn-txt';
} else if (d.unclean_last_boot) {
ban.textContent = tr('⚠ Previous shutdown was NOT graceful (auto-check ran on boot).', '⚠ Предыдущее выключение было нештатным (при загрузке выполнена автопроверка).');
ban.className = 'warn-txt';
} else if (lastFsckScheduled) {
ban.textContent = tr('📅 Full EXT4 check is scheduled for the next reboot.', '📅 Запланирована полная проверка EXT4 при следующей перезагрузке.');
ban.className = 'ok-txt';
} else {
ban.textContent = tr('✓ Last shutdown was clean.', '✓ Последнее выключение было штатным.');
ban.className = 'ok-txt';
}
const rows = [];
(d.partitions || []).forEach((p) => {
if (!p.present) return;
const stCls = (p.state === 'clean' && (!p.errors || p.errors === 0)) ? 'ok-txt' : 'err-txt';
const detail = `${p.state}${p.errors > 0 ? ` (${p.errors} err)` : ''} · ${tr('mounts', 'монтир.')} ${p.mount_count}${p.last_checked ? ` · ${p.last_checked}` : ''}`;
rows.push([`${p.mount} (${p.dev})`, detail, stCls]);
});
const last = d.last || {};
if (last.status && last.status !== 'idle') {
const lcls = (last.status === 'clean' || last.status === 'repaired') ? 'ok-txt' : (last.status === 'running' ? 'warn-txt' : 'err-txt');
rows.push([tr('Last Check Result', 'Последняя проверка'), `${last.status.toUpperCase()} (${last.mode || 'quick'}, ${last.trigger || 'manual'}) — ${last.msg || ''}`, lcls]);
}
fillKv($('fsck-detail'), rows);
const logEl = $('fsck-log');
if (d.log && d.log.trim()) {
logEl.style.display = '';
logEl.textContent = d.log;
logEl.scrollTop = logEl.scrollHeight;
} else {
logEl.style.display = 'none';
}
if (d.running && !fsckTimer) {
fsckTimer = setInterval(() => { if (!document.hidden) refreshFsck(); }, 2000);
} else if (!d.running && fsckTimer) {
clearInterval(fsckTimer);
fsckTimer = null;
refreshStorage();
}
}
async function refreshFsck() {
try {
const d = await api('/api/storage/fsck');
if (d) renderFsck(d);
} catch (_) {}
}
$('fsck-auto-en').onchange = async () => {
const res = await api('/api/storage/fsck', {
method: 'POST',
body: JSON.stringify({ action: 'config', auto_enabled: $('fsck-auto-en').checked ? 1 : 0 })
});
if (res && res.ok) { renderFsck(res); $('fsck-msg').textContent = tr('Saved.', 'Сохранено.'); }
};
$('btn-fsck-quick').onclick = async () => {
if (!confirm(tr('Temporarily pause Samba/Soulseek/Debrid to unmount and run quick e2fsck on /mnt/data?', 'Временно остановить Samba/Soulseek/Debrid для отмонтирования и быстрой проверки /mnt/data?'))) return;
$('fsck-msg').textContent = tr('Starting quick check...', 'Запуск быстрой проверки...');
const res = await api('/api/storage/fsck', { method: 'POST', body: JSON.stringify({ action: 'run_quick' }) });
$('fsck-msg').textContent = (res && res.ok) ? tr('Check started.', 'Проверка запущена.') : `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
setTimeout(refreshFsck, 400);
};
$('btn-fsck-full').onclick = async () => {
if (!confirm(tr('Full deep check of 8 TB /mnt/data can take 1–2 minutes while Samba/Soulseek/Debrid are paused. Continue?', 'Полная проверка 8 ТБ /mnt/data может занять 1–2 минуты (Samba/Soulseek/Debrid будут на паузе). Продолжить?'))) return;
$('fsck-msg').textContent = tr('Starting full deep check...', 'Запуск полной проверки...');
const res = await api('/api/storage/fsck', { method: 'POST', body: JSON.stringify({ action: 'run_full' }) });
$('fsck-msg').textContent = (res && res.ok) ? tr('Full check started.', 'Полная проверка запущена.') : `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
setTimeout(refreshFsck, 400);
};
$('btn-fsck-sched').onclick = async () => {
const act = lastFsckScheduled ? 'unschedule' : 'schedule';
const res = await api('/api/storage/fsck', { method: 'POST', body: JSON.stringify({ action: act }) });
if (res && res.ok) { renderFsck(res); $('fsck-msg').textContent = lastFsckScheduled ? tr('Scheduled for next reboot.', 'Запланировано на перезагрузку.') : tr('Cancelled.', 'Отменено.'); }
};
$('btn-net-scan').onclick = async () => {
const box = $('net-scan-list');
box.textContent = 'Scanning 5 GHz & 2.4 GHz...';
try {
const res = await api('/api/network/scan');
box.textContent = '';
const nets = res.networks || [];
if (!nets.length) { box.textContent = 'No networks found.'; return; }
nets.forEach((n) => {
const row = document.createElement('div');
row.style.cssText = 'display:flex;justify-content:space-between;align-items:center;gap:8px;padding:3px 0';
const lbl = document.createElement('span');
lbl.textContent = `${n.ssid} (${(n.band || '').toUpperCase()}, ${n.signal || '?'} dBm)`;
const sel = document.createElement('button');
sel.type = 'button'; sel.className = 'btn sm'; sel.textContent = 'Select';
sel.onclick = () => {
$('sta-ssid').value = n.ssid;
if (n.band === '5g' || n.band === '2g') $('sta-band').value = n.band;
$('sta-pass').focus();
};
row.append(lbl, sel);
box.appendChild(row);
});
} catch (_) { box.textContent = 'Scan failed.'; }
};
$('wifi-connect-form').onsubmit = async (ev) => {
ev.preventDefault();
$('wifi-msg').textContent = 'Connecting (up to 15s)...';
const res = await api('/api/network/connect', {
method: 'POST',
body: JSON.stringify({ ssid: $('sta-ssid').value.trim(), password: $('sta-pass').value, band: $('sta-band').value })
});
if (res.ok && res.sta_connected && res.sta_ip) {
$('wifi-msg').textContent = `Connected to ${res.sta_ssid} — http://${res.sta_ip}/`;
} else if (res.ok) {
$('wifi-msg').textContent = `Saved ${res.sta_ssid}. Waiting for DHCP...`;
} else {
$('wifi-msg').textContent = `Error: ${res.error || 'connect_failed'}`;
}
if (res.ok) renderNetwork(res);
};
$('btn-net-disconnect').onclick = async () => {
$('wifi-msg').textContent = 'Disconnecting...';
const res = await api('/api/network/disconnect', { method: 'POST' });
$('wifi-msg').textContent = res.ok ? 'Disconnected (dual-band AP active).' : 'Failed';
refreshNetwork();
};
if ($('net-ap-auto-off')) {
$('net-ap-auto-off').onchange = async () => {
const wantOff = $('net-ap-auto-off').checked;
const msg = $('net-ap-msg');
if (wantOff && lastNetStatus && lastNetStatus.sta_connected && lastNetStatus.sta_ip &&
window.location.hostname === (lastNetStatus.ap_ip || '192.168.60.1')) {
const ok = confirm(tr(
`Local AP (${lastNetStatus.ap_ip || '192.168.60.1'}) will turn off now. Reconnect via https://${lastNetStatus.sta_ip}/ — continue?`,
`Локальная точка доступа (${lastNetStatus.ap_ip || '192.168.60.1'}) сейчас отключится. Подключайтесь по адресу https://${lastNetStatus.sta_ip}/ — продолжить?`
));
if (!ok) { $('net-ap-auto-off').checked = false; return; }
}
msg.textContent = tr('Applying...', 'Применение...');
try {
const res = await api('/api/network/ap', {
method: 'POST',
body: JSON.stringify({ ap_auto_off: wantOff ? 1 : 0 }),
});
if (res && res.ok) {
renderNetwork(res);
if (wantOff && !res.sta_connected) {
msg.textContent = tr(
'Saved. AP stays active until connected to home Wi-Fi.',
'Сохранено. Точка доступа останется активной до подключения к домашней сети.'
);
} else {
msg.textContent = wantOff
? tr('Local AP disabled (auto-fallback active if Wi-Fi drops).', 'Точка доступа отключена (автовосстановление активно при потере связи).')
: tr('Local AP enabled.', 'Точка доступа включена.');
}
} else {
$('net-ap-auto-off').checked = !wantOff;
msg.textContent = `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
}
} catch (_) {
msg.textContent = tr('Connection switched — reconnect via home IP.', 'Соединение переключено — откройте интерфейс по IP домашней сети.');
}
};
}
$('btn-import-start').onclick = async () => {
const btn = $('btn-import-start');
if (btn) btn.disabled = true;
setImportMsg('', 'muted');
importKickTicks = 6;
await api('/api/import/start', { method: 'POST' });
setTimeout(() => refreshImport(true), 400);
};
if ($('btn-import-stop')) {
$('btn-import-stop').onclick = async () => {
if (importActionBusy) return;
importActionBusy = true;
if ($('btn-import-stop')) $('btn-import-stop').disabled = true;
if ($('btn-import-eject')) $('btn-import-eject').disabled = true;
setImportMsg(tr('Stopping import…', 'Останавливаем импорт…'), 'warn-txt');
try {
const r = await api('/api/import/stop', { method: 'POST', body: '{}' });
if (r && r.ok) {
setImportMsg(
r.was_running
? tr('Import stopped. Card stays mounted — click Eject Card before removing.', 'Импорт остановлен. Карта остаётся смонтированной — нажмите «Извлечь карту» перед извлечением.')
: tr('No active import was running.', 'Активный импорт не запущен.'),
'ok-txt'
);
} else {
setImportMsg(`${tr('Failed to stop import: ', 'Не удалось остановить импорт: ')}${(r && r.error) || 'error'}`, 'err-txt');
}
} catch (_) {
setImportMsg(tr('Failed to stop import.', 'Не удалось остановить импорт.'), 'err-txt');
} finally {
importActionBusy = false;
await refreshImport(true);
}
};
}
if ($('btn-import-eject')) {
$('btn-import-eject').onclick = async () => {
if (importActionBusy) return;
const isRunning = (lastImportState === 'running' || !!sdState.importing);
if (isRunning) {
const ok = confirm(tr(
'Import is currently running. Stop the import and safely eject the card?',
'Сейчас идёт импорт. Остановить импорт и безопасно извлечь карту?'
));
if (!ok) return;
}
importActionBusy = true;
if ($('btn-import-eject')) $('btn-import-eject').disabled = true;
if ($('btn-import-stop')) $('btn-import-stop').disabled = true;
setImportMsg(
isRunning
? tr('Stopping import and ejecting card…', 'Останавливаем импорт и извлекаем карту…')
: tr('Ejecting card…', 'Извлекаем карту…'),
'warn-txt'
);
try {
const r = await api('/api/import/eject', {
method: 'POST',
body: JSON.stringify(isRunning ? { stop: true } : {}),
});
if (r && r.ok && !r.mounted && !r.usb_mounted) {
setImportMsg(tr('Card ejected — safe to remove.', 'Карта извлечена — можно безопасно вытащить.'), 'ok-txt');
} else {
const err = (r && r.error) || 'eject_failed';
setImportMsg(`${tr('Could not eject card: ', 'Не удалось извлечь карту: ')}${err}`, 'err-txt');
}
} catch (_) {
setImportMsg(tr('Could not eject card.', 'Не удалось извлечь карту.'), 'err-txt');
} finally {
importActionBusy = false;
await refreshImport(true);
}
};
}
if ($('btn-import-refresh')) $('btn-import-refresh').onclick = () => { setImportMsg('', 'muted'); refreshImport(true); };
$('pw-form').onsubmit = async (ev) => {
ev.preventDefault();
const curPw = $('pw-cur').value;
const newPw = $('pw-new').value;
const newPw2 = $('pw-new2') ? $('pw-new2').value : newPw;
const msgEl = $('pw-msg');
if (newPw !== newPw2) {
msgEl.className = 'err-txt';
msgEl.textContent = tr('New passwords do not match.', 'Новые пароли не совпадают.');
return;
}
if (newPw.length < 6) {
msgEl.className = 'err-txt';
msgEl.textContent = tr('Password must be at least 6 characters.', 'Пароль должен быть не короче 6 символов.');
return;
}
msgEl.className = 'muted';
const res = await api('/api/auth/password', {
method: 'POST',
body: JSON.stringify({ current_password: curPw, new_password: newPw, confirm_password: newPw2 })
});
if (res.ok) {
msgEl.className = 'ok-txt';
msgEl.textContent = tr('Password updated.', 'Пароль обновлён.');
$('pw-cur').value = '';
$('pw-new').value = '';
if ($('pw-new2')) $('pw-new2').value = '';
checkDefaultCredStatus();
} else {
msgEl.className = 'err-txt';
const errMap = {
wrong_current_password: tr('Wrong current password.', 'Неверный текущий пароль.'),
password_too_short: tr('Password must be at least 6 characters.', 'Пароль должен быть не короче 6 символов.'),
password_mismatch: tr('New passwords do not match.', 'Новые пароли не совпадают.'),
};
msgEl.textContent = errMap[res.error] || `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
}
};
$('ssh-form').onsubmit = async (ev) => {
ev.preventDefault();
const res = await api('/api/system/ssh', {
method: 'POST',
body: JSON.stringify({ enabled: $('ssh-en').checked ? 1 : 0, password_auth: $('ssh-pw').checked ? 1 : 0 })
});
$('ssh-msg').textContent = res.ok ? 'Saved.' : `Error: ${res.error || 'failed'}`;
renderSsh(res);
refreshServices();
};
$('ssh-key-form').onsubmit = async (ev) => {
ev.preventDefault();
const res = await api('/api/system/ssh/keys', {
method: 'POST',
body: JSON.stringify({ key: $('ssh-key-in').value.trim() })
});
if (res.ok) { $('ssh-key-in').value = ''; $('ssh-msg').textContent = 'Key added.'; renderSsh(res); }
else $('ssh-msg').textContent = `Error: ${res.error || 'invalid_key'}`;
};
$('tls-form').onsubmit = async (ev) => {
ev.preventDefault();
const res = await api('/api/system/tls', {
method: 'POST',
body: JSON.stringify({ force_https: $('tls-force').checked ? 1 : 0 })
});
$('tls-msg').textContent = res.ok ? tr('Saved.', 'Сохранено.') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
if (res.ok) renderTls(res);
};
let batpSyncedOnce = false;
let idlePoSyncedOnce = false;
function renderIdlePoweroff(hw) {
const det = $('idle-po-detail');
if (!det) return;
const mins = Number(hw.idle_poweroff_min || 0);
const idleSec = Number(hw.idle_seconds || 0);
const busy = hw.idle_busy_reason || '';
const onUsb = !!(hw.charging || hw.ac_present);
let stTxt;
let stCls = '';
if (mins <= 0) {
stTxt = tr('Disabled', 'Отключено');
} else if (onUsb || busy === 'usb_power') {
stTxt = tr(`Armed (${mins} min) — paused on USB power`, `Активно (${mins} мин) — пауза от USB`);
stCls = 'ok-txt';
} else if (busy) {
stTxt = tr(`Armed (${mins} min) — active: ${busy}`, `Активно (${mins} мин) — занято: ${busy}`);
stCls = 'ok-txt';
} else {
const mIdle = Math.floor(idleSec / 60);
stTxt = tr(`Battery idle ${mIdle} / ${mins} min`, `Простой от батареи: ${mIdle} / ${mins} мин`);
}
fillKv(det, [[tr('Auto-Poweroff Status', 'Статус таймера'), stTxt, stCls]]);
if (!idlePoSyncedOnce && $('idle-po-min')) {
idlePoSyncedOnce = true;
$('idle-po-min').value = String(mins);
}
}
function renderBatProtect(hw) {
renderIdlePoweroff(hw);
const det = $('batp-detail');
if (!det) return;
const sup = !!hw.bat_protect_supported;
const m = Number(hw.bat_protect_mode || 0);
const paused = !!hw.bat_protect_paused;
const modeTxt = m === 0 ? tr('Off (100%)', 'Выкл (100%)')
: m === 1 ? tr('Basic (100% / 95%)', 'Базовый (100% / 95%)')
: m === 2 ? tr('Maximum (80% / 75%)', 'Максимальный (80% / 75%)')
: `${tr('Custom', 'Свой')} (${m}% / ${m - 5}%)`;
const onUsb = !!(hw.charging || hw.ac_present);
const stateTxt = !onUsb
? (paused
? tr('On battery (charge limit armed above threshold)', 'От батареи (лимит заряда взведён выше порога)')
: tr('On battery (charging allowed when plugged in)', 'От батареи (заряд разрешён при подключении)'))
: (paused
? tr('PAUSED — charging stopped (USB NVDC power active)', 'ПАУЗА — заряд остановлен (питание от USB NVDC)')
: tr('Normal — charging allowed below threshold', 'Штатный — заряд разрешён ниже порога'));
det.textContent = `${tr('MCU Support', 'Поддержка MCU')}: ${sup ? tr('Active (patched STM32F0)', 'Активна (патч STM32F0)') : tr('Not detected (stock MCU)', 'Не обнаружена (сток MCU)')}\n${tr('Active Mode', 'Текущий режим')}: ${modeTxt}\n${tr('Charger State', 'Состояние зарядника')}: ${stateTxt}`;
if (!batpSyncedOnce && sup) {
batpSyncedOnce = true;
if (m >= 50 && m <= 99) {
$('batp-mode').value = 'custom';
$('batp-custom-val').value = String(m);
$('batp-custom-wrap').style.display = '';
} else {
$('batp-mode').value = String(m);
$('batp-custom-wrap').style.display = 'none';
}
}
}
$('batp-mode').onchange = () => {
$('batp-custom-wrap').style.display = $('batp-mode').value === 'custom' ? '' : 'none';
};
$('batp-form').onsubmit = async (ev) => {
ev.preventDefault();
const sel = $('batp-mode').value;
const mode = sel === 'custom' ? Math.max(50, Math.min(99, parseInt($('batp-custom-val').value, 10) || 80)) : parseInt(sel, 10);
$('batp-msg').textContent = tr('Applying...', 'Применение...');
const res = await api('/api/system/battery-protect', {
method: 'POST',
body: JSON.stringify({ mode })
});
if (res && res.ok) {
$('batp-msg').textContent = tr('Saved & applied to MCU.', 'Сохранено и применено в MCU.');
batpSyncedOnce = false;
if (res.hardware) renderBatProtect(res.hardware);
refreshOverview();
} else {
$('batp-msg').textContent = `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
}
};
if ($('idle-po-form')) {
$('idle-po-form').onsubmit = async (ev) => {
ev.preventDefault();
const minutes = parseInt($('idle-po-min').value, 10) || 0;
$('idle-po-msg').textContent = tr('Saving...', 'Сохранение...');
const res = await api('/api/system/idle-poweroff', {
method: 'POST',
body: JSON.stringify({ minutes }),
});
if (res && res.ok) {
$('idle-po-msg').textContent = minutes > 0
? tr(`Saved (${minutes} min).`, `Сохранено (${minutes} мин).`)
: tr('Disabled.', 'Выключено.');
idlePoSyncedOnce = false;
if (res.hardware) renderIdlePoweroff(res.hardware);
} else {
$('idle-po-msg').textContent = `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
}
};
}
if ($('time-form')) {
$('time-form').onsubmit = async (ev) => {
ev.preventDefault();
const sel = $('time-tz');
const opt = sel.options[sel.selectedIndex];
const tz_name = sel.value || 'UTC';
const tz_posix = (opt && opt.dataset.posix) || 'UTC0';
const ntp_server = ($('time-ntp').value || 'pool.ntp.org').trim();
const ntp_enabled = $('time-ntp-en').checked ? 1 : 0;
$('time-msg').textContent = tr('Saving...', 'Сохранение...');
const res = await api('/api/system/time', {
method: 'POST',
body: JSON.stringify({ action: 'config', tz_name, tz_posix, ntp_server, ntp_enabled }),
});
if (res && res.ok) {
renderTime(res);
$('time-msg').textContent = tr('Timezone & NTP settings saved.', 'Настройки времени сохранены.');
} else {
$('time-msg').textContent = `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
}
};
$('btn-time-sync').onclick = async () => {
$('time-msg').textContent = tr('Syncing via NTP...', 'Синхронизация по NTP...');
const res = await api('/api/system/time', {
method: 'POST',
body: JSON.stringify({ action: 'sync' }),
});
if (res && res.ok) {
renderTime(res);
$('time-msg').textContent = `${tr('Synced', 'Синхронизировано')} (${res.last_sync_src || 'ok'}).`;
} else {
$('time-msg').textContent = `${tr('Sync failed', 'Ошибка синхронизации')}: ${(res && res.error) || 'offline'}`;
}
};
$('btn-time-browser').onclick = async () => {
const tz = browserTzPair();
const epoch = Math.floor(Date.now() / 1000);
$('time-msg').textContent = tr('Setting time from browser...', 'Установка времени из браузера...');
const res = await api('/api/system/time', {
method: 'POST',
body: JSON.stringify({ action: 'set_browser', epoch, tz_name: tz.name, tz_posix: tz.posix }),
});
if (res && res.ok) {
renderTime(res);
$('time-msg').textContent = `${tr('Set from browser', 'Установлено из браузера')}: ${res.local_time} ${res.tz_abbr}`;
} else {
$('time-msg').textContent = `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
}
};
}
$('smb-form').onsubmit = async (ev) => {
ev.preventDefault();
const res = await api('/api/system/smb', {
method: 'POST',
body: JSON.stringify({
enabled: $('smb-en').checked ? 1 : 0,
encrypt: ($('smb-enc') && !$('smb-enc').checked) ? 0 : 1,
})
});
$('smb-msg').textContent = res.ok ? tr('Saved.', 'Сохранено.') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
if (res.ok) { renderSmb(res); refreshServices(); }
};
$('slsk-cfg-form').onsubmit = async (ev) => {
ev.preventDefault();
$('slsk-cfg-msg').textContent = tr('Saving...', 'Сохранение...');
const payload = {
enabled: $('slsk-en').checked ? 1 : 0,
username: $('slsk-user').value.trim(),
server: $('slsk-srv').value.trim(),
port: Number($('slsk-srv-port').value),
share_dir: $('slsk-share').value.trim(),
download_dir: $('slsk-dl').value.trim(),
incomplete_dir: $('slsk-inc').value.trim(),
listen_port: Number($('slsk-port').value),
upnp: $('slsk-upnp').checked ? 1 : 0,
upload_slots: Number($('slsk-slots').value),
pause_on_battery: $('slsk-bat').checked ? 1 : 0,
};
if ($('slsk-pass').value) payload.password = $('slsk-pass').value;
const res = await api('/api/slsk/config', { method: 'POST', body: JSON.stringify(payload) });
$('slsk-cfg-msg').textContent = res.ok ? tr('Saved.', 'Сохранено.') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
if (res.ok) { $('slsk-pass').value = ''; renderSlskStatus(res); refreshServices(); }
};
const triggerSlskPortCheck = async () => {
await api('/api/slsk/portcheck', { method: 'POST', body: '{}' });
refreshSlsk();
setTimeout(refreshSlsk, 2500);
setTimeout(refreshSlsk, 6000);
};
$('btn-slsk-portchk').onclick = triggerSlskPortCheck;
$('slsk-pill-port').onclick = triggerSlskPortCheck;
$('btn-slsk-rescan').onclick = async () => {
await api('/api/slsk/rescan', { method: 'POST' });
setTimeout(refreshSlsk, 500);
};
async function refreshSlskLogs() {
try {
const d = await api('/api/slsk/logs');
const box = $('slsk-log-box');
const lines = d.lines || [];
if (!lines.length) {
box.textContent = tr('No logs yet (enable daemon in Settings).', 'Логов пока нет (включите демон в Настройках).');
return;
}
box.textContent = lines.map((l) => {
const dt = l.ts ? new Date(l.ts * 1000).toTimeString().slice(0, 8) : '--:--:--';
return `[${dt}] ${l.msg}`;
}).join('\n');
box.scrollTop = box.scrollHeight;
} catch (_) {}
}
$('btn-slsk-logs-ref').onclick = refreshSlskLogs;
$('btn-slsk-logs-clr').onclick = async () => {
await api('/api/slsk/logs/clear', { method: 'POST' });
refreshSlskLogs();
};

$('btn-slsk-refresh').onclick = () => { refreshSlsk(); refreshSlskTransfers(); refreshSlskWishlist(); refreshSlskChat(); refreshSlskLogs(); if (slskSearchToken) pollSlskResults(); };
$('slsk-wish-form').onsubmit = async (ev) => {
ev.preventDefault();
const q = $('slsk-wish-in').value.trim();
if (!q) return;
await api('/api/slsk/wishlist', { method: 'POST', body: JSON.stringify({ query: q }) });
$('slsk-wish-in').value = '';
refreshSlskWishlist();
};
$('slsk-pm-form').onsubmit = async (ev) => {
ev.preventDefault();
const res = await api('/api/slsk/chat/pm', {
method: 'POST',
body: JSON.stringify({ user: $('slsk-pm-user').value.trim(), message: $('slsk-pm-msg').value.trim() })
});
$('slsk-pm-status').textContent = res.ok ? tr('Sent.', 'Отправлено.') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
if (res.ok) { $('slsk-pm-msg').value = ''; refreshSlskChat(); }
};
$('slsk-browse-form').onsubmit = (ev) => {
ev.preventDefault();
startBrowseUser($('slsk-browse-user').value.trim());
};
let slskBrowseFilterTimer = null;
$('slsk-browse-filter').oninput = () => {
clearTimeout(slskBrowseFilterTimer);
slskBrowseFilterTimer = setTimeout(refreshSlskBrowse, 200);
};
$('btn-slsk-clear').onclick = async () => {
await api('/api/slsk/transfer/cancel', { method: 'POST', body: JSON.stringify({ clear: 1, scope: 'dl' }) });
slskClrQueued();
refreshSlskTransfers();
};
$('btn-slsk-clear-fail').onclick = async () => {
await api('/api/slsk/transfer/cancel', { method: 'POST', body: JSON.stringify({ clear: 1, scope: 'dl_failed' }) });
slskClrQueued();
refreshSlskTransfers();
};
$('btn-slsk-clear-ul').onclick = async () => {
await api('/api/slsk/transfer/cancel', { method: 'POST', body: JSON.stringify({ clear: 1, scope: 'ul' }) });
refreshSlskTransfers();
};
$('btn-slsk-clear-ul-fail').onclick = async () => {
await api('/api/slsk/transfer/cancel', { method: 'POST', body: JSON.stringify({ clear: 1, scope: 'ul_failed' }) });
refreshSlskTransfers();
};
let slskSearchFilterTimer = null;
$('slsk-search-filter').oninput = () => {
clearTimeout(slskSearchFilterTimer);
slskSearchFilterTimer = setTimeout(() => {
renderSlskResultRows($('slsk-res-body'), slskLastResults, $('slsk-search-filter').value);
}, 180);
};
$('slsk-search-form').onsubmit = async (ev) => {
ev.preventDefault();
const q = $('slsk-query').value.trim();
if (!q) return;
slskOpenGroups.clear();
slskLastResSig = '';
slskLastResults = [];
$('slsk-res-body').textContent = '';
$('slsk-search-msg').textContent = tr('Searching...', 'Поиск...');
const res = await api('/api/slsk/search', { method: 'POST', body: JSON.stringify({ query: q }) });
if (res.ok && res.token) {
slskSearchToken = res.token;
slskPollCount = 0;
if (slskPollTimer) clearInterval(slskPollTimer);
setTimeout(pollSlskResults, 1200);
slskPollTimer = setInterval(pollSlskResults, 3000);
} else {
$('slsk-search-msg').textContent = `${tr('Error', 'Ошибка')}: ${res.error || 'offline'}`;
}
};

/* ---- Books Library, Folder Cards, Progress & Multi-Format Reader ---- */
let booksOffset = 0;
let booksDir = '';
let booksScanPoll = null;
const READER_FMTS = new Set(['epub', 'pdf', 'fb2', 'cbz', 'cbr', 'mobi']);

function fmtBookCount(n) {
if (lang !== 'ru') return `${n} ${n === 1 ? 'book' : 'books'}`;
const m10 = n % 10, m100 = n % 100;
if (m10 === 1 && m100 !== 11) return `${n} книга`;
if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) return `${n} книги`;
return `${n} книг`;
}

async function refreshBooksStatus() {
try {
const d = await api('/api/books/status');
if (!d || !d.ok) return;
$('books-pill-cnt').textContent = fmtBookCount(d.total_books || 0);
$('books-pill-auth').textContent = `${d.total_authors || 0} ${tr('authors', 'авторов')}`;
$('books-pill-sz').textContent = fmtBytes(d.total_bytes || 0);
$('books-pill-opds').textContent = d.opds_enabled ? 'OPDS ✓' : 'OPDS ✕';
$('books-pill-opds').className = 'pill ' + (d.opds_enabled ? 'ok-txt' : '');
if (d.books_dir) $('books-dir').value = d.books_dir;
$('books-opds-en').checked = !!d.opds_enabled;
$('books-ks-en').checked = !!d.kosync_enabled;
const base = location.origin;
fillKv($('books-endpoints'), [
['OPDS 1.2 + OPDS-PSE', `${base}/opds`, d.opds_enabled ? 'ok-txt' : ''],
[tr('Komga server', 'Сервер Komga'), base, d.opds_enabled ? 'ok-txt' : ''],
[tr('Shared comic progress', 'Общий прогресс комиксов'), tr('System → Security → App passwords → Komga. API key: username:password.', 'Система → Безопасность → Пароли приложений → Komga. Ключ API — логин:пароль.'), ''],
[tr('KOReader Sync Server URL', 'Сервер синхронизации KOReader'), `${base}/koreader`, d.kosync_enabled ? 'ok-txt' : ''],
]);
if (d.scanning) {
$('books-msg').textContent = tr('Scanning books...', 'Сканирование книг...');
if (!booksScanPoll) {
booksScanPoll = setInterval(async () => {
if (document.hidden) return;
const s2 = await api('/api/books/status');
if (!s2.scanning) {
clearInterval(booksScanPoll); booksScanPoll = null;
refreshBooksStatus(); loadBooks(booksOffset);
}
}, 1500);
}
}
} catch (_) {}
}

function renderBooksCrumbs(curDir, isSearch) {
const el = $('books-crumbs');
el.textContent = '';
if (!curDir && !isSearch) {
el.classList.add('hidden');
return;
}
el.classList.remove('hidden');
if (isSearch) {
const sp = document.createElement('span');
sp.className = 'muted';
sp.textContent = tr('Search results across all folders', 'Результаты поиска по всем папкам');
const clr = document.createElement('button');
clr.type = 'button'; clr.className = 'books-crumb-btn';
clr.textContent = tr('✕ Clear filter', '✕ Сбросить фильтр');
clr.onclick = () => { $('books-search').value = ''; $('books-fmt').value = ''; loadBooks(0); };
el.append(sp, clr);
return;
}
const parts = curDir.split('/').filter(Boolean);
const upBtn = document.createElement('button');
upBtn.type = 'button'; upBtn.className = 'btn ghost sm';
upBtn.textContent = '← ' + tr('Back', 'Назад');
upBtn.onclick = () => {
booksDir = parts.slice(0, -1).join('/');
loadBooks(0);
};
el.appendChild(upBtn);

const rootBtn = document.createElement('button');
rootBtn.type = 'button'; rootBtn.className = 'books-crumb-btn';
rootBtn.textContent = '📚 ' + tr('Books', 'Книги');
rootBtn.onclick = () => { booksDir = ''; loadBooks(0); };
el.appendChild(rootBtn);

let acc = '';
parts.forEach((seg, idx) => {
acc = acc ? `${acc}/${seg}` : seg;
const sep = document.createElement('span');
sep.className = 'books-crumb-sep'; sep.textContent = '/';
el.appendChild(sep);
if (idx === parts.length - 1) {
const cur = document.createElement('span');
cur.className = 'books-crumb-cur';
cur.textContent = seg;
el.appendChild(cur);
} else {
const target = acc;
const btn = document.createElement('button');
btn.type = 'button'; btn.className = 'books-crumb-btn';
btn.textContent = seg;
btn.onclick = () => { booksDir = target; loadBooks(0); };
el.appendChild(btn);
}
});
}

function makeProgressFooter(pct, labelLeft, labelRight, isDone) {
const wrap = document.createElement('div');
wrap.className = 'book-prog-wrap';
const row = document.createElement('div');
row.className = 'book-prog-row';
const lEl = document.createElement('span'); lEl.textContent = labelLeft;
const rEl = document.createElement('span'); rEl.textContent = labelRight;
row.append(lEl, rEl);
const bar = document.createElement('div');
bar.className = 'book-prog-bar';
const fill = document.createElement('div');
fill.className = 'book-prog-fill' + (isDone ? ' done' : '');
const p = Math.max(0, Math.min(100, Math.round(pct || 0)));
fill.style.width = `${p}%`;
bar.appendChild(fill);
wrap.append(row, bar);
return wrap;
}

function buildFolderCard(f) {
const card = document.createElement('div');
card.className = 'book-card book-folder' + (f.all_finished ? ' is-read' : '');
card.onclick = () => { booksDir = f.path; loadBooks(0); };

const cov = document.createElement('div');
cov.className = 'book-cov';
if (f.cover_book_id) {
const img = document.createElement('img');
img.loading = 'lazy';
img.src = `/api/books/cover?id=${f.cover_book_id}`;
img.alt = f.name;
cov.appendChild(img);
} else {
const fb = document.createElement('div');
fb.className = 'book-cov-fb';
const ico = document.createElement('div'); ico.className = 'book-folder-ico'; ico.textContent = '📁';
const bt = document.createElement('b'); bt.textContent = f.name;
const ba = document.createElement('span'); ba.textContent = fmtBookCount(f.book_count);
fb.append(ico, bt, ba);
cov.appendChild(fb);
}
const badge = document.createElement('span');
badge.className = 'book-folder-badge';
badge.textContent = `📁 ${fmtBookCount(f.book_count)}`;
cov.appendChild(badge);
if (f.all_finished) {
const rb = document.createElement('span');
rb.className = 'book-read-badge';
rb.textContent = '✓';
rb.title = tr('All books read', 'Все книги прочитаны');
cov.appendChild(rb);
}

const info = document.createElement('div');
info.className = 'book-info';
const tEl = document.createElement('div'); tEl.className = 'book-title'; tEl.textContent = f.name; tEl.title = f.name;
const sub = document.createElement('div'); sub.className = 'book-author';
sub.textContent = fmtBookCount(f.book_count);

const foot = document.createElement('div');
foot.className = 'book-foot';
const szEl = document.createElement('span'); szEl.className = 'book-sz'; szEl.textContent = fmtBytes(f.total_bytes || 0);
const acts = document.createElement('div'); acts.className = 'actions';

const markBtn = document.createElement('button');
markBtn.type = 'button';
markBtn.className = 'btn sm ' + (f.all_finished ? 'primary' : 'ghost');
markBtn.textContent = '✓';
markBtn.title = f.all_finished
? tr('Mark all as unread', 'Снять отметку со всех книг в папке')
: tr('Mark all as read', 'Пометить все книги в папке как прочитанные');
markBtn.onclick = async (ev) => {
ev.stopPropagation();
await api('/api/books/folder/progress', {
method: 'POST',
body: JSON.stringify({ dir: f.path, finished: !f.all_finished })
});
loadBooks(booksOffset);
};

const dl = document.createElement('a');
dl.className = 'btn primary sm';
dl.href = `/api/books/folder/download?dir=${encodeURIComponent(f.path)}`;
dl.textContent = '↓';
dl.title = tr('Download folder (ZIP)', 'Скачать папку целиком (ZIP)');
dl.onclick = (ev) => ev.stopPropagation();

const del = document.createElement('button');
del.type = 'button';
del.className = 'btn ghost sm';
del.textContent = '×';
del.title = tr('Delete folder', 'Удалить папку');
del.onclick = async (ev) => {
ev.stopPropagation();
const msg = tr(
`Are you sure you want to permanently delete folder "${f.name}" (${fmtBookCount(f.book_count)}, ${fmtBytes(f.total_bytes || 0)}) from disk?`,
`Вы точно хотите безвозвратно удалить папку "${f.name}" (${fmtBookCount(f.book_count)}, ${fmtBytes(f.total_bytes || 0)}) с диска?`
);
if (!confirm(msg)) return;
const r = await api('/api/books/folder/delete', { method: 'POST', body: JSON.stringify({ dir: f.path }) });
if (!r || !r.ok) {
alert(tr('Failed to delete folder: ', 'Не удалось удалить папку: ') + ((r && r.error) || 'error'));
return;
}
setTimeout(() => { refreshBooksStatus(); loadBooks(0); }, 500);
};

acts.append(markBtn, dl, del);
foot.append(szEl, acts);
info.append(tEl, sub, foot);

const pLeft = f.all_finished
? tr('Finished ✓', 'Прочитано ✓')
: `${f.finished_count || 0}/${f.book_count} ${tr('read', 'прочит.')}`;
const pRight = `${f.progress_pct || 0}%`;
const prog = makeProgressFooter(f.progress_pct || 0, pLeft, pRight, !!f.all_finished);

card.append(cov, info, prog);
return card;
}

function buildBookCard(b, showRelFolder) {
const p = b.progress || null;
const isRead = !!(p && p.finished);
const pct = p ? Math.round((isRead ? 1 : (p.pct || 0)) * 100) : 0;
const canRead = READER_FMTS.has((b.fmt || '').toLowerCase());

const card = document.createElement('div');
card.className = 'book-card' + (isRead ? ' is-read' : '');

const openAct = () => {
if (canRead) openBookReader(b);
else {
const a = document.createElement('a');
a.href = `/api/books/download?id=${b.id}`;
a.download = '';
document.body.appendChild(a);
a.click();
a.remove();
}
};

const cov = document.createElement('div');
cov.className = 'book-cov';
cov.title = canRead ? tr('Click to read', 'Нажмите, чтобы читать') : tr('Download', 'Скачать');
cov.onclick = openAct;
if (b.has_cover) {
const img = document.createElement('img');
      img.loading = 'lazy';
      img.src = `/api/books/cover?id=${b.id}`;
      img.alt = b.title;
      cov.appendChild(img);
    } else {
      const fb = document.createElement('div');
      fb.className = 'book-cov-fb';
      const bt = document.createElement('b'); bt.textContent = b.title;
      const ba = document.createElement('span'); ba.textContent = b.author;
      fb.append(bt, ba);
      cov.appendChild(fb);
    }
    if (isRead) {
      const rb = document.createElement('span');
      rb.className = 'book-read-badge';
      rb.textContent = '✓';
      rb.title = tr('Read', 'Прочитано');
      cov.appendChild(rb);
    }
    const fmtTag = document.createElement('span');
    fmtTag.className = 'book-fmt';
    fmtTag.textContent = b.fmt;
    cov.appendChild(fmtTag);

    const info = document.createElement('div');
    info.className = 'book-info';
    const tEl = document.createElement('div');
    tEl.className = 'book-title'; tEl.textContent = b.title; tEl.title = b.title;
    tEl.onclick = openAct;
    const aEl = document.createElement('div');
    aEl.className = 'book-author'; aEl.textContent = b.author; aEl.title = b.author;
    info.append(tEl, aEl);
    if (showRelFolder && b.rel_path && b.rel_path.includes('/')) {
      const fld = b.rel_path.slice(0, b.rel_path.lastIndexOf('/'));
      const fEl = document.createElement('div');
      fEl.className = 'book-series'; fEl.textContent = '📁 ' + fld; fEl.title = fld;
      info.appendChild(fEl);
    } else if (b.series) {
      const sEl = document.createElement('div');
      sEl.className = 'book-series'; sEl.textContent = b.series; sEl.title = b.series;
      info.appendChild(sEl);
    }

    const foot = document.createElement('div');
    foot.className = 'book-foot';
    const szEl = document.createElement('span');
    szEl.className = 'muted'; szEl.style.fontSize = '11px'; szEl.textContent = fmtBytes(b.size);
    const acts = document.createElement('div');
    acts.className = 'actions';

    const markBtn = document.createElement('button');
    markBtn.type = 'button';
    markBtn.className = 'btn ghost sm' + (isRead ? ' active-toggle' : '');
    markBtn.textContent = '✓';
    markBtn.title = isRead ? tr('Mark unread', 'Сбросить «прочитано»') : tr('Mark as read', 'Отметить прочитанной');
    markBtn.onclick = async (ev) => {
      ev.stopPropagation();
      if (isRead) {
        await api('/api/books/progress', { method: 'POST', body: JSON.stringify({ id: b.id, reset: true }) });
      } else {
        await api('/api/books/progress', { method: 'POST', body: JSON.stringify({ id: b.id, pct: 1, finished: true }) });
      }
      loadBooks(booksOffset);
    };

    const dl = document.createElement('a');
    dl.className = 'btn primary sm';
    dl.href = `/api/books/download?id=${b.id}`;
    dl.textContent = '↓';
    dl.title = tr('Download', 'Скачать');
    dl.onclick = (ev) => ev.stopPropagation();

    const del = document.createElement('button');
    del.type = 'button'; del.className = 'btn ghost sm'; del.textContent = '×';
    del.title = tr('Delete', 'Удалить');
    del.onclick = async (ev) => {
      ev.stopPropagation();
      if (!confirm(`${tr('Delete book', 'Удалить книгу')} "${b.title}"?`)) return;
      await api('/api/books/delete', { method: 'POST', body: JSON.stringify({ id: b.id }) });
      setTimeout(() => { refreshBooksStatus(); loadBooks(booksOffset); }, 600);
    };
    acts.append(markBtn, dl, del);
    foot.append(szEl, acts);
    info.appendChild(foot);

    let pLeft = tr('Unread', 'Не начато');
    if (isRead) pLeft = tr('Read ✓', 'Прочитано ✓');
    else if (p && p.page > 0 && p.total > 0) pLeft = `${tr('p.', 'стр.')} ${p.page}/${p.total}`;
    else if (pct > 0) pLeft = tr('Reading', 'Читается');
    const prog = makeProgressFooter(pct, pLeft, `${pct}%`, isRead);

    card.append(cov, info, prog);
    return card;
  }

  async function loadBooks(offset = 0) {
    booksOffset = offset;
    const q = ($('books-search').value || '').trim();
    const fmt = $('books-fmt').value || '';
    const sort = $('books-sort').value || 'title';
    const isSearch = !!(q || fmt);
    const grid = $('books-grid');
    const pager = $('books-pager');

    try {
      if (!isSearch) {
        const qs = `?dir=${encodeURIComponent(booksDir)}&sort=${encodeURIComponent(sort)}`;
        const d = await api(`/api/books/browse${qs}`);
        grid.textContent = '';
        pager.textContent = '';
        renderBooksCrumbs(d.dir || booksDir, false);
        const folders = d.folders || [];
        const books = d.books || [];
        const totalInView = folders.reduce((s, f) => s + (f.book_count || 0), 0) + books.length;
        const msgParts = [];
        if (folders.length) msgParts.push(`${folders.length} ${tr('folders', 'папок')}`);
        msgParts.push(fmtBookCount(totalInView));
        $('books-msg').textContent = msgParts.join(' · ');

        if (!folders.length && !books.length) {
          const emp = document.createElement('div');
          emp.className = 'muted';
          emp.textContent = booksDir
            ? tr('This folder is empty.', 'Эта папка пуста.')
            : tr('No books found. Upload EPUB/FB2/PDF/CBZ/CBR/MOBI or copy files to /mnt/data/Books and click Rescan.',
                 'Книг не найдено. Загрузите EPUB/FB2/PDF/CBZ/CBR/MOBI или скопируйте файлы в /mnt/data/Books и нажмите «Пересканировать».');
          grid.appendChild(emp);
        } else {
          folders.forEach((f) => grid.appendChild(buildFolderCard(f)));
          books.forEach((b) => grid.appendChild(buildBookCard(b, false)));
        }
        return;
      }

      /* Search / format filter mode (flat across library) */
      renderBooksCrumbs('', true);
      const qs = `?offset=${offset}&limit=36&sort=${encodeURIComponent(sort)}`
        + (q ? `&q=${encodeURIComponent(q)}` : '')
        + (fmt ? `&fmt=${encodeURIComponent(fmt)}` : '');
      const d = await api(`/api/books/list${qs}`);
      grid.textContent = '';
      const list = d.books || [];
      $('books-msg').textContent = fmtBookCount(d.total || 0);
      if (!list.length) {
        const emp = document.createElement('div');
        emp.className = 'muted';
        emp.textContent = tr('No matching books found.', 'Подходящих книг не найдено.');
        grid.appendChild(emp);
      } else {
        list.forEach((b) => grid.appendChild(buildBookCard(b, true)));
      }
      pager.textContent = '';
      if (offset > 0) {
        const prev = document.createElement('button');
        prev.type = 'button'; prev.className = 'btn sm ghost'; prev.textContent = '← ' + tr('Prev', 'Назад');
        prev.onclick = () => loadBooks(Math.max(0, offset - 36));
        pager.appendChild(prev);
      }
      if (offset + list.length < (d.total || 0)) {
        const nxt = document.createElement('button');
        nxt.type = 'button'; nxt.className = 'btn sm ghost'; nxt.textContent = tr('Next', 'Вперёд') + ' →';
        nxt.onclick = () => loadBooks(offset + 36);
        pager.appendChild(nxt);
      }
    } catch (_) {}
  }

  /* ---- Built-in Multi-Format Book Reader (EPUB, PDF.js, FB2, CBZ, CBR, MOBI) ---- */
  let pdfJsPromise = null;
  function ensurePdfJs() {
    if (window.pdfjsLib) return Promise.resolve(window.pdfjsLib);
    if (pdfJsPromise) return pdfJsPromise;
    pdfJsPromise = new Promise((resolve, reject) => {
      const s = document.createElement('script');
      s.src = '/pdf.min.js';
      s.onload = () => {
        if (!window.pdfjsLib) { reject(new Error('pdfjs_missing')); return; }
        window.pdfjsLib.GlobalWorkerOptions.workerSrc = '/pdf.worker.min.js';
        resolve(window.pdfjsLib);
      };
      s.onerror = () => { pdfJsPromise = null; reject(new Error('pdfjs_load_failed')); };
      document.head.appendChild(s);
    });
    return pdfJsPromise;
  }

  const br = {
    open: false,
    book: null,
    fmt: '',
    pct: 0,
    pos: 0,
    page: 1,
    total: 0,
    chapter: 0,
    finished: false,
    saveTimer: null,
    theme: localStorage.getItem('korra_br_theme') || 'dark',
    fontSize: Math.max(13, Math.min(28, parseInt(localStorage.getItem('korra_br_font') || '18', 10) || 18)),
    comicMode: localStorage.getItem('korra_br_comic_mode') || 'single',
    comicRtl: localStorage.getItem('korra_br_comic_rtl') === '1',
    comicFit: localStorage.getItem('korra_br_comic_fit') || 'contain',
    pdfFit: 'width',
    pdfZoom: 1.0,
    pdfDoc: null,
    pdfRenderTask: null,
    epubChapters: [],
    epubToc: [],
    fb2Sections: [],
    fb2Binaries: new Map(),
    fb2Notes: new Map(),
    mobiSections: [],
    comicPages: [],
    webtoonObs: null,
    touchX: 0,
    touchY: 0,
    dirty: false,
  };

  function brApplyTextTheme() {
    const m = $('book-reader-modal');
    m.classList.remove('theme-sepia', 'theme-light');
    if (br.fmt === 'epub' || br.fmt === 'fb2' || br.fmt === 'mobi') {
      if (br.theme === 'sepia') m.classList.add('theme-sepia');
      else if (br.theme === 'light') m.classList.add('theme-light');
    }
    const doc = $('br-stage').querySelector('.br-doc');
    if (doc) doc.style.fontSize = `${br.fontSize}px`;
    $('br-theme-sel').value = br.theme;
  }

  function brUpdateReadBtn() {
    const btn = $('br-read-btn');
    btn.classList.toggle('active-toggle', !!br.finished);
    btn.title = br.finished ? tr('Marked as read (click to reset)', 'Прочитано (нажмите для сброса)') : tr('Mark as read', 'Отметить прочитанной');
  }

  function brUpdateFoot(posText, sliderVal, sliderMax, pctVal) {
    $('br-pos-lbl').textContent = posText;
    const sl = $('br-slider');
    sl.min = '0';
    sl.max = String(Math.max(1, sliderMax));
    sl.value = String(Math.max(0, Math.min(sliderMax, sliderVal)));
    const pctInt = Math.max(0, Math.min(100, Math.round((pctVal || 0) * 100)));
    $('br-pct-lbl').textContent = `${pctInt}%`;
    brUpdateReadBtn();
  }

  function brSaveProgress(immediate = false, explicitFinished = undefined) {
    if (!br.open || !br.book || br.book.readonly) return;
    const payload = {
      id: br.book.id,
      pct: Math.max(0, Math.min(1, br.pct || 0)),
      pos: Math.max(0, Math.min(1, br.pos || 0)),
      page: br.page || 0,
      total: br.total || 0,
      chapter: br.chapter || 0,
    };
    if (explicitFinished !== undefined) {
      payload.finished = !!explicitFinished;
      if (payload.finished) payload.pct = 1;
    } else if (payload.pct >= 0.98) {
      br.finished = true;
    }
    br.dirty = true;
    clearTimeout(br.saveTimer);
    const sendNow = () => {
      br.saveTimer = null;
      br.dirty = false;
      fetch('/api/books/progress', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(payload),
        keepalive: !!immediate,
      }).catch(() => {});
    };
    if (immediate) sendNow();
    else br.saveTimer = setTimeout(sendNow, 1100);
  }

  function brSetStageMsg(msg, showDownload) {
    const st = $('br-stage');
    st.textContent = '';
    const box = document.createElement('div');
    box.className = 'br-status-msg';
    const p = document.createElement('div'); p.textContent = msg;
    box.appendChild(p);
    if (showDownload && br.book) {
      const a = document.createElement('a');
      a.className = 'btn primary sm';
      a.href = `/api/books/download?id=${br.book.id}`;
      a.textContent = '↓ ' + tr('Download file', 'Скачать файл');
      box.appendChild(a);
    }
    st.appendChild(box);
  }

  function brResolveRelPath(baseDir, href) {
    if (!href) return '';
    const clean = href.split('#')[0].split('?')[0];
    if (!clean) return '';
    let dec = clean;
    try { dec = decodeURIComponent(clean); } catch (_) {}
    const combined = dec.startsWith('/') ? dec.slice(1) : (baseDir ? `${baseDir}${dec}` : dec);
    const out = [];
    for (const seg of combined.split('/')) {
      if (!seg || seg === '.') continue;
      if (seg === '..') { if (!out.length) return ''; out.pop(); }
      else out.push(seg);
    }
    return out.join('/');
  }

  /* Strict allowlist DOM sanitizer for EPUB & MOBI HTML (zero script/XSS surface) */
  const BR_SAFE_TAGS = new Set([
    'div','p','span','br','hr','h1','h2','h3','h4','h5','h6','blockquote','pre','code',
    'em','i','strong','b','u','s','sub','sup','small','mark','q','cite','abbr','ul','ol','li',
    'dl','dt','dd','table','thead','tbody','tfoot','tr','th','td','caption','figure','figcaption',
    'section','article','aside','header','footer','main','nav','a','img','center'
  ]);
  const BR_DROP_TAGS = new Set([
    'script','style','iframe','object','embed','form','input','button','select','textarea',
    'link','meta','base','noscript','template','head','title','audio','video','canvas'
  ]);

  function brSanitizeHtml(rawHtml, baseDir, kind, bookId, onInternalLink) {
    const parser = new DOMParser();
    let doc = null;
    if (kind === 'epub') {
      doc = parser.parseFromString(rawHtml, 'application/xhtml+xml');
      if (doc.querySelector('parsererror')) doc = parser.parseFromString(rawHtml, 'text/html');
    } else {
      doc = parser.parseFromString(rawHtml, 'text/html');
    }
    const root = doc.body || doc.documentElement;
    const frag = document.createDocumentFragment();

    function walk(node, dst) {
      if (node.nodeType === 3) {
        dst.appendChild(document.createTextNode(node.nodeValue || ''));
        return;
      }
      if (node.nodeType !== 1) return;
      const tag = (node.localName || node.tagName || '').toLowerCase();
      if (BR_DROP_TAGS.has(tag)) return;

      /* SVG image wrapper inside EPUB cover/illustration pages */
      if (tag === 'svg') {
        const imgs = node.getElementsByTagName('*');
        for (let i = 0; i < imgs.length; i++) {
          const lt = (imgs[i].localName || imgs[i].tagName || '').toLowerCase();
          if (lt === 'image') {
            const href = imgs[i].getAttribute('href') || imgs[i].getAttribute('xlink:href') || '';
            const rp = brResolveRelPath(baseDir, href);
            if (rp) {
              const im = document.createElement('img');
              im.loading = 'lazy';
              im.src = `/api/books/epub/asset?id=${bookId}&path=${encodeURIComponent(rp)}`;
              dst.appendChild(im);
            }
          }
        }
        return;
      }

      if (tag === 'img') {
        let srcUrl = '';
        if (kind === 'epub') {
          const src = node.getAttribute('src') || '';
          const rp = brResolveRelPath(baseDir, src);
          if (rp) srcUrl = `/api/books/epub/asset?id=${bookId}&path=${encodeURIComponent(rp)}`;
        } else if (kind === 'mobi') {
          let ridx = parseInt(node.getAttribute('recindex') || '0', 10);
          if (!ridx) {
            const src = node.getAttribute('src') || '';
            const km = src.match(/kindle:embed:([0-9a-fA-F]+)/i);
            if (km) ridx = parseInt(km[1], 16) || 0;
          }
          if (ridx > 0) srcUrl = `/api/books/mobi/image?id=${bookId}&idx=${ridx}`;
        }
        if (srcUrl) {
          const im = document.createElement('img');
          im.loading = 'lazy';
          im.src = srcUrl;
          im.alt = node.getAttribute('alt') || '';
          dst.appendChild(im);
        }
        return;
      }

      if (!BR_SAFE_TAGS.has(tag)) {
        for (let c = node.firstChild; c; c = c.nextSibling) walk(c, dst);
        return;
      }

      const outTag = (tag === 'center') ? 'div' : tag;
      const el = document.createElement(outTag);
      if (tag === 'center') el.style.textAlign = 'center';
      const idAttr = node.getAttribute('id') || node.getAttribute('name');
      if (idAttr && /^[A-Za-z0-9_.:-]+$/.test(idAttr)) el.setAttribute('data-br-id', idAttr);
      if (tag === 'td' || tag === 'th') {
        const cs = parseInt(node.getAttribute('colspan') || '0', 10);
        const rs = parseInt(node.getAttribute('rowspan') || '0', 10);
        if (cs > 1 && cs <= 20) el.colSpan = cs;
        if (rs > 1 && rs <= 50) el.rowSpan = rs;
      }
      if (tag === 'a') {
        const href = (node.getAttribute('href') || '').trim();
        if (href && !/^\s*(javascript|data|vbscript):/i.test(href)) {
          if (href.startsWith('#') || (!/^https?:\/\//i.test(href) && !/^mailto:/i.test(href))) {
            el.href = '#';
            el.onclick = (ev) => {
              ev.preventDefault();
              if (onInternalLink) onInternalLink(href);
            };
          } else {
            el.href = href;
            el.target = '_blank';
            el.rel = 'noopener noreferrer';
          }
        }
      }
      for (let c = node.firstChild; c; c = c.nextSibling) walk(c, el);
      dst.appendChild(el);
    }

    if (root) {
      for (let c = root.firstChild; c; c = c.nextSibling) walk(c, frag);
    }
    return frag;
  }

  function brBuildToc(items, activeIdx, onSelect) {
    const dr = $('br-toc-drawer');
    dr.textContent = '';
    if (!items || !items.length) {
      $('br-toc-btn').classList.add('hidden');
      dr.classList.add('hidden');
      return;
    }
    $('br-toc-btn').classList.remove('hidden');
    items.forEach((it, idx) => {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'br-toc-item' + (it.chapter === activeIdx ? ' active' : '');
      btn.textContent = it.title || `${tr('Chapter', 'Глава')} ${idx + 1}`;
      btn.onclick = () => {
        onSelect(it);
        if (window.innerWidth <= 720) dr.classList.add('hidden');
      };
      dr.appendChild(btn);
    });
  }

  function brAttachDocScroll(totalChapters) {
    const st = $('br-stage');
    st.onscroll = () => {
      const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
      const ratio = maxS > 10 ? Math.max(0, Math.min(1, st.scrollTop / maxS)) : 1;
      br.pos = ratio;
      br.pct = totalChapters > 0 ? Math.min(1, (br.chapter + ratio) / totalChapters) : ratio;
      if (br.chapter >= totalChapters - 1 && ratio >= 0.96) br.pct = 1;
      brUpdateFoot(
        totalChapters > 1 ? `${tr('Ch.', 'Гл.')} ${br.chapter + 1}/${totalChapters}` : `${Math.round(br.pct * 100)}%`,
        totalChapters > 1 ? br.chapter : Math.round(br.pct * 100),
        totalChapters > 1 ? Math.max(1, totalChapters - 1) : 100,
        br.pct
      );
      brSaveProgress(false);
    };
  }

  /* ---- EPUB Reader ---- */
  async function brLoadEpubChapter(chIdx, restorePos, anchorId) {
    if (!br.epubChapters.length) return;
    chIdx = Math.max(0, Math.min(br.epubChapters.length - 1, chIdx));
    br.chapter = chIdx;
    br.total = br.epubChapters.length;
    br.pos = restorePos || 0;
    const ch = br.epubChapters[chIdx];
    const baseDir = ch.path.includes('/') ? ch.path.slice(0, ch.path.lastIndexOf('/') + 1) : '';
    brSetStageMsg(tr('Loading chapter...', 'Загрузка главы...'), false);
    try {
      const r = await fetch(`/api/books/epub/asset?id=${br.book.id}&path=${encodeURIComponent(ch.path)}`);
      if (!r.ok) { brSetStageMsg(tr('Failed to load chapter.', 'Не удалось загрузить главу.'), true); return; }
      const raw = await r.text();
      const st = $('br-stage');
      st.textContent = '';
      const doc = document.createElement('div');
      doc.className = 'br-doc';
      doc.style.fontSize = `${br.fontSize}px`;
      doc.appendChild(brSanitizeHtml(raw, baseDir, 'epub', br.book.id, (href) => {
        const [pathPart, frag] = href.split('#');
        if (!pathPart && frag) {
          const tgt = doc.querySelector(`[data-br-id="${CSS.escape(frag)}"]`);
          if (tgt) tgt.scrollIntoView({ behavior: 'smooth' });
          return;
        }
        const resolved = brResolveRelPath(baseDir, pathPart);
        const targetIdx = br.epubChapters.findIndex((c) => c.path.toLowerCase() === resolved.toLowerCase());
        if (targetIdx >= 0) brLoadEpubChapter(targetIdx, 0, frag || '');
      }));
      st.appendChild(doc);
      brBuildToc(br.epubToc, chIdx, (it) => brLoadEpubChapter(it.chapter, 0, it.frag || ''));
      brAttachDocScroll(br.epubChapters.length);

      requestAnimationFrame(() => {
        if (anchorId) {
          const tgt = doc.querySelector(`[data-br-id="${CSS.escape(anchorId)}"]`);
          if (tgt) tgt.scrollIntoView();
        } else if (restorePos > 0) {
          const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
          st.scrollTop = Math.round(restorePos * maxS);
        } else {
          st.scrollTop = 0;
        }
        const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
        const ratio = maxS > 10 ? Math.max(0, Math.min(1, st.scrollTop / maxS)) : 1;
        br.pos = ratio;
        br.pct = Math.min(1, (br.chapter + ratio) / br.epubChapters.length);
        brUpdateFoot(`${tr('Ch.', 'Гл.')} ${br.chapter + 1}/${br.epubChapters.length}`, br.chapter, Math.max(1, br.epubChapters.length - 1), br.pct);
        brSaveProgress(false);
      });
    } catch (_) {
      brSetStageMsg(tr('Error loading EPUB chapter.', 'Ошибка загрузки главы EPUB.'), true);
    }
  }

  async function brLoadEpub(book) {
    $('br-ctrl-text').classList.remove('hidden');
    brApplyTextTheme();
    brSetStageMsg(tr('Opening EPUB...', 'Открытие EPUB...'), false);
    const meta = await api(`/api/books/epub/meta?id=${book.id}`);
    if (!meta || !meta.ok || !meta.chapters || !meta.chapters.length) {
      brSetStageMsg(tr('Could not parse EPUB structure.', 'Не удалось разобрать структуру EPUB.'), true);
      return;
    }
    br.epubChapters = meta.chapters;
    br.epubToc = (meta.toc && meta.toc.length)
      ? meta.toc.filter((t) => t.chapter >= 0)
      : meta.chapters.map((c, i) => ({ title: c.title || `${tr('Chapter', 'Глава')} ${i + 1}`, chapter: i, frag: '' }));
    const p = book.progress || {};
    await brLoadEpubChapter(p.chapter || 0, p.pos || 0, '');
  }

  /* ---- FB2 / FB2.zip Reader ---- */
  function fb2Local(el) { return (el.localName || el.nodeName || '').toLowerCase(); }
  function fb2Href(el) {
    for (let i = 0; i < el.attributes.length; i++) {
      const a = el.attributes[i];
      if (a.localName === 'href' || a.name.endsWith(':href') || a.name === 'href') return a.value || '';
    }
    return '';
  }

  function fb2RenderNode(node, dst) {
    if (node.nodeType === 3) {
      dst.appendChild(document.createTextNode(node.nodeValue || ''));
      return;
    }
    if (node.nodeType !== 1) return;
    const tag = fb2Local(node);
    if (tag === 'title') {
      const h = document.createElement('h2');
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, h);
      dst.appendChild(h);
      return;
    }
    if (tag === 'subtitle') {
      const h = document.createElement('h3');
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, h);
      dst.appendChild(h);
      return;
    }
    if (tag === 'p' || tag === 'v' || tag === 'text-author') {
      const p = document.createElement('p');
      if (tag === 'text-author') { p.style.textAlign = 'right'; p.style.fontStyle = 'italic'; }
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, p);
      dst.appendChild(p);
      return;
    }
    if (tag === 'empty-line') { dst.appendChild(document.createElement('br')); return; }
    if (tag === 'epigraph' || tag === 'cite') {
      const bq = document.createElement('blockquote');
      bq.className = 'br-epigraph';
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, bq);
      dst.appendChild(bq);
      return;
    }
    if (tag === 'poem') {
      const d = document.createElement('div'); d.className = 'br-poem';
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, d);
      dst.appendChild(d);
      return;
    }
    if (tag === 'stanza') {
      const d = document.createElement('div'); d.className = 'br-stanza';
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, d);
      dst.appendChild(d);
      return;
    }
    if (tag === 'strong') {
      const el = document.createElement('strong');
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, el);
      dst.appendChild(el);
      return;
    }
    if (tag === 'emphasis') {
      const el = document.createElement('em');
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, el);
      dst.appendChild(el);
      return;
    }
    if (tag === 'strikethrough') {
      const el = document.createElement('s');
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, el);
      dst.appendChild(el);
      return;
    }
    if (tag === 'sub' || tag === 'sup' || tag === 'code') {
      const el = document.createElement(tag);
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, el);
      dst.appendChild(el);
      return;
    }
    if (tag === 'image') {
      const href = fb2Href(node).replace(/^#/, '');
      const dataUrl = br.fb2Binaries.get(href);
      if (dataUrl) {
        const im = document.createElement('img');
        im.loading = 'lazy';
        im.src = dataUrl;
        im.alt = node.getAttribute('alt') || '';
        dst.appendChild(im);
      }
      return;
    }
    if (tag === 'a') {
      const href = fb2Href(node);
      const a = document.createElement('a');
      a.href = '#';
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, a);
      a.onclick = (ev) => {
        ev.preventDefault();
        const nid = href.replace(/^#/, '');
        const noteText = br.fb2Notes.get(nid);
        if (noteText) alert(noteText);
      };
      dst.appendChild(a);
      return;
    }
    if (tag === 'table' || tag === 'tr' || tag === 'td' || tag === 'th') {
      const el = document.createElement(tag);
      for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, el);
      dst.appendChild(el);
      return;
    }
    for (let c = node.firstChild; c; c = c.nextSibling) fb2RenderNode(c, dst);
  }

  function brRenderFb2Chapter(chIdx, restorePos) {
    if (!br.fb2Sections.length) return;
    chIdx = Math.max(0, Math.min(br.fb2Sections.length - 1, chIdx));
    br.chapter = chIdx;
    br.total = br.fb2Sections.length;
    br.pos = restorePos || 0;
    const sec = br.fb2Sections[chIdx];
    const st = $('br-stage');
    st.textContent = '';
    const doc = document.createElement('div');
    doc.className = 'br-doc';
    doc.style.fontSize = `${br.fontSize}px`;
    if (sec.coverDataUrl) {
      const im = document.createElement('img');
      im.src = sec.coverDataUrl;
      im.style.maxHeight = '48vh';
      doc.appendChild(im);
    }
    if (sec.node) fb2RenderNode(sec.node, doc);
    st.appendChild(doc);

    const tocItems = br.fb2Sections.map((s, i) => ({ title: s.title, chapter: i }));
    brBuildToc(tocItems, chIdx, (it) => brRenderFb2Chapter(it.chapter, 0));
    brAttachDocScroll(br.fb2Sections.length);

    requestAnimationFrame(() => {
      if (restorePos > 0) {
        const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
        st.scrollTop = Math.round(restorePos * maxS);
      } else {
        st.scrollTop = 0;
      }
      const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
      const ratio = maxS > 10 ? Math.max(0, Math.min(1, st.scrollTop / maxS)) : 1;
      br.pos = ratio;
      br.pct = Math.min(1, (br.chapter + ratio) / br.fb2Sections.length);
      brUpdateFoot(`${tr('Ch.', 'Гл.')} ${br.chapter + 1}/${br.fb2Sections.length}`, br.chapter, Math.max(1, br.fb2Sections.length - 1), br.pct);
      brSaveProgress(false);
    });
  }

  async function brLoadFb2(book) {
    $('br-ctrl-text').classList.remove('hidden');
    brApplyTextTheme();
    brSetStageMsg(tr('Loading FB2...', 'Загрузка FB2...'), false);
    try {
      const r = await fetch(`/api/books/fb2/content?id=${book.id}`);
      if (!r.ok) { brSetStageMsg(tr('Failed to load FB2.', 'Не удалось загрузить FB2.'), true); return; }
      const xmlText = await r.text();
      const parser = new DOMParser();
      let xml = parser.parseFromString(xmlText, 'application/xml');
      if (xml.querySelector('parsererror')) {
        xml = parser.parseFromString(xmlText.replace(/[\x00-\x08\x0B\x0C\x0E-\x1F]/g, ''), 'application/xml');
      }
      br.fb2Binaries = new Map();
      br.fb2Notes = new Map();
      const safeImgMimes = new Set(['image/jpeg', 'image/jpg', 'image/png', 'image/gif', 'image/webp']);
      const bins = xml.getElementsByTagName('*');
      for (let i = 0; i < bins.length; i++) {
        const el = bins[i];
        if (fb2Local(el) === 'binary') {
          const id = el.getAttribute('id') || '';
          const ct = (el.getAttribute('content-type') || 'image/jpeg').toLowerCase().trim();
          const mime = safeImgMimes.has(ct) ? (ct === 'image/jpg' ? 'image/jpeg' : ct) : 'image/jpeg';
          const b64 = (el.textContent || '').replace(/\s+/g, '');
          if (id && b64) br.fb2Binaries.set(id, `data:${mime};base64,${b64}`);
        }
      }

      /* Extract cover image if present */
      let coverDataUrl = '';
      for (let i = 0; i < bins.length; i++) {
        if (fb2Local(bins[i]) === 'coverpage') {
          const imgs = bins[i].getElementsByTagName('*');
          for (let j = 0; j < imgs.length; j++) {
            if (fb2Local(imgs[j]) === 'image') {
              const cid = fb2Href(imgs[j]).replace(/^#/, '');
              if (br.fb2Binaries.has(cid)) { coverDataUrl = br.fb2Binaries.get(cid); break; }
            }
          }
          break;
        }
      }

      /* Separate main body vs notes body */
      const bodies = [];
      for (let i = 0; i < bins.length; i++) {
        if (fb2Local(bins[i]) === 'body') bodies.push(bins[i]);
      }
      let mainBody = null;
      bodies.forEach((bd) => {
        const nm = (bd.getAttribute('name') || '').toLowerCase();
        if (nm === 'notes' || nm === 'comments') {
          for (let c = bd.firstChild; c; c = c.nextSibling) {
            if (c.nodeType === 1 && fb2Local(c) === 'section' && c.getAttribute('id')) {
              br.fb2Notes.set(c.getAttribute('id'), (c.textContent || '').trim().replace(/\s+/g, ' '));
            }
          }
        } else if (!mainBody) {
          mainBody = bd;
        }
      });
      if (!mainBody) { brSetStageMsg(tr('Empty FB2 body.', 'Пустое содержимое FB2.'), true); return; }

      /* Collect chapter sections */
      const secs = [];
      for (let c = mainBody.firstChild; c; c = c.nextSibling) {
        if (c.nodeType === 1 && fb2Local(c) === 'section') {
          let title = '';
          for (let k = c.firstChild; k; k = k.nextSibling) {
            if (k.nodeType === 1 && fb2Local(k) === 'title') {
              title = (k.textContent || '').trim().replace(/\s+/g, ' ');
              break;
            }
          }
          secs.push({ title: title || `${tr('Section', 'Глава')} ${secs.length + 1}`, node: c, coverDataUrl: '' });
        }
      }
      if (!secs.length) {
        secs.push({ title: book.title, node: mainBody, coverDataUrl });
      } else if (coverDataUrl) {
        secs[0].coverDataUrl = coverDataUrl;
      }
      br.fb2Sections = secs;
      const p = book.progress || {};
      brRenderFb2Chapter(p.chapter || 0, p.pos || 0);
    } catch (_) {
      brSetStageMsg(tr('Error rendering FB2.', 'Ошибка открытия FB2.'), true);
    }
  }

  /* ---- MOBI Reader ---- */
  function brRenderMobiSection(chIdx, restorePos) {
    if (!br.mobiSections.length) return;
    chIdx = Math.max(0, Math.min(br.mobiSections.length - 1, chIdx));
    br.chapter = chIdx;
    br.total = br.mobiSections.length;
    br.pos = restorePos || 0;
    const st = $('br-stage');
    st.textContent = '';
    const doc = document.createElement('div');
    doc.className = 'br-doc';
    doc.style.fontSize = `${br.fontSize}px`;
    doc.appendChild(brSanitizeHtml(br.mobiSections[chIdx], '', 'mobi', br.book.id, (href) => {
      if (href.startsWith('#')) {
        const tgt = doc.querySelector(`[data-br-id="${CSS.escape(href.slice(1))}"]`);
        if (tgt) tgt.scrollIntoView({ behavior: 'smooth' });
      }
    }));
    st.appendChild(doc);
    if (br.mobiSections.length > 1) {
      const tocItems = br.mobiSections.map((_, i) => ({ title: `${tr('Part', 'Часть')} ${i + 1}`, chapter: i }));
      brBuildToc(tocItems, chIdx, (it) => brRenderMobiSection(it.chapter, 0));
    } else {
      brBuildToc([], 0, () => {});
    }
    brAttachDocScroll(br.mobiSections.length);

    requestAnimationFrame(() => {
      if (restorePos > 0) {
        const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
        st.scrollTop = Math.round(restorePos * maxS);
      } else {
        st.scrollTop = 0;
      }
      const maxS = Math.max(0, st.scrollHeight - st.clientHeight);
      const ratio = maxS > 10 ? Math.max(0, Math.min(1, st.scrollTop / maxS)) : 1;
      br.pos = ratio;
      br.pct = Math.min(1, (br.chapter + ratio) / br.mobiSections.length);
      brUpdateFoot(
        br.mobiSections.length > 1 ? `${tr('Part', 'Часть')} ${br.chapter + 1}/${br.mobiSections.length}` : `${Math.round(br.pct * 100)}%`,
        br.mobiSections.length > 1 ? br.chapter : Math.round(br.pct * 100),
        br.mobiSections.length > 1 ? Math.max(1, br.mobiSections.length - 1) : 100,
        br.pct
      );
      brSaveProgress(false);
    });
  }

  async function brLoadMobi(book) {
    $('br-ctrl-text').classList.remove('hidden');
    brApplyTextTheme();
    brSetStageMsg(tr('Decoding MOBI...', 'Декодирование MOBI...'), false);
    try {
      const r = await fetch(`/api/books/mobi/content?id=${book.id}`);
      if (!r.ok) {
        let err = '';
        try { err = (await r.json()).error || ''; } catch (_) {}
        if (err === 'drm_protected') {
          brSetStageMsg(tr('This MOBI file is DRM-encrypted and cannot be opened in the browser.',
                           'Этот файл MOBI защищён DRM и не может быть открыт в браузере.'), true);
        } else if (err === 'unsupported_compression') {
          brSetStageMsg(tr('This MOBI uses Huff/CDIC compression (unsupported in lightweight viewer). Use Download.',
                           'Этот MOBI использует сжатие Huff/CDIC (не поддерживается). Скачайте файл.'), true);
        } else {
          brSetStageMsg(tr('Could not decode MOBI file.', 'Не удалось декодировать файл MOBI.'), true);
        }
        return;
      }
      const html = await r.text();
      const parts = html.split(/<mbp:pagebreak\b[^>]*\/?>/i).map((s) => s.trim()).filter(Boolean);
      br.mobiSections = (parts.length >= 2 && parts.length <= 300) ? parts : [html];
      const p = book.progress || {};
      brRenderMobiSection(p.chapter || 0, p.pos || 0);
    } catch (_) {
      brSetStageMsg(tr('Error loading MOBI.', 'Ошибка загрузки MOBI.'), true);
    }
  }

  /* ---- CBZ / CBR Comic Reader ---- */
  function brComicPreload(startIdx) {
    for (let k = 1; k <= 2; k++) {
      const idx = startIdx + k;
      if (idx >= 0 && idx < br.comicPages.length) {
        const im = new Image();
        im.src = `/api/books/comic/page?id=${br.book.id}&idx=${idx}`;
      }
    }
  }

  function brRenderComic() {
    if (br.webtoonObs) { br.webtoonObs.disconnect(); br.webtoonObs = null; }
    const total = br.comicPages.length;
    if (!total) { brSetStageMsg(tr('No image pages found in comic archive.', 'В архиве не найдено страниц-изображений.'), true); return; }
    br.total = total;
    br.page = Math.max(1, Math.min(total, br.page || 1));

    $('br-comic-mode').value = br.comicMode;
    $('br-comic-rtl').textContent = br.comicRtl ? 'RTL' : 'LTR';
    $('br-comic-rtl').classList.toggle('active-toggle', br.comicRtl);
    $('br-comic-fit').textContent = br.comicFit === 'width' ? tr('Width', 'Ширина') : tr('Fit', 'Экран');
    $('br-comic-fit').classList.toggle('active-toggle', br.comicFit === 'width');

    const st = $('br-stage');
    st.onscroll = null;
    st.textContent = '';
    const wrap = document.createElement('div');
    wrap.className = `br-comic mode-${br.comicMode}` + (br.comicFit === 'width' ? ' fit-width' : '');

    if (br.comicMode === 'webtoon') {
      // Load pages only near the viewport, max 2 at a time (device inflates each page)
      const imgs = [], q = [], bid = br.book.id;
      let busy = 0;
      const pump = () => {
        while (busy < 2 && q.length) {
          const im = q.shift(); busy++;
          const done = (ok) => {
            busy--; im.onload = im.onerror = null;
            if (ok) im.classList.add('ld');
            else if (br.book && br.book.id === bid && (im._t = (im._t || 0) + 1) < 6) setTimeout(() => { q.push(im); pump(); }, 800 * im._t);
            pump();
          };
          im.onload = () => done(1); im.onerror = () => done(0);
          im.src = `/api/books/comic/page?id=${bid}&idx=${im.dataset.pidx - 1}${im._t ? '&r=' + im._t : ''}`;
        }
      };
      const near = new IntersectionObserver((es) => es.forEach((e) => {
        if (e.isIntersecting && !e.target._q) { e.target._q = 1; q.push(e.target); near.unobserve(e.target); }
      }) || pump(), { root: st, rootMargin: '150% 0px' });
      for (let i = 0; i < total; i++) {
        const im = document.createElement('img');
        im.dataset.pidx = String(i + 1);
        im.alt = `Page ${i + 1}`;
        wrap.appendChild(im);
        imgs.push(im);
      }
      st.appendChild(wrap);
      imgs.forEach((im) => near.observe(im));
      br.webtoonObs = new IntersectionObserver((entries) => {
        for (const e of entries) {
          if (e.isIntersecting) {
            const pg = parseInt(e.target.dataset.pidx || '1', 10);
            if (pg && pg !== br.page) {
              br.page = pg;
              br.pct = br.page / total;
              brUpdateFoot(`${br.page} / ${total}`, br.page - 1, Math.max(1, total - 1), br.pct);
              brSaveProgress(false);
            }
          }
        }
      }, { root: st, threshold: 0.35 });
      const odis = br.webtoonObs.disconnect.bind(br.webtoonObs);
      br.webtoonObs.disconnect = () => { near.disconnect(); q.length = 0; odis(); };
      imgs.forEach((im) => br.webtoonObs.observe(im));
      if (br.page > 1 && imgs[br.page - 1]) {
        requestAnimationFrame(() => imgs[br.page - 1].scrollIntoView());
      }
    } else {
      const idx0 = br.page - 1;
      const showList = [idx0];
      if (br.comicMode === 'double' && idx0 + 1 < total) showList.push(idx0 + 1);
      if (br.comicRtl && showList.length === 2) showList.reverse();
      showList.forEach((pi) => {
        const im = document.createElement('img');
        im.src = `/api/books/comic/page?id=${br.book.id}&idx=${pi}`;
        im.alt = `Page ${pi + 1}`;
        wrap.appendChild(im);
      });
      wrap.onclick = (ev) => {
        const rect = wrap.getBoundingClientRect();
        const x = (ev.clientX - rect.left) / Math.max(1, rect.width);
        const step = br.comicMode === 'double' ? 2 : 1;
        if (x < 0.35) brComicGo(br.comicRtl ? step : -step);
        else if (x > 0.65) brComicGo(br.comicRtl ? -step : step);
      };
      st.appendChild(wrap);
      st.scrollTop = 0;
      brComicPreload(idx0 + (br.comicMode === 'double' ? 1 : 0));
    }

    br.pct = br.page / total;
    brUpdateFoot(`${br.page} / ${total}`, br.page - 1, Math.max(1, total - 1), br.pct);
    brSaveProgress(false);
  }

  function brComicGo(delta) {
    if (!br.comicPages.length) return;
    const np = Math.max(1, Math.min(br.comicPages.length, br.page + delta));
    if (np !== br.page) { br.page = np; brRenderComic(); }
  }

  async function brLoadComic(book) {
    $('br-ctrl-comic').classList.remove('hidden');
    brSetStageMsg(tr('Opening comic archive...', 'Открытие архива комикса...'), false);
    const d = await api(`/api/books/comic/pages?id=${book.id}`);
    if (!d || !d.ok || !d.pages || !d.pages.length) {
      brSetStageMsg(tr('Could not read comic pages (if CBR, verify unrar is installed).',
                       'Не удалось прочитать страницы комикса (для CBR требуется unrar).'), true);
      return;
    }
    br.comicPages = d.pages;
    br.page = (book.progress && book.progress.page > 0) ? book.progress.page : 1;
    brRenderComic();
  }

  /* ---- Embedded PDF.js Reader ---- */
  async function brRenderPdfPage(pageNum) {
    if (!br.pdfDoc) return;
    const total = br.pdfDoc.numPages;
    pageNum = Math.max(1, Math.min(total, pageNum));
    br.page = pageNum;
    br.total = total;
    br.pct = total > 0 ? pageNum / total : 1;

    if (br.pdfRenderTask) {
      try { br.pdfRenderTask.cancel(); } catch (_) {}
      br.pdfRenderTask = null;
    }

    const st = $('br-stage');
    let canvas = st.querySelector('canvas');
    if (!canvas) {
      st.onscroll = null;
      st.textContent = '';
      const wrap = document.createElement('div');
      wrap.className = 'br-pdf-wrap';
      canvas = document.createElement('canvas');
      canvas.onclick = (ev) => {
        const rect = canvas.getBoundingClientRect();
        const x = (ev.clientX - rect.left) / Math.max(1, rect.width);
        if (x < 0.25 && br.page > 1) brRenderPdfPage(br.page - 1);
        else if (x > 0.75 && br.page < br.total) brRenderPdfPage(br.page + 1);
      };
      wrap.appendChild(canvas);
      st.appendChild(wrap);
    }

    brUpdateFoot(`${pageNum} / ${total}`, pageNum - 1, Math.max(1, total - 1), br.pct);
    brSaveProgress(false);

    try {
      const page = await br.pdfDoc.getPage(pageNum);
      if (!br.open || br.page !== pageNum) return;
      const baseVp = page.getViewport({ scale: 1 });
      const availW = Math.max(240, st.clientWidth - 28);
      const availH = Math.max(240, st.clientHeight - 28);
      let scale = br.pdfZoom;
      if (br.pdfFit === 'width') scale = (availW / baseVp.width) * br.pdfZoom;
      else if (br.pdfFit === 'page') scale = Math.min(availW / baseVp.width, availH / baseVp.height) * br.pdfZoom;
      scale = Math.max(0.3, Math.min(4.0, scale));

      const dpr = Math.min(window.devicePixelRatio || 1, 2);
      const vp = page.getViewport({ scale: scale * dpr });
      canvas.width = Math.floor(vp.width);
      canvas.height = Math.floor(vp.height);
      canvas.style.width = `${Math.floor(vp.width / dpr)}px`;
      canvas.style.height = `${Math.floor(vp.height / dpr)}px`;

      const ctx = canvas.getContext('2d', { alpha: false });
      const task = page.render({ canvasContext: ctx, viewport: vp });
      br.pdfRenderTask = task;
      await task.promise;
      if (br.pdfRenderTask === task) br.pdfRenderTask = null;
      st.scrollTop = 0;
    } catch (e) {
      if (e && e.name === 'RenderingCancelledException') return;
    }
  }

  async function brLoadPdf(book) {
    $('br-ctrl-pdf').classList.remove('hidden');
    br.pdfFit = 'width';
    br.pdfZoom = 1.0;
    $('br-pdf-fit').textContent = tr('Fit W', 'Шир.');
    brSetStageMsg(tr('Loading PDF reader...', 'Загрузка PDF-ридера...'), false);
    try {
      const pdfjs = await ensurePdfJs();
      const pdfUrl = book.customUrl || `/api/books/download?id=${book.id}&inline=1`;
      const doc = await pdfjs.getDocument({
        url: pdfUrl,
        withCredentials: true,
        disableAutoFetch: true,
        disableStream: false,
      }).promise;
      if (!br.open || !br.book || br.book.id !== book.id) {
        try { doc.destroy(); } catch (_) {}
        return;
      }
      br.pdfDoc = doc;
      const startPage = (book.progress && book.progress.page > 0) ? book.progress.page : 1;
      await brRenderPdfPage(startPage);
    } catch (_) {
      brSetStageMsg(tr('Failed to render PDF document.', 'Не удалось открыть PDF-документ.'), true);
    }
  }

  function brHandleKey(ev) {
    if (!br.open) return;
    if (ev.target && (ev.target.tagName === 'INPUT' || ev.target.tagName === 'SELECT')) return;
    if (ev.key === 'Escape') {
      if (document.fullscreenElement === $('book-reader-modal')) brToggleFullscreen();
      else if (!ev.repeat) closeBookReader();
      return;
    }
    if (ev.key === 'ArrowUp' || ev.key === 'ArrowDown') {
      if (ev.altKey || ev.ctrlKey || ev.metaKey || ev.shiftKey || ev.defaultPrevented) return;
      ev.preventDefault();
      $('br-stage').scrollBy(0, ev.key === 'ArrowDown' ? 48 : -48);
      return;
    }
    if (ev.key === 'ArrowRight' || ev.key === ' ') {
      if (br.fmt === 'cbz' || br.fmt === 'cbr') {
        ev.preventDefault();
        const step = br.comicMode === 'double' ? 2 : 1;
        brComicGo(br.comicRtl ? -step : step);
      } else if (br.fmt === 'pdf') {
        ev.preventDefault();
        if (br.page < br.total) brRenderPdfPage(br.page + 1);
      } else if (ev.key === 'ArrowRight') {
        if (br.fmt === 'epub' && br.chapter + 1 < br.epubChapters.length) brLoadEpubChapter(br.chapter + 1, 0, '');
        else if (br.fmt === 'fb2' && br.chapter + 1 < br.fb2Sections.length) brRenderFb2Chapter(br.chapter + 1, 0);
        else if (br.fmt === 'mobi' && br.chapter + 1 < br.mobiSections.length) brRenderMobiSection(br.chapter + 1, 0);
      }
    } else if (ev.key === 'ArrowLeft') {
      if (br.fmt === 'cbz' || br.fmt === 'cbr') {
        ev.preventDefault();
        const step = br.comicMode === 'double' ? 2 : 1;
        brComicGo(br.comicRtl ? step : -step);
      } else if (br.fmt === 'pdf') {
        ev.preventDefault();
        if (br.page > 1) brRenderPdfPage(br.page - 1);
      } else if (br.fmt === 'epub' && br.chapter > 0) brLoadEpubChapter(br.chapter - 1, 0, '');
      else if (br.fmt === 'fb2' && br.chapter > 0) brRenderFb2Chapter(br.chapter - 1, 0);
      else if (br.fmt === 'mobi' && br.chapter > 0) brRenderMobiSection(br.chapter - 1, 0);
    }
  }

  async function openBookReader(book) {
    br.open = true;
    br.book = book;
    br.fmt = (book.fmt || '').toLowerCase();
    const p = book.progress || {};
    br.pct = p.pct || 0;
    br.pos = p.pos || 0;
    br.page = p.page || 1;
    br.total = p.total || 0;
    br.chapter = p.chapter || 0;
    br.finished = !!p.finished;
    br.epubChapters = []; br.epubToc = [];
    br.fb2Sections = []; br.fb2Binaries = new Map(); br.fb2Notes = new Map();
    br.mobiSections = []; br.comicPages = [];

    $('br-title').textContent = book.title || 'Book';
    $('br-sub').textContent = `${book.author || ''} · ${(book.fmt || '').toUpperCase()}`;
    $('br-dl').href = book.customUrl || `/api/books/download?id=${book.id}`;
    $('br-read-btn').classList.toggle('hidden', !!book.readonly);
    $('br-toc-btn').classList.add('hidden');
    $('br-toc-drawer').classList.add('hidden');
    $('br-ctrl-text').classList.add('hidden');
    $('br-ctrl-comic').classList.add('hidden');
    $('br-ctrl-pdf').classList.add('hidden');
    $('book-reader-modal').classList.remove('hidden', 'theme-sepia', 'theme-light');
    document.body.style.overflow = 'hidden';
    brUpdateReadBtn();
    brUpdateFullscreen();
    // Move keyboard focus out of the ZIM iframe when opening a document.
    $('br-stage').tabIndex = -1;
    $('br-stage').focus({ preventScroll: true });
    window.addEventListener('keydown', brHandleKey);

    if (br.fmt === 'epub') await brLoadEpub(book);
    else if (br.fmt === 'fb2') await brLoadFb2(book);
    else if (br.fmt === 'mobi') await brLoadMobi(book);
    else if (br.fmt === 'cbz' || br.fmt === 'cbr') await brLoadComic(book);
    else if (br.fmt === 'pdf') await brLoadPdf(book);
    else brSetStageMsg(tr('Preview not supported for this format.', 'Просмотр этого формата не поддерживается.'), true);
  }

  function closeBookReader() {
    if (!br.open) return;
    const wasReadonly = !!(br.book && br.book.readonly);
    if (br.dirty || br.saveTimer) brSaveProgress(true);
    br.open = false;
    if (document.fullscreenElement === $('book-reader-modal')) brToggleFullscreen();
    window.removeEventListener('keydown', brHandleKey);
    if (br.webtoonObs) { br.webtoonObs.disconnect(); br.webtoonObs = null; }
    if (br.pdfRenderTask) { try { br.pdfRenderTask.cancel(); } catch (_) {} br.pdfRenderTask = null; }
    if (br.pdfDoc) { try { br.pdfDoc.destroy(); } catch (_) {} br.pdfDoc = null; }
    br.fb2Sections = []; br.fb2Binaries = {}; br.fb2Notes = {};
    br.mobiSections = []; br.epubChapters = []; br.epubToc = []; br.comicPages = [];
    if ($('br-toc-list')) $('br-toc-list').textContent = '';
    $('br-stage').onscroll = null;
    $('br-stage').textContent = '';
    $('book-reader-modal').classList.add('hidden');
    document.body.style.overflow = '';
    br.book = null;
    if (!wasReadonly && $('tab-books') && $('tab-books').classList.contains('active')) {
      setTimeout(() => loadBooks(booksOffset), 180);
    }
  }

  /* Reader UI controls wiring */
  function brUpdateFullscreen() {
    const btn = $('br-fs');
    const active = document.fullscreenElement === $('book-reader-modal');
    btn.classList.toggle('hidden', !document.fullscreenEnabled);
    btn.classList.toggle('active-toggle', active);
    btn.setAttribute('aria-pressed', String(active));
    btn.title = active ? tr('Exit fullscreen (Esc)', 'Выйти из полноэкранного режима (Esc)') : tr('Fullscreen', 'На весь экран');
    btn.setAttribute('aria-label', btn.title);
  }
  async function brToggleFullscreen() {
    const reader = $('book-reader-modal');
    try {
      if (document.fullscreenElement === reader) await document.exitFullscreen();
      else await reader.requestFullscreen();
    } catch (_) {
      if (br.open) alert(tr('Fullscreen unavailable', 'Полноэкранный режим недоступен'));
    }
  }
  $('book-reader-modal').addEventListener('fullscreenchange', () => {
    $('book-reader-modal').classList.remove('show-controls');
    if (document.fullscreenElement === $('book-reader-modal')) $('br-stage').focus({ preventScroll: true });
    brUpdateFullscreen();
  });
  $('br-stage').addEventListener('click', (ev) => {
    if (document.fullscreenElement !== $('book-reader-modal') || ev.target.closest('a, button') || !window.getSelection().isCollapsed) return;
    const rect = $('br-stage').getBoundingClientRect();
    const x = (ev.clientX - rect.left) / rect.width;
    if (x >= 0.35 && x <= 0.65) $('book-reader-modal').classList.toggle('show-controls');
  });
  $('br-fs').onclick = brToggleFullscreen;
  $('br-close').onclick = closeBookReader;
  $('br-toc-btn').onclick = () => $('br-toc-drawer').classList.toggle('hidden');
  $('br-theme-sel').onchange = () => {
    br.theme = $('br-theme-sel').value;
    localStorage.setItem('korra_br_theme', br.theme);
    brApplyTextTheme();
  };
  $('br-font-dec').onclick = () => {
    br.fontSize = Math.max(13, br.fontSize - 2);
    localStorage.setItem('korra_br_font', String(br.fontSize));
    brApplyTextTheme();
  };
  $('br-font-inc').onclick = () => {
    br.fontSize = Math.min(28, br.fontSize + 2);
    localStorage.setItem('korra_br_font', String(br.fontSize));
    brApplyTextTheme();
  };
  $('br-comic-mode').onchange = () => {
    br.comicMode = $('br-comic-mode').value;
    localStorage.setItem('korra_br_comic_mode', br.comicMode);
    if (br.comicPages.length) brRenderComic();
  };
  $('br-comic-rtl').onclick = () => {
    br.comicRtl = !br.comicRtl;
    localStorage.setItem('korra_br_comic_rtl', br.comicRtl ? '1' : '0');
    if (br.comicPages.length) brRenderComic();
  };
  $('br-comic-fit').onclick = () => {
    br.comicFit = br.comicFit === 'width' ? 'contain' : 'width';
    localStorage.setItem('korra_br_comic_fit', br.comicFit);
    $('br-comic-fit').textContent = br.comicFit === 'width' ? tr('Width', 'Ширина') : tr('Fit', 'Экран');
    $('br-comic-fit').classList.toggle('active-toggle', br.comicFit === 'width');
    if (br.comicPages.length) brRenderComic();
  };
  $('br-pdf-zout').onclick = () => { br.pdfZoom = Math.max(0.5, +(br.pdfZoom - 0.2).toFixed(2)); brRenderPdfPage(br.page); };
  $('br-pdf-zin').onclick = () => { br.pdfZoom = Math.min(3.0, +(br.pdfZoom + 0.2).toFixed(2)); brRenderPdfPage(br.page); };
  $('br-pdf-fit').onclick = () => {
    br.pdfFit = br.pdfFit === 'width' ? 'page' : 'width';
    br.pdfZoom = 1.0;
    $('br-pdf-fit').textContent = br.pdfFit === 'width' ? tr('Fit W', 'Шир.') : tr('Fit P', 'Стр.');
    brRenderPdfPage(br.page);
  };
  $('br-read-btn').onclick = () => {
    if (!br.open || !br.book) return;
    br.finished = !br.finished;
    if (br.finished) br.pct = 1;
    else if (br.pct >= 0.98) br.pct = 0;
    brUpdateReadBtn();
    brSaveProgress(true, br.finished);
  };
  $('br-prev').onclick = () => {
    if (br.fmt === 'cbz' || br.fmt === 'cbr') brComicGo(-(br.comicMode === 'double' ? 2 : 1));
    else if (br.fmt === 'pdf') brRenderPdfPage(br.page - 1);
    else if (br.fmt === 'epub') brLoadEpubChapter(br.chapter - 1, 0, '');
    else if (br.fmt === 'fb2') brRenderFb2Chapter(br.chapter - 1, 0);
    else if (br.fmt === 'mobi') brRenderMobiSection(br.chapter - 1, 0);
  };
  $('br-next').onclick = () => {
    if (br.fmt === 'cbz' || br.fmt === 'cbr') brComicGo(br.comicMode === 'double' ? 2 : 1);
    else if (br.fmt === 'pdf') brRenderPdfPage(br.page + 1);
    else if (br.fmt === 'epub') brLoadEpubChapter(br.chapter + 1, 0, '');
    else if (br.fmt === 'fb2') brRenderFb2Chapter(br.chapter + 1, 0);
    else if (br.fmt === 'mobi') brRenderMobiSection(br.chapter + 1, 0);
  };
  $('br-slider').onchange = () => {
    const v = parseInt($('br-slider').value, 10) || 0;
    if (br.fmt === 'cbz' || br.fmt === 'cbr') { br.page = v + 1; brRenderComic(); }
    else if (br.fmt === 'pdf') brRenderPdfPage(v + 1);
    else if (br.fmt === 'epub') brLoadEpubChapter(v, 0, '');
    else if (br.fmt === 'fb2') brRenderFb2Chapter(v, 0);
    else if (br.fmt === 'mobi') {
      if (br.mobiSections.length > 1) brRenderMobiSection(v, 0);
      else {
        const st = $('br-stage');
        st.scrollTop = Math.round((v / 100) * Math.max(0, st.scrollHeight - st.clientHeight));
      }
    }
  };
  $('br-stage').addEventListener('touchstart', (ev) => {
    if (ev.touches.length === 1) { br.touchX = ev.touches[0].clientX; br.touchY = ev.touches[0].clientY; }
  }, { passive: true });
  $('br-stage').addEventListener('touchend', (ev) => {
    if (!br.open || ev.changedTouches.length !== 1) return;
    if (br.fmt !== 'cbz' && br.fmt !== 'cbr' && br.fmt !== 'pdf') return;
    if ((br.fmt === 'cbz' || br.fmt === 'cbr') && br.comicMode === 'webtoon') return;
    const dx = ev.changedTouches[0].clientX - br.touchX;
    const dy = ev.changedTouches[0].clientY - br.touchY;
    if (Math.abs(dx) > 55 && Math.abs(dx) > Math.abs(dy) * 1.5) {
      if (br.fmt === 'pdf') brRenderPdfPage(br.page + (dx < 0 ? 1 : -1));
      else {
        const step = br.comicMode === 'double' ? 2 : 1;
        const dir = dx < 0 ? 1 : -1;
        brComicGo(br.comicRtl ? -dir * step : dir * step);
      }
    }
  }, { passive: true });

  let brResizeTimer = null;
  window.addEventListener('resize', () => {
    if (!br.open || br.fmt !== 'pdf') return;
    clearTimeout(brResizeTimer);
    brResizeTimer = setTimeout(() => { if (br.open && br.fmt === 'pdf') brRenderPdfPage(br.page); }, 180);
  });

  $('btn-books-cfg-toggle').onclick = () => { $('books-cfg-wrap').classList.toggle('hidden'); };
  $('btn-books-rescan').onclick = async () => {
    $('books-msg').textContent = tr('Scanning books...', 'Сканирование книг...');
    await api('/api/books/rescan', { method: 'POST', body: '{}' });
    refreshBooksStatus();
  };
  let booksSearchDeb = null;
  $('books-search').oninput = () => {
    clearTimeout(booksSearchDeb);
    booksSearchDeb = setTimeout(() => loadBooks(0), 220);
  };
  $('books-fmt').onchange = () => loadBooks(0);
  $('books-sort').onchange = () => loadBooks(0);
  $('books-cfg-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const res = await api('/api/books/config', {
      method: 'POST',
      body: JSON.stringify({
        books_dir: $('books-dir').value.trim(),
        opds_enabled: $('books-opds-en').checked ? 1 : 0,
        kosync_enabled: $('books-ks-en').checked ? 1 : 0,
      })
    });
    $('books-cfg-msg').textContent = res.ok ? tr('Saved.', 'Сохранено.') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
    if (res.ok) { booksDir = ''; refreshBooksStatus(); setTimeout(() => loadBooks(0), 800); }
  };
  $('books-upload').onchange = (ev) => {
    const f = ev.target.files[0];
    if (!f) return;
    $('books-msg').textContent = `${tr('Uploading', 'Загрузка')} ${f.name}...`;
    const xhr = new XMLHttpRequest();
    xhr.onload = () => {
      ev.target.value = '';
      try {
        const res = JSON.parse(xhr.responseText);
        $('books-msg').textContent = res.ok ? tr('Uploaded, scanning...', 'Загружено, сканирование...') : `${tr('Error', 'Ошибка')}: ${res.error || 'upload_failed'}`;
      } catch (_) {}
      refreshBooksStatus();
      setTimeout(() => { refreshBooksStatus(); loadBooks(booksOffset); }, 1200);
    };
    xhr.open('POST', `/api/books/upload?name=${encodeURIComponent(f.name)}`);
    xhr.send(f);
  };

  // ---- Debrid ----
  let debridTab = 'downloads';
  let debridAutoTimer = null;
  let debridDefaultDir = '/mnt/data/Downloads/Debrid';
  let debridDestTouched = false;
  let debridLastProvs = [];

  function switchDebridTab(name) {
    debridTab = name;
    document.querySelectorAll('#debrid-subtabs .subtab').forEach((b) => b.classList.toggle('active', b.dataset.debridTab === name));
    document.querySelectorAll('#tab-debrid .subpanel').forEach((p) => p.classList.toggle('active', p.id === `debrid-pane-${name}`));
    if (name === 'downloads') refreshDebridTasks();
    if (name === 'settings') refreshDebridStatus(true);
    if (name === 'logs') refreshDebridLogs();
  }
  document.querySelectorAll('#debrid-subtabs .subtab').forEach((b) => {
    b.onclick = () => switchDebridTab(b.dataset.debridTab);
  });

  let debridAutoTick = 0;
  let debridHasActive = false;
  let debridTasksInFlight = false;
  function startDebridAuto() {
    if (debridAutoTimer) return;
    debridAutoTick = 0;
    debridAutoTimer = setInterval(() => {
      if (!$('tab-debrid').classList.contains('active')) { stopDebridAuto(); return; }
      if (document.hidden) return;
      debridAutoTick++;
      if (debridTab === 'downloads') {
        if (debridHasActive || debridAutoTick % 5 === 0) refreshDebridTasks();
      } else if (debridTab === 'logs') {
        refreshDebridLogs();
      }
    }, 2000);
  }
  function stopDebridAuto() {
    if (debridAutoTimer) { clearInterval(debridAutoTimer); debridAutoTimer = null; }
  }

  $('debrid-add-dest').addEventListener('input', () => { debridDestTouched = true; });

  const removedProviders = new Set();
  function updateProviderChoices() {
    const select = $('debrid-active');
    const active = select.value;
    const rows = debridLastProvs.filter(p => $(`debrid-key-${p.id}`));
    select.replaceChildren(...rows.map(p => new Option(p.name, p.id)));
    if (rows.some(p => p.id === active)) select.value = active;
    select.disabled = !rows.length;
  }

  function renderDebridProviders(st, rebuildInputs) {
    debridLastProvs = st.providers || [];
    const saved = debridLastProvs.filter(p => p.has_key);
    const select = $('debrid-add-prov');
    const current = select.value;
    select.replaceChildren(...saved.map(p => new Option(p.name, p.id)));
    select.disabled = !saved.length;
    if (saved.some(p => p.id === current)) select.value = current;
    else if (saved.some(p => p.id === st.active)) select.value = st.active;
    if (!rebuildInputs) return;
    removedProviders.clear();
    $('debrid-prov-list').replaceChildren();
    saved.forEach(addDebridProvider);
    updateProviderChoices();
    if (saved.some(p => p.id === st.active)) $('debrid-active').value = st.active;
  }

  function addDebridProvider(p) {
      removedProviders.delete(p.id);
      const row = document.createElement('div');
      row.className = 'debrid-prov-row';

      const head = document.createElement('div');
      head.className = 'debrid-prov-head';
      const nm = document.createElement('div');
      nm.className = 'debrid-prov-name';
      nm.textContent = p.name;
      if (p.torrent) { const t = document.createElement('span'); t.className = 'tag-pill cap'; t.textContent = 'Torrent'; nm.appendChild(t); }
      if (p.magnet) { const t = document.createElement('span'); t.className = 'tag-pill cap'; t.textContent = 'Magnet'; nm.appendChild(t); }
      { const t = document.createElement('span'); t.className = 'tag-pill cap'; t.textContent = 'Web'; nm.appendChild(t); }
      if (p.nzb) { const t = document.createElement('span'); t.className = 'tag-pill cap'; t.textContent = 'NZB'; nm.appendChild(t); }
      if (p.has_key) {
        const t = document.createElement('span');
        t.className = 'tag-pill saved';
        t.textContent = tr('API Key Saved', 'Ключ сохранён');
        nm.appendChild(t);
      }
      const vmsg = document.createElement('span');
      vmsg.id = `debrid-vmsg-${p.id}`;
      vmsg.className = 'muted';
      head.append(nm, vmsg);

      const ctrl = document.createElement('div');
      ctrl.className = 'debrid-prov-ctrl';
      const inp = document.createElement('input');
      inp.type = 'password';
      inp.id = `debrid-key-${p.id}`;
      inp.autocomplete = 'new-password';
      inp.required = !p.has_key;
      inp.placeholder = p.has_key
        ? tr('API Key (saved — leave blank to keep)', 'API-ключ (сохранён — оставьте пустым)')
        : tr(`Enter ${p.name} API Key / Token`, `Введите API-ключ / токен ${p.name}`);

      const btnTest = document.createElement('button');
      btnTest.type = 'button';
      btnTest.className = 'btn sm';
      btnTest.textContent = tr('Test', 'Проверить');
      btnTest.onclick = async () => {
        if (!p.has_key || inp.value) {
          vmsg.textContent = tr('Save the new key first.', 'Сначала сохраните новый ключ.');
          return;
        }
        vmsg.className = 'muted';
        vmsg.textContent = tr('Checking...', 'Проверка...');
        const r = await api('/api/debrid/verify', { method: 'POST', body: JSON.stringify({ provider: p.id }) });
        if (r.ok) {
          vmsg.className = 'ok-txt';
          vmsg.textContent = `✓ ${r.info || 'OK'}`;
        } else {
          vmsg.className = 'err-txt';
          vmsg.textContent = `× ${r.error || 'failed'}`;
        }
      };

      ctrl.append(inp, btnTest, removeButton(p.name, () => {
        if (p.has_key) removedProviders.add(p.id);
        row.remove();
        updateProviderChoices();
      }));
      row.append(head, ctrl);
      $('debrid-prov-list').appendChild(row);
  }

  async function refreshDebridStatus(rebuildInputs) {
    const st = await api('/api/debrid/status');
    if (!st || !st.ok) return;
    debridDefaultDir = st.download_dir || '/mnt/data/Downloads/Debrid';
    const actProv = (st.providers || []).find((p) => p.id === st.active);
    const pName = actProv ? actProv.name : (st.active || 'TorBox');
    $('debrid-pill-prov').textContent = `${pName} ${actProv && actProv.has_key ? '✓' : '— ' + tr('no key', 'нет ключа')}`;
    $('debrid-pill-prov').className = 'pill ' + (actProv && actProv.has_key ? 'ok-txt' : '');
    $('debrid-pill-active').textContent = `${st.active_tasks || 0} ${tr('active', 'активных')}`;
    $('debrid-pill-ram').textContent = `${((st.rss_kb || 0) / 1024).toFixed(1)} MiB`;

    $('debrid-dl-dir').value = debridDefaultDir;
    $('debrid-inc-dir').value = st.incomplete_dir || `${debridDefaultDir}/.incomplete`;
    $('debrid-bat').checked = !!st.pause_on_battery;
    if (!debridDestTouched || !$('debrid-add-dest').value.trim()) {
      $('debrid-add-dest').value = debridDefaultDir;
    }

    renderDebridProviders(st, !!rebuildInputs);
    jacredCache = st.jacred;
    const saved = st.search?.indexers || [];
    legacyJacred = saved.filter(ix => ix.type === 'jacred' && (!jacredCache?.dynamic ||
      (ix.url.startsWith('https://docs.jacred.stream/trackers/') && ix.id !== jacredId(ix.url.split('/').pop()))));
    const regular = saved.filter(ix => ix.type !== 'jacred');
    const group = saved.find(ix => ix.type === 'jacred');
    searchSources = regular.slice();
    if (group) {
      const ids = new Set(regular.map(ix => ix.id.toLowerCase()));
      for (const [slug, count] of Object.entries(jacredCache?.sources || {})) {
        if (!/^[a-z0-9]{1,32}$/.test(slug) || !(count > 0)) continue;
        const id = jacredId(slug);
        if (ids.has(id)) continue;
        const legacy = legacyJacred.find(ix => ix.url.endsWith('/'+slug));
        if (!jacredCache.dynamic && !legacy) continue;
        searchSources.push(jacredCache.dynamic ? {id, name:`JacRed · ${slug}`, type:'jacred', protocol:'torrent'} : legacy);
      }
    }
    updateSearchSources();
    if (rebuildInputs) {
      debridIndexers = st.search?.indexers ? regular : null;
      if (group) {
        const preset = ixCatalog.find(ix => ix.type === 'jacred');
        debridIndexers.unshift(group.url === preset.url ? group : {...preset, id:group.id});
      }
      renderDebridIndexers(st);
    }
  }

  // Offline presets contain only public endpoints, never accounts or Prowlarr IDs.
  let jacredCache, legacyJacred = [];
  function jacredId(slug) { return slug === 'rutracker' ? slug : `jr_${slug}`; }
  const ixCatalog = [
    ['JacRed', 'jacred', 'https://jacred.su/database/latest.tar.zst'],
    ['The Pirate Bay · Apibay', 'apibay', 'https://apibay.org'],
    ['Nyaa.si', 'nyaa', 'https://nyaa.si'],
    ['RuTor', 'rutor', 'https://rutor.is'],
    ['RuTracker', 'rutracker', 'https://disk.yandex.ru/d/EPd4aUMWzv2aSQ'],
    ['YTS', 'yts', 'https://yts.bz'],
    ['AnimeTosho', 'torznab', 'https://feed.animetosho.org/api'],
    ['Anthelion', 'torznab', 'https://anthelion.me/api.php'],
    ['Torrent Network', 'torznab', 'https://tntracker.org/api/torznab/api'],
    ['Generic Torznab', 'torznab', ''], ['Generic Newznab', 'newznab', ''],
    ...[
      ['abNZB', 'abnzb.com'], ['altHUB', 'api.althub.co.za'], ['AnimeTosho (Usenet)', 'feed.animetosho.org'],
      ['DOGnzb', 'api.dognzb.cr'], ['DrunkenSlug', 'drunkenslug.com'], ['GingaDADDY', 'www.gingadaddy.com'],
      ['Miatrix', 'miatrix.com'], ['Newz69', 'newz69.keagaming.com'], ['NinjaCentral', 'ninjacentral.co.za'],
      ['Nzb.life', 'api.nzb.life'], ['NZBCat', 'nzb.cat'], ['NZBFinder', 'nzbfinder.ws'],
      ['NZBGeek', 'api.nzbgeek.info'], ['NZBNest', 'nzbnest.com'], ['NZBNDX', 'www.nzbndx.com'],
      ['NZBNoob', 'nzbnoob.com'], ['NzbPlanet', 'api.nzbplanet.net'], ['nzbRAGE', 'nzbrage.com'],
      ['NZBStars', 'nzbstars.com'],
      ['Tabula Rasa', 'www.tabula-rasa.pw/api/v1'], ['Treasure Map', 'treasure-maps.com'],
      ['UsenetCrawler', 'www.usenet-crawler.com']
    ].map(([name, host]) => [name, 'newznab', `https://${host}/api`])
  ].map(([name, type, url]) => ({name, type, url, protocol: type === 'newznab' ? 'usenet' : 'torrent'}));
  const picker = $('debrid-picker');
  const editor = $('ix-editor');
  let debridIndexers = null;
  function removeButton(name, onRemove) {
    const b = document.createElement('button');
    b.type = 'button'; b.className = 'btn sm ix-x'; b.textContent = '×';
    b.title = tr('Remove ', 'Убрать ') + name;
    b.setAttribute('aria-label', b.title);
    b.onclick = () => { if (confirm(b.title + '?')) onRemove(); };
    return b;
  }
  function ixKind(ix) {
    if (ix.type === 'jacred') return tr('Torrent · Local JacRed', 'Торренты · Локальный JacRed');
    if (ix.type === 'rutracker') return tr('Torrent · Local FTS5 cache','Торренты · Локальный кэш FTS5');
    return ix.type === 'newznab' ? 'Usenet · Newznab' : ix.type === 'torznab' ? 'Torrent · Torznab' : 'Torrent · ' + ix.type.toUpperCase();
  }
  function pickDebrid(services) {
    $('debrid-picker-title').textContent = services ? tr('Add service','Добавить сервис') : tr('Add indexer','Добавить индексер');
    editor.classList.add('hidden');
    $('debrid-choices').classList.remove('hidden');
    const filter = $('debrid-filter'), options = $('debrid-options');
    filter.value = '';
    filter.placeholder = tr('Filter by name or type…','Название или тип…');
    filter.oninput = () => {
      options.replaceChildren();
      for (const p of services ? debridLastProvs : ixCatalog) {
        const info = services ? (p.nzb ? 'Torrent · NZB' : 'Torrent') : ixKind(p);
        if (!`${p.name} ${info}`.toLowerCase().includes(filter.value.trim().toLowerCase())) continue;
        const b = document.createElement('button');
        b.className = 'btn pick'; b.type = 'button'; b.textContent = p.name;
        b.disabled = services ? !!$(`debrid-key-${p.id}`) : p.type === 'jacred' && debridIndexers.some(ix => ix.type === 'jacred');
        const tag = document.createElement('small'); tag.textContent = (b.disabled ? '✓ ' : '') + info;
        b.append(tag);
        b.onclick = () => {
          if (!services) { editIndexer(p, true); return; }
          picker.close(); addDebridProvider(p); updateProviderChoices(); $(`debrid-key-${p.id}`).focus();
        };
        options.append(b);
      }
      if (!options.children.length) options.textContent = tr('No matches','Ничего не найдено');
    };
    filter.oninput(); picker.showModal(); filter.focus();
  }
  $('btn-debrid-prov-add').onclick = () => pickDebrid(true);
  $('btn-debrid-ix-add').onclick = () => pickDebrid(false);
  $('ix-close').onclick = () => picker.close();
  picker.onclose = () => { editor.reset(); editor.onsubmit = null; $('ix-test').onclick = null; };
  function ixLine(ix) { return [ix.id, ix.name, ix.protocol, ix.type, ix.url, ix.key || ''].join('|'); }
  async function probeIndexer(ix, btn, feedback) {
    btn.disabled = true;
    feedback.className = 'ix-result muted'; feedback.textContent = tr('Testing…','Проверка…');
    try {
      if (ix.type === 'jacred' && !jacredCache?.dynamic) ix = searchSources.find(row => row.type === 'jacred') || ix;
      const r = await api('/api/debrid/indexer/test', {method:'POST', body:JSON.stringify({indexer:ixLine(ix)})});
      feedback.className = 'ix-result ' + (r.ok ? 'ok-txt' : 'err-txt');
      feedback.textContent = r.ok ? '✓ OK' : r.error === 'empty_snapshot' ? tr('No records in snapshot','В снимке нет записей') : r.error === 'cache_not_ready' ? tr('Cache not ready','Кэш не готов') : r.error === 'http_error' ? `HTTP ${r.status}` : (r.error || tr('Failed','Ошибка'));
    } catch (_) {
      feedback.textContent = tr('No response','Нет ответа');
    } finally { btn.disabled = false; }
  }
  function editIndexer(ix, adding) {
    const name = $('ix-name'), url = $('ix-url'), key = $('ix-key'), feedback = $('ix-feedback');
    $('debrid-choices').classList.add('hidden'); editor.classList.remove('hidden');
    $('debrid-picker-title').textContent = ixKind(ix);
    name.value = ix.name; url.value = ix.url; key.value = ix.key || '';
    url.readOnly = ix.type === 'rutracker' || ix.type === 'jacred';
    key.closest('label').classList.toggle('hidden', !['newznab','torznab'].includes(ix.type));
    key.placeholder = ix.has_key ? tr('Leave blank to keep the key','Пустое поле сохранит ключ') : '';
    $('ix-apply').textContent = adding ? tr('Add','Добавить') : tr('Apply','Применить');
    feedback.className = 'ix-result muted';
    feedback.textContent = ix.type === 'jacred' ? tr('Weekly update · Trackers are detected from the snapshot.', 'Обновление раз в неделю. Трекеры определяются по снимку.') : url.readOnly ? tr('Yandex Disk · checked daily after saving. Test checks the local cache.', 'Яндекс Диск · проверка раз в сутки после сохранения. Тест проверяет локальный кэш.') : '';
    editor.oninput = () => { feedback.textContent = ''; };
    const draft = () => {
      if (!editor.reportValidity()) return null;
      const row = {...ix, name:name.value.trim(), url:url.value.trim(), key:key.value.trim()};
      if (!row.name || new TextEncoder().encode(row.name).length > 95 || !/^https?:\/\/[^\s@?#]+$/.test(row.url) ||
          /[|;=\x00-\x1f]/.test(row.name+row.url+row.key) || /\s/.test(row.key)) {
        feedback.textContent = tr('Check name, HTTP(S) URL and key.','Проверьте название, HTTP(S) URL и ключ.'); return null;
      }
      if (ix.has_key && row.url !== ix.url && !row.key) {
        feedback.textContent = tr('Enter a key for the new URL.','Для нового адреса введите ключ заново.'); return null;
      }
      if (adding) {
        const slug = row.name.toLowerCase().replace(/[^a-z0-9]+/g,'-').slice(0,32) || row.type;
        row.id = slug;
        for (let i=2; debridIndexers.some(x => x.id.toLowerCase() === row.id); i++) row.id = `${slug}-${i}`;
      }
      return row;
    };
    $('ix-test').onclick = ev => { const row = draft(); if (row) probeIndexer(row, ev.currentTarget, feedback); };
    editor.onsubmit = ev => {
      ev.preventDefault();
      const row = draft(); if (!row) return;
      if (adding) debridIndexers.unshift(row);
      else debridIndexers[debridIndexers.indexOf(ix)] = row;
      picker.close(); renderDebridIndexers();
      if (adding) $('ix-reset').click();
      msg('debrid-cfg-msg', tr('Save & Apply to persist changes.', 'Нажмите «Сохранить и применить».'), 'muted');
    };
    if (!picker.open) picker.showModal(); name.focus();
  }
  // Filter visibility only: saving must always include every configured indexer.
  function filterIndexers() {
    const q = $('ix-find').value.trim().toLowerCase();
    const proto = $('ix-protocol').value, via = $('ix-connection').value;
    const rows = $('debrid-ix-list').children;
    let count = 0;
    for (let i = 0; i < rows.length; i++) {
      const ix = debridIndexers[i];
      const match = (!proto || ix.protocol === proto) && (!via || via === (/^prl\d+$/.test(ix.id) ? 'prl' : 'direct')) &&
        `${ix.name} ${ix.id} ${ixKind(ix)}`.toLowerCase().includes(q);
      rows[i].classList.toggle('hidden', !match);
      if (match) count++;
    }
    $('ix-count').textContent = count === rows.length ? count : `${count} / ${rows.length}`;
    $('ix-none').classList.toggle('hidden', !!count || !rows.length);
    $('debrid-ix-list').scrollTop = 0;
  }
  $('ix-filters').oninput = filterIndexers;
  $('ix-find').onkeydown = ev => { if (ev.key === 'Enter') ev.preventDefault(); };
  $('ix-reset').onclick = () => {
    $('ix-find').value = $('ix-protocol').value = $('ix-connection').value = '';
    filterIndexers();
  };
  function renderDebridIndexers(st) {
    $('btn-debrid-ix-add').disabled = !debridIndexers || debridIndexers.length >= 96;
    const wrap = $('debrid-ix-list'); wrap.replaceChildren();
    for (const ix of debridIndexers || []) {
      const row = document.createElement('div'); row.className = 'ix-row';
      const edit = document.createElement('button'); edit.type = 'button'; edit.className = 'ix-edit';
      const name = document.createElement('strong'), desc = document.createElement('small');
      name.textContent = ix.name;
      desc.textContent = ixKind(ix) + (/^prl\d+$/.test(ix.id) ? ' · Prowlarr' : '') + (ix.has_key || ix.key ? ' · 🔑' : '');
      if (ix.type === 'rutracker' || ix.type === 'jacred') {
        const cache = ix.type === 'jacred' ? jacredCache : st?.rutracker;
        if (cache?.rows) {
          desc.textContent += ` · ${cache.version}`;
          desc.textContent += ` · ${cache.rows.toLocaleString()}`;
          if (ix.type === 'jacred') desc.textContent += ` · ${Object.values(cache.sources || {}).filter(n => n > 0).length} ${tr('trackers','трекеров')}`;
        }
        if (cache?.state === 'updating') desc.textContent += tr(' · Updating…',' · Обновление…');
        if (cache?.state === 'retry') desc.textContent += tr(' · Update failed, retry in 1 h',' · Сбой обновления, повтор через час');
      }
      edit.title = tr('Edit ', 'Изменить ') + ix.name; edit.append(name, desc); edit.onclick = () => editIndexer(ix,false);
      const result = document.createElement('span'); result.className = 'ix-result'; result.setAttribute('role','status');
      const test = document.createElement('button'); test.className = 'btn sm ix-test'; test.type = 'button';
      test.textContent = tr('Test','Проверить'); test.onclick = () => probeIndexer(ix,test,result);
      const rm = removeButton(ix.name, () => { debridIndexers.splice(debridIndexers.indexOf(ix),1); renderDebridIndexers(); });
      rm.classList.add('ix-remove');
      row.append(edit, result, test, rm); wrap.append(row);
    }
    filterIndexers();
  }

  function fmtEta(remBytes, speedBps) {
    if (!speedBps || speedBps <= 0 || remBytes <= 0) return '';
    const s = Math.round(remBytes / speedBps);
    if (s < 60) return `${s}s`;
    const m = Math.floor(s / 60), rs = s % 60;
    if (m < 60) return `${m}m ${String(rs).padStart(2, '0')}s`;
    const h = Math.floor(m / 60), rm = m % 60;
    return `${h}h ${String(rm).padStart(2, '0')}m`;
  }

  function renderDebridTasks(tasks) {
    const tb = $('debrid-dl-body');
    tb.textContent = '';
    const isPending = (s) => ['ready', 'cloud', 'submitting', 'queued'].includes(s);
    const rank = { downloading: 0, ready: 1, cloud: 1, submitting: 1, queued: 1, failed: 2, cancelled: 3, completed: 4 };
    const list = (tasks || []).slice().sort((a, b) => {
      const ra = rank[a.state] ?? 9, rb = rank[b.state] ?? 9;
      if (ra !== rb) return ra - rb;
      if (ra === 1) {
        const pa = (a.priority !== undefined) ? a.priority : (a.id || 0);
        const pb = (b.priority !== undefined) ? b.priority : (b.id || 0);
        return pa - pb;
      }
      return (b.id || 0) - (a.id || 0);
    });
    const runCnt = list.filter((t) => ['submitting', 'cloud', 'downloading'].includes(t.state)).length;
    const qCnt = list.filter((t) => t.state === 'queued' || t.state === 'ready').length;
    const activeCnt = runCnt + qCnt;
    debridHasActive = activeCnt > 0;
    const doneCnt = list.filter((t) => t.state === 'completed').length;
    $('debrid-badge-dl').textContent = activeCnt ? String(activeCnt) : '';
    $('debrid-pill-active').textContent = `${activeCnt} ${tr('in queue', 'в очереди')}`;
    $('debrid-dl-meta').textContent = list.length
      ? `${runCnt} ${tr('active', 'активно')} · ${qCnt} ${tr('queued', 'в очереди')} · ${doneCnt} ${tr('done', 'готово')}`
      : '';

    if (!list.length) {
      const trEl = document.createElement('tr');
      const td = document.createElement('td');
      td.colSpan = 4;
      td.className = 'muted';
      td.textContent = tr('Download queue is empty. Paste any link (hoster, direct URL, magnet) or attach a .torrent / .nzb file above.', 'Очередь загрузок пуста. Вставьте любую ссылку (файлообменник, прямой URL, magnet) или прикрепите .torrent / .nzb файл выше.');
      trEl.appendChild(td);
      tb.appendChild(trEl);
      return;
    }

    const pendingPeers = list.filter((x) => isPending(x.state));
    const pendingIdxMap = new Map(pendingPeers.map((x, i) => [x.id, i]));
    const frag = document.createDocumentFragment();
    list.forEach((t) => {
      const trEl = document.createElement('tr');
      const tdN = document.createElement('td');
      const titleDiv = document.createElement('div');
      titleDiv.style.fontWeight = '600';
      titleDiv.style.wordBreak = 'break-word';
      titleDiv.textContent = t.name || `#${t.id}`;
      const subDiv = document.createElement('div');
      subDiv.className = 't-sub';
      let subTxt = `→ ${t.dest_dir || debridDefaultDir}`;
      if (t.files_total > 1) subTxt += ` · ${t.files_done}/${t.files_total} ${tr('files', 'файлов')}`;
      if (t.state === 'downloading' && t.current_file && t.current_file !== t.name) subTxt += ` · ${t.current_file}`;
      subDiv.textContent = subTxt;
      tdN.append(titleDiv, subDiv);

      const tdS = document.createElement('td');
      const pSpan = document.createElement('div');
      pSpan.textContent = t.provider_name || t.provider;
      const kSpan = document.createElement('span');
      kSpan.className = 'tag-pill' + (t.kind === 'nzb' ? ' nzb' : '');
      kSpan.textContent = t.kind === 'url' ? 'WEB' : (t.kind || 'magnet').toUpperCase();
      tdS.append(pSpan, kSpan);

      const tdP = document.createElement('td');
      let pct = 0;
      let label = '';
      let indet = false;
      if (t.state === 'completed') {
        pct = 100;
        label = `${tr('Completed', 'Готово')}${t.already_on_ssd ? ` · ${tr('already on SSD', 'уже на SSD')}` : ''} · ${fmtBytes(t.size || t.done || 0)}`;
      } else if (t.state === 'downloading') {
        pct = t.size > 0 ? Math.min(100, Math.round((t.done * 100) / t.size)) : 0;
        const eta = t.size > t.done ? fmtEta(t.size - t.done, t.speed) : '';
        label = `${tr('Downloading', 'Скачивание')} ${pct}% · ${fmtBytes(t.done)}/${fmtBytes(t.size)}`
          + (t.speed > 0 ? ` · ${fmtBytes(t.speed)}/s` : '')
          + (eta ? ` · ${eta}` : '');
      } else if (t.state === 'ready') {
        pct = (t.size > 0 && t.done > 0) ? Math.min(100, Math.round((t.done * 100) / t.size)) : 0;
        label = `${tr('Ready in cloud — SSD queue', 'Готово в облаке — очередь SSD')}${t.queue_pos > 0 ? ` #${t.queue_pos}` : ''}`
          + (t.size > 0 ? ` · ${fmtBytes(t.size)}` : '');
      } else if (t.state === 'cloud') {
        pct = Math.max(0, Math.min(100, t.cloud_pct || 0));
        label = `${tr('Debrid cloud', 'Облако Debrid')} (${t.cloud_state || 'caching'}) ${pct}%`;
      } else if (t.state === 'submitting') {
        indet = true;
        label = tr('Submitting to Debrid...', 'Отправка в Debrid...');
      } else if (t.state === 'queued') {
        label = t.retries ? `${tr('Auto-retry', 'Автоповтор')} ${t.retries}/3 · ${t.error}`
          : `${tr('Queued', 'В очереди')}${t.queue_pos > 0 ? ` (#${t.queue_pos})` : ''}`;
      } else if (t.state === 'failed') {
        label = `${tr('Failed', 'Ошибка')}: ${debridError(t.error || 'error')}`;
      } else if (t.state === 'cancelled') {
        if (t.error === 'duplicate_in_queue') label = tr('Duplicate — already in queue', 'Дубликат — уже в очереди');
        else if (t.error === 'already_downloaded') label = tr('Skipped — already downloaded', 'Пропущено — уже скачано');
        else label = tr('Cancelled', 'Отменено');
      }
      const lDiv = document.createElement('div');
      lDiv.className = t.state === 'failed' ? 'err-txt' : (t.state === 'completed' ? 'ok-txt' : '');
      lDiv.style.fontSize = '12.5px';
      lDiv.textContent = label;
      tdP.appendChild(lDiv);
      if (['queued', 'submitting', 'cloud', 'ready', 'downloading', 'completed'].includes(t.state)) {
        const bar = document.createElement('div');
        bar.className = 't-bar';
        const fill = document.createElement('div');
        fill.className = 't-bar-fill' + (t.state === 'completed' ? ' done' : (t.state === 'cloud' ? ' cloud' : (indet ? ' indet' : '')));
        if (!indet) fill.style.width = `${pct}%`;
        bar.appendChild(fill);
        tdP.appendChild(bar);
      }

      const tdA = document.createElement('td');
      const acts = document.createElement('div');
      acts.className = 'actions';
      if (isPending(t.state)) {
        if (pendingPeers.length > 1) {
          const idxInPeers = pendingIdxMap.get(t.id);
          const btnUp = document.createElement('button');
          btnUp.type = 'button';
          btnUp.className = 'btn ghost sm';
          btnUp.textContent = '↑';
          btnUp.title = tr('Move up in queue', 'Поднять в очереди');
          btnUp.disabled = idxInPeers <= 0;
          btnUp.onclick = async () => {
            await api('/api/debrid/move', { method: 'POST', body: JSON.stringify({ id: t.id, dir: 'up' }) });
            refreshDebridTasks();
          };
          const btnDn = document.createElement('button');
          btnDn.type = 'button';
          btnDn.className = 'btn ghost sm';
          btnDn.textContent = '↓';
          btnDn.title = tr('Move down in queue', 'Опустить в очереди');
          btnDn.disabled = idxInPeers >= pendingPeers.length - 1;
          btnDn.onclick = async () => {
            await api('/api/debrid/move', { method: 'POST', body: JSON.stringify({ id: t.id, dir: 'down' }) });
            refreshDebridTasks();
          };
          acts.append(btnUp, btnDn);
        }
      }
      const btnDir = document.createElement('button');
      btnDir.type = 'button';
      btnDir.className = 'btn ghost sm';
      btnDir.textContent = '📁';
      btnDir.title = tr('Move to directory', 'Переместить в директорию');
      btnDir.onclick = () => openDebridDestModal(t);
      acts.appendChild(btnDir);

      if (t.state === 'failed' || t.state === 'cancelled') {
        const btnRetry = document.createElement('button');
        btnRetry.type = 'button';
        btnRetry.className = 'btn ghost sm';
        btnRetry.textContent = '↻';
        btnRetry.title = tr('Retry', 'Повторить');
        btnRetry.onclick = async () => {
          await api('/api/debrid/cancel', { method: 'POST', body: JSON.stringify({ retry: t.id }) });
          refreshDebridTasks();
        };
        acts.appendChild(btnRetry);
      }
      const btnDel = document.createElement('button');
      btnDel.type = 'button';
      btnDel.className = 'btn ghost sm';
      btnDel.textContent = '×';
      btnDel.title = ['completed', 'failed', 'cancelled'].includes(t.state) ? tr('Remove', 'Удалить') : tr('Cancel', 'Отменить');
      btnDel.onclick = async () => {
        await api('/api/debrid/cancel', { method: 'POST', body: JSON.stringify({ id: t.id }) });
        refreshDebridTasks();
      };
      acts.appendChild(btnDel);
      tdA.appendChild(acts);

      trEl.append(tdN, tdS, tdP, tdA);
      frag.appendChild(trEl);
    });
    tb.appendChild(frag);
  }

  let debridDestTaskId = 0;

  function openDebridDestModal(t) {
    debridDestTaskId = t.id;
    $('debrid-dest-mtitle').textContent = tr('Move to Directory', 'Переместить в директорию');
    $('debrid-dest-task').textContent = t.name || `#${t.id}`;
    $('debrid-dest-hint').textContent = t.state === 'completed'
      ? tr('Downloaded file/folder on SSD will be moved to the new directory.', 'Скачанный файл/папка на SSD будет перенесён в новую директорию.')
      : tr('File will be saved to this directory upon completion (created automatically if missing).', 'Файл сохранится в эту директорию по завершении (создастся автоматически, если её нет).');
    $('debrid-dest-inp').value = (t.dest_dir || debridDefaultDir || '/mnt/data/Downloads/Debrid').replace(/\/+$/, '');
    $('debrid-dest-err').textContent = '';
    $('debrid-dest-ok').textContent = tr('Move', 'Переместить');
    $('debrid-dest-cancel').textContent = tr('Cancel', 'Отмена');
    $('debrid-dest-modal').classList.remove('hidden');
    setTimeout(() => { $('debrid-dest-inp').focus(); $('debrid-dest-inp').select(); }, 20);
  }

  function closeDebridDestModal() {
    $('debrid-dest-modal').classList.add('hidden');
    debridDestTaskId = 0;
  }

  $('debrid-dest-mclose').onclick = closeDebridDestModal;
  $('debrid-dest-cancel').onclick = closeDebridDestModal;
  $('debrid-dest-modal').addEventListener('click', (ev) => {
    if (ev.target === $('debrid-dest-modal')) closeDebridDestModal();
  });
  $('debrid-dest-inp').addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') closeDebridDestModal();
  });
  $('debrid-dest-form').onsubmit = async (ev) => {
    ev.preventDefault();
    if (!debridDestTaskId) return;
    const newDest = $('debrid-dest-inp').value.trim().replace(/\/+$/, '');
    const errEl = $('debrid-dest-err');
    if (!newDest || !newDest.startsWith('/mnt/data')) {
      errEl.textContent = tr('Path must be inside /mnt/data', 'Путь должен находиться внутри /mnt/data');
      return;
    }
    errEl.textContent = '';
    const r = await api('/api/debrid/dest', {
      method: 'POST',
      body: JSON.stringify({ id: debridDestTaskId, dest_dir: newDest })
    });
    if (r && r.ok) {
      closeDebridDestModal();
      refreshDebridTasks();
    } else {
      const code = (r && r.error) || 'move_failed';
      errEl.textContent = code === 'target_exists'
        ? tr('A file with the same name already exists in the target directory.', 'Файл с таким именем уже существует в целевой папке.')
        : `${tr('Error', 'Ошибка')}: ${debridError(code)}`;
    }
  };

  async function refreshDebridTasks() {
    if (debridTasksInFlight) return;
    debridTasksInFlight = true;
    try {
      const r = await api('/api/debrid/tasks');
      if (r && r.ok) renderDebridTasks(r.tasks || []);
    } catch (_) {
    } finally {
      debridTasksInFlight = false;
    }
  }

  async function refreshDebridLogs() {
    const r = await api('/api/debrid/logs');
    if (!r || !r.ok) return;
    const pre = $('debrid-logs-pre');
    pre.textContent = (r.lines || []).map((l) => {
      const d = new Date((l.ts || 0) * 1000);
      return `[${d.toTimeString().slice(0, 8)}] ${l.msg}`;
    }).join('\n') || tr('No log entries yet.', 'Записей пока нет.');
    pre.scrollTop = pre.scrollHeight;
  }

  $('btn-debrid-refresh').onclick = () => {
    refreshDebridStatus(debridTab === 'settings');
    if (debridTab === 'downloads') refreshDebridTasks();
    if (debridTab === 'logs') refreshDebridLogs();
  };

  $('btn-debrid-clear').onclick = async () => {
    await api('/api/debrid/cancel', { method: 'POST', body: JSON.stringify({ clear: 1, scope: 'completed' }) });
    refreshDebridTasks();
  };
  $('btn-debrid-clear-fail').onclick = async () => {
    await api('/api/debrid/cancel', { method: 'POST', body: JSON.stringify({ clear: 1, scope: 'failed' }) });
    refreshDebridTasks();
  };
  $('btn-debrid-logs-clr').onclick = async () => {
    await api('/api/debrid/logs/clear', { method: 'POST', body: '{}' });
    refreshDebridLogs();
  };

  function debridStateLabel(st) {
    const map = {
      queued: tr('Queued', 'В очереди'),
      submitting: tr('Submitting', 'Отправка'),
      cloud: tr('In cloud', 'В облаке'),
      ready: tr('SSD queue', 'Очередь SSD'),
      downloading: tr('Downloading', 'Скачивание'),
      completed: tr('Completed', 'Готово'),
    };
    return map[st] || st || '';
  }

  function debridError(code) {
    return code === 'dest_not_writable' ? tr('Cannot write to this folder. Choose another destination.', 'Нет записи в эту папку. Выберите другую папку.') : code;
  }

  function showDebridAddError(msg, r, onForce) {
    msg.textContent = '';
    msg.className = 'err-txt';
    if (r && r.error === 'duplicate_in_queue') {
      const stLbl = debridStateLabel(r.existing_state);
      const who = r.existing_name ? `: ${r.existing_name}` : '';
      const idTxt = r.existing_id ? `#${r.existing_id}${stLbl ? ', ' + stLbl : ''}` : stLbl;
      msg.textContent = `${tr('Already in queue', 'Эта раздача уже в очереди')}${idTxt ? ` (${idTxt})` : ''}${who}`;
      return;
    }
    if (r && r.error === 'already_downloaded') {
      const who = r.existing_name || '';
      const where = r.existing_dest ? ` → ${r.existing_dest}` : '';
      const span = document.createElement('span');
      span.textContent = `${tr('Already downloaded', 'Эта раздача уже скачана')}${who ? `: ${who}` : ''}${where} `;
      msg.appendChild(span);
      if (typeof onForce === 'function') {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'btn ghost sm';
        btn.style.marginLeft = '6px';
        btn.textContent = tr('Download anyway', 'Скачать повторно');
        btn.onclick = () => onForce();
        msg.appendChild(btn);
      }
      return;
    }
    msg.textContent = `${tr('Error', 'Ошибка')}: ${debridError(r?.error || 'failed')}`;
  }

  async function submitDebridAdd(force, result) {
    const prov = $('debrid-add-prov').value;
    const msg = $(result ? 'debrid-search-msg' : 'debrid-add-msg');
    if (!prov) {
      msg.className = 'err-txt';
      msg.textContent = tr('Add a service in Settings first.', 'Сначала добавьте сервис в настройках.');
      return;
    }
    const dest = $('debrid-add-dest').value.trim().replace(/\/+$/, '') || debridDefaultDir;
    const src = result ? result.link : $('debrid-add-src').value.trim();
    const file = !result && $('debrid-add-file').files[0];

    if (!file && !src) {
      msg.className = 'err-txt';
      msg.textContent = tr('Paste a link or attach a .torrent / .nzb file.', 'Вставьте ссылку или прикрепите .torrent / .nzb файл.');
      return;
    }

    if (file) {
      msg.className = 'muted';
      msg.textContent = `${tr('Uploading', 'Загрузка')} ${file.name}...`;
      const xhr = new XMLHttpRequest();
      xhr.upload.onprogress = (e) => {
        if (e.lengthComputable) {
          const pct = Math.round((e.loaded * 100) / e.total);
          msg.textContent = `${tr('Uploading', 'Загрузка')} ${file.name} (${pct}%)...`;
        }
      };
      xhr.onload = () => {
        try {
          const r = JSON.parse(xhr.responseText);
          if (r.ok) {
            msg.className = 'ok-txt';
            msg.textContent = `${tr('Queued task', 'Добавлено в очередь')} #${r.id} → ${dest}`;
            $('debrid-add-file').value = '';
            refreshDebridTasks();
          } else {
            showDebridAddError(msg, r, () => submitDebridAdd(true));
          }
        } catch (_) {
          msg.className = 'err-txt';
          msg.textContent = `${tr('Upload failed', 'Ошибка загрузки')} (HTTP ${xhr.status})`;
        }
      };
      xhr.onerror = () => { msg.className = 'err-txt'; msg.textContent = tr('Network error', 'Ошибка сети'); };
      xhr.open('POST', `/api/debrid/upload?provider=${encodeURIComponent(prov)}&dest=${encodeURIComponent(dest)}&name=${encodeURIComponent(file.name)}${force ? '&force=1' : ''}`);
      xhr.send(file);
      return;
    }

    msg.className = 'muted';
    msg.textContent = tr('Submitting...', 'Отправка...');
    const payload = { provider: prov, dest_dir: dest, source: src };
    if (result?.usenet) payload.kind = 'nzb';
    if (force) payload.force = 1;
    const r = await api('/api/debrid/add', {
      method: 'POST',
      body: JSON.stringify(payload)
    });
    if (r.ok) {
      msg.className = 'ok-txt';
      msg.textContent = `${tr('Queued task', 'Добавлено в очередь')} #${r.id} → ${dest}`;
      if (!result) $('debrid-add-src').value = '';
      refreshDebridTasks();
    } else {
      showDebridAddError(msg, r, () => submitDebridAdd(true, result));
    }
  }

  $('debrid-add-form').onsubmit = async (ev) => {
    ev.preventDefault();
    await submitDebridAdd(false);
  };

  // Search the saved sources, never unsaved edits in the settings dialog.
  let searchSources = [];
  const searchSource = $('sf-indexer'), searchProtocol = $('sf-protocol');
  function updateSeedInput() {
    const ix = searchSources.find(x => x.id === searchSource.value);
    $('sf-seeds').disabled = (ix?.protocol || searchProtocol.value) === 'usenet';
  }
  function updateSearchSources() {
    const previous = searchSource.value;
    const options = searchSources.filter(ix => !searchProtocol.value || ix.protocol === searchProtocol.value)
      .sort((a,b) => a.name.localeCompare(b.name));
    searchSource.replaceChildren(searchSource.options[0], ...options.map(ix => new Option(ix.name, ix.id)));
    searchSource.value = options.some(ix => ix.id === previous) ? previous : '';
    updateSeedInput();
  }
  let searchRows = null;
  $('sf-reset').onclick = () => {
    $('sf-fields').querySelectorAll('input, select').forEach(el => { el.value = ''; });
    updateSearchSources();
    $('sf-fields').dispatchEvent(new Event('input'));
  };
  $('sf-fields').oninput = (ev) => {
    if (ev.target === searchProtocol) updateSearchSources();
    if (ev.target === searchSource) updateSeedInput();
    const min = $('sf-minsize'), max = $('sf-maxsize');
    max.setCustomValidity(max.value && +min.value > +max.value ?
      tr('Maximum is below minimum.', 'Верхняя граница меньше нижней.') : '');
    renderSearchResults();
  };
  function searchFilters() {
    const params = {};
    for (const name of ['indexer','protocol','cat','quality','sort','minsize','maxsize','seeds']) {
      const field = $('sf-' + name);
      if (!field.value || field.disabled) continue;
      const value = name.endsWith('size') ? Math.round(+field.value * 1024 ** 3) : name === 'seeds' ? +field.value : field.value;
      params[name === 'seeds' ? 'minseeds' : name] = value;
    }
    return params;
  }
  function renderSearchResults() {
    if (!searchRows || $('sf-fields').querySelector(':invalid')) return;
    const f = searchFilters();
    const rows = searchRows.filter(r =>
      (!f.indexer || r.indexer === f.indexer) && (!f.protocol || r.protocol === f.protocol) &&
      (!f.cat || r.category[0] === f.cat[0]) &&
      (!f.quality || r.title.toLowerCase().includes(f.quality) || (f.quality === '2160p' && /4k/i.test(r.title))) &&
      (!f.minsize || r.size >= f.minsize) && (!f.maxsize || (r.size > 0 && r.size <= f.maxsize)) &&
      (!f.minseeds || r.seeds >= f.minseeds));
    if (f.sort === 'largest') rows.sort((a,b) => b.size - a.size);
    if (f.sort === 'smallest') rows.sort((a,b) => (a.size || Infinity) - (b.size || Infinity));
    if (f.sort === 'title') rows.sort((a,b) => a.title.localeCompare(b.title, undefined, {sensitivity:'base'}));
    if (f.sort === 'seeds') rows.sort((a,b) => b.seeds - a.seeds || (a.seeds >= 0 ? b.size - a.size : 0));
    const out = $('debrid-search-results');
    out.replaceChildren(...rows.map(r => r.row));
    out.scrollTop = 0;
    msg('debrid-search-msg', rows.length ? `${rows.length} ${tr('results', 'результатов')}` :
      tr('No matches. Try different filters.', 'Нет совпадений. Попробуйте изменить фильтры.'));
  }
  function debridSearchRow(item, category) {
    const link = item.querySelector('link') ? item.querySelector('link').textContent : '';
    const title = item.querySelector('title') ? item.querySelector('title').textContent : '';
    const size = item.querySelector('size') ? +item.querySelector('size').textContent : 0;
    const attrs = Array.from(item.getElementsByTagNameNS('*', 'attr'));
    const aget = (n) => { const a = attrs.find((x) => x.getAttribute('name') === n); return a ? a.getAttribute('value') : ''; };
    const seeders = aget('seeders');
    const idx = aget('indexer');
    const row = document.createElement('div');
    row.className = 'debrid-search-item';
    row.style.cssText = 'display:flex;align-items:center;gap:10px;padding:8px 0;border-bottom:1px solid var(--border,#333)';
    const meta = [];
    if (idx) meta.push(idx);
    const usenet = aget('protocol') === 'usenet';
    meta.push(usenet ? 'Usenet' : 'Torrent');
    if (!usenet && seeders && +seeders >= 0) meta.push(`S:${seeders}`);
    if (size > 0) meta.push(fmtBytes(size));
    row.innerHTML = `<div style="flex:1;min-width:0"><div style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap"></div><div class="muted" style="font-size:12px"></div></div>`;
    row.firstChild.firstChild.textContent = title;
    row.firstChild.firstChild.title = title;
    row.firstChild.lastChild.textContent = meta.join(' · ');
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'btn sm primary';
    btn.textContent = tr('Download via Debrid', 'Скачать через Debrid');
    btn.disabled = !link;
    btn.onclick = async () => {
      btn.disabled = true;
      try { await submitDebridAdd(false, {link, usenet}); }
      finally { btn.disabled = false; }
    };
    row.appendChild(btn);
    return {row, title, size, indexer: aget('indexerId'), protocol: aget('protocol'),
      category: aget('category') || category || '', seeds: usenet ? -1 : +seeders};
  }
  function msg(id, text, cls) {
    const el = $(id);
    el.className = cls || 'muted';
    el.textContent = text;
  }


  $('debrid-search-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const q = $('debrid-search-q').value.trim();
    if (!q) return;
    const submit = ev.currentTarget.querySelector('[type=submit]');
    if (submit.disabled) return;
    searchRows = null;
    $('debrid-search-results').replaceChildren();
    msg('debrid-search-msg', tr('Searching...', 'Поиск...'));
    const filters = searchFilters();
    const params = new URLSearchParams({q, ...filters});
    submit.disabled = true;
    let xml = null;
    try {
      const r = await fetch(`/api/debrid/search?${params}`);
      if (r.status === 401) { showLogin(); return; }
      xml = await r.text();
    } catch (_) {
      msg('debrid-search-msg', tr('Network error', 'Ошибка сети'), 'err-txt');
      return;
    } finally { submit.disabled = false; }
    if (q !== $('debrid-search-q').value.trim()) {
      msg('debrid-search-msg', tr('Search changed. Search again.', 'Условия изменены. Запустите поиск ещё раз.'));
      return;
    }
    if (xml[0] !== '<') {
      let err = 'search_failed';
      try { err = (JSON.parse(xml).error) || err; } catch (_) {}
      msg('debrid-search-msg', `${tr('Error', 'Ошибка')}: ${err}`, 'err-txt');
      return;
    }
    const doc = new DOMParser().parseFromString(xml, 'application/xml');
    const error = doc.querySelector('error, parsererror');
    if (error) {
      msg('debrid-search-msg', error.getAttribute('description') || tr('Invalid response', 'Неверный ответ'), 'err-txt');
      return;
    }
    searchRows = Array.from(doc.querySelectorAll('item')).slice(0, 100).map(it => debridSearchRow(it, filters.cat));
    renderSearchResults();
  };

  $('debrid-cfg-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const payload = {
      active: $('debrid-active').value,
      download_dir: $('debrid-dl-dir').value.trim(),
      incomplete_dir: $('debrid-inc-dir').value.trim(),
      pause_on_battery: $('debrid-bat').checked ? 1 : 0,
    };
    debridLastProvs.forEach((p) => {
      const el = $(`debrid-key-${p.id}`);
      if (el && el.value.trim()) payload[`key_${p.id}`] = el.value.trim();
    });
    removedProviders.forEach(id => { payload[`clear_${id}`] = 1; });
    if (debridIndexers !== null) {
      // Retain custom tracker IDs for existing clients, and all entries on older daemons.
      const rows = debridIndexers.flatMap(ix => ix.type === 'jacred' && legacyJacred.length ? legacyJacred : [ix]);
      payload.search_indexers = rows.map(ixLine).join(';');
    }
    const r = await api('/api/debrid/config', { method: 'POST', body: JSON.stringify(payload) });
    const msg = $('debrid-cfg-msg');
    if (r && r.ok) {
      msg.className = 'ok-txt';
      msg.textContent = tr('Saved and reloaded.', 'Сохранено и применено.');
      debridDestTouched = false;
      refreshDebridStatus(true);
    } else {
      msg.className = 'err-txt';
      msg.textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'save_failed'}`;
    }
  };

  // ---- Music Player, Tag Editor & Renamer ----
  let musicTab = 'folders';
  let musicQueue = [];
  let musicSavedQueue = [];
  let musicIdx = -1;
  let musicShuffleMode = 'off'; // off | tracks | folders
  let musicRepeat = 'all';      // off | all | one
  let musicFldOffset = 0;
  let musicTrkOffset = 0;
  let musicOpenFolder = null;
  let musicEditTarget = null;   // { type: 'track', track } | { type: 'folder', folder }
  let musicCfg = { dir_fmt: '{album_artist}/{year} - {album}', file_fmt: '{track:02d} - {title}' };
  let musicSeeking = false;
  let musicPendingSeek = null;
  let musicFolderHydrated = false;
  let musicRadioState = { mode: '', seed: '', label: '', fromYear: '', toYear: '' };
  let musicRadioLoaded = false;
  let musicRadioArtists = [];
  let musicRadioPickedArtist = null;
  let musicRadioAcMatches = [];
  let musicRadioAcIdx = -1;
  let musicScrob = { id: '', root: -1, startedAt: 0, duration: 0, accumSec: 0, playingSince: 0, nowSent: false, submitted: false };
  const mAudio = $('music-audio');

  function resetMusicScrob(t) {
    musicScrob = {
      id: (t && t.id) || '',
      root: (t && t.root === 0) ? 0 : -1,
      startedAt: Math.floor(Date.now() / 1000),
      duration: (t && t.duration) || 0,
      accumSec: 0,
      playingSince: 0,
      nowSent: false,
      submitted: false,
    };
  }
  function musicScrobPlayedSec() {
    return musicScrob.accumSec + (musicScrob.playingSince ? Math.max(0, (Date.now() - musicScrob.playingSince) / 1000) : 0);
  }
  function musicScrobPauseAccum() {
    if (musicScrob.playingSince) {
      musicScrob.accumSec += Math.max(0, (Date.now() - musicScrob.playingSince) / 1000);
      musicScrob.playingSince = 0;
    }
  }
  function sendMusicScrobble(id, submission, ts) {
    if (!id) return;
    const payload = submission ? { id, submission: true, ts } : { id, submission: false };
    api('/api/music/scrobble', { method: 'POST', body: JSON.stringify(payload) }).catch(() => {});
  }
  function checkMusicScrobSubmit(dur, minRatio) {
    if (!musicScrob.id || musicScrob.root !== 0 || musicScrob.submitted) return;
    const d = dur > 0 ? dur : (musicScrob.duration || 0);
    const thr = d > 0 ? Math.min(240, Math.max(5, d * minRatio)) : 30;
    if (musicScrobPlayedSec() >= thr) {
      musicScrob.submitted = true;
      sendMusicScrobble(musicScrob.id, true, musicScrob.startedAt);
    }
  }

  const savedVol = parseInt(localStorage.getItem('korra_music_vol') || '85', 10);
  $('music-vol').value = String(isNaN(savedVol) ? 85 : savedVol);
  mAudio.volume = (isNaN(savedVol) ? 85 : savedVol) / 100;

  function fmtDur(sec) {
    if (!sec || !isFinite(sec) || sec < 0) return '0:00';
    const s = Math.floor(sec), h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), rs = s % 60;
    if (h > 0) return `${h}:${String(m).padStart(2, '0')}:${String(rs).padStart(2, '0')}`;
    return `${m}:${String(rs).padStart(2, '0')}`;
  }
  function fmtQual(t) {
    const parts = [(t.fmt || '').toUpperCase()];
    if (t.sample_rate >= 48000) parts.push(`${(t.sample_rate / 1000).toFixed(1)} kHz`);
    if (t.bitrate > 0) parts.push(`${t.bitrate} kbps`);
    return parts.filter(Boolean).join(' · ');
  }
  function switchMusicTab(name) {
    musicTab = name;
    document.querySelectorAll('#music-subtabs .subtab').forEach((b) => b.classList.toggle('active', b.dataset.musicTab === name));
    document.querySelectorAll('#tab-music .subpanel').forEach((p) => p.classList.toggle('active', p.id === `music-pane-${name}`));
    if (name === 'folders') loadMusicFolders(musicFldOffset);
    if (name === 'tracks') loadMusicTracks(musicTrkOffset);
    if (name === 'radio') loadMusicRadioOptions(false);
    if (name === 'settings') {
      refreshMusicStatus();
      refreshMusicScrobbleStatus();
      if ($('music-sub-url')) $('music-sub-url').textContent = `${location.origin}  (OpenSubsonic 1.16.1 · /rest/ping)`;
    }
  }
  document.querySelectorAll('#music-subtabs .subtab').forEach((b) => {
    b.onclick = () => switchMusicTab(b.dataset.musicTab);
  });

  const SHUF_SVG_BASE = '<svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="16 3 21 3 21 8"></polyline><line x1="4" y1="20" x2="21" y2="3"></line><polyline points="21 16 21 21 16 21"></polyline><line x1="15" y1="15" x2="21" y2="21"></line><line x1="4" y1="4" x2="9" y2="9"></line></svg>';
  const SHUF_SVG_TRACK = `${SHUF_SVG_BASE}<svg viewBox="0 0 24 24" width="12" height="12" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M9 18V5l12-2v13"></path><circle cx="6" cy="18" r="3"></circle><circle cx="18" cy="16" r="3"></circle></svg>`;
  const SHUF_SVG_FOLDER = `${SHUF_SVG_BASE}<svg viewBox="0 0 24 24" width="12" height="12" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z"></path></svg>`;

  function updateShuffleButtons() {
    const shufBtn = $('btn-music-shuffle');
    shufBtn.classList.toggle('active-toggle', musicShuffleMode !== 'off');
    shufBtn.innerHTML = musicShuffleMode === 'tracks' ? SHUF_SVG_TRACK
      : (musicShuffleMode === 'folders' ? SHUF_SVG_FOLDER : SHUF_SVG_BASE);
    shufBtn.title = musicShuffleMode === 'tracks'
      ? tr('Shuffle: Tracks (click for Folders)', 'Шафл: треки (нажмите для папок)')
      : (musicShuffleMode === 'folders'
        ? tr('Shuffle: Folders (click to turn off)', 'Шафл: папки (нажмите для отключения)')
        : tr('Shuffle: Off (click for Tracks)', 'Шафл: выкл (нажмите для треков)'));
    const qPill = $('music-pill-q');
    if (musicQueue.length > 0 && musicIdx >= 0) {
      qPill.classList.remove('hidden');
      const modeLbl = musicShuffleMode === 'folders' ? tr(' · Folder Shuffle', ' · Шафл папок')
        : (musicShuffleMode === 'tracks' ? tr(' · Track Shuffle', ' · Шафл треков') : '');
      qPill.textContent = `${musicIdx + 1}/${musicQueue.length}${modeLbl}`;
    } else {
      qPill.classList.add('hidden');
    }
  }

  function renderNowPlaying(t) {
    const art = $('music-art');
    art.textContent = '';
    if (t && t.has_cover && t.cover_id) {
      const img = document.createElement('img');
      img.src = `/api/music/cover?id=${encodeURIComponent(t.cover_id)}`;
      img.onerror = () => { art.innerHTML = '<svg viewBox="0 0 24 24" class="music-art-svg"><circle cx="12" cy="12" r="9" fill="none" stroke="currentColor" stroke-width="1.6"/><circle cx="12" cy="12" r="2.6" fill="currentColor"/></svg>'; };
      art.appendChild(img);
    } else {
      art.innerHTML = '<svg viewBox="0 0 24 24" class="music-art-svg"><circle cx="12" cy="12" r="9" fill="none" stroke="currentColor" stroke-width="1.6"/><circle cx="12" cy="12" r="2.6" fill="currentColor"/></svg>';
    }
    if (!t) return;
    $('music-now-title').textContent = t.title || t.rel_path;
    $('music-now-sub').textContent = [t.artist || tr('Unknown Artist', 'Неизвестный'), t.album || t.folder || ''].filter(Boolean).join(' · ');
    $('music-now-fmt').textContent = fmtQual(t);
    $('music-now-fmt').classList.remove('hidden');
    $('music-now-src').textContent = t.root_name || 'Music';
    $('music-now-src').classList.remove('hidden');
    $('btn-music-now-tag').classList.remove('hidden');
    $('btn-music-now-tag').onclick = () => openMusicTagEditor({ type: 'track', track: t });
    if ($('btn-music-now-radio')) {
      const seedAr = t.album_artist || t.artist || '';
      const isMusicRoot = (t.root === undefined || t.root === 0);
      $('btn-music-now-radio').classList.toggle('hidden', !isMusicRoot || (!t.id && !seedAr));
      $('btn-music-now-radio').onclick = () => startMusicRadio('artist', t.id || seedAr, `${tr('Artist Radio', 'Радио артиста')}: ${seedAr || t.title}`, true);
    }
    updateShuffleButtons();
    document.querySelectorAll('#music-fld-tracks tr, #music-trk-body tr, #music-radio-tracks tr').forEach((trEl) => {
      trEl.classList.toggle('music-row-active', trEl.dataset.tid === t.id);
    });
  }

  async function hydrateMusicFolderQueue(track) {
    if (!track || !track.folder_id || musicFolderHydrated) return;
    musicFolderHydrated = true;
    try {
      const r = await api(`/api/music/tracks?folder=${encodeURIComponent(track.folder_id)}&limit=200`);
      if (r && r.tracks && r.tracks.length && musicQueue[musicIdx] && musicQueue[musicIdx].id === track.id) {
        const idx = r.tracks.findIndex((x) => x.id === track.id);
        if (idx >= 0) {
          musicQueue = r.tracks;
          musicIdx = idx;
          updateShuffleButtons();
        }
      }
    } catch (_) {}
  }

  function playMusicAt(index, startPos) {
    if (!musicQueue.length) return;
    if (index < 0) index = musicQueue.length - 1;
    if (index >= musicQueue.length) {
      if (musicRepeat === 'all') index = 0;
      else { mAudio.pause(); return; }
    }
    musicIdx = index;
    const t = musicQueue[musicIdx];
    musicPendingSeek = (typeof startPos === 'number' && isFinite(startPos) && startPos > 0) ? startPos : null;
    resetMusicScrob(t);
    renderNowPlaying(t);
    mAudio.src = `/api/music/stream?id=${encodeURIComponent(t.id)}`;
    mAudio.play().catch(() => {});
    if (musicQueue.length === 1 && t.folder_id) hydrateMusicFolderQueue(t);
    sbPlayerActivate('music', true);
    sbPlayerSave('music', true);
  }

  mAudio.addEventListener('play', () => {
    sbPlayerActivate('music', false);
    const aba = $('ab-audio');
    if (aba && !aba.paused) aba.pause();
    $('btn-music-play').textContent = '⏸';
    $('music-art').classList.add('playing');
    msActivate('music', true);
    sbPlayerRender();
    sbPlayerSave('music', true);
    if (!musicScrob.playingSince) musicScrob.playingSince = Date.now();
    if (musicScrob.id && musicScrob.root === 0 && !musicScrob.nowSent) {
      musicScrob.nowSent = true;
      musicScrob.startedAt = Math.floor(Date.now() / 1000);
      sendMusicScrobble(musicScrob.id, false, 0);
    }
  });
  mAudio.addEventListener('pause', () => {
    musicScrobPauseAccum();
    $('btn-music-play').textContent = '▶';
    $('music-art').classList.remove('playing');
    msOnPause('music');
    sbPlayerRender();
    sbPlayerSave('music', true);
  });
  mAudio.addEventListener('loadedmetadata', () => {
    const dur = isFinite(mAudio.duration) && mAudio.duration > 0 ? mAudio.duration : 0;
    if (dur > 0 && !musicScrob.duration) musicScrob.duration = dur;
    if (musicPendingSeek !== null) {
      const target = dur > 1 ? Math.min(musicPendingSeek, dur - 0.5) : musicPendingSeek;
      musicPendingSeek = null;
      if (target > 0) {
        try { mAudio.currentTime = target; } catch (_) {}
      }
    }
    msSyncPos('music', true);
    sbPlayerRender();
  });
  mAudio.addEventListener('seeked', () => {
    msSyncPos('music', true);
    sbPlayerRender();
    sbPlayerSave('music', true);
  });
  mAudio.addEventListener('timeupdate', () => {
    if (musicPendingSeek !== null) return;
    const dur = isFinite(mAudio.duration) && mAudio.duration > 0 ? mAudio.duration : ((musicQueue[musicIdx] && musicQueue[musicIdx].duration) || 0);
    $('music-t-cur').textContent = fmtDur(mAudio.currentTime);
    $('music-t-dur').textContent = fmtDur(dur);
    if (!musicSeeking && dur > 0) {
      $('music-seek').value = String(Math.min(1000, Math.round((mAudio.currentTime / dur) * 1000)));
    }
    if (!mAudio.paused) checkMusicScrobSubmit(dur, 0.5);
    msSyncPos('music', false);
    sbPlayerRender();
    if (!mAudio.paused) sbPlayerSave('music', false);
  });
  mAudio.addEventListener('ended', () => {
    musicScrobPauseAccum();
    const d = isFinite(mAudio.duration) && mAudio.duration > 0 ? mAudio.duration : (musicScrob.duration || 0);
    checkMusicScrobSubmit(d, 0.45);
    if (musicRepeat === 'one') {
      resetMusicScrob(musicQueue[musicIdx]);
      mAudio.currentTime = 0;
      mAudio.play().catch(() => {});
    } else playMusicAt(musicIdx + 1);
  });

  $('music-seek').addEventListener('mousedown', () => { musicSeeking = true; });
  $('music-seek').addEventListener('touchstart', () => { musicSeeking = true; }, { passive: true });
  $('music-seek').addEventListener('change', () => {
    musicSeeking = false;
    const dur = isFinite(mAudio.duration) ? mAudio.duration : 0;
    if (dur > 0) mAudio.currentTime = (parseInt($('music-seek').value, 10) / 1000) * dur;
  });
  $('music-vol').oninput = () => {
    const v = parseInt($('music-vol').value, 10);
    mAudio.volume = v / 100;
    localStorage.setItem('korra_music_vol', String(v));
  };
  $('btn-music-play').onclick = () => {
    if (!mAudio.src && musicQueue.length) {
      const idx = musicIdx >= 0 ? musicIdx : 0;
      playMusicAt(idx, musicPendingSeek || 0);
      return;
    }
    if (!mAudio.src) { startMusicShuffle('tracks'); return; }
    if (mAudio.paused) mAudio.play().catch(() => {});
    else mAudio.pause();
  };
  $('btn-music-prev').onclick = () => {
    if (mAudio.currentTime > 3) { mAudio.currentTime = 0; return; }
    playMusicAt(musicIdx - 1);
  };
  $('btn-music-next').onclick = () => playMusicAt(musicIdx + 1);
  $('btn-music-repeat').onclick = () => {
    musicRepeat = musicRepeat === 'all' ? 'one' : (musicRepeat === 'one' ? 'off' : 'all');
    $('btn-music-repeat').textContent = musicRepeat === 'one' ? '↻1' : (musicRepeat === 'all' ? '↻' : '→');
    $('btn-music-repeat').classList.toggle('active-toggle', musicRepeat !== 'off');
  };
  $('btn-music-repeat').classList.add('active-toggle');

  async function stopMusicShuffle() {
    const cur = musicQueue[musicIdx];
    musicShuffleMode = 'off';
    if (cur && musicSavedQueue.length) {
      const idx = musicSavedQueue.findIndex((x) => x.id === cur.id);
      if (idx >= 0) {
        musicQueue = musicSavedQueue.slice();
        musicIdx = idx;
        musicSavedQueue = [];
        updateShuffleButtons();
        return;
      }
    }
    musicSavedQueue = [];
    updateShuffleButtons();
    if (cur && cur.folder_id) {
      try {
        const r = await api(`/api/music/tracks?folder=${encodeURIComponent(cur.folder_id)}&limit=200`);
        if (musicShuffleMode === 'off' && r && r.tracks && r.tracks.length && musicQueue[musicIdx] && musicQueue[musicIdx].id === cur.id) {
          const idx = r.tracks.findIndex((x) => x.id === cur.id);
          if (idx >= 0) {
            musicQueue = r.tracks;
            musicIdx = idx;
            updateShuffleButtons();
          }
        }
      } catch (_) {}
    }
  }

  async function startMusicShuffle(mode) {
    const rootSel = musicTab === 'tracks' ? $('music-trk-root').value : $('music-fld-root').value;
    const url = `/api/music/shuffle?mode=${encodeURIComponent(mode)}&root=${encodeURIComponent(rootSel)}&limit=200`;
    const r = await api(url);
    if (r && r.ok && r.tracks && r.tracks.length) {
      if (musicShuffleMode === 'off' && musicQueue.length) musicSavedQueue = musicQueue.slice();
      musicShuffleMode = mode;
      musicQueue = r.tracks;
      playMusicAt(0);
    }
  }
  $('btn-music-shuffle').onclick = () => {
    if (musicShuffleMode === 'off') startMusicShuffle('tracks');
    else if (musicShuffleMode === 'tracks') startMusicShuffle('folders');
    else stopMusicShuffle();
  };
  updateShuffleButtons();

  function updateFmtExample() {
    const df = ($('mc-dir-fmt').value || '').trim();
    const ff = ($('mc-file-fmt').value || '{track:02d} - {title}').trim();
    const rep = (s) => s
      .replace(/\{album_artist\}/g, 'Pink Floyd').replace(/\{artist\}/g, 'Pink Floyd')
      .replace(/\{album\}/g, 'Wish You Were Here').replace(/\{title\}/g, 'Shine On You Crazy Diamond')
      .replace(/\{year\}/g, '1975').replace(/\{track:02d\}/g, '01').replace(/\{track\}/g, '1')
      .replace(/\{disc\}/g, '1').replace(/\{genre\}/g, 'Progressive Rock');
    const ex = (df ? `${rep(df)}/` : '') + `${rep(ff)}.flac`;
    $('mc-fmt-example').textContent = `${tr('Example', 'Пример')}: /mnt/data/Music/${ex}`;
  }
  $('mc-dir-fmt').oninput = updateFmtExample;
  $('mc-file-fmt').oninput = updateFmtExample;

  let mrFmtDirty = false;
  {
    const savedDf = localStorage.getItem('korra_mr_dir_fmt');
    const savedFf = localStorage.getItem('korra_mr_file_fmt');
    if (savedDf !== null) $('mr-dir-fmt').value = savedDf;
    if (savedFf) $('mr-file-fmt').value = savedFf;
  }
  async function persistMusicRenameFmt() {
    const df = $('mr-dir-fmt').value.trim();
    const ff = $('mr-file-fmt').value.trim();
    localStorage.setItem('korra_mr_dir_fmt', df);
    if (ff) localStorage.setItem('korra_mr_file_fmt', ff);
    $('mc-dir-fmt').value = df;
    if (ff) $('mc-file-fmt').value = ff;
    updateFmtExample();
    if (!ff) return;
    try {
      const r = await api('/api/music/config', { method: 'POST', body: JSON.stringify({ dir_fmt: df, file_fmt: ff }) });
      if (r && r.ok) mrFmtDirty = false;
    } catch (_) {}
  }
  $('mr-dir-fmt').oninput = () => {
    mrFmtDirty = true;
    localStorage.setItem('korra_mr_dir_fmt', $('mr-dir-fmt').value.trim());
  };
  $('mr-file-fmt').oninput = () => {
    mrFmtDirty = true;
    const v = $('mr-file-fmt').value.trim();
    if (v) localStorage.setItem('korra_mr_file_fmt', v);
  };
  $('mr-dir-fmt').onchange = persistMusicRenameFmt;
  $('mr-file-fmt').onchange = persistMusicRenameFmt;

  let musicScanTimer = null;
  async function refreshMusicStatus() {
    const st = await api('/api/music/status');
    if (!st || !st.ok) return;
    musicCfg = st;
    $('music-pill-cnt').textContent = st.scanning
      ? tr('Scanning library...', 'Сканирование...')
      : `${st.total_tracks || 0} ${tr('tracks', 'треков')}`;
    $('music-pill-fld').textContent = `${st.total_folders || 0} ${tr('folders', 'папок')}`;
    $('music-pill-sz').textContent = fmtBytes(st.total_bytes || 0);
    if (document.activeElement !== $('mc-music-dir')) $('mc-music-dir').value = st.music_dir || '/mnt/data/Music';
    if (document.activeElement !== $('mc-slsk-dir')) $('mc-slsk-dir').value = st.slsk_dir || '/mnt/data/Downloads/Soulseek';
    const srvDf = st.dir_fmt !== undefined ? st.dir_fmt : '{album_artist}/{year} - {album}';
    const srvFf = st.file_fmt || '{track:02d} - {title}';
    if (document.activeElement !== $('mc-dir-fmt')) $('mc-dir-fmt').value = srvDf;
    if (document.activeElement !== $('mc-file-fmt')) $('mc-file-fmt').value = srvFf;
    if (!mrFmtDirty && document.activeElement !== $('mr-dir-fmt') && document.activeElement !== $('mr-file-fmt')) {
      $('mr-dir-fmt').value = srvDf;
      $('mr-file-fmt').value = srvFf;
      localStorage.setItem('korra_mr_dir_fmt', srvDf);
      localStorage.setItem('korra_mr_file_fmt', srvFf);
    }
    $('mc-discogs').placeholder = st.has_discogs_token
      ? tr('Discogs token (saved — leave blank to keep)', 'Токен Discogs (сохранён — оставьте пустым)')
      : tr('Optional Discogs token', 'Опциональный токен Discogs');
    updateFmtExample();
    clearTimeout(musicScanTimer);
    if (st.scanning) {
      musicScanTimer = setTimeout(() => {
        if (!document.hidden && $('tab-music').classList.contains('active')) {
          refreshMusicStatus();
          if (musicTab === 'folders') loadMusicFolders(musicFldOffset);
          else if (musicTab === 'tracks') loadMusicTracks(musicTrkOffset);
        }
      }, 900);
    }
  }

  $('btn-music-rescan').onclick = async () => {
    await api('/api/music/rescan', { method: 'POST', body: '{}' });
    refreshMusicStatus();
  };

  function makeTrackRow(t, idx, list) {
    const trEl = document.createElement('tr');
    trEl.dataset.tid = t.id;
    if (musicQueue[musicIdx] && musicQueue[musicIdx].id === t.id) trEl.classList.add('music-row-active');

    const tdNum = document.createElement('td');
    tdNum.className = 'music-num muted';
    tdNum.textContent = t.track_no > 0 ? String(t.track_no) : String(idx + 1);

    const tdN = document.createElement('td');
    const a = document.createElement('a');
    a.style.fontWeight = '600';
    a.textContent = t.title || t.rel_path;
    a.onclick = () => { musicShuffleMode = 'off'; musicSavedQueue = []; musicQueue = list.slice(); playMusicAt(idx); };
    const sub = document.createElement('div');
    sub.className = 't-sub';
    sub.textContent = t.artist || tr('Unknown Artist', 'Неизвестный');
    tdN.append(a, sub);

    const tdQ = document.createElement('td');
    const qp = document.createElement('span');
    qp.className = 'tag-pill';
    qp.textContent = fmtQual(t);
    tdQ.appendChild(qp);

    const tdD = document.createElement('td');
    tdD.className = 'music-time';
    tdD.textContent = fmtDur(t.duration);

    const tdA = document.createElement('td');
    const acts = document.createElement('div');
    acts.className = 'actions';
    const bPlay = document.createElement('button');
    bPlay.type = 'button'; bPlay.className = 'btn ghost sm'; bPlay.textContent = '▶';
    bPlay.onclick = () => { musicShuffleMode = 'off'; musicSavedQueue = []; musicQueue = list.slice(); playMusicAt(idx); };
    const bTag = document.createElement('button');
    bTag.type = 'button'; bTag.className = 'btn ghost sm'; bTag.textContent = '✎';
    bTag.title = tr('Edit tags & rename', 'Теги и переименование');
    bTag.onclick = () => openMusicTagEditor({ type: 'track', track: t });
    acts.append(bPlay, bTag);
    tdA.appendChild(acts);

    trEl.append(tdNum, tdN, tdQ, tdD, tdA);
    return trEl;
  }

  async function openMusicFolder(f) {
    musicOpenFolder = f;
    $('music-folder-detail').classList.remove('hidden');
    const cov = $('music-fld-cov');
    cov.textContent = '';
    if (f.has_cover && f.cover_id) {
      const img = document.createElement('img');
      img.src = `/api/music/cover?id=${encodeURIComponent(f.cover_id)}`;
      cov.appendChild(img);
    } else {
      cov.textContent = '🎵';
    }
    $('music-fld-title').textContent = f.title || f.folder;
    $('music-fld-sub').textContent = [f.artist, f.year, `${f.track_count} ${tr('tracks', 'треков')}`, f.root_name, f.folder].filter(Boolean).join(' · ');

    const r = await api(`/api/music/tracks?folder=${encodeURIComponent(f.folder_id)}&limit=200`);
    const tracks = (r && r.tracks) || [];
    const tb = $('music-fld-tracks');
    tb.textContent = '';
    tracks.forEach((t, i) => tb.appendChild(makeTrackRow(t, i, tracks)));
    $('btn-music-fld-play').onclick = () => {
      if (!tracks.length) return;
      musicShuffleMode = 'off';
      musicSavedQueue = [];
      musicQueue = tracks.slice();
      playMusicAt(0);
    };
    $('btn-music-fld-tag').onclick = () => openMusicTagEditor({ type: 'folder', folder: f, sample: tracks[0] });
    if ($('btn-music-fld-radio')) {
      const ar = f.artist || (tracks[0] && (tracks[0].album_artist || tracks[0].artist)) || '';
      const isMusicRoot = (f.root === undefined || f.root === 0);
      $('btn-music-fld-radio').classList.toggle('hidden', !isMusicRoot || (!f.folder_id && !ar));
      $('btn-music-fld-radio').onclick = () => startMusicRadio('artist', f.folder_id ? `al-${f.folder_id}` : ar, `${tr('Artist Radio', 'Радио артиста')}: ${ar || f.title}`, true);
    }
  }

  let musicEnrichTimer = null;
  async function pollMusicRadioEnrich() {
    const st = await api('/api/music/radio/enrich/status');
    if (!st || !st.ok) return;
    const active = !!st.active;
    const pending = !!st.pending_resume;
    const prog = $('music-enrich-prog');
    const bar = $('music-enrich-bar');
    const cur = $('music-enrich-cur');
    if ($('btn-radio-enrich')) $('btn-radio-enrich').disabled = active;
    if ($('btn-radio-enrich-force')) $('btn-radio-enrich-force').disabled = active;
    if ($('btn-radio-enrich-stop')) $('btn-radio-enrich-stop').classList.toggle('hidden', !active && !pending);
    const matched = st.cached_albums || st.enriched || 0;
    const tot = st.total || 0;
    const notFound = (tot > matched && (st.done || 0) >= tot) ? (tot - matched) : 0;
    if (tot > 0 && $('music-enrich-pill')) {
      $('music-enrich-pill').textContent = `${matched} ${tr('matched', 'найдено')} / ${tot}`;
      $('music-enrich-pill').title = notFound > 0
        ? `${matched} ${tr('matched online', 'найдено онлайн')} · ${notFound} ${tr('not found online (using file tags)', 'не найдено онлайн (используются теги файлов)')}`
        : `${matched} / ${tot} ${tr('matched online', 'найдено онлайн')}`;
    }
    if (prog && bar && cur) {
      prog.classList.toggle('hidden', !active && !pending && !st.reason);
      const pct = tot > 0 ? Math.min(100, Math.round(((st.done || 0) / tot) * 100)) : 0;
      bar.style.width = `${(active || pending) ? pct : 100}%`;
      if (active) {
        cur.textContent = `${st.done || 0}/${tot} · ${st.current || '...'}`;
      } else if (pending) {
        const pmap = {
          paused_battery: tr('Paused on battery — auto-resumes on USB power', 'Пауза на батарее — возобновится при подключении USB'),
          paused_offline: tr('Paused offline — auto-resumes when Wi-Fi connects', 'Пауза без сети — возобновится при появлении Wi-Fi'),
        };
        const lbl = pmap[st.reason] || tr('Resuming interrupted job automatically...', 'Автоматическое возобновление прерванной задачи...');
        cur.textContent = `${lbl} (${st.done || 0}/${tot})`;
      } else if (st.reason) {
        const rmap = {
          completed: tr('Done', 'Готово'),
          stopped: tr('Stopped', 'Остановлено'),
          paused_battery: tr('Paused on battery (saved progress)', 'Пауза на батарее (прогресс сохранён)'),
          paused_offline: tr('Paused offline (saved progress)', 'Пауза без сети (прогресс сохранён)'),
          empty_library: tr('Library is empty', 'Библиотека пуста'),
        };
        const nfTxt = (st.reason === 'completed' && notFound > 0)
          ? ` · ${notFound} ${tr('not found online (using file tags)', 'не найдено онлайн (теги файлов)')}`
          : '';
        cur.textContent = `${rmap[st.reason] || st.reason} · +${st.enriched || 0} ${tr('enriched', 'обогащено')}, ${st.skipped || 0} ${tr('cached', 'в кэше')}${nfTxt}`;
      }
    }
    if (active) {
      clearTimeout(musicEnrichTimer);
      musicEnrichTimer = setTimeout(() => {
        if (!document.hidden && $('tab-music').classList.contains('active')) pollMusicRadioEnrich();
      }, 1200);
    } else if (pending) {
      clearTimeout(musicEnrichTimer);
      musicEnrichTimer = setTimeout(() => {
        if (!document.hidden && $('tab-music').classList.contains('active')) pollMusicRadioEnrich();
      }, 4000);
    } else if (musicEnrichTimer) {
      clearTimeout(musicEnrichTimer);
      musicEnrichTimer = null;
      loadMusicRadioOptions(true);
    }
  }
  async function startMusicRadioEnrich(force) {
    const r = await api('/api/music/radio/enrich', { method: 'POST', body: JSON.stringify({ force: !!force }) });
    if (r && r.ok) {
      musicEnrichTimer = setTimeout(pollMusicRadioEnrich, 400);
      pollMusicRadioEnrich();
    }
  }
  if ($('btn-radio-enrich')) $('btn-radio-enrich').onclick = () => startMusicRadioEnrich(false);
  if ($('btn-radio-enrich-force')) $('btn-radio-enrich-force').onclick = () => startMusicRadioEnrich(true);
  if ($('btn-radio-enrich-stop')) $('btn-radio-enrich-stop').onclick = async () => {
    await api('/api/music/radio/enrich/stop', { method: 'POST', body: '{}' });
    pollMusicRadioEnrich();
  };

  function renderMusicRadioOptions(r) {
    if (!r || !r.ok) return;
    if ($('music-enrich-pill')) {
      const m = r.enriched_albums || 0;
      const t = r.total_albums || 0;
      $('music-enrich-pill').textContent = `${m} ${tr('matched', 'найдено')} / ${t}`;
      if (m > 0 && t > m) {
        $('music-enrich-pill').title = `${m} ${tr('matched online', 'найдено онлайн')} · ${t - m} ${tr('not found online (using file tags)', 'не найдено онлайн (используются теги файлов)')}`;
      } else {
        $('music-enrich-pill').title = `${m} / ${t} ${tr('matched online', 'найдено онлайн')}`;
      }
    }
    const moodBox = $('music-radio-moods');
    if (moodBox) {
      moodBox.textContent = '';
      const moods = r.moods || [];
      if (!moods.length) {
        const em = document.createElement('span');
        em.className = 'muted';
        em.textContent = tr('Scan your music library to build Mood Radio stations.', 'Просканируйте библиотеку для создания станций настроения.');
        moodBox.appendChild(em);
      } else {
        moods.forEach((m) => {
          const btn = document.createElement('button');
          btn.type = 'button';
          btn.className = 'radio-chip';
          btn.dataset.moodSlug = m.slug;
          const lbl = document.createElement('span');
          lbl.textContent = m.label;
          const cnt = document.createElement('span');
          cnt.className = 'radio-chip-cnt';
          cnt.textContent = String(m.count || 0);
          btn.append(lbl, cnt);
          btn.onclick = () => startMusicRadio('mood', m.slug, `${tr('Mood Radio', 'Радио настроения')}: ${m.label}`, false);
          moodBox.appendChild(btn);
        });
      }
    }
    musicRadioArtists = (r.artists || []).slice().sort((a, b) => (a.name || '').localeCompare(b.name || '', undefined, { sensitivity: 'base' }));
    const arInput = $('music-radio-artist-q');
    if (arInput) arInput.placeholder = tr('Search artist…', 'Поиск артиста…');
    const gnSel = $('music-radio-genre');
    if (gnSel) {
      const prev = gnSel.value;
      gnSel.textContent = '';
      const anyOpt = document.createElement('option');
      anyOpt.value = '';
      anyOpt.textContent = tr('Any Style / Genre', 'Любой стиль / жанр');
      gnSel.appendChild(anyOpt);
      (r.genres || []).slice().sort((a, b) => (a.name || '').localeCompare(b.name || '', undefined, { sensitivity: 'base' })).forEach((g) => {
        const opt = document.createElement('option');
        opt.value = g.name;
        opt.textContent = `${g.name} (${g.songs})`;
        gnSel.appendChild(opt);
      });
      if (prev) gnSel.value = prev;
    }
  }

  async function loadMusicRadioOptions(force) {
    if (musicRadioLoaded && !force) return;
    if (!musicRadioLoaded) {
      try {
        const cached = localStorage.getItem('korra_radio_opts_v1');
        if (cached) {
          const cr = JSON.parse(cached);
          if (cr && cr.ok) renderMusicRadioOptions(cr);
        }
      } catch (_) {}
    }
    const r = await api('/api/music/radio/options');
    if (!r || !r.ok) return;
    musicRadioLoaded = true;
    try { localStorage.setItem('korra_radio_opts_v1', JSON.stringify(r)); } catch (_) {}
    renderMusicRadioOptions(r);
    if (r.enriching || r.enrich_pending) pollMusicRadioEnrich();
  }

  async function startMusicRadio(mode, seed, label, switchTab, fromYear, toYear) {
    if (switchTab) switchMusicTab('radio');
    const qs = new URLSearchParams({ mode: mode || 'mix', seed: seed || '', limit: '60' });
    if (fromYear) qs.set('fromYear', String(fromYear));
    if (toYear) qs.set('toYear', String(toYear));
    const r = await api(`/api/music/radio?${qs.toString()}`);
    if (!r || !r.ok) return;
    const tracks = r.tracks || [];
    musicRadioState = { mode: mode || 'mix', seed: seed || '', label: label || 'Radio', fromYear: fromYear || '', toYear: toYear || '' };
    document.querySelectorAll('#music-radio-moods .radio-chip').forEach((c) => {
      c.classList.toggle('active', mode === 'mood' && c.dataset.moodSlug === seed);
    });
    const simWrap = $('music-radio-similar-wrap');
    const simBox = $('music-radio-similar');
    if (simWrap && simBox) {
      const sims = r.similar_artists || [];
      simBox.textContent = '';
      simWrap.classList.toggle('hidden', !sims.length);
      sims.forEach((sa) => {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'radio-chip';
        btn.textContent = sa.name;
        btn.onclick = () => {
          musicRadioPickedArtist = sa;
          if ($('music-radio-artist-q')) $('music-radio-artist-q').value = sa.name;
          hideRadioArtistList();
          startMusicRadio('artist', sa.id, `${tr('Artist Radio', 'Радио артиста')}: ${sa.name}`, false);
        };
        simBox.appendChild(btn);
      });
    }
    const qCard = $('music-radio-queue-card');
    if (qCard) qCard.classList.remove('hidden');
    if ($('music-radio-title')) $('music-radio-title').textContent = label || tr('Radio', 'Радио');
    if ($('music-radio-sub')) $('music-radio-sub').textContent = `${tracks.length} ${tr('tracks', 'треков')}`;
    const tb = $('music-radio-tracks');
    if (tb) {
      tb.textContent = '';
      tracks.forEach((t, i) => {
        const trEl = document.createElement('tr');
        trEl.dataset.tid = t.id;
        const tdNum = document.createElement('td'); tdNum.className = 'music-num muted'; tdNum.textContent = String(i + 1);
        const tdN = document.createElement('td');
        const main = document.createElement('div'); main.className = 't-main'; main.textContent = t.title || t.rel_path;
        const sub = document.createElement('div'); sub.className = 't-sub'; sub.textContent = t.artist || '';
        tdN.append(main, sub);
        const tdAl = document.createElement('td'); tdAl.className = 'muted'; tdAl.textContent = t.album || t.folder || '';
        const tdG = document.createElement('td'); tdG.className = 'muted'; tdG.textContent = t.genre || '—';
        const tdD = document.createElement('td'); tdD.className = 'music-time'; tdD.textContent = fmtDur(t.duration);
        const tdA = document.createElement('td');
        const bPlay = document.createElement('button'); bPlay.type = 'button'; bPlay.className = 'btn ghost sm'; bPlay.textContent = '▶';
        bPlay.onclick = () => { musicShuffleMode = 'off'; musicSavedQueue = []; musicQueue = tracks.slice(); playMusicAt(i); };
        tdA.appendChild(bPlay);
        trEl.append(tdNum, tdN, tdAl, tdG, tdD, tdA);
        trEl.ondblclick = () => { musicShuffleMode = 'off'; musicSavedQueue = []; musicQueue = tracks.slice(); playMusicAt(i); };
        tb.appendChild(trEl);
      });
    }
    if (tracks.length) {
      musicShuffleMode = 'off';
      musicSavedQueue = [];
      musicQueue = tracks.slice();
      playMusicAt(0);
    }
  }
  function hideRadioArtistList() {
    const box = $('music-radio-artist-list');
    if (box) box.classList.add('hidden');
    musicRadioAcIdx = -1;
  }
  function findRadioArtistMatches(query) {
    const q = (query || '').trim().toLowerCase();
    if (!q) return musicRadioArtists.slice(0, 40);
    const pref = [], sub = [];
    for (let i = 0; i < musicRadioArtists.length; i++) {
      const a = musicRadioArtists[i];
      const lo = (a.name || '').toLowerCase();
      if (lo.startsWith(q)) pref.push(a);
      else if (lo.includes(q)) sub.push(a);
      if (pref.length + sub.length >= 60 && pref.length >= 40) break;
    }
    return pref.concat(sub).slice(0, 40);
  }
  function pickRadioArtist(a, launch) {
    if (!a) return;
    musicRadioPickedArtist = a;
    const inp = $('music-radio-artist-q');
    if (inp) inp.value = a.name;
    hideRadioArtistList();
    if (launch) startMusicRadio('artist', a.id, `${tr('Artist Radio', 'Радио артиста')}: ${a.name}`, false);
  }
  function renderRadioArtistList(query) {
    const box = $('music-radio-artist-list');
    if (!box) return;
    musicRadioAcMatches = findRadioArtistMatches(query);
    musicRadioAcIdx = musicRadioAcMatches.length ? 0 : -1;
    box.textContent = '';
    if (!musicRadioAcMatches.length) {
      const em = document.createElement('div');
      em.className = 'radio-artist-empty';
      em.textContent = tr('No matching artists', 'Артисты не найдены');
      box.appendChild(em);
    } else {
      musicRadioAcMatches.forEach((a, idx) => {
        const item = document.createElement('button');
        item.type = 'button';
        item.className = 'radio-artist-item' + (idx === musicRadioAcIdx ? ' active' : '');
        const nm = document.createElement('span');
        nm.textContent = a.name;
        const cnt = document.createElement('span');
        cnt.className = 'radio-chip-cnt';
        cnt.textContent = `${a.albums || 0}`;
        item.append(nm, cnt);
        item.onmousedown = (e) => { e.preventDefault(); pickRadioArtist(a, true); };
        box.appendChild(item);
      });
    }
    box.classList.remove('hidden');
  }
  function updateRadioArtistActive() {
    const box = $('music-radio-artist-list');
    if (!box) return;
    const items = box.querySelectorAll('.radio-artist-item');
    items.forEach((el, i) => {
      el.classList.toggle('active', i === musicRadioAcIdx);
      if (i === musicRadioAcIdx) el.scrollIntoView({ block: 'nearest' });
    });
  }
  function resolveTypedRadioArtist() {
    const inp = $('music-radio-artist-q');
    const q = (inp ? inp.value : '').trim();
    if (!q) return null;
    if (musicRadioPickedArtist && (musicRadioPickedArtist.name || '').toLowerCase() === q.toLowerCase()) {
      return musicRadioPickedArtist;
    }
    const exact = musicRadioArtists.find((a) => (a.name || '').toLowerCase() === q.toLowerCase());
    if (exact) return exact;
    const matches = findRadioArtistMatches(q);
    return matches.length ? matches[0] : null;
  }
  const arQ = $('music-radio-artist-q');
  if (arQ) {
    arQ.placeholder = tr('Search artist…', 'Поиск артиста…');
    arQ.addEventListener('focus', () => {
      if (!musicRadioArtists.length) loadMusicRadioOptions(false).then(() => renderRadioArtistList(arQ.value));
      else renderRadioArtistList(arQ.value);
    });
    arQ.addEventListener('input', () => {
      musicRadioPickedArtist = null;
      renderRadioArtistList(arQ.value);
    });
    arQ.addEventListener('keydown', (e) => {
      const box = $('music-radio-artist-list');
      const open = box && !box.classList.contains('hidden');
      if (e.key === 'ArrowDown') {
        e.preventDefault();
        if (!open) { renderRadioArtistList(arQ.value); return; }
        if (musicRadioAcMatches.length) {
          musicRadioAcIdx = (musicRadioAcIdx + 1) % musicRadioAcMatches.length;
          updateRadioArtistActive();
        }
      } else if (e.key === 'ArrowUp') {
        e.preventDefault();
        if (open && musicRadioAcMatches.length) {
          musicRadioAcIdx = (musicRadioAcIdx - 1 + musicRadioAcMatches.length) % musicRadioAcMatches.length;
          updateRadioArtistActive();
        }
      } else if (e.key === 'Escape') {
        hideRadioArtistList();
      } else if (e.key === 'Enter') {
        e.preventDefault();
        const target = (open && musicRadioAcIdx >= 0 && musicRadioAcMatches[musicRadioAcIdx]) || resolveTypedRadioArtist();
        if (target) pickRadioArtist(target, true);
      }
    });
    document.addEventListener('click', (e) => {
      if (!e.target.closest('.radio-artist-ac')) hideRadioArtistList();
    });
  }
  if ($('btn-radio-refresh')) $('btn-radio-refresh').onclick = () => loadMusicRadioOptions(true);
  if ($('btn-radio-mix')) $('btn-radio-mix').onclick = () => startMusicRadio('mix', '', tr('Library Mix Radio', 'Микс библиотеки'), false);
  if ($('btn-radio-artist')) $('btn-radio-artist').onclick = () => {
    const a = resolveTypedRadioArtist();
    if (!a) { if ($('music-radio-artist-q')) $('music-radio-artist-q').focus(); return; }
    pickRadioArtist(a, true);
  };
  if ($('btn-radio-style')) $('btn-radio-style').onclick = () => {
    const g = ($('music-radio-genre') && $('music-radio-genre').value) || '';
    const fy = ($('music-radio-from') && $('music-radio-from').value.trim()) || '';
    const ty = ($('music-radio-to') && $('music-radio-to').value.trim()) || '';
    const era = (fy || ty) ? ` (${fy || '…'}–${ty || '…'})` : '';
    const lbl = `${g || tr('Style Radio', 'Стиль-радио')}${era}`;
    startMusicRadio(g ? 'style' : 'mix', g, lbl, false, fy, ty);
  };
  if ($('btn-radio-reroll')) $('btn-radio-reroll').onclick = () => {
    if (musicRadioState.mode) startMusicRadio(musicRadioState.mode, musicRadioState.seed, musicRadioState.label, false, musicRadioState.fromYear, musicRadioState.toYear);
  };
  $('btn-music-fld-back').onclick = () => {
    musicOpenFolder = null;
    $('music-folder-detail').classList.add('hidden');
  };

  const savedFldLim = parseInt(localStorage.getItem('korra_music_fld_lim') || '48', 10);
  if ([24, 48, 96].includes(savedFldLim) && $('music-fld-limit')) $('music-fld-limit').value = String(savedFldLim);
  const savedTrkLim = parseInt(localStorage.getItem('korra_music_trk_lim') || '100', 10);
  if ([50, 100, 200].includes(savedTrkLim) && $('music-trk-limit')) $('music-trk-limit').value = String(savedTrkLim);

  function renderMusicPager(ids, total, offset, limit, onPage, scrollElId) {
    const totalPages = Math.max(1, Math.ceil((total || 0) / limit));
    const curPage = Math.min(totalPages, Math.floor((offset || 0) / limit) + 1);
    const goPage = (p, doScroll) => {
      const target = Math.max(1, Math.min(totalPages, p));
      if (target === curPage) return;
      onPage((target - 1) * limit);
      if (doScroll && scrollElId && $(scrollElId)) {
        $(scrollElId).scrollIntoView({ behavior: 'smooth', block: 'start' });
      }
    };
    const pages = [];
    const addP = (p) => { if (p >= 1 && p <= totalPages && !pages.includes(p)) pages.push(p); };
    addP(1);
    for (let p = curPage - 2; p <= curPage + 2; p++) addP(p);
    addP(totalPages);
    pages.sort((a, b) => a - b);

    ids.forEach((id, idxInIds) => {
      const el = $(id);
      if (!el) return;
      el.textContent = '';
      if (totalPages <= 1) return;
      const isBottom = idxInIds > 0;

      const mkBtn = (label, title, disabled, active, fn) => {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'btn sm' + (active ? ' primary' : ' ghost');
        b.textContent = label;
        if (title) b.title = title;
        if (active) b.setAttribute('aria-current', 'page');
        b.disabled = !!disabled;
        b.onclick = fn;
        return b;
      };

      el.appendChild(mkBtn('«', tr('First page', 'Первая страница'), curPage <= 1, false, () => goPage(1, isBottom)));
      el.appendChild(mkBtn('←', tr('Previous page', 'Предыдущая'), curPage <= 1, false, () => goPage(curPage - 1, isBottom)));

      let prev = 0;
      pages.forEach((p) => {
        if (prev && p - prev > 1) {
          const dots = document.createElement('span');
          dots.className = 'pager-dots';
          dots.textContent = '…';
          el.appendChild(dots);
        }
        el.appendChild(mkBtn(String(p), `${tr('Page', 'Стр.')} ${p}`, false, p === curPage, () => goPage(p, isBottom)));
        prev = p;
      });

      el.appendChild(mkBtn('→', tr('Next page', 'Следующая'), curPage >= totalPages, false, () => goPage(curPage + 1, isBottom)));
      el.appendChild(mkBtn('»', tr('Last page', 'Последняя страница'), curPage >= totalPages, false, () => goPage(totalPages, isBottom)));

      if (totalPages > 7) {
        const inp = document.createElement('input');
        inp.type = 'number';
        inp.min = '1';
        inp.max = String(totalPages);
        inp.className = 'pager-jump';
        inp.placeholder = '#';
        inp.title = tr('Go to page (Enter)', 'Перейти на страницу (Enter)');
        inp.onkeydown = (ev) => {
          if (ev.key === 'Enter') {
            const v = parseInt(inp.value, 10);
            if (!isNaN(v)) goPage(v, isBottom);
          }
        };
        el.appendChild(inp);
      }

      const start = offset + 1;
      const end = Math.min(total, offset + limit);
      const info = document.createElement('span');
      info.className = 'pager-info';
      info.textContent = `${start}–${end} / ${total} · ${curPage}/${totalPages}`;
      el.appendChild(info);
    });
  }

  async function loadMusicFolders(offset) {
    musicFldOffset = offset || 0;
    const root = $('music-fld-root').value;
    const q = $('music-fld-q').value.trim();
    const limit = parseInt(($('music-fld-limit') && $('music-fld-limit').value) || '48', 10) || 48;
    const r = await api(`/api/music/folders?root=${encodeURIComponent(root)}&q=${encodeURIComponent(q)}&offset=${musicFldOffset}&limit=${limit}`);
    const grid = $('music-folders-grid');
    grid.textContent = '';
    if (!r || !r.ok) return;
    $('music-fld-msg').textContent = `${r.total || 0} ${tr('folders', 'папок')}`;
    const folders = r.folders || [];
    if (!folders.length) {
      grid.innerHTML = `<div class="muted">${tr('No music folders indexed yet. Click Rescan.', 'Папок с музыкой пока нет. Нажмите Пересканировать.')}</div>`;
      renderMusicPager(['music-fld-pager-top', 'music-fld-pager'], 0, 0, limit, loadMusicFolders, 'music-fld-card');
      return;
    }
    folders.forEach((f) => {
      const card = document.createElement('div');
      card.className = 'music-card';
      card.onclick = () => openMusicFolder(f);

      const cov = document.createElement('div');
      cov.className = 'music-cov';
      if (f.has_cover && f.cover_id) {
        const img = document.createElement('img');
        img.loading = 'lazy';
        img.src = `/api/music/cover?id=${encodeURIComponent(f.cover_id)}`;
        cov.appendChild(img);
      } else {
        const fb = document.createElement('div');
        fb.className = 'music-cov-fb';
        fb.textContent = f.title || f.folder;
        cov.appendChild(fb);
      }
      const sb = document.createElement('span');
      sb.className = 'music-src-badge';
      sb.textContent = f.root_name;
      const pb = document.createElement('button');
      pb.type = 'button'; pb.className = 'music-card-play'; pb.textContent = '▶';
      pb.onclick = async (ev) => {
        ev.stopPropagation();
        const trs = await api(`/api/music/tracks?folder=${encodeURIComponent(f.folder_id)}&limit=200`);
        if (trs && trs.tracks && trs.tracks.length) {
          musicShuffleMode = 'off';
          musicSavedQueue = [];
          musicQueue = trs.tracks;
          playMusicAt(0);
        }
      };
      cov.append(sb, pb);

      const info = document.createElement('div');
      info.className = 'music-card-info';
      const ti = document.createElement('div'); ti.className = 'book-title'; ti.textContent = f.title || f.folder;
      const ar = document.createElement('div'); ar.className = 'book-author'; ar.textContent = [f.artist, f.year].filter(Boolean).join(' · ') || f.folder;
      const ct = document.createElement('div'); ct.className = 't-sub'; ct.textContent = `${f.track_count} ${tr('tracks', 'треков')}`;
      info.append(ti, ar, ct);
      card.append(cov, info);
      grid.appendChild(card);
    });

    renderMusicPager(['music-fld-pager-top', 'music-fld-pager'], r.total || 0, musicFldOffset, limit, loadMusicFolders, 'music-fld-card');
  }

  let musicSearchTimer = null;
  {
    const savedFldRoot = localStorage.getItem('korra_music_fld_root');
    if (savedFldRoot === '' || savedFldRoot === '0' || savedFldRoot === '1') $('music-fld-root').value = savedFldRoot;
    const savedTrkRoot = localStorage.getItem('korra_music_trk_root');
    if (savedTrkRoot === '' || savedTrkRoot === '0' || savedTrkRoot === '1') $('music-trk-root').value = savedTrkRoot;
  }
  $('music-fld-root').onchange = () => {
    localStorage.setItem('korra_music_fld_root', $('music-fld-root').value);
    loadMusicFolders(0);
  };
  $('music-fld-q').oninput = () => { clearTimeout(musicSearchTimer); musicSearchTimer = setTimeout(() => loadMusicFolders(0), 220); };
  if ($('music-fld-limit')) $('music-fld-limit').onchange = () => {
    localStorage.setItem('korra_music_fld_lim', $('music-fld-limit').value);
    loadMusicFolders(0);
  };

  async function loadMusicTracks(offset) {
    musicTrkOffset = offset || 0;
    const root = $('music-trk-root').value;
    const q = $('music-trk-q').value.trim();
    const limit = parseInt(($('music-trk-limit') && $('music-trk-limit').value) || '100', 10) || 100;
    const r = await api(`/api/music/tracks?root=${encodeURIComponent(root)}&q=${encodeURIComponent(q)}&offset=${musicTrkOffset}&limit=${limit}`);
    const tb = $('music-trk-body');
    tb.textContent = '';
    if (!r || !r.ok) return;
    $('music-trk-msg').textContent = `${r.total || 0} ${tr('tracks', 'треков')}`;
    const list = r.tracks || [];
    list.forEach((t, i) => {
      const row = makeTrackRow(t, i, list);
      row.children[0].textContent = String(musicTrkOffset + i + 1);
      const tdAlb = document.createElement('td');
      tdAlb.className = 't-sub';
      tdAlb.textContent = `${t.album || t.folder || ''} (${t.root_name})`;
      row.insertBefore(tdAlb, row.children[2]);
      tb.appendChild(row);
    });
    renderMusicPager(['music-trk-pager-top', 'music-trk-pager'], r.total || 0, musicTrkOffset, limit, loadMusicTracks, 'music-trk-card');
  }
  $('music-trk-root').onchange = () => {
    localStorage.setItem('korra_music_trk_root', $('music-trk-root').value);
    loadMusicTracks(0);
  };
  $('music-trk-q').oninput = () => { clearTimeout(musicSearchTimer); musicSearchTimer = setTimeout(() => loadMusicTracks(0), 220); };
  if ($('music-trk-limit')) $('music-trk-limit').onchange = () => {
    localStorage.setItem('korra_music_trk_lim', $('music-trk-limit').value);
    loadMusicTracks(0);
  };

  let mtCoverPrevTimer = null;
  function updateMusicCoverPreview() {
    const box = $('mt-cover-prev');
    const info = $('mt-cover-info');
    if (!box) return;
    box.textContent = '';
    const url = ($('mt-cover').value || '').trim();
    let src = '';
    let isNew = false;
    if (url && /^https?:\/\//i.test(url)) {
      src = `/api/music/cover-proxy?url=${encodeURIComponent(url)}`;
      isNew = true;
    } else if (musicEditTarget) {
      const cid = musicEditTarget.type === 'track'
        ? (musicEditTarget.track.has_cover ? musicEditTarget.track.cover_id : '')
        : (musicEditTarget.folder.has_cover ? musicEditTarget.folder.cover_id : '');
      if (cid) src = `/api/music/cover?id=${encodeURIComponent(cid)}`;
    }
    if (!src) {
      box.textContent = '💿';
      if (info) info.textContent = tr('No cover art', 'Обложка не выбрана');
      return;
    }
    if (info) info.textContent = isNew ? tr('Loading cover preview...', 'Загрузка превью обложки...') : tr('Current cover', 'Текущая обложка');
    const img = document.createElement('img');
    img.decoding = 'async';
    img.alt = '';
    img.src = src;
    img.onload = () => {
      const dim = (img.naturalWidth && img.naturalHeight) ? ` · ${img.naturalWidth}×${img.naturalHeight}` : '';
      if (info) info.textContent = (isNew ? tr('New cover ready to embed', 'Новая обложка (будет встроена)') : tr('Current embedded/folder cover', 'Текущая обложка')) + dim;
    };
    img.onerror = () => {
      img.remove();
      box.textContent = '💿';
      if (info) info.textContent = isNew ? tr('Could not load preview from this URL', 'Не удалось загрузить превью по ссылке') : tr('No cover art', 'Обложка не найдена');
    };
    box.appendChild(img);
  }
  $('mt-cover').oninput = () => {
    clearTimeout(mtCoverPrevTimer);
    mtCoverPrevTimer = setTimeout(updateMusicCoverPreview, 350);
  };

  function openMusicTagEditor(target) {
    musicEditTarget = target;
    switchMusicTab('tags');
    $('music-lookup-res').textContent = '';
    $('music-lookup-msg').textContent = '';
    $('music-tag-msg').textContent = '';
    $('music-ren-list').textContent = '';
    $('music-ren-msg').textContent = '';
    $('mt-cover').value = '';
    updateMusicCoverPreview();
    if (target.type === 'track') {
      const t = target.track;
      $('music-tag-target').textContent = `${tr('Editing track', 'Редактирование трека')}: ${t.root_name}/${t.rel_path}`;
      $('mt-title').disabled = false; $('mt-track').disabled = false;
      $('mt-title').value = t.title || '';
      $('mt-artist').value = t.artist || '';
      $('mt-aa').value = t.album_artist || t.artist || '';
      $('mt-album').value = t.album || '';
      $('mt-genre').value = t.genre || '';
      $('mt-year').value = t.year || '';
      $('mt-track').value = t.track_no || '';
      $('mt-disc').value = t.disc_no || '';
      $('music-lookup-mode').value = 'track';
      $('music-lookup-q').value = [t.artist, t.title || t.album].filter(Boolean).join(' - ');
    } else {
      const f = target.folder, s = target.sample || {};
      $('music-tag-target').textContent = `${tr('Batch editing album folder', 'Пакетное редактирование альбома')} (${f.track_count} ${tr('tracks', 'треков')}): ${f.root_name}/${f.folder}`;
      $('mt-title').value = ''; $('mt-title').disabled = true;
      $('mt-track').value = ''; $('mt-track').disabled = true;
      $('mt-artist').value = f.artist || s.artist || '';
      $('mt-aa').value = s.album_artist || f.artist || '';
      $('mt-album').value = f.title || s.album || '';
      $('mt-genre').value = s.genre || '';
      $('mt-year').value = f.year || s.year || '';
      $('mt-disc').value = s.disc_no || '';
      $('music-lookup-mode').value = 'album';
      $('music-lookup-q').value = [f.artist, f.title].filter(Boolean).join(' - ');
    }
  }

  $('music-lookup-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const src = $('music-lookup-src').value;
    const mode = $('music-lookup-mode').value || 'album';
    const q = $('music-lookup-q').value.trim();
    if (!q) return;
    $('music-lookup-msg').textContent = tr('Searching online metadata...', 'Поиск метаданных онлайн...');
    $('music-lookup-res').textContent = '';
    const body = { source: src, mode, query: q };
    const curAr = $('mt-artist').value.trim();
    const curAl = $('mt-album').value.trim();
    const curTi = $('mt-title').disabled ? '' : $('mt-title').value.trim();
    if (curAr && q.toLowerCase().includes(curAr.toLowerCase())) body.artist = curAr;
    if (mode === 'album' && curAl && q.toLowerCase().includes(curAl.toLowerCase())) body.album = curAl;
    if (mode === 'track' && curTi && q.toLowerCase().includes(curTi.toLowerCase())) body.title = curTi;
    const r = await api('/api/music/lookup', { method: 'POST', body: JSON.stringify(body) });
    if (!r || !r.ok) {
      const err = (r && r.error) || 'lookup_failed';
      if (err === 'discogs_token_required') {
        $('music-lookup-msg').textContent = tr(
          'Discogs API requires a free Personal Access Token — add it in Music → Settings (discogs.com/settings/developers), or use Deezer / iTunes / MusicBrainz without a key.',
          'Discogs API требует бесплатный Personal Access Token — укажите его в «Музыка → Настройки» (discogs.com/settings/developers) или выберите Deezer / iTunes / MusicBrainz без ключа.'
        );
      } else if (err === 'discogs_invalid_token') {
        $('music-lookup-msg').textContent = tr(
          'Discogs rejected the token (HTTP 401). Please update your Personal Access Token in Music → Settings.',
          'Discogs отклонил токен (HTTP 401). Проверьте Personal Access Token в «Музыка → Настройки».'
        );
      } else {
        $('music-lookup-msg').textContent = `${tr('Error', 'Ошибка')}: ${err}`;
      }
      return;
    }
    const ms = r.matches || [];
    $('music-lookup-msg').textContent = ms.length
      ? `${ms.length} ${tr('matches found — click Fill to apply', 'совпадений найдено — нажмите Подставить')}`
      : tr('No matches found. Try another source or simpler query.', 'Ничего не найдено. Попробуйте другой источник или упростите запрос.');
    ms.forEach((m) => {
      const row = document.createElement('div');
      row.className = 'music-lookup-item';
      const covBox = document.createElement('div');
      covBox.className = 'music-lookup-cov';
      if (m.cover_url) {
        const img = document.createElement('img');
        img.loading = 'lazy';
        img.decoding = 'async';
        img.alt = '';
        img.src = `/api/music/cover-proxy?url=${encodeURIComponent(m.cover_url)}`;
        img.onerror = () => { img.remove(); covBox.textContent = '💿'; };
        covBox.appendChild(img);
      } else {
        covBox.textContent = '💿';
      }
      row.appendChild(covBox);
      const txt = document.createElement('div');
      txt.style.flex = '1'; txt.style.minWidth = '180px';
      const l1 = document.createElement('div'); l1.style.fontWeight = '600';
      l1.textContent = [m.artist, m.title || m.album].filter(Boolean).join(' — ');
      const l2 = document.createElement('div'); l2.className = 't-sub';
      l2.textContent = [m.album, m.year, m.genre, m.track_no > 0 ? `#${m.track_no}` : '', m.source.toUpperCase()].filter(Boolean).join(' · ');
      txt.append(l1, l2);

      const btn = document.createElement('button');
      btn.type = 'button'; btn.className = 'btn sm primary';
      btn.textContent = tr('Fill', 'Подставить');
      btn.onclick = () => {
        if (!$('mt-title').disabled && m.title) $('mt-title').value = m.title;
        if (m.artist) $('mt-artist').value = m.artist;
        if (m.album_artist || m.artist) $('mt-aa').value = m.album_artist || m.artist;
        if (m.album) $('mt-album').value = m.album;
        if (m.genre) $('mt-genre').value = m.genre;
        if (m.year) $('mt-year').value = m.year;
        if (!$('mt-track').disabled && m.track_no > 0) $('mt-track').value = String(m.track_no);
        if (m.cover_url) {
          $('mt-cover').value = m.cover_url;
          updateMusicCoverPreview();
        }
        $('music-tag-msg').textContent = tr('Fields filled — click Save Tags to write into file.', 'Поля заполнены — нажмите Сохранить теги для записи в файл.');
      };
      row.append(txt, btn);
      $('music-lookup-res').appendChild(row);
    });
  };

  $('music-tag-form').onsubmit = async (ev) => {
    ev.preventDefault();
    if (!musicEditTarget) {
      $('music-tag-msg').textContent = tr('Select a track or album first.', 'Сначала выберите трек или альбом.');
      return;
    }
    const payload = {
      artist: $('mt-artist').value.trim(),
      album_artist: $('mt-aa').value.trim(),
      album: $('mt-album').value.trim(),
      genre: $('mt-genre').value.trim(),
      year: $('mt-year').value.trim(),
    };
    if ($('mt-cover').value.trim()) payload.cover_url = $('mt-cover').value.trim();
    if ($('mt-disc').value !== '') payload.disc_no = parseInt($('mt-disc').value, 10) || 0;
    if (musicEditTarget.type === 'track') {
      payload.id = musicEditTarget.track.id;
      payload.title = $('mt-title').value.trim();
      if ($('mt-track').value !== '') payload.track_no = parseInt($('mt-track').value, 10) || 0;
    } else {
      payload.folder_id = musicEditTarget.folder.folder_id;
    }
    $('music-tag-msg').textContent = tr('Writing tags...', 'Запись тегов...');
    const r = await api('/api/music/tags', { method: 'POST', body: JSON.stringify(payload) });
    if (r && r.ok) {
      $('music-tag-msg').textContent = `${tr('Saved tags to', 'Теги записаны в')} ${r.updated || 1} ${tr('file(s)', 'файл(ов)')}.`;
      refreshMusicStatus();
      if (musicOpenFolder) openMusicFolder(musicOpenFolder);
    } else {
      $('music-tag-msg').textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'write_failed'}`;
    }
  };

  async function runMusicRename(preview) {
    if (!musicEditTarget) {
      $('music-ren-msg').textContent = tr('Select a track or album first.', 'Сначала выберите трек или альбом.');
      return;
    }
    const dirFmt = $('mr-dir-fmt').value.trim();
    const fileFmt = $('mr-file-fmt').value.trim();
    localStorage.setItem('korra_mr_dir_fmt', dirFmt);
    if (fileFmt) localStorage.setItem('korra_mr_file_fmt', fileFmt);
    const payload = {
      dir_fmt: dirFmt,
      file_fmt: fileFmt,
      preview: preview ? 1 : 0,
    };
    if (musicEditTarget.type === 'track') payload.id = musicEditTarget.track.id;
    else payload.folder_id = musicEditTarget.folder.folder_id;

    $('music-ren-msg').textContent = preview ? tr('Calculating preview...', 'Предпросмотр...') : tr('Renaming...', 'Переименование...');
    const r = await api('/api/music/rename', { method: 'POST', body: JSON.stringify(payload) });
    const list = $('music-ren-list');
    list.textContent = '';
    if (!r || !r.ok) {
      $('music-ren-msg').textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'rename_failed'}`;
      return;
    }
    mrFmtDirty = false;
    $('mc-dir-fmt').value = dirFmt;
    if (fileFmt) $('mc-file-fmt').value = fileFmt;
    updateFmtExample();
    (r.items || []).forEach((it) => {
      const row = document.createElement('div');
      row.className = 'kv-row';
      const k = document.createElement('span'); k.className = 'kv-k mono'; k.textContent = it.old;
      const v = document.createElement('span'); v.className = 'kv-v mono ' + (it.ok ? 'ok-txt' : 'err-txt');
      v.textContent = it.ok ? `→ ${it.new}` : `× ${it.error}`;
      row.append(k, v);
      list.appendChild(row);
    });
    $('music-ren-msg').textContent = preview
      ? `${(r.items || []).length} ${tr('file(s) previewed', 'файл(ов) в предпросмотре')}`
      : `${tr('Renamed', 'Переименовано')}: ${r.renamed || 0}`;
    if (!preview && r.renamed > 0) {
      refreshMusicStatus();
      musicOpenFolder = null;
      $('music-folder-detail').classList.add('hidden');
    }
  }
  $('btn-music-ren-prev').onclick = () => runMusicRename(true);
  $('btn-music-ren-apply').onclick = () => runMusicRename(false);

  $('music-cfg-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const payload = {
      music_dir: $('mc-music-dir').value.trim(),
      slsk_dir: $('mc-slsk-dir').value.trim(),
      dir_fmt: $('mc-dir-fmt').value.trim(),
      file_fmt: $('mc-file-fmt').value.trim(),
    };
    if ($('mc-discogs').value.trim()) payload.discogs_token = $('mc-discogs').value.trim();
    const r = await api('/api/music/config', { method: 'POST', body: JSON.stringify(payload) });
    $('music-cfg-msg').textContent = r && r.ok
      ? tr('Saved.', 'Сохранено.')
      : `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'save_failed'}`;
    if (r && r.ok) {
      mrFmtDirty = false;
      $('mr-dir-fmt').value = payload.dir_fmt;
      $('mr-file-fmt').value = payload.file_fmt;
      localStorage.setItem('korra_mr_dir_fmt', payload.dir_fmt);
      localStorage.setItem('korra_mr_file_fmt', payload.file_fmt);
      $('mc-discogs').value = '';
      refreshMusicStatus();
    }
  };

  let musicLbHasToken = false;
  function renderMusicScrobbleStatus(st) {
    if (!st || !st.ok || !$('mlb-status-pill')) return;
    musicLbHasToken = !!st.has_token;
    const pill = $('mlb-status-pill');
    if (st.has_token && st.enabled) {
      pill.textContent = st.user
        ? `${tr('Connected', 'Подключено')}: ${st.user}`
        : tr('Enabled', 'Включено');
      pill.className = 'pill ok';
    } else if (st.has_token) {
      pill.textContent = st.user
        ? `${tr('Paused', 'Пауза')}: ${st.user}`
        : tr('Paused', 'Пауза');
      pill.className = 'pill warn';
    } else {
      pill.textContent = tr('Not configured', 'Не настроено');
      pill.className = 'pill';
    }
    $('mlb-enabled').checked = !!st.enabled;
    $('mlb-subsonic-fwd').checked = !!st.subsonic_fwd;
    $('mlb-token').placeholder = st.has_token
      ? tr('Token saved — leave blank to keep', 'Токен сохранён — оставьте пустым')
      : tr('Paste ListenBrainz user token', 'Вставьте токен пользователя ListenBrainz');
    const parts = [
      `${tr('Queued', 'В очереди')}: ${st.queued || 0}`,
      `${tr('Sent', 'Отправлено')}: ${st.sent || 0}`,
    ];
    if (st.flushing) parts.push(tr('Syncing…', 'Отправка…'));
    if (st.error) parts.push(`${tr('Error', 'Ошибка')}: ${st.error}`);
    $('mlb-stats').textContent = parts.join(' · ');
    $('btn-mlb-flush').disabled = !st.has_token || !st.enabled || !(st.queued > 0);
    $('btn-mlb-clear').disabled = !st.has_token;
    if (st.lastfm) renderMusicLfmStatus(st.lastfm);
  }

  let musicLfmState = {};
  let musicLfmPollTimer = null;
  function stopMusicLfmPoll() {
    if (musicLfmPollTimer) { clearInterval(musicLfmPollTimer); musicLfmPollTimer = null; }
  }
  function renderMusicLfmStatus(lf) {
    if (!lf || !$('mlfm-status-pill')) return;
    musicLfmState = lf;
    const pill = $('mlfm-status-pill');
    const ready = !!(lf.has_api_key && lf.has_secret && lf.has_session);
    if (ready && lf.enabled) {
      pill.textContent = lf.user ? `${tr('Connected', 'Подключено')}: ${lf.user}` : tr('Enabled', 'Включено');
      pill.className = 'pill ok';
    } else if (ready) {
      pill.textContent = lf.user ? `${tr('Paused', 'Пауза')}: ${lf.user}` : tr('Paused', 'Пауза');
      pill.className = 'pill warn';
    } else if (lf.has_api_key && lf.has_secret) {
      pill.textContent = tr('API key saved — click Connect', 'API-ключ сохранён — нажмите Подключить');
      pill.className = 'pill warn';
    } else {
      pill.textContent = tr('Not configured', 'Не настроено');
      pill.className = 'pill';
    }
    $('mlfm-enabled').checked = !!lf.enabled;
    $('mlfm-subsonic-fwd').checked = !!lf.subsonic_fwd;
    $('mlfm-key').placeholder = lf.has_api_key
      ? `${tr('Saved', 'Сохранён')}${lf.api_key_hint ? ' (' + lf.api_key_hint + ')' : ''} — ${tr('leave blank to keep', 'оставьте пустым')}`
      : tr('Paste Last.fm API key', 'Вставьте Last.fm API key');
    $('mlfm-secret').placeholder = lf.has_secret
      ? tr('Secret saved — leave blank to keep', 'Секрет сохранён — оставьте пустым')
      : tr('Paste Shared Secret', 'Вставьте Shared Secret');
    const parts = [
      `${tr('Queued', 'В очереди')}: ${lf.queued || 0}`,
      `${tr('Sent', 'Отправлено')}: ${lf.sent || 0}`,
    ];
    if (lf.flushing) parts.push(tr('Syncing…', 'Отправка…'));
    if (lf.error) parts.push(`${tr('Error', 'Ошибка')}: ${lf.error}`);
    $('mlfm-stats').textContent = parts.join(' · ');
    $('btn-mlfm-flush').disabled = !ready || !lf.enabled || !(lf.queued > 0);
    $('btn-mlfm-clear').disabled = !(lf.has_session || lf.has_api_key || lf.has_secret);
    $('btn-mlfm-clear').textContent = lf.has_session
      ? tr('Disconnect', 'Отключить')
      : tr('Clear Keys', 'Удалить ключи');
    if (typeof slskRecShowTab === 'function') slskRecShowTab(ready && !!lf.user);
  }

  if ($('music-lfm-form')) {
    $('music-lfm-form').onsubmit = async (ev) => {
      ev.preventDefault();
      const payload = {
        enabled: $('mlfm-enabled').checked,
        subsonic_fwd: $('mlfm-subsonic-fwd').checked,
      };
      const k = $('mlfm-key').value.trim(), s = $('mlfm-secret').value.trim();
      if (k) payload.api_key = k;
      if (s) payload.api_secret = s;
      $('mlfm-msg').textContent = tr('Saving…', 'Сохранение…');
      const r = await api('/api/music/scrobble/lastfm/config', { method: 'POST', body: JSON.stringify(payload) });
      if (r && r.ok) {
        $('mlfm-key').value = '';
        $('mlfm-secret').value = '';
        renderMusicScrobbleStatus(r);
        $('mlfm-msg').textContent = tr('Saved.', 'Сохранено.');
      } else {
        $('mlfm-msg').textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'save_failed'}`;
      }
    };
    $('btn-mlfm-connect').onclick = async () => {
      stopMusicLfmPoll();
      const payload = {};
      const k = $('mlfm-key').value.trim(), s = $('mlfm-secret').value.trim();
      if (k) payload.api_key = k;
      if (s) payload.api_secret = s;
      $('mlfm-msg').textContent = tr('Requesting Last.fm token…', 'Запрос токена Last.fm…');
      const r = await api('/api/music/scrobble/lastfm/auth-start', { method: 'POST', body: JSON.stringify(payload) });
      if (!r || !r.ok || !r.auth_url) {
        $('mlfm-msg').textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'auth_start_failed'}`;
        return;
      }
      $('mlfm-key').value = '';
      $('mlfm-secret').value = '';
      const box = $('mlfm-auth-box');
      box.classList.remove('hidden');
      box.innerHTML = `${tr('Approve access on Last.fm, then return here:', 'Подтвердите доступ на Last.fm и вернитесь сюда:')} <a href="${escHtml(r.auth_url)}" target="_blank" rel="noopener noreferrer" style="color:var(--accent);word-break:break-all">${escHtml(r.auth_url)}</a>`;
      $('mlfm-msg').textContent = tr('Waiting for Last.fm authorization…', 'Ожидание подтверждения на Last.fm…');
      try { window.open(r.auth_url, '_blank', 'noopener,noreferrer'); } catch (_) {}
      let tries = 0;
      musicLfmPollTimer = setInterval(async () => {
        if (++tries > 100) {
          stopMusicLfmPoll();
          $('mlfm-msg').textContent = tr('Authorization timed out. Click Connect Last.fm again.', 'Время ожидания истекло. Нажмите «Подключить Last.fm» снова.');
          return;
        }
        try {
          const p = await api('/api/music/scrobble/lastfm/auth-poll', { method: 'POST', body: JSON.stringify({ token: r.token }) });
          if (p && p.ok && p.status === 'authorized') {
            stopMusicLfmPoll();
            box.classList.add('hidden');
            $('mlfm-msg').textContent = `${tr('Connected as', 'Подключено как')} ${p.user || 'Last.fm'}.`;
            refreshMusicScrobbleStatus();
          } else if (p && !p.ok) {
            stopMusicLfmPoll();
            $('mlfm-msg').textContent = `${tr('Error', 'Ошибка')}: ${p.error || 'auth_failed'}`;
          }
        } catch (_) {}
      }, 3000);
    };
    $('btn-mlfm-flush').onclick = async () => {
      $('mlfm-msg').textContent = tr('Flushing queue…', 'Отправка очереди…');
      const r = await api('/api/music/scrobble/lastfm/flush', { method: 'POST', body: '{}' });
      if (r && r.ok) {
        renderMusicScrobbleStatus(r);
        setTimeout(() => { refreshMusicScrobbleStatus(); $('mlfm-msg').textContent = ''; }, 1200);
      }
    };
    $('btn-mlfm-clear').onclick = async () => {
      stopMusicLfmPoll();
      $('mlfm-auth-box').classList.add('hidden');
      const body = musicLfmState.has_session ? { disconnect: true } : { clear: true };
      const r = await api('/api/music/scrobble/lastfm/config', { method: 'POST', body: JSON.stringify(body) });
      if (r && r.ok) {
        $('mlfm-key').value = '';
        $('mlfm-secret').value = '';
        renderMusicScrobbleStatus(r);
        $('mlfm-msg').textContent = musicLfmState.has_api_key
          ? tr('Session disconnected (API key kept).', 'Сессия отключена (API-ключ сохранён).')
          : tr('Last.fm credentials removed.', 'Ключи Last.fm удалены.');
      }
    };
  }

  async function refreshMusicScrobbleStatus() {
    if (!$('music-lb-form')) return;
    try {
      const st = await api('/api/music/scrobble/status');
      renderMusicScrobbleStatus(st);
    } catch (_) {}
  }

  if ($('music-lb-form')) {
    $('music-lb-form').onsubmit = async (ev) => {
      ev.preventDefault();
      const tok = $('mlb-token').value.trim();
      const payload = {
        enabled: $('mlb-enabled').checked,
        subsonic_fwd: $('mlb-subsonic-fwd').checked,
      };
      if (tok) {
        payload.token = tok;
        if (!musicLbHasToken) payload.enabled = true;
      } else if (musicLbHasToken) {
        payload.test = true;
      }
      $('mlb-msg').textContent = tr('Verifying token…', 'Проверка токена…');
      const r = await api('/api/music/scrobble/config', { method: 'POST', body: JSON.stringify(payload) });
      if (r && r.ok) {
        $('mlb-token').value = '';
        renderMusicScrobbleStatus(r);
        $('mlb-msg').textContent = r.has_token
          ? `${tr('Connected as', 'Подключено как')} ${r.user || 'ListenBrainz'}.`
          : tr('Saved.', 'Сохранено.');
      } else {
        $('mlb-msg').textContent = `${tr('Error', 'Ошибка')}: ${(r && r.error) || 'save_failed'}`;
      }
    };
    $('btn-mlb-flush').onclick = async () => {
      $('mlb-msg').textContent = tr('Flushing queue…', 'Отправка очереди…');
      const r = await api('/api/music/scrobble/flush', { method: 'POST', body: '{}' });
      if (r && r.ok) {
        renderMusicScrobbleStatus(r);
        setTimeout(() => {
          refreshMusicScrobbleStatus();
          $('mlb-msg').textContent = '';
        }, 1200);
      }
    };
    $('btn-mlb-clear').onclick = async () => {
      const r = await api('/api/music/scrobble/config', { method: 'POST', body: JSON.stringify({ clear_token: true }) });
      if (r && r.ok) {
        $('mlb-token').value = '';
        renderMusicScrobbleStatus(r);
        $('mlb-msg').textContent = tr('Token removed.', 'Токен удалён.');
      }
    };
  }

  $('ota-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const f = $('ota-file').files[0];
    if (!f) return;
    const mf = $('ota-manifest') && $('ota-manifest').files[0];
    let manB64 = '';
    if (mf) {
      const mtxt = await mf.text();
      manB64 = btoa(unescape(encodeURIComponent(mtxt)));
    }
    const sha = $('ota-sha').value.trim();
    const xhr = new XMLHttpRequest();
    $('ota-prog').classList.remove('hidden');
    $('ota-msg').textContent = tr('Uploading & verifying...', 'Загрузка и проверка...');
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable) $('ota-prog-fill').style.width = `${Math.round((e.loaded / e.total) * 100)}%`;
    };
    xhr.onload = () => {
      $('ota-prog').classList.add('hidden');
      try {
        const res = JSON.parse(xhr.responseText);
        $('ota-msg').textContent = res.ok
          ? tr('OTA staged! Click Reboot to install.', 'OTA подготовлено! Нажмите Перезагрузить.')
          : `${tr('Error', 'Ошибка')}: ${res.error || 'ota_failed'}`;
      } catch (_) { $('ota-msg').textContent = tr('Upload error', 'Ошибка загрузки'); }
    };
    xhr.onerror = () => { $('ota-prog').classList.add('hidden'); $('ota-msg').textContent = tr('Network error', 'Ошибка сети'); };
    const qs = sha ? `?sha256=${encodeURIComponent(sha)}` : '';
    xhr.open('POST', `/api/system/ota${qs}`);
    if (manB64) xhr.setRequestHeader('X-Korra-OTA-Manifest', manB64);
    xhr.send(f);
  };
  if ($('fw-form')) {
    $('fw-form').onsubmit = async (ev) => {
      ev.preventDefault();
      const res = await api('/api/system/firewall', {
        method: 'POST',
        body: JSON.stringify({
          enabled: $('fw-en').checked ? 1 : 0,
          sta_allow_http: $('fw-sta-http').checked ? 1 : 0,
          sta_allow_https: $('fw-sta-https').checked ? 1 : 0,
          sta_allow_ssh: $('fw-sta-ssh').checked ? 1 : 0,
          sta_allow_smb: $('fw-sta-smb').checked ? 1 : 0,
        }),
      });
      $('fw-msg').textContent = res && res.ok ? tr('Applied.', 'Применено.') : `${tr('Error', 'Ошибка')}: ${(res && res.error) || 'failed'}`;
      if (res && res.ok) renderFirewall(res);
    };
  }
  if ($('apw-form')) {
    $('apw-form').onsubmit = async (ev) => {
      ev.preventDefault();
      const res = await api('/api/system/app-passwords', {
        method: 'POST',
        body: JSON.stringify({ label: $('apw-label').value.trim(), scope: $('apw-scope').value }),
      });
      const box = $('apw-created');
      if (res && res.ok && box) {
        box.textContent = `${tr('Save now (shown once):', 'Сохраните сейчас (показывается 1 раз):')} ${res.username} : ${res.password} (${res.scope})`;
        if (res.scope === 'komga') box.textContent += ` · API key: ${res.username}:${res.password}`;
        if (res.scope === 'subsonic') box.textContent += ` · Subsonic URL: ${location.origin} · API Key / Password: ${res.password}`;
        box.classList.remove('hidden');
        $('apw-label').value = '';
        refreshAppPasswords();
      }
    };
  }

  const savedTheme = localStorage.getItem('korra_theme') || 'dark';
  if (savedTheme === 'light') document.documentElement.dataset.theme = 'light';
  if ($('sys-theme')) {
    $('sys-theme').value = savedTheme === 'light' ? 'light' : 'dark';
    $('sys-theme').onchange = () => {
      const cur = $('sys-theme').value === 'light' ? 'light' : 'dark';
      document.documentElement.dataset.theme = cur;
      localStorage.setItem('korra_theme', cur);
    };
  }

  if ($('sys-lang')) {
    $('sys-lang').value = lang;
    $('sys-lang').onchange = () => {
      lang = $('sys-lang').value === 'ru' ? 'ru' : 'en';
      localStorage.setItem('korra_lang', lang);
      api('/api/system/lang', { method: 'POST', body: JSON.stringify({ lang }) }).catch(() => {});
      applyI18n();
      sbPlayerRender();
      if (!$('app').classList.contains('hidden')) {
        refreshOverview(true);
        const activeTab = document.querySelector('.tab.active');
        const id = activeTab ? activeTab.id : '';
        if (id === 'tab-storage') { if (lastStorageVol) renderStorageVol(lastStorageVol); refreshStorage(); refreshFsck(); }
        else if (id === 'tab-network') refreshNetwork();
        else if (id === 'tab-import') refreshImport();
        else if (id === 'tab-slsk') { refreshSlsk(); refreshSlskTransfers(); }
        else if (id === 'tab-debrid') { refreshDebridStatus(false); refreshDebridTasks(); }
        else if (id === 'tab-sync') refreshSyncStatus(false);
        else if (id === 'tab-files') renderFilesTable();
        else if (id === 'tab-system') {
          if (lastOverviewHw) renderBatProtect(lastOverviewHw);
          const activeSys = document.querySelector('#sys-subtabs .subtab.active');
          const k = (activeSys && activeSys.dataset.sysTab) || 'general';
          if (k === 'general') { refreshServices(); refreshTime(); }
          else if (k === 'memory') refreshMemory();
          else if (k === 'services') { refreshSsh(); refreshSmb(); refreshWebdav(); }
          else if (k === 'security') { refreshTls(); refreshFirewall(); refreshAppPasswords(); }
          else if (k === 'telegram') { refreshTelegram(); refresh2fa(); }
          else if (k === 'logs') refreshSystemLogs(false);
        }
      }
    };
  }

  $('fm-hidden').onchange = () => {
    showHiddenFiles = $('fm-hidden').checked;
    localStorage.setItem('korra_show_hidden', showHiddenFiles ? '1' : '0');
    if (fmInSearch) runFmSearch(); else loadFiles(curPath, 0);
  };
  $('fm-refresh').onclick = () => { refreshSdStatus(); refreshFmTrash(fmInTrash); if (!fmInTrash) { if (fmInSearch) runFmSearch(); else loadFiles(curPath); } };
  if ($('fm-trash-btn')) $('fm-trash-btn').onclick = () => setFmTrashMode(!fmInTrash);
  if ($('fm-trash-back')) $('fm-trash-back').onclick = () => setFmTrashMode(false);
  if ($('fm-trash-empty')) $('fm-trash-empty').onclick = emptyFmTrash;
  if ($('fm-act-restore')) $('fm-act-restore').onclick = () => restoreFmTrash(fmRendered.filter((e) => fmSelected.has(e.id)).map((e) => e.id));
  if ($('fm-root-ssd')) $('fm-root-ssd').onclick = () => switchFmRoot('ssd');
  if ($('fm-root-sd')) $('fm-root-sd').onclick = () => switchFmRoot('sd');
  if ($('fm-sd-mount')) $('fm-sd-mount').onclick = () => mountSdCard();
  if ($('fm-sd-unmount')) $('fm-sd-unmount').onclick = () => unmountSdCard();
  $('fm-paste').onclick = () => pasteFmInto(curPath);
  $('fm-paste-cancel').onclick = () => { fmClip = null; renderFilesTable(); };
  $('fm-up').onclick = () => {
    if (fmInSearch) { exitFmSearch(true); return; }
    if (curPath === '/') return;
    const p = curPath.replace(/\/[^/]+$/, '') || '/';
    loadFiles(p);
  };
  $('fm-mkdir').onclick = async () => {
    const name = prompt(tr('Folder name:', 'Имя папки:'));
    if (!name) return;
    const full = curPath === '/' ? `/${name}` : `${curPath}/${name}`;
    await api('/api/files/mkdir', { method: 'POST', body: JSON.stringify({ path: full }) });
    loadFiles(curPath);
  };
  $('fm-upload').onchange = (ev) => uploadFmFiles(ev.target.files);
  $('fm-view-list').onclick = () => { fmView = 'list'; localStorage.setItem('korra_fm_view', 'list'); renderFilesTable(); };
  $('fm-view-grid').onclick = () => { fmView = 'grid'; localStorage.setItem('korra_fm_view', 'grid'); renderFilesTable(); };
  document.querySelectorAll('.fm-sort').forEach((th) => {
    th.onclick = () => {
      if (fmInTrash) return;
      const k = th.dataset.sort;
      if (fmSortKey === k) fmSortDir = fmSortDir === 'asc' ? 'desc' : 'asc';
      else { fmSortKey = k; fmSortDir = 'asc'; }
      localStorage.setItem('korra_fm_sort', fmSortKey);
      localStorage.setItem('korra_fm_sdir', fmSortDir);
      if (fmInSearch) renderFilesTable(); else loadFiles(curPath, 0);
    };
  });
  $('fm-sel-all').onchange = () => {
    if ($('fm-sel-all').checked) fmRendered.forEach((e) => fmSelected.add(fmEntryPath(e)));
    else fmSelected.clear();
    syncFmSelectionDom();
  };
  $('fm-sel-clr').onclick = () => { fmSelected.clear(); syncFmSelectionDom(); };
  let fmMoveItems = [];
  function openFmMoveModal(items) {
    if (!items || !items.length) return;
    fmMoveItems = items;
    $('fm-mv-title').textContent = tr('Move to Folder', 'Переместить в папку');
    $('fm-mv-items').textContent = items.length === 1
      ? `${items[0].type === 'dir' ? '📁' : '📄'} ${items[0].name}`
      : `${items.length} ${tr('selected items', 'выбранных элементов')}`;
    $('fm-mv-hint').textContent = tr(
      'Type target folder inside /mnt/data (press Tab to autocomplete; missing folders are created automatically).',
      'Укажите папку внутри /mnt/data (Tab для автодополнения; отсутствующие папки создадутся автоматически).'
    );
    const parent = (items.length === 1 ? items[0].path.replace(/\/[^/]+$/, '') : curPath) || '/';
    $('fm-mv-inp').value = parent === '/' ? '/mnt/data' : `/mnt/data${parent}`;
    $('fm-mv-err').textContent = '';
    $('fm-mv-ok').textContent = tr('Move', 'Переместить');
    $('fm-mv-cancel').textContent = tr('Cancel', 'Отмена');
    $('fm-move-modal').classList.remove('hidden');
    setTimeout(() => { $('fm-mv-inp').focus(); $('fm-mv-inp').select(); }, 20);
  }
  function closeFmMoveModal() {
    $('fm-move-modal').classList.add('hidden');
    fmMoveItems = [];
  }
  $('fm-mv-close').onclick = closeFmMoveModal;
  $('fm-mv-cancel').onclick = closeFmMoveModal;
  $('fm-move-modal').addEventListener('click', (ev) => {
    if (ev.target === $('fm-move-modal')) closeFmMoveModal();
  });
  $('fm-mv-inp').addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') closeFmMoveModal();
  });
  $('fm-move-form').onsubmit = async (ev) => {
    ev.preventDefault();
    if (!fmMoveItems.length) return;
    const raw = $('fm-mv-inp').value.trim();
    const errEl = $('fm-mv-err');
    let dstDir = '';
    if (raw === '/mnt/data' || raw === '/mnt/data/' || raw === '/') {
      dstDir = '/';
    } else if (raw.startsWith('/mnt/data/')) {
      dstDir = raw.slice('/mnt/data'.length).replace(/\/+$/, '') || '/';
    } else if (raw.startsWith('/') && !raw.startsWith('/mnt/')) {
      dstDir = raw.replace(/\/+$/, '') || '/';
    } else {
      errEl.textContent = tr('Path must be inside /mnt/data', 'Путь должен находиться внутри /mnt/data');
      return;
    }
    if (dstDir.split('/').includes('..')) {
      errEl.textContent = tr('Invalid path', 'Некорректный путь');
      return;
    }
    for (const it of fmMoveItems) {
      if (it.type === 'dir' && (dstDir === it.path || dstDir.startsWith(it.path + '/'))) {
        errEl.textContent = tr('Cannot move a folder into itself.', 'Нельзя переместить папку саму в себя.');
        return;
      }
    }
    errEl.textContent = '';
    $('fm-mv-ok').disabled = true;
    try {
      // Ensure destination folder exists (create missing segments automatically)
      if (dstDir !== '/') {
        const segs = dstDir.split('/').filter(Boolean);
        let acc = '';
        for (const seg of segs) {
          acc += '/' + seg;
          await api('/api/files/mkdir', { method: 'POST', body: JSON.stringify({ path: acc }) }).catch(() => {});
        }
      }
      const errs = [];
      for (const it of fmMoveItems) {
        const to = dstDir === '/' ? `/${it.name}` : `${dstDir}/${it.name}`;
        if (to === it.path) continue;
        const r = await api('/api/files/move', { method: 'POST', body: JSON.stringify({ from: it.path, to }) });
        if (!r || !r.ok) {
          const code = (r && r.error) || 'move_failed';
          errs.push(`${it.name}: ${code === 'target_exists' ? tr('already exists', 'уже существует') : code}`);
        }
      }
      if (errs.length) {
        errEl.textContent = errs.join('; ');
      } else {
        fmSelected.clear();
        closeFmMoveModal();
        if (fmInSearch) runFmSearch(); else loadFiles(curPath);
      }
    } finally {
      $('fm-mv-ok').disabled = false;
    }
  };

  $('fm-act-move').onclick = () => {
    const items = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e))).map((e) => ({ path: fmEntryPath(e), name: e.name, type: e.type }));
    openFmMoveModal(items);
  };
  $('fm-act-cut').onclick = () => {
    const items = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e))).map((e) => ({ path: fmEntryPath(e), name: e.name, type: e.type }));
    if (items.length) { fmClip = { op: 'cut', items }; fmSelected.clear(); renderFilesTable(); }
  };
  $('fm-act-copy').onclick = () => {
    const items = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e))).map((e) => ({ path: fmEntryPath(e), name: e.name, type: e.type }));
    if (items.length) { fmClip = { op: 'copy', items }; fmSelected.clear(); renderFilesTable(); }
  };
  $('fm-act-rename').onclick = () => {
    const sel = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e)));
    if (sel.length === 1) renameFmItem({ path: fmEntryPath(sel[0]), name: sel[0].name, type: sel[0].type });
  };
  $('fm-act-info').onclick = () => {
    const sel = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e)));
    if (sel.length === 1) showFmInfo({ path: fmEntryPath(sel[0]), name: sel[0].name, type: sel[0].type });
  };
  $('fm-act-dl').onclick = () => {
    const sel = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e)));
    if (sel.length === 1 && sel[0].type !== 'dir') window.location = `/api/files/download?path=${encodeURIComponent(fmEntryPath(sel[0]))}${fmRootQs('&')}`;
  };
  $('fm-act-del').onclick = () => {
    if (fmInTrash) { purgeFmTrash(fmRendered.filter((e) => fmSelected.has(e.id)).map((e) => e.id)); return; }
    const items = fmRendered.filter((e) => fmSelected.has(fmEntryPath(e))).map((e) => ({ path: fmEntryPath(e), name: e.name, type: e.type }));
    deleteFmItems(items);
  };
  $('fm-search').oninput = () => { clearTimeout(fmSearchTimer); fmSearchTimer = setTimeout(runFmSearch, 240); };
  $('fm-type').onchange = () => runFmSearch();
  $('fm-rec').onchange = () => { if (fmInSearch) runFmSearch(); };
  $('fm-search-clr').onclick = () => exitFmSearch(true);
  $('fm-search-exit').onclick = () => exitFmSearch(true);
  $('fm-m-close').onclick = closeFmModal;
  $('fm-m-prev').onclick = () => stepFmPreview(-1);
  $('fm-m-next').onclick = () => stepFmPreview(1);
  $('fm-m-save').onclick = saveFmEditor;
  $('fm-modal').onclick = (ev) => { if (ev.target === $('fm-modal')) closeFmModal(); };

  let fmDragDepth = 0;
  const dz = $('fm-dropzone');
  if (dz) {
    dz.addEventListener('dragenter', (ev) => { if (fmRoot === 'sd' || fmInTrash) return; ev.preventDefault(); fmDragDepth++; $('fm-drop-overlay').classList.remove('hidden'); });
    dz.addEventListener('dragover', (ev) => { if (fmRoot === 'sd' || fmInTrash) return; ev.preventDefault(); });
    dz.addEventListener('dragleave', () => { fmDragDepth = Math.max(0, fmDragDepth - 1); if (fmDragDepth === 0) $('fm-drop-overlay').classList.add('hidden'); });
    dz.addEventListener('drop', (ev) => {
      if (fmRoot === 'sd' || fmInTrash) return;
      ev.preventDefault(); fmDragDepth = 0; $('fm-drop-overlay').classList.add('hidden');
      if (ev.dataTransfer && ev.dataTransfer.files && ev.dataTransfer.files.length) uploadFmFiles(ev.dataTransfer.files);
    });
  }

  document.addEventListener('keydown', (ev) => {
    if (!$('tab-files').classList.contains('active')) return;
    const modalOpen = !$('fm-modal').classList.contains('hidden');
    if (modalOpen) {
      if (ev.key === 'Escape') { closeFmModal(); return; }
      if (ev.key === 'ArrowLeft' && !fmEditorPath) { stepFmPreview(-1); return; }
      if (ev.key === 'ArrowRight' && !fmEditorPath) { stepFmPreview(1); return; }
      if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 's' && fmEditorPath) { ev.preventDefault(); saveFmEditor(); return; }
      return;
    }
    const tag = (ev.target && ev.target.tagName) || '';
    if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') {
      if (ev.key === 'Escape' && ev.target === $('fm-search')) { $('fm-search').blur(); exitFmSearch(true); }
      return;
    }
    if (ev.key === '/' && !fmInTrash) { ev.preventDefault(); $('fm-search').focus(); }
    else if (ev.key === 'Backspace' && !fmInTrash) { ev.preventDefault(); $('fm-up').click(); }
    else if (ev.key === 'Escape') { if (fmSelected.size) { fmSelected.clear(); syncFmSelectionDom(); } else if (fmInTrash) setFmTrashMode(false); else if (fmInSearch) exitFmSearch(true); }
    else if (ev.key === 'Delete' && fmSelected.size && fmRoot !== 'sd') { $('fm-act-del').click(); }
  });

  $('zram-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const res = await api('/api/memory/apply', {
      method: 'POST',
      body: JSON.stringify({
        zram_enabled: $('z-en').checked ? 1 : 0,
        zram_size_mb: Number($('z-mb').value),
        swappiness: Number($('z-swap').value),
        disk_swap_enabled: $('d-en').checked ? 1 : 0,
        disk_swap_size_mb: Number($('d-mb').value)
      })
    });
    $('zram-msg').textContent = res.ok ? 'Saved & applied.' : `Failed: ${res.error || 'error'}`;
    refreshMemory();
  };

  // ---- Syncthing P2P Sync ----
  const escHtml = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  let syncTimer = null, lastSyncTraffic;
  let lastSyncData = null;
  let lastSyncQrId = '';

  document.querySelectorAll('#sync-subtabs .subtab').forEach((btn) => {
    btn.onclick = () => {
      document.querySelectorAll('#sync-subtabs .subtab').forEach((b) => b.classList.remove('active'));
      document.querySelectorAll('#tab-sync .subpanel').forEach((p) => p.classList.remove('active'));
      btn.classList.add('active');
      const k = btn.dataset.syncTab;
      const pane = $(`sync-pane-${k}`);
      if (pane) pane.classList.add('active');
      if (k === 'logs') refreshSyncLogs();
    };
  });

  let sysLogsTimer = null;
  let sysLogsDebounce = null;
  function stopSysLogsAuto() {
    if (sysLogsTimer) { clearInterval(sysLogsTimer); sysLogsTimer = null; }
  }
  function startSysLogsAuto() {
    stopSysLogsAuto();
    sysLogsTimer = setInterval(() => {
      if (document.hidden) return;
      if ($('tab-system') && $('tab-system').classList.contains('active') &&
          $('sys-pane-logs') && $('sys-pane-logs').classList.contains('active')) {
        refreshSystemLogs(false);
      } else {
        stopSysLogsAuto();
      }
    }, 5000);
  }
  function buildSysLogsQuery(asDownload) {
    const src = ($('sys-logs-src') && $('sys-logs-src').value) || 'syslog';
    const lines = ($('sys-logs-lines') && $('sys-logs-lines').value) || '200';
    const q = ($('sys-logs-q') && $('sys-logs-q').value.trim()) || '';
    const isKern = (src === 'syslog' || src === 'kernel');
    const hideNoise = isKern && $('sys-logs-noise') ? ($('sys-logs-noise').checked ? '1' : '0') : '0';
    let qs = `source=${encodeURIComponent(src)}&lines=${encodeURIComponent(lines)}&hide_noise=${hideNoise}`;
    if (q) qs += `&q=${encodeURIComponent(q)}`;
    if (asDownload) qs += '&format=text';
    return qs;
  }
  function updateSysLogsControls() {
    const src = ($('sys-logs-src') && $('sys-logs-src').value) || 'syslog';
    const wrap = $('sys-logs-noise-wrap');
    if (wrap) wrap.classList.toggle('hidden', src !== 'syslog' && src !== 'kernel');
    const dl = $('btn-sys-logs-dl');
    if (dl) dl.href = `/api/system/logs?${buildSysLogsQuery(true)}`;
  }
  async function refreshSystemLogs(forceBottom) {
    const pre = $('sys-logs-pre');
    if (!pre) return;
    updateSysLogsControls();
    const nearBottom = forceBottom || (pre.scrollHeight - pre.scrollTop - pre.clientHeight < 48);
    const res = await api(`/api/system/logs?${buildSysLogsQuery(false)}`);
    if (!res || !res.ok) {
      pre.textContent = tr('Failed to load logs.', 'Не удалось загрузить логи.');
      return;
    }
    const meta = $('sys-logs-meta');
    if (meta) {
      let m = `${res.path || res.source} · ${res.returned || 0} ${tr('lines', 'строк')}`;
      if (res.filtered_noise > 0) m += ` (${res.filtered_noise} ${tr('noise hidden', 'шума скрыто')})`;
      meta.textContent = m;
    }
    pre.textContent = (res.text && res.text.length) ? res.text : tr('(no matching log entries)', '(нет подходящих записей в логе)');
    if (nearBottom) pre.scrollTop = pre.scrollHeight;
  }
  if ($('sys-logs-src')) $('sys-logs-src').onchange = () => refreshSystemLogs(true);
  if ($('sys-logs-lines')) $('sys-logs-lines').onchange = () => refreshSystemLogs(true);
  if ($('sys-logs-noise')) $('sys-logs-noise').onchange = () => refreshSystemLogs(true);
  if ($('sys-logs-q')) {
    $('sys-logs-q').oninput = () => {
      updateSysLogsControls();
      if (sysLogsDebounce) clearTimeout(sysLogsDebounce);
      sysLogsDebounce = setTimeout(() => refreshSystemLogs(true), 260);
    };
    $('sys-logs-q').onkeydown = (ev) => {
      if (ev.key === 'Enter') { ev.preventDefault(); refreshSystemLogs(true); }
    };
  }
  if ($('sys-logs-auto')) {
    $('sys-logs-auto').onchange = () => {
      if ($('sys-logs-auto').checked) { refreshSystemLogs(false); startSysLogsAuto(); }
      else stopSysLogsAuto();
    };
  }
  if ($('btn-sys-logs-ref')) $('btn-sys-logs-ref').onclick = () => refreshSystemLogs(true);
  if ($('btn-sys-logs-copy')) {
    $('btn-sys-logs-copy').onclick = async () => {
      const pre = $('sys-logs-pre');
      const btn = $('btn-sys-logs-copy');
      if (!pre || !btn) return;
      try {
        await navigator.clipboard.writeText(pre.textContent || '');
        const orig = btn.textContent;
        btn.textContent = tr('Copied', 'Скопировано');
        setTimeout(() => { btn.textContent = orig; }, 1200);
      } catch (_) {}
    };
  }

  document.querySelectorAll('#sys-subtabs .subtab').forEach((btn) => {
    btn.onclick = () => {
      document.querySelectorAll('#sys-subtabs .subtab').forEach((b) => b.classList.remove('active'));
      document.querySelectorAll('#tab-system .subpanel').forEach((p) => p.classList.remove('active'));
      btn.classList.add('active');
      const k = btn.dataset.sysTab;
      const pane = $(`sys-pane-${k}`);
      if (pane) pane.classList.add('active');
      if (k === 'general') { refreshServices(); refreshTime(); }
      if (k === 'memory') refreshMemory();
      if (k === 'services') { refreshSsh(); refreshSmb(); refreshWebdav(); }
      if (k === 'security') { refreshTls(); refreshFirewall(); refreshAppPasswords(); }
      if (k === 'telegram') { refreshTelegram(); refresh2fa(); }
      if (k === 'logs') {
        refreshSystemLogs(true);
        if ($('sys-logs-auto') && $('sys-logs-auto').checked) startSysLogsAuto();
      } else {
        stopSysLogsAuto();
      }
    };
  });

  function stopSyncAuto() {
    if (syncTimer) { clearInterval(syncTimer); syncTimer = null; }
  }
  function startSyncAuto() {
    stopSyncAuto();
    syncTimer = setInterval(() => {
      if (document.hidden) return;
      if ($('tab-sync') && $('tab-sync').classList.contains('active')) refreshSyncStatus(false, true);
    }, 5000);
  }

  // Self-contained ISO/IEC 18004 QR Code (Version 4-M Alphanumeric, 33x33) -> SVG
  function makeQrSvg(text, px) {
    const ALNUM = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:';
    const s = String(text || '').toUpperCase();
    for (let i = 0; i < s.length; i++) if (ALNUM.indexOf(s[i]) < 0) return '';
    if (s.length > 90) return '';
    const bits = [];
    const pushBits = (val, n) => { for (let i = n - 1; i >= 0; i--) bits.push((val >> i) & 1); };
    pushBits(0b0010, 4); // Alphanumeric
    pushBits(s.length, 9);
    for (let i = 0; i < s.length; i += 2) {
      if (i + 1 < s.length) pushBits(ALNUM.indexOf(s[i]) * 45 + ALNUM.indexOf(s[i + 1]), 11);
      else pushBits(ALNUM.indexOf(s[i]), 6);
    }
    const maxBits = 64 * 8;
    for (let i = 0; i < 4 && bits.length < maxBits; i++) bits.push(0);
    while (bits.length % 8) bits.push(0);
    const data = [];
    for (let i = 0; i < bits.length; i += 8) {
      let b = 0;
      for (let j = 0; j < 8; j++) b = (b << 1) | bits[i + j];
      data.push(b);
    }
    const pads = [0xEC, 0x11];
    for (let p = 0; data.length < 64; p ^= 1) data.push(pads[p]);

    // GF(256) with primitive poly 0x11D
    const exp = new Uint8Array(512), log = new Uint8Array(256);
    for (let x = 1, i = 0; i < 255; i++) {
      exp[i] = x; log[x] = i;
      x = (x << 1) ^ (x & 0x80 ? 0x11D : 0);
    }
    for (let i = 255; i < 512; i++) exp[i] = exp[i - 255];
    const gfMul = (a, b) => (a && b) ? exp[log[a] + log[b]] : 0;
    let gen = [1];
    for (let i = 0; i < 18; i++) {
      const ng = new Array(gen.length + 1).fill(0);
      const factor = exp[i];
      for (let j = 0; j < gen.length; j++) {
        ng[j] ^= gen[j];
        ng[j + 1] ^= gfMul(gen[j], factor);
      }
      gen = ng;
    }
    const rsEc = (block) => {
      const rem = new Array(18).fill(0);
      for (const byte of block) {
        const f = byte ^ rem.shift();
        rem.push(0);
        if (f) for (let j = 0; j < 18; j++) rem[j] ^= gfMul(gen[j + 1], f);
      }
      return rem;
    };
    const b0 = data.slice(0, 32), b1 = data.slice(32, 64);
    const e0 = rsEc(b0), e1 = rsEc(b1);
    const codewords = [];
    for (let i = 0; i < 32; i++) { codewords.push(b0[i], b1[i]); }
    for (let i = 0; i < 18; i++) { codewords.push(e0[i], e1[i]); }
    const stream = [];
    for (const cw of codewords) for (let i = 7; i >= 0; i--) stream.push((cw >> i) & 1);
    for (let i = 0; i < 7; i++) stream.push(0); // 7 remainder bits for v4

    const N = 33;
    const mat = Array.from({ length: N }, () => new Int8Array(N)); // 0=empty, 1=dark, -1=light
    const res = Array.from({ length: N }, () => new Uint8Array(N));
    const setF = (r, c, dark) => { if (r >= 0 && r < N && c >= 0 && c < N) { mat[r][c] = dark ? 1 : -1; res[r][c] = 1; } };
    const finder = (r0, c0) => {
      for (let r = -1; r <= 7; r++) for (let c = -1; c <= 7; c++) {
        const inside = r >= 0 && r <= 6 && c >= 0 && c <= 6;
        const dark = inside && (r === 0 || r === 6 || c === 0 || c === 6 || (r >= 2 && r <= 4 && c >= 2 && c <= 4));
        setF(r0 + r, c0 + c, dark);
      }
    };
    finder(0, 0); finder(0, N - 7); finder(N - 7, 0);
    // Alignment pattern centered at (26, 26)
    for (let r = -2; r <= 2; r++) for (let c = -2; c <= 2; c++) {
      setF(26 + r, 26 + c, Math.max(Math.abs(r), Math.abs(c)) !== 1);
    }
    // Timing patterns
    for (let i = 8; i < N - 8; i++) { setF(6, i, i % 2 === 0); setF(i, 6, i % 2 === 0); }
    // Dark module & reserve format areas
    setF(25, 8, true);
    for (let i = 0; i < 9; i++) {
      if (!res[8][i]) res[8][i] = 1;
      if (!res[i][8]) res[i][8] = 1;
    }
    for (let i = 0; i < 8; i++) {
      if (!res[8][N - 1 - i]) res[8][N - 1 - i] = 1;
      if (!res[N - 1 - i][8]) res[N - 1 - i][8] = 1;
    }
    // Place data bits + mask 0 ((r + c) % 2 === 0)
    let bi = 0;
    for (let col = N - 1; col > 0; col -= 2) {
      if (col === 6) col--;
      const up = ((N - 1 - col) >> 1) % 2 === 0;
      for (let i = 0; i < N; i++) {
        const r = up ? (N - 1 - i) : i;
        for (let dx = 0; dx < 2; dx++) {
          const c = col - dx;
          if (!res[r][c]) {
            let bit = bi < stream.length ? stream[bi++] : 0;
            if ((r + c) % 2 === 0) bit ^= 1;
            mat[r][c] = bit ? 1 : -1;
          }
        }
      }
    }
    // Format info for ECC-M (00) + mask 0 (000) -> 0x5412 = 101010000010010 (MSB first)
    const fmt = 0x5412;
    const fbit = (i) => ((fmt >> (14 - i)) & 1) === 1;
    const f1 = [[8,0],[8,1],[8,2],[8,3],[8,4],[8,5],[8,7],[8,8],[7,8],[5,8],[4,8],[3,8],[2,8],[1,8],[0,8]];
    const f2 = [[N-1,8],[N-2,8],[N-3,8],[N-4,8],[N-5,8],[N-6,8],[N-7,8],[8,N-8],[8,N-7],[8,N-6],[8,N-5],[8,N-4],[8,N-3],[8,N-2],[8,N-1]];
    for (let i = 0; i < 15; i++) {
      const d = fbit(i) ? 1 : -1;
      mat[f1[i][0]][f1[i][1]] = d;
      mat[f2[i][0]][f2[i][1]] = d;
    }
    const q = 3, sz = N + q * 2;
    let dPath = '';
    for (let r = 0; r < N; r++) {
      for (let c = 0; c < N; c++) {
        if (mat[r][c] === 1) dPath += `M${c + q},${r + q}h1v1h-1z`;
      }
    }
    return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${sz} ${sz}" width="${px || 156}" height="${px || 156}" shape-rendering="crispEdges"><rect width="${sz}" height="${sz}" fill="#fff"/><path d="${dPath}" fill="#000"/></svg>`;
  }

  function renderSync(st, fillForm) {
    lastSyncData = st;
    const badge = $('sync-badge');
    const toggleBtn = $('sync-toggle');
    const running = !!st.running;
    const apiReady = !!st.api_ready;
    const enabled = !!st.enabled;
    const cfg = st.config || {};

    if (!st.installed) {
      badge.textContent = tr('Not Installed', 'Не установлен');
      badge.style.color = '#ef4444';
    } else if (running && apiReady) {
      badge.textContent = tr('Running', 'Работает');
      badge.style.color = '#22c55e';
    } else if (running) {
      badge.textContent = tr('Starting...', 'Запуск...');
      badge.style.color = '#f59e0b';
    } else {
      badge.textContent = tr('Stopped', 'Остановлен');
      badge.style.color = 'var(--muted)';
    }
    toggleBtn.textContent = enabled ? tr('Stop & Disable', 'Остановить и выключить') : tr('Enable & Start', 'Включить и запустить');
    toggleBtn.className = enabled ? 'btn danger sm' : 'btn primary sm';

    const rssMb = st.rss_kb ? (st.rss_kb / 1024).toFixed(1) : '0.0';
    $('sync-val-ram').textContent = running ? `${rssMb} MiB / ${cfg.mem_limit_mib || 96} MiB` : '0 MiB';

    const myId = (st.system && st.system.myID) || '';
    const conns = (st.connections && st.connections.connections) || {};
    const total = (st.connections && st.connections.total) || {};
    const remoteDevs = (st.devices || []).filter((d) => d.deviceID && d.deviceID !== myId);
    const onlineCnt = remoteDevs.filter((d) => conns[d.deviceID] && conns[d.deviceID].connected).length;
    $('sync-val-peers').textContent = running ? `${onlineCnt}/${remoteDevs.length} ${tr('peers', 'пиров')}` : '0 ' + tr('peers', 'пиров');
    const nowMs = performance.now();
    const elapsed = lastSyncTraffic ? (nowMs-lastSyncTraffic.t)/1000 : 0;
    const speed = k => elapsed > 0 && total[k] >= lastSyncTraffic[k] ? ` (${fmtBytes((total[k]-lastSyncTraffic[k])/elapsed)}/s)` : '';
    $('sync-val-traffic').textContent = running
      ? `↓ ${fmtBytes(total.inBytesTotal || 0)}${speed('inBytesTotal')} · ↑ ${fmtBytes(total.outBytesTotal || 0)}${speed('outBytesTotal')}`
      : '↓ 0 B · ↑ 0 B';
    lastSyncTraffic = running ? {...total, t:nowMs} : null;
    $('sync-val-mode').textContent = cfg.lan_only
      ? tr('LAN Only', 'Только LAN')
      : tr('Internet P2P + LAN', 'Интернет P2P + LAN');
    const bF = $('sync-badge-folders'), bD = $('sync-badge-devices');
    if (bF) bF.textContent = (st.folders && st.folders.length) ? String(st.folders.length) : '';
    if (bD) bD.textContent = remoteDevs.length ? String(remoteDevs.length) : '';

    if (myId) {
      $('sync-id-box').classList.remove('hidden');
      $('sync-my-id').textContent = myId;
      if (!$('sync-qr-wrap').classList.contains('hidden') && myId !== lastSyncQrId) {
        $('sync-qr-wrap').innerHTML = makeQrSvg(myId, 152);
        lastSyncQrId = myId;
      }
    } else {
      $('sync-id-box').classList.add('hidden');
      lastSyncQrId = '';
    }

    if (fillForm) {
      $('sync-lan-only').checked = !!cfg.lan_only;
      $('sync-mem-lim').value = String(cfg.mem_limit_mib || 96);
      $('sync-cpu-procs').value = String(cfg.cpu_procs || 1);
      $('sync-rescan').value = String(cfg.rescan_interval_s || 21600);
      $('sync-watch-delay').value = String(cfg.watcher_delay_s || 30);
      $('sync-max-recv').value = String(cfg.max_recv_kibs || 0);
      $('sync-max-send').value = String(cfg.max_send_kibs || 0);
    }

    // Pending devices & folders
    const pDevs = st.pending_devices || {};
    const pFlds = st.pending_folders || {};
    const pWrap = $('sync-pending-list');
    pWrap.textContent = '';
    let pCount = 0;
    Object.entries(pDevs).forEach(([did, info]) => {
      pCount++;
      const row = document.createElement('div'); row.className = 'sync-item';
      const main = document.createElement('div'); main.className = 'sync-item-main';
      main.innerHTML = `<div class="sync-item-title">${escHtml(info.name || tr('New Device', 'Новое устройство'))} <span class="sync-badge warn">${tr('Device Request', 'Запрос устройства')}</span></div><div class="sync-item-meta">${escHtml(did)} · ${escHtml(info.address || '')}</div>`;
      const acts = document.createElement('div'); acts.className = 'fm-row-acts';
      const bAcc = document.createElement('button'); bAcc.className = 'btn primary sm'; bAcc.textContent = tr('Accept', 'Принять');
      bAcc.onclick = async () => {
        await api('/api/sync/device', { method: 'POST', body: JSON.stringify({ action: 'add', device_id: did, name: info.name || did.slice(0, 7) }) });
        refreshSyncStatus(false);
      };
      const bDis = document.createElement('button'); bDis.className = 'btn sm'; bDis.textContent = tr('Dismiss', 'Отклонить');
      bDis.onclick = async () => {
        await api('/api/sync/device', { method: 'POST', body: JSON.stringify({ action: 'dismiss_pending', device_id: did }) });
        refreshSyncStatus(false);
      };
      acts.append(bAcc, bDis);
      row.append(main, acts);
      pWrap.appendChild(row);
    });
    Object.entries(pFlds).forEach(([fid, info]) => {
      const offeredBy = info.offeredBy || {};
      Object.entries(offeredBy).forEach(([did, offer]) => {
        pCount++;
        const lbl = offer.label || fid;
        const devObj = remoteDevs.find((d) => d.deviceID === did);
        const devName = (devObj && devObj.name) || did.slice(0, 7);
        const row = document.createElement('div'); row.className = 'sync-item';
        const main = document.createElement('div'); main.className = 'sync-item-main';
        main.innerHTML = `<div class="sync-item-title">${escHtml(lbl)} <span class="sync-badge warn">${tr('Shared Folder', 'Общая папка')}</span></div><div class="sync-item-meta">ID: ${escHtml(fid)} · ${tr('from', 'от')} ${escHtml(devName)}</div>`;
        const acts = document.createElement('div'); acts.className = 'fm-row-acts';
        const bAcc = document.createElement('button'); bAcc.className = 'btn primary sm'; bAcc.textContent = tr('Add Folder', 'Добавить папку');
        bAcc.onclick = () => openSyncFolderModal({
          mode: 'add', id: fid, label: lbl,
          path: '/mnt/data/Sync/' + lbl.replace(/[^A-Za-z0-9._ -]/g, '_'),
          type: 'sendreceive', fsWatcherEnabled: true,
          rescanIntervalS: cfg.rescan_interval_s || 21600,
          devices: [{ deviceID: did }]
        });
        const bDis = document.createElement('button'); bDis.className = 'btn sm'; bDis.textContent = tr('Dismiss', 'Отклонить');
        bDis.onclick = async () => {
          await api('/api/sync/folder', { method: 'POST', body: JSON.stringify({ action: 'dismiss_pending', id: fid, device_id: did }) });
          refreshSyncStatus(false);
        };
        acts.append(bAcc, bDis);
        row.append(main, acts);
        pWrap.appendChild(row);
      });
    });
    $('sync-pending-card').classList.toggle('hidden', pCount === 0);

    // Folders list
    const fWrap = $('sync-folders-list');
    fWrap.textContent = '';
    const folders = st.folders || [];
    const fstats = st.folder_stats || {};
    if (!running || !apiReady) {
      fWrap.textContent = enabled
        ? tr('Waiting for Syncthing daemon to start...', 'Ожидание запуска Syncthing...')
        : tr('Syncthing is disabled. Click "Enable & Start" above to begin.', 'Syncthing выключен. Нажмите «Включить и запустить» выше.');
    } else if (!folders.length) {
      fWrap.textContent = tr('No folders configured yet. Click "+ Add Folder" to sync a folder on /mnt/data.', 'Папки ещё не добавлены. Нажмите «+ Добавить папку», чтобы синхронизировать папку на /mnt/data.');
    } else {
      folders.forEach((f) => {
        const fs = fstats[f.id] || {};
        const state = f.paused ? 'paused' : (fs.state || 'unknown');
        const scan = state === 'scanning' && f.scanProgressIntervalS >= 0 && (st.scan_events || []).slice().reverse().find(e =>
          e.data?.folder === f.id && e.data.total > 0 && Date.parse(e.time) >= Date.parse(fs.stateChanged))?.data;
        const stateCls = state === 'idle' ? 'ok' : (state === 'error' ? 'err' : 'warn');
        const pct = (fs.globalBytes > 0 && fs.needBytes > 0)
          ? Math.max(0, Math.min(99, Math.round(((fs.globalBytes - fs.needBytes) / fs.globalBytes) * 100)))
          : (state === 'idle' ? 100 : 0);
        const typeLbl = f.type === 'receiveonly' ? tr('Receive Only', 'Только приём')
          : (f.type === 'sendonly' ? tr('Send Only', 'Только отправка') : tr('Send & Receive', 'Двусторонняя'));
        const sharedIds = (f.devices || []).filter((d) => d.deviceID !== myId).map((d) => d.deviceID);
        const sharedOnline = sharedIds.filter((id) => conns[id] && conns[id].connected).length;
        const sharedNames = sharedIds.map((id) => {
          const dev = remoteDevs.find((x) => x.deviceID === id);
          return (dev && dev.name) || id.slice(0, 7);
        });
        const row = document.createElement('div'); row.className = 'sync-item';
        const main = document.createElement('div'); main.className = 'sync-item-main';
        const roDiff = (f.type === 'receiveonly') ? (fs.receiveOnlyTotalItems || 0) : 0;
        const needItems = Number(fs.needTotalItems || fs.needFiles || 0);
        const needBytes = Number(fs.needBytes || 0);
        const pullErrs = Number(fs.pullErrors || fs.errors || 0);
        const outOfSync = needItems > 0 || needBytes > 0;
        let stateLabel = state;
        let effCls = stateCls;
        if (state === 'paused') {
          stateLabel = tr('Paused', 'На паузе');
          effCls = 'warn';
        } else if (state === 'syncing') {
          stateLabel = `${tr('Syncing', 'Синхронизация')} ${pct}%`;
        } else if (state === 'idle') {
          if (outOfSync) {
            if (sharedIds.length > 0 && sharedOnline === 0) {
              stateLabel = tr(`Out of Sync (${pct}% · peer offline)`, `Не синхронизировано (${pct}% · пир офлайн)`);
              effCls = 'warn';
            } else if (pullErrs > 0) {
              stateLabel = tr(`Failed Items (${pullErrs})`, `Ошибки синхр. (${pullErrs})`);
              effCls = 'err';
            } else {
              stateLabel = tr(`Out of Sync (${pct}%)`, `Не синхронизировано (${pct}%)`);
              effCls = 'warn';
            }
          } else if (pullErrs > 0) {
            stateLabel = tr(`Failed Items (${pullErrs})`, `Ошибки синхр. (${pullErrs})`);
            effCls = 'err';
          } else if (roDiff > 0) {
            stateLabel = tr('Local Additions', 'Локальные отличия');
            effCls = 'warn';
          } else {
            stateLabel = tr('Up to Date', 'Синхронизировано');
            effCls = 'ok';
          }
        }
        main.innerHTML = `<div class="sync-item-title">${escHtml(f.label || f.id)} <span class="sync-badge ${effCls}">${escHtml(stateLabel)}</span> <span class="sync-badge">${escHtml(typeLbl)}</span>`
          + (roDiff > 0 ? ` <span class="sync-badge warn">${tr('Diff', 'Отличий')}: ${roDiff}</span>` : '')
          + `</div>`
          + `<div class="sync-item-meta">${escHtml(f.path)} · ID: ${escHtml(f.id)} · ${fs.localFiles || 0}/${fs.globalFiles || 0} ${tr('files', 'файлов')} (${fmtBytes(fs.localBytes || 0)})`
          + (fs.needBytes ? ` · ${tr('Remaining','Осталось')}: ${fmtBytes(fs.needBytes)} (${Number(fs.needFiles || 0)})` : '')
          + (state.endsWith('-waiting') ? ` · ${tr('Waiting for a folder slot','Ждёт свободного слота папки')}` : '')
          + (scan ? ` · ${Math.min(100,Math.floor(100*scan.current/scan.total))}% · ${fmtBytes(scan.current)} / ${fmtBytes(scan.total)} · ${fmtBytes(scan.rate || 0)}/s`
            : state === 'scanning' ? ` · ${tr('Index sequence','Номер изменения индекса')}: ${Number(fs.sequence || 0)}` : '')
          + (sharedNames.length ? ` · ${tr('Peers', 'Устройства')}: ${escHtml(sharedNames.join(', '))}` : '')
          + (fs.error ? `<br><span style="color:#ef4444">${escHtml(fs.error)}</span>` : '')
          + `</div>`
          + (state === 'syncing' ? `<div class="bar" style="margin-top:6px"><div class="fill accent" style="width:${pct}%"></div></div>` : '');
        const acts = document.createElement('div'); acts.className = 'fm-row-acts';
        const mkBtn = (txt, title, cls, fn) => {
          const b = document.createElement('button');
          b.type = 'button'; b.className = 'btn sm' + (cls ? ' ' + cls : '');
          b.textContent = txt; b.title = title; b.onclick = fn;
          return b;
        };
        if (f.type === 'receiveonly' && roDiff > 0) {
          acts.appendChild(mkBtn(tr('Revert', 'Сбросить'), tr('Revert local changes to match remote peer 1-to-1', 'Привести папку 1-в-1 к удалённому устройству'), 'danger', async () => {
            if (!confirm(tr(
              `Revert ${roDiff} local differences in "${f.label || f.id}"?\n\nLocal-only files will be deleted and modified files will be overwritten with versions from the remote peer. Identical files will not be re-downloaded.`,
              `Сбросить ${roDiff} локальных отличий в «${f.label || f.id}»?\n\nЛишние локальные файлы будут удалены, а отличающиеся перезаписаны версиями с удалённого устройства. Совпадающие файлы заново скачиваться не будут.`
            ))) return;
            await api('/api/sync/folder', { method: 'POST', body: JSON.stringify({ action: 'revert', id: f.id }) });
            refreshSyncStatus(false);
          }));
        }
        acts.append(
          mkBtn('↻', tr('Rescan', 'Пересканировать'), '', async () => {
            await api('/api/sync/folder', { method: 'POST', body: JSON.stringify({ action: 'rescan', id: f.id }) });
            refreshSyncStatus(false);
          }),
          mkBtn(f.paused ? '▶' : '⏸', f.paused ? tr('Resume', 'Возобновить') : tr('Pause', 'Пауза'), '', async () => {
            await api('/api/sync/folder', { method: 'POST', body: JSON.stringify({ action: f.paused ? 'resume' : 'pause', id: f.id }) });
            refreshSyncStatus(false);
          }),
          mkBtn('.stignore', tr('Ignore Patterns', 'Исключения (.stignore)'), '', () => openSyncIgnoreModal(f)),
          mkBtn('✎', tr('Edit', 'Изменить'), '', () => openSyncFolderModal({ ...f, mode: 'update' })),
          mkBtn('✕', tr('Remove from Sync', 'Удалить из синхронизации'), 'danger', async () => {
            if (!confirm(tr(`Remove folder "${f.label || f.id}" from Syncthing? (Files on SSD will NOT be deleted)`, `Убрать папку «${f.label || f.id}» из Syncthing? (Файлы на SSD НЕ будут удалены)`))) return;
            await api('/api/sync/folder', { method: 'POST', body: JSON.stringify({ action: 'remove', id: f.id }) });
            refreshSyncStatus(false);
          })
        );
        row.append(main, acts);
        fWrap.appendChild(row);
      });
    }

    // Remote devices list
    const dWrap = $('sync-devices-list');
    dWrap.textContent = '';
    if (!running || !apiReady) {
      dWrap.textContent = '—';
    } else if (!remoteDevs.length) {
      dWrap.textContent = tr('No remote devices added yet. Scan the QR code above on your phone or click "+ Add Device".', 'Удалённые устройства не добавлены. Отсканируйте QR-код выше с телефона или нажмите «+ Добавить устройство».');
    } else {
      remoteDevs.forEach((d) => {
        const cn = conns[d.deviceID] || {};
        const online = !!cn.connected;
        const stCls = d.paused ? 'warn' : (online ? 'ok' : '');
        const stTxt = d.paused ? tr('Paused', 'Пауза')
          : (online ? `${tr('Connected', 'Подключено')} (${cn.type || 'P2P'})` : tr('Disconnected', 'Не в сети'));
        const row = document.createElement('div'); row.className = 'sync-item';
        const main = document.createElement('div'); main.className = 'sync-item-main';
        main.innerHTML = `<div class="sync-item-title">${escHtml(d.name || d.deviceID.slice(0, 7))} <span class="sync-badge ${stCls}">${escHtml(stTxt)}</span></div>`
          + `<div class="sync-item-meta">${escHtml(d.deviceID)}`
          + (cn.address ? ` · ${escHtml(cn.address)}` : '')
          + ` · ↓ ${fmtBytes(cn.inBytesTotal || 0)} ↑ ${fmtBytes(cn.outBytesTotal || 0)}</div>`;
        const acts = document.createElement('div'); acts.className = 'fm-row-acts';
        const bPause = document.createElement('button'); bPause.type = 'button'; bPause.className = 'btn sm';
        bPause.textContent = d.paused ? '▶' : '⏸';
        bPause.title = d.paused ? tr('Resume', 'Возобновить') : tr('Pause', 'Пауза');
        bPause.onclick = async () => {
          await api('/api/sync/device', { method: 'POST', body: JSON.stringify({ action: d.paused ? 'resume' : 'pause', device_id: d.deviceID }) });
          refreshSyncStatus(false);
        };
        const bDel = document.createElement('button'); bDel.type = 'button'; bDel.className = 'btn danger sm';
        bDel.textContent = '✕'; bDel.title = tr('Remove Device', 'Удалить устройство');
        bDel.onclick = async () => {
          if (!confirm(tr(`Remove device "${d.name || d.deviceID}"?`, `Удалить устройство «${d.name || d.deviceID}»?`))) return;
          await api('/api/sync/device', { method: 'POST', body: JSON.stringify({ action: 'remove', device_id: d.deviceID }) });
          refreshSyncStatus(false);
        };
        acts.append(bPause, bDel);
        row.append(main, acts);
        dWrap.appendChild(row);
      });
    }
  }

  async function refreshSyncStatus(fillForm, poll = false) {
    try {
      const st = await api('/api/sync/status' + (poll ? '?poll=1' : ''));
      if (st && st.ok) renderSync(st, fillForm);
    } catch (e) {
      $('sync-msg').textContent = String(e.message || e);
    }
  }

  async function refreshSyncLogs() {
    try {
      const r = await api('/api/sync/logs');
      $('sync-logs-pre').textContent = (r && r.lines && r.lines.length) ? r.lines.join('\n') : tr('No logs yet.', 'Логов пока нет.');
    } catch (_) {}
  }

  function openSyncFolderModal(f) {
    const mode = f ? (f.mode || 'update') : 'add';
    const cfg = (lastSyncData && lastSyncData.config) || {};
    const myId = (lastSyncData && lastSyncData.system && lastSyncData.system.myID) || '';
    const remoteDevs = ((lastSyncData && lastSyncData.devices) || []).filter((d) => d.deviceID !== myId);
    const chosen = new Set(((f && f.devices) || []).map((d) => d.deviceID));

    $('sync-fld-mode').value = mode;
    $('sync-fld-mtitle').textContent = mode === 'add' ? tr('Add Sync Folder', 'Добавить папку синхронизации') : tr('Edit Sync Folder', 'Изменить папку синхронизации');
    $('sync-fld-label').value = (f && f.label) || '';
    $('sync-fld-id').value = (f && f.id) || '';
    $('sync-fld-id').readOnly = (mode === 'update');
    $('sync-fld-path').value = (f && f.path) || '/mnt/data/Sync/';
    $('sync-fld-type').value = (f && f.type) || 'sendreceive';
    $('sync-scan-progress').checked = f?.scanProgressIntervalS >= 0;
    $('sync-ignore-perms').checked = !!f?.ignorePerms;
    $('sync-fld-watch').checked = f ? (f.fsWatcherEnabled !== false) : true;
    $('sync-fld-rescan').value = String((f && f.rescanIntervalS) || cfg.rescan_interval_s || 21600);
    $('sync-fld-err').classList.add('hidden');

    const dl = $('sync-fld-devs');
    dl.textContent = '';
    if (!remoteDevs.length) {
      dl.innerHTML = `<span class="muted" style="font-size:12px">${tr('No remote devices yet (you can share later).', 'Удалённых устройств пока нет (можно расшарить позже).')}</span>`;
    } else {
      remoteDevs.forEach((d) => {
        const lbl = document.createElement('label'); lbl.className = 'row';
        const cb = document.createElement('input'); cb.type = 'checkbox'; cb.value = d.deviceID;
        cb.checked = chosen.has(d.deviceID);
        const sp = document.createElement('span'); sp.textContent = `${d.name || d.deviceID.slice(0, 7)} (${d.deviceID.slice(0, 7)}…)`;
        lbl.append(cb, sp);
        dl.appendChild(lbl);
      });
    }
    $('sync-fld-modal').classList.remove('hidden');
  }

  async function openSyncIgnoreModal(f) {
    $('sync-ign-fid').value = f.id;
    $('sync-ign-title').textContent = `.stignore — ${f.label || f.id}`;
    $('sync-ign-text').value = '';
    $('sync-ign-err').classList.add('hidden');
    $('sync-ign-modal').classList.remove('hidden');
    try {
      const r = await api('/api/sync/ignores?folder=' + encodeURIComponent(f.id));
      if (r && r.ok && r.data && Array.isArray(r.data.ignore)) {
        $('sync-ign-text').value = r.data.ignore.join('\n');
      }
    } catch (e) {
      $('sync-ign-err').textContent = String(e.message || e);
      $('sync-ign-err').classList.remove('hidden');
    }
  }

  $('sync-fld-label').oninput = () => {
    if ($('sync-fld-mode').value !== 'add') return;
    const raw = $('sync-fld-label').value.trim();
    const slug = raw.toLowerCase().replace(/[^a-z0-9._-]+/g, '-').replace(/^-+|-+$/g, '');
    if (!$('sync-fld-id').dataset.touched && slug) $('sync-fld-id').value = slug;
    if (!$('sync-fld-path').dataset.touched && raw) $('sync-fld-path').value = '/mnt/data/Sync/' + raw.replace(/[^A-Za-z0-9._ -]/g, '_');
  };
  $('sync-fld-id').oninput = () => { $('sync-fld-id').dataset.touched = '1'; };
  $('sync-fld-path').oninput = () => { $('sync-fld-path').dataset.touched = '1'; };

  $('sync-toggle').onclick = async () => {
    const nextEn = !(lastSyncData && lastSyncData.enabled);
    $('sync-msg').textContent = nextEn ? tr('Starting Syncthing...', 'Запуск Syncthing...') : tr('Stopping Syncthing...', 'Остановка Syncthing...');
    const r = await api('/api/sync/config', { method: 'POST', body: JSON.stringify({ enabled: nextEn }) });
    if (r && r.ok) {
      $('sync-msg').textContent = '';
      renderSync(r, true);
      if (nextEn) setTimeout(() => { refreshSyncStatus(false); refreshSyncLogs(); }, 2500);
    } else {
      $('sync-msg').textContent = tr('Failed: ', 'Ошибка: ') + ((r && r.error) || 'error');
    }
  };
  $('sync-refresh').onclick = () => { refreshSyncStatus(false); refreshSyncLogs(); };
  $('sync-logs-refresh').onclick = refreshSyncLogs;
  $('sync-copy-id').onclick = async () => {
    const id = $('sync-my-id').textContent;
    if (navigator.clipboard) await navigator.clipboard.writeText(id).catch(() => {});
    $('sync-msg').textContent = tr('Device ID copied!', 'ID устройства скопирован!');
    setTimeout(() => { $('sync-msg').textContent = ''; }, 2000);
  };
  $('sync-qr-btn').onclick = () => {
    const wrap = $('sync-qr-wrap');
    const show = wrap.classList.contains('hidden');
    wrap.classList.toggle('hidden', !show);
    const id = $('sync-my-id').textContent;
    if (show && id && id !== lastSyncQrId) {
      wrap.innerHTML = makeQrSvg(id, 152);
      lastSyncQrId = id;
    }
  };

  $('sync-cfg-form').onsubmit = async (ev) => {
    ev.preventDefault();
    $('sync-cfg-msg').textContent = tr('Applying...', 'Применение...');
    const r = await api('/api/sync/config', {
      method: 'POST',
      body: JSON.stringify({
        lan_only: $('sync-lan-only').checked,
        mem_limit_mib: Number($('sync-mem-lim').value),
        cpu_procs: Number($('sync-cpu-procs').value),
        rescan_interval_s: Number($('sync-rescan').value),
        watcher_delay_s: Number($('sync-watch-delay').value),
        max_recv_kibs: Number($('sync-max-recv').value),
        max_send_kibs: Number($('sync-max-send').value)
      })
    });
    $('sync-cfg-msg').textContent = (r && r.ok) ? tr('Saved & applied.', 'Сохранено и применено.') : (tr('Failed: ', 'Ошибка: ') + ((r && r.error) || 'error'));
    if (r && r.ok) renderSync(r, false);
  };

  $('sync-add-folder').onclick = () => {
    delete $('sync-fld-id').dataset.touched;
    delete $('sync-fld-path').dataset.touched;
    openSyncFolderModal(null);
  };
  $('sync-fld-mclose').onclick = $('sync-fld-mcancel').onclick = () => $('sync-fld-modal').classList.add('hidden');
  $('sync-fld-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const devIds = Array.from($('sync-fld-devs').querySelectorAll('input:checked')).map((c) => c.value);
    const r = await api('/api/sync/folder', {
      method: 'POST',
      body: JSON.stringify({
        action: $('sync-fld-mode').value,
        id: $('sync-fld-id').value.trim(),
        label: $('sync-fld-label').value.trim(),
        path: $('sync-fld-path').value.trim(),
        type: $('sync-fld-type').value,
        scan_progress: $('sync-scan-progress').checked,
        ignore_perms: $('sync-ignore-perms').checked,
        fs_watcher: $('sync-fld-watch').checked,
        rescan_interval_s: Number($('sync-fld-rescan').value),
        device_ids: devIds
      })
    });
    if (r && r.ok) {
      $('sync-fld-modal').classList.add('hidden');
      refreshSyncStatus(false);
    } else {
      $('sync-fld-err').textContent = (r && r.error) || 'error';
      $('sync-fld-err').classList.remove('hidden');
    }
  };

  $('sync-add-device').onclick = () => {
    $('sync-dev-id').value = '';
    $('sync-dev-name').value = '';
    $('sync-dev-auto').checked = false;
    $('sync-dev-err').classList.add('hidden');
    $('sync-dev-modal').classList.remove('hidden');
  };
  $('sync-dev-mclose').onclick = $('sync-dev-mcancel').onclick = () => $('sync-dev-modal').classList.add('hidden');
  $('sync-dev-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const r = await api('/api/sync/device', {
      method: 'POST',
      body: JSON.stringify({
        action: 'add',
        device_id: $('sync-dev-id').value.trim(),
        name: $('sync-dev-name').value.trim(),
        auto_accept: $('sync-dev-auto').checked
      })
    });
    if (r && r.ok) {
      $('sync-dev-modal').classList.add('hidden');
      refreshSyncStatus(false);
    } else {
      $('sync-dev-err').textContent = (r && r.error) || 'error';
      $('sync-dev-err').classList.remove('hidden');
    }
  };

  $('sync-ign-mclose').onclick = $('sync-ign-mcancel').onclick = () => $('sync-ign-modal').classList.add('hidden');
  $('sync-ign-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const r = await api('/api/sync/ignores', {
      method: 'POST',
      body: JSON.stringify({ folder: $('sync-ign-fid').value, text: $('sync-ign-text').value })
    });
    if (r && r.ok) $('sync-ign-modal').classList.add('hidden');
    else {
      $('sync-ign-err').textContent = (r && r.error) || 'error';
      $('sync-ign-err').classList.remove('hidden');
    }
  };

  // ---- WebDAV Settings (System tab) ----
  if ($('dav-form')) {
    $('dav-form').onsubmit = async (ev) => {
      ev.preventDefault();
      $('dav-msg').textContent = tr('Saving...', 'Сохранение...');
      const r = await api('/api/system/webdav', { method: 'POST', body: JSON.stringify({ enabled: $('dav-en').checked ? 1 : 0 }) });
      if (r && r.ok) {
        renderWebdav(r);
        $('dav-msg').textContent = tr('Saved.', 'Сохранено.');
      } else {
        $('dav-msg').textContent = tr('Failed: ', 'Ошибка: ') + ((r && r.error) || 'error');
      }
    };
  }

  // ---- Zero-Knowledge KeePass Vault (.kdbx) + Generator + WebDAV ----
  let kdbxLoaded = null;
  function loadKdbx() {
    if (window.KorraKdbx) return Promise.resolve(window.KorraKdbx);
    if (kdbxLoaded) return kdbxLoaded;
    kdbxLoaded = new Promise((resolve, reject) => {
      const s = document.createElement('script');
      s.src = '/kdbx.js';
      s.onload = () => window.KorraKdbx ? resolve(window.KorraKdbx) : reject(new Error('kdbx.js load failed'));
      s.onerror = () => reject(new Error('Failed to load /kdbx.js'));
      document.head.appendChild(s);
    });
    return kdbxLoaded;
  }

  let vaultState = {
    open: false, path: '', etag: '', password: '', keyFile: null,
    data: null, dirty: false, groupUuid: '__all__',
    lockAt: 0, timer: null
  };

  document.querySelectorAll('#vault-subtabs .subtab').forEach((btn) => {
    btn.onclick = () => {
      document.querySelectorAll('#vault-subtabs .subtab').forEach((b) => b.classList.remove('active'));
      document.querySelectorAll('#tab-vault .subpanel').forEach((p) => p.classList.remove('active'));
      btn.classList.add('active');
      const k = btn.dataset.vaultTab;
      const pane = $(`vault-pane-${k}`);
      if (pane) pane.classList.add('active');
      if (k === 'gen') runVaultGen();
      if (k === 'sync') renderVaultDavInfo();
    };
  });

  function touchVaultActivity() {
    if (vaultState.open) vaultState.lockAt = Date.now() + 5 * 60 * 1000;
  }

  function lockVault(msg) {
    vaultState.open = false;
    vaultState.password = '';
    vaultState.keyFile = null;
    vaultState.data = null;
    vaultState.dirty = false;
    vaultState.etag = '';
    if (vaultState.timer) { clearInterval(vaultState.timer); vaultState.timer = null; }
    $('vault-pass').value = '';
    $('vault-keyfile').value = '';
    $('vault-locked-view').classList.remove('hidden');
    $('vault-unlocked-view').classList.add('hidden');
    $('vault-entry-modal').classList.add('hidden');
    $('vault-group-modal').classList.add('hidden');
    $('vault-btn-save').classList.add('hidden');
    $('vault-btn-lock').classList.add('hidden');
    $('vault-pill-timer').classList.add('hidden');
    $('vault-pill-state').textContent = tr('Locked', 'Заблокировано');
    $('vault-pill-state').style.color = 'var(--muted)';
    $('vault-pill-count').textContent = '0 ' + tr('entries', 'записей');
    if (msg) { $('vault-msg').textContent = msg; refreshVaultList(); }
  }

  function updateVaultHeader() {
    const st = vaultState;
    $('vault-pill-state').textContent = st.open
      ? (st.dirty ? tr('Unlocked · Unsaved*', 'Открыто · Не сохранено*') : tr('Unlocked', 'Открыто'))
      : tr('Locked', 'Заблокировано');
    $('vault-pill-state').style.color = st.open ? (st.dirty ? '#f59e0b' : '#22c55e') : 'var(--muted)';
    $('vault-pill-file').textContent = st.path || tr('No vault', 'Нет базы');
    const n = (st.data && st.data.entries) ? st.data.entries.length : 0;
    $('vault-pill-count').textContent = `${n} ${tr('entries', 'записей')}`;
    $('vault-btn-save').classList.toggle('hidden', !st.open);
    $('vault-btn-lock').classList.toggle('hidden', !st.open);
    $('vault-pill-timer').classList.toggle('hidden', !st.open);
  }

  async function showVaultVersions(v, panel, meta) {
    panel.textContent = tr('Loading…', 'Загрузка…');
    try {
      const { versions } = await api('/api/vault/versions?path=' + encodeURIComponent(v.path));
      const current = versions[0];
      meta.textContent = `${v.path} · ${fmtBytes(current.size)}`;
      panel.textContent = tr('Previous versions: ', 'Предыдущие версии: ') + `${versions.length - 1} / 30`;
      versions.forEach((ver, i) => {
        const row = document.createElement('div'); row.className = 'sync-item';
        const title = document.createElement('span');
        const stamp = new Date(ver.time * 1000).toLocaleString();
        title.textContent = `#${parseInt(ver.id.slice(0, 16), 16)} · ${stamp} · ${fmtBytes(ver.size)}`;
        row.append(title);
        if (!i) row.append(tr('Current', 'Текущая'));
        else {
          const btn = document.createElement('button'); btn.type = 'button'; btn.className = 'btn sm';
          btn.textContent = tr('Restore', 'Восстановить');
          btn.onclick = async () => {
            if (vaultState.open || !confirm(tr(
              `Restore ${v.path} from ${stamp}? The current version will stay in history.`,
              `Восстановить ${v.path} от ${stamp}? Текущая версия останется в истории.`))) return;
            btn.disabled = true;
            try {
              const r = await api('/api/vault/restore', { method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ path: v.path, id: ver.id, current: current.id }) });
              if (r.error === 'locked') {
                $('vault-msg').textContent = tr('Locked by a WebDAV client.', 'База заблокирована клиентом WebDAV.');
                return;
              }
              if (!r.ok) throw new Error();
              $('vault-path').value = v.path;
              $('vault-msg').textContent = tr('Version restored. Unlock the vault to open it.', 'Версия восстановлена. Разблокируйте базу, чтобы открыть её.');
              await showVaultVersions(v, panel, meta);
            } catch (_) {
              $('vault-msg').textContent = tr('Could not confirm restore. Refresh versions.', 'Не удалось подтвердить восстановление. Обновите список версий.');
            } finally { btn.disabled = false; }
          };
          row.append(btn);
        }
        panel.append(row);
      });
    } catch (_) { panel.textContent = tr('Version history unavailable.', 'История версий недоступна.'); }
  }

  async function refreshVaultList() {
    try {
      const r = await api('/api/vault/list');
      const wrap = $('vault-list');
      wrap.textContent = '';
      if (!r || !r.ok || !r.vaults || !r.vaults.length) {
        wrap.textContent = tr('No .kdbx databases found on /mnt/data. Click "+ New Vault" or sync one via Syncthing / WebDAV.',
          'Базы .kdbx на /mnt/data не найдены. Нажмите «+ Новая база» или синхронизируйте существующую через Syncthing / WebDAV.');
        return;
      }
      r.vaults.forEach((v) => {
        const row = document.createElement('div'); row.className = 'sync-item';
        const main = document.createElement('div'); main.className = 'sync-item-main';
        main.innerHTML = `<div class="sync-item-title">🔐 ${escHtml(v.name)}</div><div class="sync-item-meta">${escHtml(v.path)} · ${fmtBytes(v.size)}</div>`;
        const b = document.createElement('button'); b.type = 'button'; b.className = 'btn sm primary';
        b.textContent = tr('Select', 'Выбрать');
        b.onclick = () => { $('vault-path').value = v.path; $('vault-pass').focus(); };
        const versions = document.createElement('button'); versions.type = 'button'; versions.className = 'btn sm';
        versions.textContent = tr('Versions', 'Версии');
        const panel = document.createElement('div'); panel.hidden = true;
        versions.setAttribute('aria-expanded', 'false');
        versions.onclick = () => {
          panel.hidden = !panel.hidden;
          versions.setAttribute('aria-expanded', String(!panel.hidden));
          if (!panel.hidden) showVaultVersions(v, panel, main.querySelector('.sync-item-meta'));
        };
        row.append(main, versions, b);
        wrap.append(row, panel);
      });
      if (!$('vault-path').value && r.vaults[0]) $('vault-path').value = r.vaults[0].path;
    } catch (_) {}
  }

  function renderVaultDavInfo() {
    const base = `${location.origin}/dav/`;
    const mdns = 'https://korraos.local/dav/';
    const wrap = $('vault-dav-detail');
    if (!wrap) return;
    const rows = [
      [tr('WebDAV URL (current)', 'URL WebDAV (текущий)'), base, true],
      [tr('WebDAV URL (mDNS)', 'URL WebDAV (mDNS)'), mdns, true],
      [tr('Username', 'Логин'), 'admin', true],
      [tr('Password', 'Пароль'), tr('Your KorraOS admin password', 'Ваш пароль администратора KorraOS'), false],
      [tr('Recommended Vault Path', 'Рекомендуемый путь базы'), '/dav/Sync/Passwords/vault.kdbx', true],
    ];
    wrap.innerHTML = rows.map(([k, v, isCode]) =>
      `<div class="vault-sync-item"><span class="lbl">${escHtml(k)}</span>${isCode ? `<code>${escHtml(v)}</code>` : `<span class="val">${escHtml(v)}</span>`}</div>`
    ).join('');
  }

  function vaultCollectGroupSubtree(rootUuid) {
    const groups = (vaultState.data && vaultState.data.groups) || [];
    const set = new Set([rootUuid]);
    let changed = true;
    while (changed) {
      changed = false;
      for (const g of groups) {
        if (g.parentUuid && set.has(g.parentUuid) && !set.has(g.uuid)) {
          set.add(g.uuid);
          changed = true;
        }
      }
    }
    return set;
  }

  function deleteVaultGroup(g) {
    if (!vaultState.open || !vaultState.data || !g || !g.parentUuid) return;
    const toRemove = vaultCollectGroupSubtree(g.uuid);
    const subCnt = toRemove.size - 1;
    const entryCnt = (vaultState.data.entries || []).filter((e) => toRemove.has(e.groupUuid)).length;
    let msg;
    if (entryCnt === 0 && subCnt === 0) {
      msg = tr(`Delete empty group "${g.name}"?`, `Удалить пустую группу «${g.name}»?`);
    } else {
      const parts = [];
      if (entryCnt > 0) parts.push(`${entryCnt} ${tr('entries', 'записей')}`);
      if (subCnt > 0) parts.push(`${subCnt} ${tr('subgroups', 'подгрупп')}`);
      msg = tr(
        `Delete group "${g.name}" along with ${parts.join(' and ')}?`,
        `Удалить группу «${g.name}» вместе с ${parts.join(' и ')}?`
      );
    }
    if (!confirm(msg)) return;
    vaultState.data.groups = vaultState.data.groups.filter((x) => !toRemove.has(x.uuid));
    vaultState.data.entries = vaultState.data.entries.filter((e) => !toRemove.has(e.groupUuid));
    if (toRemove.has(vaultState.groupUuid)) vaultState.groupUuid = '__all__';
    vaultState.dirty = true;
    touchVaultActivity();
    $('vault-msg').textContent = tr('Group deleted — click Save to write .kdbx.', 'Группа удалена — нажмите «Сохранить» для записи .kdbx.');
    updateVaultHeader(); renderVaultGroups(); renderVaultEntries();
  }

  function openVaultGroupModal() {
    if (!vaultState.open || !vaultState.data) return;
    touchVaultActivity();
    const sel = $('vg-parent');
    sel.textContent = '';
    const groups = vaultState.data.groups || [];
    groups.forEach((g) => {
      const opt = document.createElement('option');
      opt.value = g.uuid;
      opt.textContent = '  '.repeat(g.depth || 0) + g.name;
      sel.appendChild(opt);
    });
    const defParent = (vaultState.groupUuid && vaultState.groupUuid !== '__all__' && groups.some((g) => g.uuid === vaultState.groupUuid))
      ? vaultState.groupUuid
      : (groups[0] ? groups[0].uuid : '');
    sel.value = defParent;
    $('vg-name').value = '';
    $('vault-group-modal').classList.remove('hidden');
    setTimeout(() => $('vg-name').focus(), 20);
  }

  function renderVaultGroups() {
    const wrap = $('vault-groups-list');
    wrap.textContent = '';
    const ents = (vaultState.data && vaultState.data.entries) || [];
    const groups = (vaultState.data && vaultState.data.groups) || [];
    const mkRow = (uuid, label, cnt, depth, groupObj) => {
      const row = document.createElement('div');
      row.className = 'vault-grp-row';
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'vault-grp-btn' + (vaultState.groupUuid === uuid ? ' active' : '');
      b.style.paddingLeft = (9 + depth * 12) + 'px';
      b.innerHTML = `<span>${escHtml(label)}</span><span class="muted">${cnt}</span>`;
      b.onclick = () => { vaultState.groupUuid = uuid; touchVaultActivity(); renderVaultGroups(); renderVaultEntries(); };
      row.appendChild(b);
      if (groupObj && groupObj.parentUuid) {
        const del = document.createElement('button');
        del.type = 'button';
        del.className = 'vault-grp-del';
        del.textContent = '×';
        del.title = tr('Delete group', 'Удалить группу');
        del.onclick = (ev) => { ev.stopPropagation(); deleteVaultGroup(groupObj); };
        row.appendChild(del);
      }
      wrap.appendChild(row);
    };
    mkRow('__all__', tr('All Entries', 'Все записи'), ents.length, 0, null);
    groups.forEach((g) => {
      const cnt = ents.filter((e) => e.groupUuid === g.uuid).length;
      mkRow(g.uuid, g.name, cnt, g.depth || 0, g);
    });
  }

  function copySecret(val, label) {
    touchVaultActivity();
    if (navigator.clipboard) navigator.clipboard.writeText(val).catch(() => {});
    $('vault-msg').textContent = tr(`${label} copied!`, `${label} скопировано!`);
    setTimeout(() => { if ($('vault-msg').textContent.includes(label)) $('vault-msg').textContent = ''; }, 2500);
  }

  let vaultRenderSeq = 0;
  async function renderVaultEntries() {
    const seq = ++vaultRenderSeq;
    const wrap = $('vault-entries-list');
    if (!vaultState.open || !vaultState.data) { wrap.textContent = ''; return; }
    const q = ($('vault-search').value || '').trim().toLowerCase();
    const groupsById = new Map(vaultState.data.groups.map((g) => [g.uuid, g.name]));
    const list = vaultState.data.entries.filter((e) => {
      if (vaultState.groupUuid !== '__all__' && e.groupUuid !== vaultState.groupUuid) return false;
      if (!q) return true;
      return (e.title || '').toLowerCase().includes(q)
        || (e.username || '').toLowerCase().includes(q)
        || (e.url || '').toLowerCase().includes(q)
        || (e.notes || '').toLowerCase().includes(q)
        || (e.tags || '').toLowerCase().includes(q);
    });
    if (!list.length) {
      wrap.textContent = tr('No matching entries.', 'Записи не найдены.');
      return;
    }
    const K = await loadKdbx();
    if (seq !== vaultRenderSeq) return;
    const nowSec = Math.floor(Date.now() / 1000);
    const frag = document.createDocumentFragment();
    for (const e of list) {
      const row = document.createElement('div'); row.className = 'sync-item';
      const main = document.createElement('div'); main.className = 'sync-item-main';
      const gname = groupsById.get(e.groupUuid) || '';
      const urlHtml = e.url && /^https?:\/\//i.test(e.url)
        ? ` · <a href="${escHtml(e.url)}" target="_blank" rel="noopener noreferrer" style="color:var(--accent)">${escHtml(e.url.replace(/^https?:\/\//i, '').slice(0, 42))}</a>`
        : (e.url ? ` · ${escHtml(e.url)}` : '');
      main.innerHTML = `<div class="sync-item-title">${escHtml(e.title)} ${gname ? `<span class="sync-badge">${escHtml(gname)}</span>` : ''}</div>`
        + `<div class="sync-item-meta">${escHtml(e.username || '—')}${urlHtml}</div>`;

      const acts = document.createElement('div'); acts.className = 'fm-row-acts';
      if (e.totp) {
        const tp = await K.totp(e.totp).catch(() => null);
        if (seq !== vaultRenderSeq) return;
        if (tp) {
          const tb = document.createElement('button');
          tb.type = 'button'; tb.className = 'vault-totp-pill';
          tb.dataset.totpSpec = e.totp;
          tb.dataset.totpCode = tp.code;
          tb.dataset.totpPeriod = String(tp.period || 30);
          tb.dataset.totpStep = String(Math.floor(nowSec / (tp.period || 30)));
          tb.textContent = `${tp.code.slice(0, 3)} ${tp.code.slice(3)} (${tp.remaining}s)`;
          tb.title = tr('Click to copy 2FA code', 'Нажмите, чтобы скопировать 2FA код');
          tb.onclick = () => copySecret(tb.dataset.totpCode || tp.code, '2FA');
          acts.appendChild(tb);
        }
      }
      const mkB = (txt, title, cls, fn) => {
        const b = document.createElement('button');
        b.type = 'button'; b.className = 'btn sm' + (cls ? ' ' + cls : '');
        b.textContent = txt; b.title = title; b.onclick = fn;
        return b;
      };
      if (e.username) acts.appendChild(mkB('👤', tr('Copy Username', 'Копировать логин'), '', () => copySecret(e.username, tr('Username', 'Логин'))));
      if (e.password) acts.appendChild(mkB('🔑', tr('Copy Password', 'Копировать пароль'), '', () => copySecret(e.password, tr('Password', 'Пароль'))));
      acts.appendChild(mkB('✎', tr('Edit', 'Изменить'), '', () => openVaultEntryModal(e)));
      acts.appendChild(mkB('✕', tr('Delete', 'Удалить'), 'danger', () => {
        if (!confirm(tr(`Delete "${e.title}"?`, `Удалить запись «${e.title}»?`))) return;
        vaultState.data.entries = vaultState.data.entries.filter((x) => x.uuid !== e.uuid);
        vaultState.dirty = true;
        touchVaultActivity();
        updateVaultHeader(); renderVaultGroups(); renderVaultEntries();
      }));
      row.append(main, acts);
      frag.appendChild(row);
    }
    if (seq !== vaultRenderSeq) return;
    wrap.textContent = '';
    wrap.appendChild(frag);
  }

  function startVaultTicker() {
    if (vaultState.timer) clearInterval(vaultState.timer);
    vaultState.timer = setInterval(async () => {
      if (!vaultState.open) return;
      const nowMs = Date.now();
      const remMs = vaultState.lockAt - nowMs;
      if (remMs <= 0) {
        lockVault(tr('Vault auto-locked after 5 minutes of inactivity.', 'База автоматически заблокирована после 5 минут бездействия.'));
        return;
      }
      if (document.hidden || !$('tab-vault').classList.contains('active')) return;
      const sec = Math.ceil(remMs / 1000);
      $('vault-pill-timer').textContent = `${Math.floor(sec / 60)}:${String(sec % 60).padStart(2, '0')}`;
      // Refresh visible TOTP pills: recompute HMAC only on period rollover (every ~30s), tick countdown locally
      const pills = document.querySelectorAll('.vault-totp-pill[data-totp-spec]');
      if (pills.length && window.KorraKdbx) {
        const nowSec = Math.floor(nowMs / 1000);
        for (const p of pills) {
          const period = Number(p.dataset.totpPeriod) || 30;
          const step = Math.floor(nowSec / period);
          let code = p.dataset.totpCode || '';
          let rem = period - (nowSec % period);
          if (!code || String(step) !== p.dataset.totpStep) {
            const tp = await window.KorraKdbx.totp(p.dataset.totpSpec, nowMs).catch(() => null);
            if (!tp) continue;
            code = tp.code;
            rem = tp.remaining;
            p.dataset.totpCode = code;
            p.dataset.totpPeriod = String(tp.period || period);
            p.dataset.totpStep = String(Math.floor(nowSec / (tp.period || period)));
          }
          p.textContent = `${code.slice(0, 3)} ${code.slice(3)} (${rem}s)`;
        }
      }
    }, 1000);
  }

  function davUrlForRel(rel) {
    const clean = rel.startsWith('/') ? rel : ('/' + rel);
    return '/dav' + clean.split('/').map((seg) => encodeURIComponent(seg)).join('/');
  }

  $('vault-unlock-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const rel = $('vault-path').value.trim();
    const pw = $('vault-pass').value;
    const kfInput = $('vault-keyfile');
    let kfBytes = null;
    if (kfInput.files && kfInput.files[0]) {
      kfBytes = new Uint8Array(await kfInput.files[0].arrayBuffer());
    }
    $('vault-unlock-btn').disabled = true;
    $('vault-unlock-msg').textContent = tr('Decrypting locally (Argon2)...', 'Расшифровка локально (Argon2)...');
    try {
      const K = await loadKdbx();
      const resp = await fetch(davUrlForRel(rel), { credentials: 'same-origin' });
      if (!resp.ok) throw new Error(`HTTP ${resp.status} (${rel})`);
      const etag = resp.headers.get('ETag') || '';
      const buf = await resp.arrayBuffer();
      const data = await K.open(buf, pw, kfBytes);
      vaultState.open = true;
      vaultState.path = rel.startsWith('/') ? rel : ('/' + rel);
      vaultState.etag = etag;
      vaultState.password = pw;
      vaultState.keyFile = kfBytes;
      vaultState.data = data;
      vaultState.dirty = false;
      vaultState.groupUuid = '__all__';
      touchVaultActivity();
      $('vault-pass').value = '';
      $('vault-unlock-msg').textContent = '';
      $('vault-msg').textContent = `${data.dbName} · KDBX ${data.version}`;
      $('vault-locked-view').classList.add('hidden');
      $('vault-unlocked-view').classList.remove('hidden');
      updateVaultHeader(); renderVaultGroups(); renderVaultEntries(); startVaultTicker();
    } catch (e) {
      $('vault-unlock-msg').textContent = String(e.message || e);
    } finally {
      $('vault-unlock-btn').disabled = false;
    }
  };

  async function saveActiveVault(forceOverwrite) {
    if (!vaultState.open || !vaultState.data) return;
    $('vault-btn-save').disabled = true;
    $('vault-msg').textContent = tr('Encrypting & saving atomically...', 'Шифрование и атомарное сохранение...');
    try {
      const K = await loadKdbx();
      const blob = await K.save(vaultState.data, vaultState.password, vaultState.keyFile);
      const headers = { 'Content-Type': 'application/octet-stream' };
      if (vaultState.etag && !forceOverwrite) headers['If-Match'] = vaultState.etag;
      const resp = await fetch(davUrlForRel(vaultState.path), {
        method: 'PUT', credentials: 'same-origin', headers, body: blob
      });
      if (resp.status === 412) {
        if (confirm(tr('This vault was modified on another device (ETag conflict). Overwrite anyway?',
            'База была изменена с другого устройства (конфликт ETag). Перезаписать принудительно?'))) {
          return await saveActiveVault(true);
        }
        $('vault-msg').textContent = tr('Save cancelled (conflict).', 'Сохранение отменено (конфликт).');
        return;
      }
      if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
      vaultState.etag = resp.headers.get('ETag') || '';
      vaultState.dirty = false;
      touchVaultActivity();
      updateVaultHeader();
      $('vault-msg').textContent = tr('Vault saved & encrypted (KDBX 4.0 Argon2id).', 'База сохранена и зашифрована (KDBX 4.0 Argon2id).');
    } catch (e) {
      $('vault-msg').textContent = tr('Save failed: ', 'Ошибка сохранения: ') + String(e.message || e);
    } finally {
      $('vault-btn-save').disabled = false;
    }
  }

  $('vault-btn-save').onclick = () => saveActiveVault(false);
  $('vault-btn-lock').onclick = () => lockVault(tr('Vault locked.', 'База заблокирована.'));
  $('vault-btn-refresh').onclick = () => { if (!vaultState.open) refreshVaultList(); else renderVaultEntries(); };
  let vaultSearchTimer = null;
  $('vault-search').oninput = () => {
    touchVaultActivity();
    clearTimeout(vaultSearchTimer);
    vaultSearchTimer = setTimeout(renderVaultEntries, 180);
  };

  function openVaultEntryModal(e) {
    touchVaultActivity();
    const sel = $('ve-group');
    sel.textContent = '';
    (vaultState.data.groups || []).forEach((g) => {
      const opt = document.createElement('option');
      opt.value = g.uuid; opt.textContent = '  '.repeat(g.depth || 0) + g.name;
      sel.appendChild(opt);
    });
    const defGrp = (vaultState.groupUuid !== '__all__') ? vaultState.groupUuid
      : ((vaultState.data.groups[1] && vaultState.data.groups[1].uuid) || vaultState.data.groups[0].uuid);
    $('ve-mtitle').textContent = e ? tr('Edit Entry', 'Изменить запись') : tr('New Entry', 'Новая запись');
    $('ve-uuid').value = e ? e.uuid : '';
    sel.value = (e && e.groupUuid) ? e.groupUuid : defGrp;
    $('ve-title').value = e ? e.title : '';
    $('ve-user').value = e ? e.username : '';
    $('ve-pass').value = e ? e.password : '';
    $('ve-pass').type = 'password';
    $('ve-url').value = e ? e.url : '';
    $('ve-totp').value = e ? e.totp : '';
    $('ve-notes').value = e ? e.notes : '';
    $('vault-entry-modal').classList.remove('hidden');
  }

  $('vault-add-group').onclick = openVaultGroupModal;
  $('vg-mclose').onclick = $('vg-mcancel').onclick = () => $('vault-group-modal').classList.add('hidden');
  $('vault-group-form').onsubmit = async (ev) => {
    ev.preventDefault();
    if (!vaultState.open || !vaultState.data) return;
    const name = $('vg-name').value.trim();
    if (!name) return;
    const groups = vaultState.data.groups || [];
    const parentUuid = $('vg-parent').value || (groups[0] ? groups[0].uuid : null);
    const parent = groups.find((g) => g.uuid === parentUuid) || groups[0];
    if (!parent) return;
    const K = await loadKdbx();
    const newGrp = {
      uuid: K.newUuid(),
      name,
      parentUuid: parent.uuid,
      depth: (parent.depth || 0) + 1
    };
    /* Insert right after the last descendant of parent so tree order stays intact */
    const subtree = vaultCollectGroupSubtree(parent.uuid);
    let insertAt = groups.length;
    for (let i = groups.length - 1; i >= 0; i--) {
      if (subtree.has(groups[i].uuid)) { insertAt = i + 1; break; }
    }
    groups.splice(insertAt, 0, newGrp);
    vaultState.groupUuid = newGrp.uuid;
    vaultState.dirty = true;
    touchVaultActivity();
    $('vault-group-modal').classList.add('hidden');
    $('vault-msg').textContent = tr('Group added — click Save to write .kdbx.', 'Группа добавлена — нажмите «Сохранить» для записи .kdbx.');
    updateVaultHeader(); renderVaultGroups(); renderVaultEntries();
  };

  $('vault-add-entry').onclick = () => openVaultEntryModal(null);
  $('ve-mclose').onclick = $('ve-mcancel').onclick = () => $('vault-entry-modal').classList.add('hidden');
  $('ve-pass-eye').onclick = () => { $('ve-pass').type = ($('ve-pass').type === 'password') ? 'text' : 'password'; };
  $('ve-pass-gen').onclick = async () => {
    const K = await loadKdbx();
    $('ve-pass').value = K.generatePassword({ length: 20, upper: true, lower: true, digits: true, symbols: true }).password;
    $('ve-pass').type = 'text';
  };
  $('vault-entry-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const K = await loadKdbx();
    const uuid = $('ve-uuid').value || K.newUuid();
    const rec = {
      uuid,
      groupUuid: $('ve-group').value,
      title: $('ve-title').value.trim(),
      username: $('ve-user').value.trim(),
      password: $('ve-pass').value,
      url: $('ve-url').value.trim(),
      totp: $('ve-totp').value.trim(),
      notes: $('ve-notes').value,
      mtime: new Date().toISOString().replace(/\.\d+Z$/, 'Z')
    };
    const idx = vaultState.data.entries.findIndex((x) => x.uuid === uuid);
    if (idx >= 0) vaultState.data.entries[idx] = { ...vaultState.data.entries[idx], ...rec };
    else vaultState.data.entries.unshift(rec);
    vaultState.dirty = true;
    touchVaultActivity();
    $('vault-entry-modal').classList.add('hidden');
    updateVaultHeader(); renderVaultGroups(); renderVaultEntries();
  };

  $('vault-btn-new').onclick = () => {
    $('vn-pass1').value = ''; $('vn-pass2').value = '';
    $('vn-err').classList.add('hidden');
    $('vault-new-modal').classList.remove('hidden');
  };
  $('vn-mclose').onclick = $('vn-mcancel').onclick = () => $('vault-new-modal').classList.add('hidden');
  $('vault-new-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const p1 = $('vn-pass1').value, p2 = $('vn-pass2').value;
    if (p1 !== p2) {
      $('vn-err').textContent = tr('Passwords do not match', 'Пароли не совпадают');
      $('vn-err').classList.remove('hidden');
      return;
    }
    let rel = $('vn-path').value.trim();
    if (!rel.startsWith('/')) rel = '/' + rel;
    if (!/\.kdbx$/i.test(rel)) rel += '.kdbx';
    const name = $('vn-name').value.trim() || 'My Passwords';
    $('vn-err').classList.add('hidden');
    try {
      const K = await loadKdbx();
      // Ensure parent directories exist via MKCOL
      const parts = rel.split('/').filter(Boolean);
      for (let i = 1; i < parts.length; i++) {
        const dirRel = '/' + parts.slice(0, i).join('/');
        await fetch(davUrlForRel(dirRel), { method: 'MKCOL', credentials: 'same-origin' }).catch(() => {});
      }
      const empty = K.createEmptyVault(name);
      const blob = await K.save(empty, p1, null);
      const resp = await fetch(davUrlForRel(rel), {
        method: 'PUT', credentials: 'same-origin',
        headers: { 'Content-Type': 'application/octet-stream', 'If-None-Match': '*' },
        body: blob
      });
      if (resp.status === 412) throw new Error(tr('File already exists at this path', 'Файл по этому пути уже существует'));
      if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
      $('vault-new-modal').classList.add('hidden');
      $('vault-path').value = rel;
      // Unlock newly created vault immediately
      vaultState.open = true; vaultState.path = rel;
      vaultState.etag = resp.headers.get('ETag') || '';
      vaultState.password = p1; vaultState.keyFile = null;
      vaultState.data = empty; vaultState.dirty = false; vaultState.groupUuid = '__all__';
      touchVaultActivity();
      $('vault-locked-view').classList.add('hidden');
      $('vault-unlocked-view').classList.remove('hidden');
      $('vault-msg').textContent = tr('New KDBX 4.0 vault created!', 'Новая база KDBX 4.0 создана!');
      updateVaultHeader(); renderVaultGroups(); renderVaultEntries(); startVaultTicker();
    } catch (e) {
      $('vn-err').textContent = String(e.message || e);
      $('vn-err').classList.remove('hidden');
    }
  };

  async function runVaultGen() {
    try {
      const K = await loadKdbx();
      const len = Number($('vgen-len').value) || 20;
      $('vgen-len-lbl').textContent = `${tr('Length', 'Длина')}: ${len}`;
      const r = K.generatePassword({
        length: len, upper: $('vgen-up').checked, lower: $('vgen-lo').checked,
        digits: $('vgen-num').checked, symbols: $('vgen-sym').checked, noAmbiguous: $('vgen-noamb').checked
      });
      $('vgen-out').textContent = r.password;
      $('vgen-entropy').textContent = `${tr('Entropy', 'Энтропия')}: ~${r.entropy} ${tr('bits', 'бит')}`;
    } catch (_) {}
  }
  ['vgen-len','vgen-up','vgen-lo','vgen-num','vgen-sym','vgen-noamb'].forEach((id) => {
    if ($(id)) $(id).oninput = runVaultGen;
  });
  if ($('vgen-regen')) $('vgen-regen').onclick = runVaultGen;
  if ($('vgen-copy')) $('vgen-copy').onclick = () => {
    const val = $('vgen-out').textContent;
    if (navigator.clipboard) navigator.clipboard.writeText(val).catch(() => {});
    const btn = $('vgen-copy');
    btn.textContent = tr('✓ Copied', '✓ Скопировано');
    setTimeout(() => { btn.textContent = tr('Copy', 'Копировать'); }, 1500);
  };
  if ($('vault-dav-copy')) $('vault-dav-copy').onclick = () => {
    const url = `${location.origin}/dav/`;
    if (navigator.clipboard) navigator.clipboard.writeText(url).catch(() => {});
    const btn = $('vault-dav-copy');
    btn.textContent = tr('✓ Copied', '✓ Скопировано');
    setTimeout(() => { btn.textContent = tr('Copy WebDAV URL', 'Скопировать URL WebDAV'); }, 1500);
  };

  // ---- Path Autocomplete (Tab-to-'/' + existing dir suggestions, allows new dirs) ----
  const pathAcCache = new Map();
  async function fetchDirList(relParent) {
    const key = relParent || '/';
    const hit = pathAcCache.get(key);
    if (hit && Date.now() - hit.ts < 10000) return hit.dirs;
    try {
      const dirs = [];
      for (let offset = 0; offset < 10000; offset += 500) {
        const r = await api(`/api/files/list?path=${encodeURIComponent(key)}&offset=${offset}&limit=500&sort=name&dir=asc&hidden=0`);
        if (!r || !r.ok || !Array.isArray(r.entries) || !r.entries.length) break;
        let hitFile = false;
        for (const e of r.entries) {
          if (e.type === 'dir') dirs.push(e.name);
          else { hitFile = true; break; }
        }
        if (hitFile || offset + r.entries.length >= (r.total || 0)) break;
      }
      dirs.sort((a, b) => a.localeCompare(b, undefined, { sensitivity: 'base' }));
      pathAcCache.set(key, { ts: Date.now(), dirs });
      return dirs;
    } catch (_) {
      return [];
    }
  }

  function longestCommonPrefix(arr) {
    if (!arr.length) return '';
    let p = arr[0];
    for (let i = 1; i < arr.length; i++) {
      let j = 0;
      const s = arr[i];
      while (j < p.length && j < s.length && p[j].toLowerCase() === s[j].toLowerCase()) j++;
      p = p.slice(0, j);
      if (!p) break;
    }
    return p;
  }

  function attachPathAutocomplete(inp) {
    if (!inp || inp.dataset.pathAc) return;
    inp.dataset.pathAc = '1';
    const wrap = document.createElement('div');
    wrap.className = 'path-ac-wrap';
    inp.parentNode.insertBefore(wrap, inp);
    wrap.appendChild(inp);

    const menu = document.createElement('div');
    menu.className = 'path-ac-menu hidden';
    wrap.appendChild(menu);

    let items = [];
    let activeIdx = -1;
    let userMoved = false;
    let reqSeq = 0;
    let curBaseFull = '/mnt/data/';
    let curPrefix = '';

    const closeMenu = () => { menu.classList.add('hidden'); activeIdx = -1; };

    const applyPath = (fullPath) => {
      inp.value = fullPath;
      inp.focus();
      inp.setSelectionRange(fullPath.length, fullPath.length);
      inp.dispatchEvent(new Event('input', { bubbles: true }));
    };

    const renderMenu = () => {
      menu.textContent = '';
      const hasExact = items.some((n) => n.toLowerCase() === curPrefix.toLowerCase());
      if (!items.length && !curPrefix) { closeMenu(); return; }
      items.slice(0, 40).forEach((name, idx) => {
        const div = document.createElement('div');
        div.className = 'path-ac-item' + (idx === activeIdx ? ' active' : '');
        const full = curBaseFull + name + '/';
        const sp = document.createElement('span');
        sp.append('📁 ' + curBaseFull);
        if (curPrefix) {
          const b = document.createElement('b');
          b.textContent = name.slice(0, curPrefix.length);
          sp.appendChild(b);
        }
        sp.append(name.slice(curPrefix.length) + '/');
        const kbd = document.createElement('span');
        kbd.className = 'muted';
        kbd.style.fontSize = '11px';
        kbd.textContent = 'Tab';
        div.append(sp, kbd);
        div.onmousedown = (ev) => {
          ev.preventDefault();
          applyPath(full);
        };
        menu.appendChild(div);
      });
      if (!hasExact && curPrefix) {
        const hint = document.createElement('div');
        hint.className = 'path-ac-hint';
        hint.innerHTML = `<span>✨ ${tr('New folder will be created:', 'Будет создана новая папка:')} <code>${escHtml(curBaseFull + curPrefix)}</code></span>`;
        menu.appendChild(hint);
      } else if (items.length) {
        const hint = document.createElement('div');
        hint.className = 'path-ac-hint';
        hint.textContent = tr('Tab: complete to "/" · ↑↓: navigate · Enter or type new name', 'Tab: дополнить до «/» · ↑↓: выбор · Enter или введите новое имя');
        menu.appendChild(hint);
      }
      menu.classList.remove('hidden');
    };

    const update = async () => {
      const mySeq = ++reqSeq;
      const raw = inp.value;
      const ROOT = '/mnt/data';
      if (!raw || ROOT.startsWith(raw) && raw.length < ROOT.length) {
        curBaseFull = '/';
        curPrefix = raw.replace(/^\/+/, '');
        items = ['mnt/data'];
        activeIdx = 0;
        renderMenu();
        return;
      }
      let rel = raw;
      if (raw === ROOT) rel = '/';
      else if (raw.startsWith(ROOT + '/')) rel = raw.slice(ROOT.length);
      else if (!raw.startsWith('/')) rel = '/' + raw;
      else { closeMenu(); return; }

      const lastSlash = rel.lastIndexOf('/');
      const parentRel = lastSlash <= 0 ? '/' : rel.slice(0, lastSlash);
      const prefix = rel.slice(lastSlash + 1);
      curBaseFull = ROOT + (parentRel === '/' ? '/' : parentRel + '/');
      curPrefix = prefix;

      const dirs = await fetchDirList(parentRel);
      if (mySeq !== reqSeq || document.activeElement !== inp) return;
      const showHidden = prefix.startsWith('.');
      items = dirs.filter((d) => (showHidden || !d.startsWith('.')) && d.toLowerCase().startsWith(prefix.toLowerCase()));
      activeIdx = items.length ? 0 : -1;
      userMoved = false;
      renderMenu();
    };

    inp.addEventListener('focus', () => { pathAcCache.clear(); update(); });
    inp.addEventListener('input', () => { update(); });
    inp.addEventListener('blur', () => { setTimeout(closeMenu, 140); });
    inp.addEventListener('keydown', (ev) => {
      if (menu.classList.contains('hidden')) {
        if (ev.key === 'Tab' && inp.value.startsWith('/mnt/data')) { update(); }
        return;
      }
      if (ev.key === 'Escape') {
        ev.preventDefault();
        closeMenu();
        return;
      }
      if (ev.key === 'ArrowDown' && items.length) {
        ev.preventDefault();
        activeIdx = (activeIdx + 1) % Math.min(items.length, 40);
        userMoved = true;
        renderMenu();
        return;
      }
      if (ev.key === 'ArrowUp' && items.length) {
        ev.preventDefault();
        const lim = Math.min(items.length, 40);
        activeIdx = (activeIdx - 1 + lim) % lim;
        userMoved = true;
        renderMenu();
        return;
      }
      if (ev.key === 'Tab' && items.length) {
        ev.preventDefault();
        const lcp = longestCommonPrefix(items);
        if (items.length === 1 || userMoved || lcp.length <= curPrefix.length) {
          const chosen = items[activeIdx >= 0 ? activeIdx : 0];
          const target = chosen === 'mnt/data' ? '/mnt/data/' : (curBaseFull + chosen + '/');
          applyPath(target);
        } else {
          applyPath(curBaseFull + lcp);
        }
        return;
      }
      if (ev.key === 'Enter' && userMoved && activeIdx >= 0 && items[activeIdx]) {
        ev.preventDefault();
        const chosen = items[activeIdx];
        applyPath(chosen === 'mnt/data' ? '/mnt/data/' : (curBaseFull + chosen + '/'));
      }
    });
  }

  attachPathAutocomplete($('debrid-add-dest'));
  attachPathAutocomplete($('debrid-dl-dir'));
  attachPathAutocomplete($('debrid-dest-inp'));
  attachPathAutocomplete($('fm-mv-inp'));
  attachPathAutocomplete($('sync-fld-path'));

  /* ---- Audiobooks Player (/mnt/data/Audiobooks) ---- */
  const abAudio = $('ab-audio');
  let abBooks = [];
  let abState = { last_book: '', repeat_one: false, rate: 1.0, books: {} };
  let abCurBook = '';
  let abCurBookObj = null;
  let abQueue = [];
  let abIdx = -1;
  let abDetailBook = '';
  let abDetailTracks = [];
  let abSeeking = false;
  let abPendingSeek = null;
  let abLastSaveTs = 0;
  let abRestoredOnce = false;
  let abSearchTimer = null;

  try {
    const savedVol = localStorage.getItem('korra_ab_vol');
    if (savedVol !== null) {
      const v = Math.max(0, Math.min(100, parseInt(savedVol, 10) || 90));
      $('ab-vol').value = String(v);
      abAudio.volume = v / 100;
    } else {
      abAudio.volume = 0.9;
    }
    const cachedSt = localStorage.getItem('korra_ab_state');
    if (cachedSt) {
      const parsed = JSON.parse(cachedSt);
      if (parsed && typeof parsed === 'object') {
        abState = Object.assign({ last_book: '', repeat_one: false, rate: 1.0, books: {} }, parsed);
      }
    }
  } catch (_) {}

  function fmtAbDur(sec) {
    sec = Math.max(0, Math.floor(sec || 0));
    const h = Math.floor(sec / 3600);
    const m = Math.floor((sec % 3600) / 60);
    const s = sec % 60;
    if (h > 0) return `${h}:${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
    return `${m}:${String(s).padStart(2, '0')}`;
  }

  function updateAbRepeatUi() {
    const btn = $('btn-ab-repeat-one');
    if (!btn) return;
    btn.classList.toggle('active-toggle', !!abState.repeat_one);
    btn.title = abState.repeat_one
      ? tr('Repeat current track: ON', 'Повтор текущего трека: ВКЛ')
      : tr('Repeat current track: OFF', 'Повтор текущего трека: ВЫКЛ');
  }

  function applyAbRateUi() {
    const r = Number(abState.rate) || 1.0;
    abAudio.playbackRate = r;
    const sel = $('ab-rate');
    if (!sel) return;
    let matched = false;
    for (const opt of sel.options) {
      if (Math.abs(parseFloat(opt.value) - r) < 0.01) { sel.value = opt.value; matched = true; break; }
    }
    if (!matched) sel.value = '1';
  }

  function saveAbState(immediate, useKeepalive) {
    const now = Date.now();
    if (!immediate && now - abLastSaveTs < 5000) return;
    abLastSaveTs = now;

    const payload = {
      repeat_one: !!abState.repeat_one,
      rate: Number(abState.rate) || 1.0,
    };
    if (abCurBook && abIdx >= 0 && abQueue[abIdx]) {
      const cur = abQueue[abIdx];
      const pos = abPendingSeek !== null ? abPendingSeek : (isFinite(abAudio.currentTime) ? abAudio.currentTime : 0);
      const dur = isFinite(abAudio.duration) && abAudio.duration > 0 ? abAudio.duration : ((abState.books[abCurBook] && abState.books[abCurBook].dur) || 0);
      abState.last_book = abCurBook;
      abState.books[abCurBook] = {
        track: cur.rel,
        pos: Math.round(pos * 100) / 100,
        dur: Math.round(dur * 100) / 100,
        idx: abIdx,
        total: abQueue.length,
        updated: Math.floor(now / 1000),
      };
      payload.book = abCurBook;
      payload.track = cur.rel;
      payload.pos = abState.books[abCurBook].pos;
      payload.dur = abState.books[abCurBook].dur;
      payload.idx = abIdx;
      payload.total = abQueue.length;
    } else if (abState.last_book) {
      payload.last_book = abState.last_book;
    }

    try { localStorage.setItem('korra_ab_state', JSON.stringify(abState)); } catch (_) {}

    const bodyStr = JSON.stringify(payload);
    if (useKeepalive) {
      try {
        fetch('/api/audiobooks/state', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: bodyStr,
          keepalive: true,
        }).catch(() => {});
      } catch (_) {}
    } else {
      api('/api/audiobooks/state', { method: 'POST', body: bodyStr }).catch(() => {});
    }
  }

  function renderAbArt(bookName, hasCover) {
    const art = $('ab-art');
    art.textContent = '';
    if (bookName && hasCover) {
      const img = document.createElement('img');
      img.src = `/api/audiobooks/cover?book=${encodeURIComponent(bookName)}`;
      img.alt = '';
      img.onerror = () => renderAbArt('', false);
      art.appendChild(img);
    } else {
      art.innerHTML = '<svg viewBox="0 0 24 24" class="music-art-svg"><path d="M4 13a8 8 0 0 1 16 0v5a2 2 0 0 1-2 2h-1a1 1 0 0 1-1-1v-4a1 1 0 0 1 1-1h1v-1a6 6 0 0 0-12 0v1h1a1 1 0 0 1 1 1v4a1 1 0 0 1-1 1H6a2 2 0 0 1-2-2v-5z" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linejoin="round"/></svg>';
    }
  }

  function renderAbNowPlaying() {
    const t = abIdx >= 0 ? abQueue[abIdx] : null;
    if (!t || !abCurBook) {
      $('ab-now-title').textContent = tr('Select an audiobook folder to play', 'Выберите папку аудиокниги для воспроизведения');
      $('ab-now-sub').textContent = '/mnt/data/Audiobooks';
      $('ab-now-fmt').classList.add('hidden');
      $('ab-now-pos').classList.add('hidden');
      renderAbArt('', false);
      return;
    }
    $('ab-now-title').textContent = abCurBook;
    const subParts = [];
    if (t.folder) subParts.push(t.folder);
    subParts.push(t.name);
    $('ab-now-sub').textContent = subParts.join(' / ');
    $('ab-now-fmt').textContent = (t.fmt || 'audio').toUpperCase();
    $('ab-now-fmt').classList.remove('hidden');
    $('ab-now-pos').textContent = `${abIdx + 1} / ${abQueue.length}`;
    $('ab-now-pos').classList.remove('hidden');
    renderAbArt(abCurBook, !!(abCurBookObj && abCurBookObj.has_cover));
    highlightAbDetailRows();
  }

  function highlightAbDetailRows() {
    const tbody = $('ab-tracks-body');
    if (!tbody) return;
    const curPath = (abCurBook && abIdx >= 0 && abQueue[abIdx]) ? abQueue[abIdx].path : '';
    tbody.querySelectorAll('tr').forEach((row) => {
      row.classList.toggle('music-row-active', !!curPath && row.dataset.abPath === curPath);
    });
  }

  function loadAbTrack(index, startPos, autoplay) {
    if (!abQueue.length) return;
    if (index < 0) index = 0;
    if (index >= abQueue.length) return;
    abIdx = index;
    const t = abQueue[abIdx];
    const seekSec = (typeof startPos === 'number' && isFinite(startPos) && startPos > 0) ? startPos : 0;
    abPendingSeek = seekSec > 0 ? seekSec : null;
    renderAbNowPlaying();

    const wantSrc = `/api/audiobooks/stream?path=${encodeURIComponent(t.path)}`;
    const prevDur = (abState.books[abCurBook] && abState.books[abCurBook].track === t.rel && abState.books[abCurBook].dur > 0)
      ? abState.books[abCurBook].dur : 0;
    $('ab-t-cur').textContent = fmtAbDur(seekSec);
    $('ab-t-dur').textContent = fmtAbDur(prevDur);
    $('ab-seek').value = prevDur > 0 ? String(Math.min(1000, Math.round((seekSec / prevDur) * 1000))) : '0';

    abAudio.src = wantSrc;
    abAudio.playbackRate = Number(abState.rate) || 1.0;
    if (autoplay) {
      abAudio.play().catch(() => {});
    } else if (msActiveKind === 'audiobooks') {
      msActivate('audiobooks', false);
    }
    saveAbState(true);
    if (autoplay || sbPlayerKind === 'audiobooks') {
      sbPlayerActivate('audiobooks', true);
      sbPlayerSave('audiobooks', true);
    }
    renderAbGrid();
  }

  async function selectAbBookAndPlay(bookName, fromStart, autoplay) {
    const r = await api(`/api/audiobooks/tracks?book=${encodeURIComponent(bookName)}`);
    if (!r || !r.ok || !r.tracks || !r.tracks.length) return;
    abCurBook = r.book;
    abCurBookObj = { name: r.book, has_cover: !!r.has_cover, is_dir: !!r.is_dir, tracks: r.tracks.length, size: r.total_size };
    abQueue = r.tracks;

    let startIdx = 0;
    let startPos = 0;
    const saved = !fromStart && abState.books && abState.books[r.book];
    if (saved) {
      const found = abQueue.findIndex((x) => x.rel === saved.track);
      if (found >= 0) {
        startIdx = found;
        startPos = Number(saved.pos) || 0;
      } else if (typeof saved.idx === 'number' && saved.idx >= 0 && saved.idx < abQueue.length) {
        startIdx = saved.idx;
        startPos = Number(saved.pos) || 0;
      }
    }
    loadAbTrack(startIdx, startPos, autoplay);
  }

  async function openAbDetail(bookName, opts) {
    const r = await api(`/api/audiobooks/tracks?book=${encodeURIComponent(bookName)}`);
    if (!r || !r.ok) {
      if (abDetailBook === bookName) {
        $('ab-detail').classList.add('hidden');
        abDetailBook = '';
        abDetailTracks = [];
      }
      return;
    }
    abDetailBook = r.book;
    abDetailTracks = r.tracks || [];
    if (!abDetailTracks.length) {
      $('ab-detail').classList.add('hidden');
      abDetailBook = '';
      return;
    }
    $('ab-detail').classList.remove('hidden');
    $('ab-det-title').textContent = r.book;
    $('ab-det-sub').textContent = `${abDetailTracks.length} ${tr('tracks', 'треков')} · ${fmtBytes(r.total_size || 0)}`;

    const cov = $('ab-det-cov');
    cov.textContent = '';
    if (r.has_cover) {
      const img = document.createElement('img');
      img.src = `/api/audiobooks/cover?book=${encodeURIComponent(r.book)}`;
      img.alt = '';
      cov.appendChild(img);
    } else {
      cov.innerHTML = '<span style="font-size:32px;opacity:.75">🎧</span>';
    }

    const saved = abState.books && abState.books[r.book];
    const savedIdx = saved ? abDetailTracks.findIndex((x) => x.rel === saved.track) : -1;
    if (saved && savedIdx >= 0) {
      $('ab-det-prog').textContent = `${tr('Saved position', 'Сохранённая позиция')}: #${savedIdx + 1}/${abDetailTracks.length} · ${fmtAbDur(saved.pos || 0)}`;
      $('btn-ab-play-resume').textContent = tr('▶ Resume', '▶ Продолжить');
      $('btn-ab-play-start').classList.remove('hidden');
    } else {
      $('ab-det-prog').textContent = '';
      $('btn-ab-play-resume').textContent = tr('▶ Play', '▶ Слушать');
      $('btn-ab-play-start').classList.add('hidden');
    }

    const tbody = $('ab-tracks-body');
    tbody.textContent = '';
    const frag = document.createDocumentFragment();
    abDetailTracks.forEach((t, i) => {
      const row = document.createElement('tr');
      row.dataset.abPath = t.path;
      const tdNum = document.createElement('td');
      tdNum.className = 'muted mono';
      tdNum.textContent = String(i + 1);

      const tdName = document.createElement('td');
      const titleEl = document.createElement('div');
      titleEl.textContent = t.name;
      titleEl.style.fontWeight = '500';
      tdName.appendChild(titleEl);
      if (t.folder) {
        const sub = document.createElement('span');
        sub.className = 'ab-sub-label mono';
        sub.textContent = t.folder;
        tdName.appendChild(sub);
      }

      const tdFmt = document.createElement('td');
      tdFmt.className = 'muted mono';
      tdFmt.textContent = (t.fmt || '').toUpperCase();

      const tdSz = document.createElement('td');
      tdSz.className = 'muted mono';
      tdSz.textContent = fmtBytes(t.size || 0);

      const tdAct = document.createElement('td');
      const actWrap = document.createElement('div');
      actWrap.className = 'actions';
      const btnP = document.createElement('button');
      btnP.type = 'button';
      btnP.className = 'btn sm ghost';
      btnP.textContent = '▶';
      btnP.title = tr('Play track', 'Воспроизвести трек');
      btnP.onclick = (ev) => {
        ev.stopPropagation();
        abCurBook = r.book;
        abCurBookObj = { name: r.book, has_cover: !!r.has_cover, is_dir: !!r.is_dir, tracks: abDetailTracks.length, size: r.total_size };
        abQueue = abDetailTracks.slice();
        loadAbTrack(i, 0, true);
      };
      const btnDel = document.createElement('button');
      btnDel.type = 'button';
      btnDel.className = 'btn sm ghost';
      btnDel.textContent = '×';
      btnDel.title = tr('Delete track', 'Удалить трек');
      btnDel.onclick = (ev) => {
        ev.stopPropagation();
        deleteAbTrack(r.book, t);
      };
      actWrap.append(btnP, btnDel);
      tdAct.appendChild(actWrap);

      row.style.cursor = 'pointer';
      row.onclick = () => {
        abCurBook = r.book;
        abCurBookObj = { name: r.book, has_cover: !!r.has_cover, is_dir: !!r.is_dir, tracks: abDetailTracks.length, size: r.total_size };
        abQueue = abDetailTracks.slice();
        loadAbTrack(i, 0, true);
      };

      row.append(tdNum, tdName, tdFmt, tdSz, tdAct);
      frag.appendChild(row);
    });
    tbody.appendChild(frag);
    highlightAbDetailRows();
    if (!opts || !opts.noScroll) {
      $('ab-detail').scrollIntoView({ behavior: 'smooth', block: 'nearest' });
    }
  }

  async function deleteAbTrack(bookName, trackObj) {
    const label = trackObj.folder ? `${trackObj.folder}/${trackObj.name}` : trackObj.name;
    const sz = trackObj.size ? ` (${fmtBytes(trackObj.size)})` : '';
    const msg = tr(
      `Are you sure you want to permanently delete track "${label}"${sz} from disk?`,
      `Вы точно хотите безвозвратно удалить трек "${label}"${sz} с диска?`
    );
    if (!confirm(msg)) return;
    const r = await api('/api/audiobooks/delete-track', {
      method: 'POST',
      body: JSON.stringify({ path: trackObj.path }),
    });
    if (!r || !r.ok) {
      alert(tr('Failed to delete track: ', 'Не удалось удалить трек: ') + ((r && r.error) || 'error'));
      return;
    }

    if (abState.books && abState.books[bookName] && abState.books[bookName].track === trackObj.rel) {
      delete abState.books[bookName];
      if (abState.last_book === bookName && !trackObj.path.includes('/')) abState.last_book = '';
    }

    if (abCurBook === bookName && abQueue.length) {
      const qIdx = abQueue.findIndex((x) => x.path === trackObj.path);
      if (qIdx >= 0) {
        const wasPlaying = !abAudio.paused;
        abQueue.splice(qIdx, 1);
        if (abCurBookObj) {
          abCurBookObj.tracks = abQueue.length;
          abCurBookObj.size = Math.max(0, (abCurBookObj.size || 0) - (trackObj.size || 0));
        }
        if (!abQueue.length) {
          abAudio.pause();
          abAudio.removeAttribute('src');
          abAudio.load();
          abCurBook = '';
          abCurBookObj = null;
          abIdx = -1;
          abPendingSeek = null;
          $('ab-t-cur').textContent = '0:00';
          $('ab-t-dur').textContent = '0:00';
          $('ab-seek').value = '0';
          renderAbNowPlaying();
        } else if (qIdx === abIdx) {
          loadAbTrack(Math.min(qIdx, abQueue.length - 1), 0, wasPlaying);
        } else {
          if (qIdx < abIdx) abIdx--;
          renderAbNowPlaying();
          saveAbState(true);
        }
      }
    }

    try { localStorage.setItem('korra_ab_state', JSON.stringify(abState)); } catch (_) {}
    const prevScrollY = window.scrollY;
    await loadAudiobooks();
    if (abDetailBook === bookName) {
      await openAbDetail(bookName, { noScroll: true });
      window.scrollTo(0, prevScrollY);
    }
  }

  async function deleteAudiobook(bookName, tracksCnt, sizeBytes) {
    const info = tracksCnt ? ` (${tracksCnt} ${tr('tracks', 'треков')}, ${fmtBytes(sizeBytes || 0)})` : '';
    const msg = tr(
      `Are you sure you want to permanently delete audiobook "${bookName}"${info} from disk?`,
      `Вы точно хотите безвозвратно удалить аудиокнигу "${bookName}"${info} с диска?`
    );
    if (!confirm(msg)) return;
    const r = await api('/api/audiobooks/delete', { method: 'POST', body: JSON.stringify({ book: bookName }) });
    if (!r || !r.ok) {
      alert(tr('Failed to delete audiobook: ', 'Не удалось удалить аудиокнигу: ') + ((r && r.error) || 'error'));
      return;
    }
    if (abCurBook === bookName) {
      abAudio.pause();
      abAudio.removeAttribute('src');
      abAudio.load();
      abCurBook = '';
      abCurBookObj = null;
      abQueue = [];
      abIdx = -1;
      abPendingSeek = null;
      $('ab-t-cur').textContent = '0:00';
      $('ab-t-dur').textContent = '0:00';
      $('ab-seek').value = '0';
      renderAbNowPlaying();
    }
    if (abDetailBook === bookName) {
      $('ab-detail').classList.add('hidden');
      abDetailBook = '';
      abDetailTracks = [];
    }
    if (abState.last_book === bookName) abState.last_book = '';
    if (abState.books && abState.books[bookName]) delete abState.books[bookName];
    try { localStorage.setItem('korra_ab_state', JSON.stringify(abState)); } catch (_) {}
    await loadAudiobooks();
  }

  function renderAbGrid() {
    const grid = $('ab-grid');
    if (!grid) return;
    grid.textContent = '';
    if (!abBooks.length) {
      const empty = document.createElement('div');
      empty.className = 'muted';
      empty.style.gridColumn = '1 / -1';
      empty.style.padding = '16px 4px';
      empty.textContent = tr(
        'No audiobooks found. Place audiobook folders into /mnt/data/Audiobooks/ (MP3, M4B, M4A, OGG, OPUS, FLAC, WAV).',
        'Аудиокниги не найдены. Добавьте папки с аудиокнигами в /mnt/data/Audiobooks/ (MP3, M4B, M4A, OGG, OPUS, FLAC, WAV).'
      );
      grid.appendChild(empty);
      return;
    }

    const frag = document.createDocumentFragment();
    for (const b of abBooks) {
      const card = document.createElement('div');
      card.className = 'music-card';
      if (abCurBook && abCurBook === b.name) card.style.borderColor = 'var(--accent)';

      const cov = document.createElement('div');
      cov.className = 'music-cov';
      if (b.has_cover) {
        const img = document.createElement('img');
        img.loading = 'lazy';
        img.src = `/api/audiobooks/cover?book=${encodeURIComponent(b.name)}`;
        img.alt = '';
        cov.appendChild(img);
      } else {
        const fb = document.createElement('div');
        fb.className = 'music-cov-fb';
        fb.textContent = b.name;
        cov.appendChild(fb);
      }

      const cntBadge = document.createElement('span');
      cntBadge.className = 'music-src-badge';
      cntBadge.textContent = `${b.tracks} ${tr('tr.', 'тр.')}`;
      cov.appendChild(cntBadge);

      if (abState.last_book && abState.last_book === b.name) {
        const lastBadge = document.createElement('span');
        lastBadge.className = 'ab-badge-last';
        lastBadge.textContent = tr('Last', 'Последняя');
        cov.appendChild(lastBadge);
      }

      const playBtn = document.createElement('button');
      playBtn.type = 'button';
      playBtn.className = 'music-card-play';
      playBtn.textContent = '▶';
      playBtn.title = tr('Play / Resume', 'Слушать / Продолжить');
      playBtn.onclick = (ev) => {
        ev.stopPropagation();
        selectAbBookAndPlay(b.name, false, true);
        openAbDetail(b.name);
      };
      cov.appendChild(playBtn);

      const info = document.createElement('div');
      info.className = 'music-card-info';
      const ttl = document.createElement('div');
      ttl.style.fontWeight = '600';
      ttl.style.fontSize = '13.5px';
      ttl.style.overflow = 'hidden';
      ttl.style.textOverflow = 'ellipsis';
      ttl.style.whiteSpace = 'nowrap';
      ttl.textContent = b.name;
      ttl.title = b.name;

      const meta = document.createElement('div');
      meta.className = 'muted';
      meta.style.fontSize = '12px';
      meta.style.overflow = 'hidden';
      meta.style.textOverflow = 'ellipsis';
      meta.style.whiteSpace = 'nowrap';
      const saved = abState.books && abState.books[b.name];
      if (saved && saved.total > 0) {
        const idxNum = Math.min(saved.total, (saved.idx || 0) + 1);
        meta.textContent = `#${idxNum}/${saved.total} · ${fmtAbDur(saved.pos || 0)}`;
      } else {
        meta.textContent = fmtBytes(b.size || 0);
      }

      const foot = document.createElement('div');
      foot.className = 'book-foot';
      const delBtn = document.createElement('button');
      delBtn.type = 'button';
      delBtn.className = 'btn ghost sm';
      delBtn.textContent = '×';
      delBtn.title = tr('Delete audiobook', 'Удалить аудиокнигу');
      delBtn.onclick = (ev) => {
        ev.stopPropagation();
        deleteAudiobook(b.name, b.tracks, b.size);
      };
      foot.append(meta, delBtn);
      info.append(ttl, foot);

      if (saved && saved.total > 0) {
        const pct = Math.min(100, Math.max(2, Math.round((((saved.idx || 0) + (saved.dur > 0 ? Math.min(1, (saved.pos || 0) / saved.dur) : 0)) / saved.total) * 100)));
        const bar = document.createElement('div');
        bar.className = 'ab-prog-bar';
        const fill = document.createElement('div');
        fill.className = 'ab-prog-fill';
        fill.style.width = `${pct}%`;
        bar.appendChild(fill);
        info.appendChild(bar);
      }

      card.append(cov, info);
      card.onclick = () => openAbDetail(b.name);
      frag.appendChild(card);
    }
    grid.appendChild(frag);
  }

  async function loadAudiobooks() {
    const q = ($('ab-search').value || '').trim();
    const [stRes, listRes] = await Promise.all([
      api('/api/audiobooks/state'),
      api(`/api/audiobooks/list${q ? '?q=' + encodeURIComponent(q) : ''}`),
    ]);
    if (stRes && stRes.ok) {
      abState = {
        last_book: stRes.last_book || '',
        repeat_one: !!stRes.repeat_one,
        rate: Number(stRes.rate) || 1.0,
        books: (stRes.books && typeof stRes.books === 'object') ? stRes.books : {},
      };
      try { localStorage.setItem('korra_ab_state', JSON.stringify(abState)); } catch (_) {}
      updateAbRepeatUi();
      applyAbRateUi();
    }
    if (listRes && listRes.ok) {
      abBooks = listRes.books || [];
      $('ab-pill-books').textContent = `${listRes.total_books || 0} ${tr('audiobooks', 'аудиокниг')}`;
      $('ab-pill-tracks').textContent = `${listRes.total_tracks || 0} ${tr('tracks', 'треков')}`;
      $('ab-pill-sz').textContent = fmtBytes(listRes.total_bytes || 0);
      if (listRes.dir) $('ab-pill-dir').textContent = listRes.dir;
      $('ab-msg').textContent = q ? `${abBooks.length} ${tr('found', 'найдено')}` : '';
      renderAbGrid();
    }

    /* Restore last played audiobook & exact position once on first visit */
    if (!abRestoredOnce && !abCurBook && abState.last_book) {
      abRestoredOnce = true;
      const exists = abBooks.some((b) => b.name === abState.last_book);
      if (exists) {
        await selectAbBookAndPlay(abState.last_book, false, false);
      }
    }
  }

  abAudio.addEventListener('loadedmetadata', () => {
    abAudio.playbackRate = Number(abState.rate) || 1.0;
    const dur = isFinite(abAudio.duration) && abAudio.duration > 0 ? abAudio.duration : 0;
    $('ab-t-dur').textContent = fmtAbDur(dur);
    if (abPendingSeek !== null) {
      const target = dur > 1 ? Math.min(abPendingSeek, dur - 0.5) : abPendingSeek;
      abPendingSeek = null;
      if (target > 0) {
        try { abAudio.currentTime = target; } catch (_) {}
      }
      $('ab-t-cur').textContent = fmtAbDur(abAudio.currentTime || target);
      if (dur > 0) $('ab-seek').value = String(Math.min(1000, Math.round(((abAudio.currentTime || target) / dur) * 1000)));
    }
    msSyncPos('audiobooks', true);
    sbPlayerRender();
  });
  abAudio.addEventListener('play', () => {
    sbPlayerActivate('audiobooks', false);
    if (!mAudio.paused) mAudio.pause();
    abAudio.playbackRate = Number(abState.rate) || 1.0;
    $('btn-ab-play').textContent = '⏸';
    $('ab-art').classList.add('playing');
    msActivate('audiobooks', true);
    sbPlayerRender();
    sbPlayerSave('audiobooks', true);
  });
  abAudio.addEventListener('pause', () => {
    $('btn-ab-play').textContent = '▶';
    $('ab-art').classList.remove('playing');
    if (abCurBook && abIdx >= 0) saveAbState(true);
    msOnPause('audiobooks');
    sbPlayerRender();
    sbPlayerSave('audiobooks', true);
  });
  abAudio.addEventListener('timeupdate', () => {
    if (abPendingSeek !== null) return;
    const dur = isFinite(abAudio.duration) && abAudio.duration > 0 ? abAudio.duration : 0;
    $('ab-t-cur').textContent = fmtAbDur(abAudio.currentTime);
    if (dur > 0) {
      $('ab-t-dur').textContent = fmtAbDur(dur);
      if (!abSeeking) $('ab-seek').value = String(Math.min(1000, Math.round((abAudio.currentTime / dur) * 1000)));
    }
    if (!abAudio.paused && abCurBook && abIdx >= 0) saveAbState(false);
    msSyncPos('audiobooks', false);
    sbPlayerRender();
    if (!abAudio.paused) sbPlayerSave('audiobooks', false);
  });
  abAudio.addEventListener('seeked', () => {
    if (abPendingSeek === null && abCurBook && abIdx >= 0) saveAbState(true);
    msSyncPos('audiobooks', true);
    sbPlayerRender();
    sbPlayerSave('audiobooks', true);
  });
  abAudio.addEventListener('ratechange', () => {
    msSyncPos('audiobooks', true);
  });
  abAudio.addEventListener('ended', () => {
    if (!abQueue.length || abIdx < 0) return;
    if (abState.repeat_one) {
      abPendingSeek = null;
      abAudio.currentTime = 0;
      abAudio.play().catch(() => {});
      saveAbState(true);
    } else if (abIdx + 1 < abQueue.length) {
      loadAbTrack(abIdx + 1, 0, true);
    } else {
      saveAbState(true);
    }
  });

  $('ab-seek').addEventListener('mousedown', () => { abSeeking = true; });
  $('ab-seek').addEventListener('touchstart', () => { abSeeking = true; }, { passive: true });
  const clearSeekFlags = () => { musicSeeking = false; abSeeking = false; };
  window.addEventListener('mouseup', clearSeekFlags);
  window.addEventListener('touchend', clearSeekFlags, { passive: true });
  window.addEventListener('touchcancel', clearSeekFlags, { passive: true });
  $('ab-seek').addEventListener('change', () => {
    abSeeking = false;
    const dur = isFinite(abAudio.duration) ? abAudio.duration : 0;
    if (dur > 0) {
      abPendingSeek = null;
      abAudio.currentTime = (parseInt($('ab-seek').value, 10) / 1000) * dur;
      saveAbState(true);
    }
  });
  $('ab-vol').oninput = () => {
    const v = parseInt($('ab-vol').value, 10);
    abAudio.volume = v / 100;
    localStorage.setItem('korra_ab_vol', String(v));
  };
  $('ab-rate').onchange = () => {
    const r = parseFloat($('ab-rate').value);
    if (r >= 0.5 && r <= 3.0) {
      abState.rate = r;
      abAudio.playbackRate = r;
      saveAbState(true);
    }
  };
  $('btn-ab-play').onclick = () => {
    if (!abAudio.src) {
      if (abQueue.length && abIdx >= 0) { loadAbTrack(abIdx, abPendingSeek || 0, true); return; }
      if (abState.last_book) { selectAbBookAndPlay(abState.last_book, false, true); return; }
      if (abBooks.length) { selectAbBookAndPlay(abBooks[0].name, false, true); return; }
      return;
    }
    if (abAudio.paused) abAudio.play().catch(() => {});
    else abAudio.pause();
  };
  $('btn-ab-prev').onclick = () => {
    if (!abQueue.length) return;
    if (abAudio.currentTime > 5 && abPendingSeek === null) {
      abAudio.currentTime = 0;
      saveAbState(true);
      return;
    }
    if (abIdx > 0) loadAbTrack(abIdx - 1, 0, !abAudio.paused);
  };
  $('btn-ab-next').onclick = () => {
    if (!abQueue.length) return;
    if (abIdx + 1 < abQueue.length) loadAbTrack(abIdx + 1, 0, !abAudio.paused);
  };

  /* ---- OS Media Session API (macOS Control Center / Linux MPRIS / Windows SMTC / Lock Screen) ---- */
  let msActiveKind = '';
  let msLastPosTs = 0;
  let msMetaToken = 0;
  const msArtCache = new Map();
  let msFallbackArt = {};

  function msMakeFallbackArt(kind) {
    if (msFallbackArt[kind]) return msFallbackArt[kind];
    try {
      const cv = document.createElement('canvas');
      cv.width = 256; cv.height = 256;
      const ctx = cv.getContext('2d');
      const g = ctx.createLinearGradient(0, 0, 256, 256);
      g.addColorStop(0, kind === 'audiobooks' ? '#1e3a5f' : '#1e293b');
      g.addColorStop(1, '#0f172a');
      ctx.fillStyle = g;
      ctx.fillRect(0, 0, 256, 256);
      ctx.fillStyle = '#3b82f6';
      ctx.font = 'bold 116px system-ui, -apple-system, sans-serif';
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillText(kind === 'audiobooks' ? '🎧' : '♪', 128, 122);
      ctx.fillStyle = '#94a3b8';
      ctx.font = '600 22px system-ui, -apple-system, sans-serif';
      ctx.fillText('KorraOS', 128, 218);
      msFallbackArt[kind] = cv.toDataURL('image/png');
      return msFallbackArt[kind];
    } catch (_) {
      return '';
    }
  }

  async function msFetchArtworkDataUrl(url) {
    if (!url) return '';
    if (msArtCache.has(url)) return msArtCache.get(url);
    try {
      const r = await fetch(url, { credentials: 'same-origin' });
      if (!r.ok) return '';
      const blob = await r.blob();
      let dataUrl = '';
      if (blob.size <= 262144 && /^image\/(jpeg|png|webp)$/.test(blob.type)) {
        dataUrl = await new Promise((resolve) => {
          const fr = new FileReader();
          fr.onload = () => resolve(typeof fr.result === 'string' ? fr.result : '');
          fr.onerror = () => resolve('');
          fr.readAsDataURL(blob);
        });
      } else {
        const objUrl = URL.createObjectURL(blob);
        try {
          const img = await new Promise((resolve, reject) => {
            const im = new Image();
            im.onload = () => resolve(im);
            im.onerror = reject;
            im.src = objUrl;
          });
          const maxD = 512;
          const sc = Math.min(1, maxD / Math.max(img.naturalWidth || 1, img.naturalHeight || 1));
          const cv = document.createElement('canvas');
          cv.width = Math.max(1, Math.round((img.naturalWidth || maxD) * sc));
          cv.height = Math.max(1, Math.round((img.naturalHeight || maxD) * sc));
          cv.getContext('2d').drawImage(img, 0, 0, cv.width, cv.height);
          dataUrl = cv.toDataURL('image/jpeg', 0.88);
        } finally {
          URL.revokeObjectURL(objUrl);
        }
      }
      if (dataUrl) {
        if (msArtCache.size >= 16) msArtCache.delete(msArtCache.keys().next().value);
        msArtCache.set(url, dataUrl);
      }
      return dataUrl;
    } catch (_) {
      return '';
    }
  }

  function msBuildPayload(kind) {
    if (kind === 'music') {
      const t = musicIdx >= 0 ? musicQueue[musicIdx] : null;
      if (!t) return null;
      return {
        title: t.title || (t.rel_path || '').split('/').pop() || 'Music',
        artist: t.artist || tr('Unknown Artist', 'Неизвестный'),
        album: t.album || t.folder || 'KorraOS Music',
        coverUrl: (t.has_cover && t.cover_id) ? `/api/music/cover?id=${encodeURIComponent(t.cover_id)}` : ''
      };
    }
    if (kind === 'audiobooks') {
      const t = abIdx >= 0 ? abQueue[abIdx] : null;
      if (!t || !abCurBook) return null;
      const trackLabel = [t.folder, t.name].filter(Boolean).join(' / ') || abCurBook;
      return {
        title: trackLabel,
        artist: abCurBook,
        album: `KorraOS · ${tr('Audiobooks', 'Аудиокниги')} (${abIdx + 1}/${abQueue.length})`,
        coverUrl: (abCurBookObj && abCurBookObj.has_cover) ? `/api/audiobooks/cover?book=${encodeURIComponent(abCurBook)}` : ''
      };
    }
    return null;
  }

  function msApplyMetadata(kind, payload, artSrc) {
    if (!('mediaSession' in navigator) || typeof MediaMetadata !== 'function') return;
    const artwork = [];
    if (artSrc) {
      const mime = artSrc.startsWith('data:image/png') ? 'image/png'
        : (artSrc.startsWith('data:image/webp') ? 'image/webp' : 'image/jpeg');
      artwork.push({ src: artSrc, sizes: '512x512', type: mime });
    }
    try {
      navigator.mediaSession.metadata = new MediaMetadata({
        title: payload.title,
        artist: payload.artist,
        album: payload.album,
        artwork
      });
    } catch (_) {}
  }

  function msSyncPos(kind, force) {
    if (!('mediaSession' in navigator) || typeof navigator.mediaSession.setPositionState !== 'function') return;
    if (msActiveKind !== kind) return;
    const now = Date.now();
    if (!force && now - msLastPosTs < 1000) return;
    msLastPosTs = now;
    const el = kind === 'music' ? mAudio : abAudio;
    const dur = isFinite(el.duration) && el.duration > 0 ? el.duration : 0;
    if (!dur) return;
    const pos = Math.max(0, Math.min(dur, isFinite(el.currentTime) ? el.currentTime : 0));
    const rate = isFinite(el.playbackRate) && el.playbackRate > 0 ? el.playbackRate : 1.0;
    try {
      navigator.mediaSession.setPositionState({ duration: dur, playbackRate: rate, position: pos });
    } catch (_) {}
  }

  function msActivate(kind, isPlaying) {
    if (!('mediaSession' in navigator)) return;
    msActiveKind = kind;
    const payload = msBuildPayload(kind);
    if (!payload) return;
    const tok = ++msMetaToken;
    const cached = payload.coverUrl ? msArtCache.get(payload.coverUrl) : '';
    const initArt = cached || msMakeFallbackArt(kind);
    msApplyMetadata(kind, payload, initArt);
    try { navigator.mediaSession.playbackState = isPlaying ? 'playing' : 'paused'; } catch (_) {}
    msSyncPos(kind, true);
    if (payload.coverUrl && !cached) {
      msFetchArtworkDataUrl(payload.coverUrl).then((dataUrl) => {
        if (dataUrl && tok === msMetaToken && msActiveKind === kind) {
          msApplyMetadata(kind, payload, dataUrl);
        }
      });
    }
  }

  function msOnPause(kind) {
    if (!('mediaSession' in navigator) || msActiveKind !== kind) return;
    try { navigator.mediaSession.playbackState = 'paused'; } catch (_) {}
    msSyncPos(kind, true);
  }

  if ('mediaSession' in navigator) {
    const msSetHandler = (act, fn) => {
      try { navigator.mediaSession.setActionHandler(act, fn); } catch (_) {}
    };
    const msActiveEl = () => (msActiveKind === 'audiobooks' ? abAudio : (msActiveKind === 'music' ? mAudio : null));
    msSetHandler('play', () => {
      if (msActiveKind === 'audiobooks') $('btn-ab-play').click();
      else if (msActiveKind === 'music') $('btn-music-play').click();
    });
    msSetHandler('pause', () => {
      const el = msActiveEl();
      if (el && !el.paused) el.pause();
    });
    msSetHandler('stop', () => {
      const el = msActiveEl();
      if (!el) return;
      el.pause();
      if (msActiveKind === 'music') el.currentTime = 0;
      msOnPause(msActiveKind);
    });
    msSetHandler('previoustrack', () => {
      if (msActiveKind === 'audiobooks') $('btn-ab-prev').click();
      else if (msActiveKind === 'music') $('btn-music-prev').click();
    });
    msSetHandler('nexttrack', () => {
      if (msActiveKind === 'audiobooks') $('btn-ab-next').click();
      else if (msActiveKind === 'music') $('btn-music-next').click();
    });
    msSetHandler('seekbackward', (details) => {
      const el = msActiveEl();
      if (!el) return;
      const off = (details && details.seekOffset) || (msActiveKind === 'audiobooks' ? 15 : 10);
      el.currentTime = Math.max(0, (el.currentTime || 0) - off);
      if (msActiveKind === 'audiobooks' && abCurBook && abIdx >= 0) saveAbState(true);
      msSyncPos(msActiveKind, true);
    });
    msSetHandler('seekforward', (details) => {
      const el = msActiveEl();
      if (!el) return;
      const off = (details && details.seekOffset) || (msActiveKind === 'audiobooks' ? 15 : 10);
      const dur = isFinite(el.duration) && el.duration > 0 ? el.duration : Infinity;
      el.currentTime = Math.min(dur, (el.currentTime || 0) + off);
      if (msActiveKind === 'audiobooks' && abCurBook && abIdx >= 0) saveAbState(true);
      msSyncPos(msActiveKind, true);
    });
    msSetHandler('seekto', (details) => {
      const el = msActiveEl();
      if (!el || !details || typeof details.seekTime !== 'number' || !isFinite(details.seekTime)) return;
      const dur = isFinite(el.duration) && el.duration > 0 ? el.duration : details.seekTime;
      if (msActiveKind === 'audiobooks') abPendingSeek = null;
      el.currentTime = Math.max(0, Math.min(dur, details.seekTime));
      if (msActiveKind === 'audiobooks' && abCurBook && abIdx >= 0) saveAbState(true);
      msSyncPos(msActiveKind, true);
    });
  }
  $('btn-ab-back15').onclick = () => {
    if (!abAudio.src) return;
    abPendingSeek = null;
    abAudio.currentTime = Math.max(0, (abAudio.currentTime || 0) - 15);
    saveAbState(true);
  };
  $('btn-ab-fwd30').onclick = () => {
    if (!abAudio.src) return;
    abPendingSeek = null;
    const dur = isFinite(abAudio.duration) ? abAudio.duration : (abAudio.currentTime + 30);
    abAudio.currentTime = Math.min(dur, (abAudio.currentTime || 0) + 30);
    saveAbState(true);
  };
  $('btn-ab-repeat-one').onclick = () => {
    abState.repeat_one = !abState.repeat_one;
    updateAbRepeatUi();
    saveAbState(true);
  };
  $('btn-ab-back').onclick = () => {
    $('ab-detail').classList.add('hidden');
    abDetailBook = '';
  };
  $('btn-ab-play-resume').onclick = () => {
    if (abDetailBook) selectAbBookAndPlay(abDetailBook, false, true);
  };
  $('btn-ab-play-start').onclick = () => {
    if (abDetailBook) selectAbBookAndPlay(abDetailBook, true, true);
  };
  $('btn-ab-det-del').onclick = () => {
    if (!abDetailBook) return;
    const b = abBooks.find((x) => x.name === abDetailBook);
    deleteAudiobook(abDetailBook, b ? b.tracks : abDetailTracks.length, b ? b.size : 0);
  };
  $('btn-ab-abs').onclick = () => {
    document.querySelector('#nav [data-tab="system"]').click();
    document.querySelector('#sys-subtabs [data-sys-tab="security"]').click();
    $('apw-scope').value = 'abs';
    $('apw-label').focus();
    $('apw-form').scrollIntoView({ block: 'center' });
  };
  $('btn-ab-refresh').onclick = () => loadAudiobooks();
  $('ab-search').oninput = () => {
    clearTimeout(abSearchTimer);
    abSearchTimer = setTimeout(() => loadAudiobooks(), 200);
  };
  /* ---- Persistent Sidebar Mini-Player (Music & Audiobooks) ---- */
  let sbPlayerKind = '';
  let sbSavedMedia = null;
  let sbLastSaveTs = 0;
  let sbArtSrcKey = '';

  function sbPlayerActivate(kind, show) {
    sbPlayerKind = kind;
    if (show) sbPlayerRender();
  }

  function sbPlayerSave(kind, force) {
    if (sbPlayerKind && sbPlayerKind !== kind) return;
    const now = Date.now();
    if (!force && now - sbLastSaveTs < 3000) return;
    sbLastSaveTs = now;
    let payload = null;
    if (kind === 'music' && musicIdx >= 0 && musicQueue[musicIdx]) {
      const t = musicQueue[musicIdx];
      const pos = musicPendingSeek !== null ? musicPendingSeek : (isFinite(mAudio.currentTime) ? mAudio.currentTime : 0);
      const dur = isFinite(mAudio.duration) && mAudio.duration > 0 ? mAudio.duration : (t.duration || 0);
      payload = {
        kind: 'music',
        updated: Math.floor(now / 1000),
        pos: Math.round(pos * 100) / 100,
        dur: Math.round(dur * 100) / 100,
        track: {
          id: t.id, title: t.title || '', artist: t.artist || '', album_artist: t.album_artist || '', album: t.album || '',
          folder: t.folder || '', folder_id: t.folder_id || '', rel_path: t.rel_path || '',
          fmt: t.fmt || '', sample_rate: t.sample_rate || 0, bitrate: t.bitrate || 0,
          duration: t.duration || 0, has_cover: !!t.has_cover, cover_id: t.cover_id || '',
          root: t.root === undefined ? -1 : t.root, root_name: t.root_name || ''
        }
      };
    } else if (kind === 'audiobooks' && abCurBook && abIdx >= 0 && abQueue[abIdx]) {
      const t = abQueue[abIdx];
      const pos = abPendingSeek !== null ? abPendingSeek : (isFinite(abAudio.currentTime) ? abAudio.currentTime : 0);
      const dur = isFinite(abAudio.duration) && abAudio.duration > 0 ? abAudio.duration : ((abState.books[abCurBook] && abState.books[abCurBook].dur) || 0);
      payload = {
        kind: 'audiobooks',
        updated: Math.floor(now / 1000),
        book: abCurBook,
        has_cover: !!(abCurBookObj && abCurBookObj.has_cover),
        track_rel: t.rel || '',
        track_name: t.name || '',
        track_folder: t.folder || '',
        idx: abIdx,
        total: abQueue.length,
        pos: Math.round(pos * 100) / 100,
        dur: Math.round(dur * 100) / 100
      };
    }
    if (!payload) return;
    sbSavedMedia = payload;
    try { localStorage.setItem('korra_last_media', JSON.stringify(payload)); } catch (_) {}
  }

  function sbPlayerGetView() {
    const k = sbPlayerKind || (sbSavedMedia && sbSavedMedia.kind) || '';
    if (k === 'music') {
      const t = (musicIdx >= 0 && musicQueue[musicIdx]) || (sbSavedMedia && sbSavedMedia.kind === 'music' ? sbSavedMedia.track : null);
      if (!t) return null;
      const loaded = !!(mAudio.src && musicIdx >= 0 && musicQueue[musicIdx] && musicQueue[musicIdx].id === t.id);
      const pos = loaded && musicPendingSeek === null ? (isFinite(mAudio.currentTime) ? mAudio.currentTime : 0)
        : (musicPendingSeek !== null ? musicPendingSeek : ((sbSavedMedia && sbSavedMedia.pos) || 0));
      const dur = loaded && isFinite(mAudio.duration) && mAudio.duration > 0 ? mAudio.duration
        : (t.duration || (sbSavedMedia && sbSavedMedia.dur) || 0);
      return {
        kind: 'music',
        playing: loaded && !mAudio.paused,
        label: tr('Music', 'Музыка'),
        title: t.title || (t.rel_path || '').split('/').pop() || 'Music',
        sub: t.artist || t.album || t.folder || tr('Unknown Artist', 'Неизвестный'),
        coverUrl: (t.has_cover && t.cover_id) ? `/api/music/cover?id=${encodeURIComponent(t.cover_id)}` : '',
        pos, dur
      };
    }
    if (k === 'audiobooks') {
      const hasLive = !!(abCurBook && abIdx >= 0 && abQueue[abIdx]);
      const book = hasLive ? abCurBook : (sbSavedMedia && sbSavedMedia.kind === 'audiobooks' ? sbSavedMedia.book : '');
      if (!book) return null;
      const t = hasLive ? abQueue[abIdx] : null;
      const hasCov = hasLive ? !!(abCurBookObj && abCurBookObj.has_cover) : !!(sbSavedMedia && sbSavedMedia.has_cover);
      const pos = hasLive && abPendingSeek === null ? (isFinite(abAudio.currentTime) ? abAudio.currentTime : 0)
        : (abPendingSeek !== null ? abPendingSeek : ((sbSavedMedia && sbSavedMedia.pos) || 0));
      const dur = hasLive && isFinite(abAudio.duration) && abAudio.duration > 0 ? abAudio.duration
        : ((sbSavedMedia && sbSavedMedia.dur) || (abState.books && abState.books[book] && abState.books[book].dur) || 0);
      const sub = t ? ([t.folder, t.name].filter(Boolean).join(' / ')) : ((sbSavedMedia && (sbSavedMedia.track_name || sbSavedMedia.track_rel)) || '');
      return {
        kind: 'audiobooks',
        playing: hasLive && !abAudio.paused,
        label: tr('Audiobooks', 'Аудиокниги'),
        title: book,
        sub: sub || '/mnt/data/Audiobooks',
        coverUrl: hasCov ? `/api/audiobooks/cover?book=${encodeURIComponent(book)}` : '',
        pos, dur
      };
    }
    return null;
  }

  function sbPlayerRender() {
    const box = $('sb-player');
    if (!box) return;
    const v = sbPlayerGetView();
    if (!v) { box.classList.add('hidden'); return; }
    box.classList.remove('hidden');
    box.classList.toggle('playing', v.playing);
    $('sb-pl-kind').textContent = v.label;
    $('sb-pl-title').textContent = v.title;
    $('sb-pl-title').title = v.title;
    $('sb-pl-sub').textContent = v.sub;
    $('sb-pl-sub').title = v.sub;
    $('sb-pl-play').textContent = v.playing ? '⏸' : '▶';
    $('sb-pl-time').textContent = `${fmtDur(v.pos)} / ${fmtDur(v.dur)}`;
    const pct = v.dur > 0 ? Math.max(0, Math.min(100, (v.pos / v.dur) * 100)) : 0;
    $('sb-pl-bar').style.width = `${pct.toFixed(1)}%`;

    const artKey = `${v.kind}|${v.coverUrl}`;
    if (artKey !== sbArtSrcKey) {
      sbArtSrcKey = artKey;
      const art = $('sb-pl-art');
      art.textContent = '';
      if (v.coverUrl) {
        const img = document.createElement('img');
        img.src = v.coverUrl;
        img.alt = '';
        img.onerror = () => { art.textContent = v.kind === 'audiobooks' ? '🎧' : '♪'; };
        art.appendChild(img);
      } else {
        art.textContent = v.kind === 'audiobooks' ? '🎧' : '♪';
      }
    }
  }

  async function sbPlayerRestore() {
    try {
      const raw = localStorage.getItem('korra_last_media');
      if (raw) {
        const parsed = JSON.parse(raw);
        if (parsed && (parsed.kind === 'music' || parsed.kind === 'audiobooks')) {
          sbSavedMedia = parsed;
          sbPlayerKind = parsed.kind;
          if (parsed.kind === 'music' && parsed.track && parsed.track.id && !mAudio.src) {
            musicQueue = [parsed.track];
            musicIdx = 0;
            musicFolderHydrated = false;
            musicPendingSeek = parsed.pos > 0 ? parsed.pos : null;
            renderNowPlaying(parsed.track);
            $('music-t-cur').textContent = fmtDur(parsed.pos || 0);
            $('music-t-dur').textContent = fmtDur(parsed.dur || parsed.track.duration || 0);
            const d0 = parsed.dur || parsed.track.duration || 0;
            if (d0 > 0) $('music-seek').value = String(Math.min(1000, Math.round(((parsed.pos || 0) / d0) * 1000)));
          }
          sbPlayerRender();
          return;
        }
      }
    } catch (_) {}

    /* Fallback on fresh browser/device: check server-side last played audiobook */
    try {
      const stRes = await api('/api/audiobooks/state');
      if (stRes && stRes.ok && stRes.last_book) {
        const b = (stRes.books && stRes.books[stRes.last_book]) || {};
        sbSavedMedia = {
          kind: 'audiobooks',
          updated: b.updated || 0,
          book: stRes.last_book,
          has_cover: true,
          track_rel: b.track || '',
          track_name: (b.track || '').split('/').pop() || '',
          idx: b.idx || 0,
          total: b.total || 0,
          pos: b.pos || 0,
          dur: b.dur || 0
        };
        sbPlayerKind = 'audiobooks';
        sbPlayerRender();
      }
    } catch (_) {}
  }

  $('sb-pl-open').onclick = () => {
    const k = sbPlayerKind || (sbSavedMedia && sbSavedMedia.kind) || 'music';
    const btn = document.querySelector(`#nav [data-tab="${k === 'audiobooks' ? 'audiobooks' : 'music'}"]`);
    if (btn) btn.click();
  };
  $('sb-pl-play').onclick = async () => {
    const k = sbPlayerKind || (sbSavedMedia && sbSavedMedia.kind) || '';
    if (k === 'music') {
      if (!mAudio.src && musicQueue.length) {
        playMusicAt(musicIdx >= 0 ? musicIdx : 0, musicPendingSeek || 0);
      } else {
        $('btn-music-play').click();
      }
    } else if (k === 'audiobooks') {
      if (!abAudio.src && sbSavedMedia && sbSavedMedia.book) {
        await selectAbBookAndPlay(sbSavedMedia.book, false, true);
      } else {
        $('btn-ab-play').click();
      }
    }
  };
  $('sb-pl-prev').onclick = async () => {
    const k = sbPlayerKind || (sbSavedMedia && sbSavedMedia.kind) || '';
    if (k === 'music') {
      if (musicQueue.length === 1 && musicQueue[0].folder_id && !musicFolderHydrated) {
        await hydrateMusicFolderQueue(musicQueue[0]);
      }
      $('btn-music-prev').click();
    } else if (k === 'audiobooks') {
      if (!abQueue.length && sbSavedMedia && sbSavedMedia.book) {
        await selectAbBookAndPlay(sbSavedMedia.book, false, false);
      }
      $('btn-ab-prev').click();
    }
  };
  $('sb-pl-next').onclick = async () => {
    const k = sbPlayerKind || (sbSavedMedia && sbSavedMedia.kind) || '';
    if (k === 'music') {
      if (musicQueue.length === 1 && musicQueue[0].folder_id && !musicFolderHydrated) {
        await hydrateMusicFolderQueue(musicQueue[0]);
      }
      $('btn-music-next').click();
    } else if (k === 'audiobooks') {
      if (!abQueue.length && sbSavedMedia && sbSavedMedia.book) {
        await selectAbBookAndPlay(sbSavedMedia.book, false, false);
      }
      $('btn-ab-next').click();
    }
  };
  window.addEventListener('pagehide', () => {
    if (sbPlayerKind) sbPlayerSave(sbPlayerKind, true);
  });
  $('sb-pl-prog').onclick = (ev) => {
    const rect = $('sb-pl-prog').getBoundingClientRect();
    const frac = Math.max(0, Math.min(1, (ev.clientX - rect.left) / Math.max(1, rect.width)));
    const k = sbPlayerKind || (sbSavedMedia && sbSavedMedia.kind) || '';
    if (k === 'music' && isFinite(mAudio.duration) && mAudio.duration > 0) {
      musicPendingSeek = null;
      mAudio.currentTime = frac * mAudio.duration;
      sbPlayerRender();
      sbPlayerSave('music', true);
    } else if (k === 'audiobooks' && isFinite(abAudio.duration) && abAudio.duration > 0) {
      abPendingSeek = null;
      abAudio.currentTime = frac * abAudio.duration;
      saveAbState(true);
      sbPlayerRender();
      sbPlayerSave('audiobooks', true);
    }
  };

  document.addEventListener('visibilitychange', () => {
    if (document.hidden) {
      if (abCurBook && abIdx >= 0) saveAbState(true, true);
      if (sbPlayerKind) sbPlayerSave(sbPlayerKind, true);
    }
  });
  window.addEventListener('pagehide', () => {
    if (abCurBook && abIdx >= 0) saveAbState(true, true);
    if (sbPlayerKind) sbPlayerSave(sbPlayerKind, true);
  });
  updateAbRepeatUi();
  applyAbRateUi();

  // ---- Offline Knowledge (OpenZIM, World PMTiles Maps, LastbookData, Pack Downloader) ----
  let knTab = 'wiki';
  let knPackCat = 'all';
  let knZims = [];
  let knCurZimId = '';
  let knMaps = [];
  let knCurMapId = '';
  let knPins = [];
  let knPacks = [];
  let knDlTimer = null;
  let knMapLibrePromise = null;
  let knPmtilesProto = null;
  let knMap = null;
  let knSavedView = null;
  let knMapDark = localStorage.getItem('korra_map_theme') !== 'light';
  let knPinMode = false;
  let knRulerMode = false;
  let knRulerPts = [];
  let knMapMarkers = [];
  let knRulerMarkers = [];
  let knZimSearchDeb = null;
  let knLbLoaded = false;

  const KN_WORLD_CITIES = [
    ['Tbilisi', 'Тбилиси', 44.8271, 41.7151, 11], ['Batumi', 'Батуми', 41.6367, 41.6168, 12],
    ['Kutaisi', 'Кутаиси', 42.7058, 42.2679, 12], ['Moscow', 'Москва', 37.6173, 55.7558, 10],
    ['Saint Petersburg', 'Санкт-Петербург', 30.3351, 59.9343, 10], ['Novosibirsk', 'Новосибирск', 82.9346, 55.0084, 10],
    ['Yekaterinburg', 'Екатеринбург', 60.6057, 56.8389, 10], ['Kazan', 'Казань', 49.1221, 55.7887, 11],
    ['Sochi', 'Сочи', 39.7257, 43.5855, 11], ['Vladivostok', 'Владивосток', 131.8855, 43.1155, 11],
    ['Yerevan', 'Ереван', 44.5152, 40.1872, 11], ['Baku', 'Баку', 49.8671, 40.4093, 11],
    ['Almaty', 'Алматы', 76.8897, 43.2389, 11], ['Astana', 'Астана', 71.4491, 51.1694, 11],
    ['Tashkent', 'Ташкент', 69.2401, 41.2995, 11], ['Bishkek', 'Бишкек', 74.5698, 42.8746, 11],
    ['Minsk', 'Минск', 27.5615, 53.9006, 11], ['Kyiv', 'Киев', 30.5234, 50.4501, 10],
    ['Istanbul', 'Стамбул', 28.9784, 41.0082, 10], ['Ankara', 'Анкара', 32.8597, 39.9334, 11],
    ['Antalya', 'Анталья', 30.7133, 36.8969, 11], ['Dubai', 'Дубай', 55.2708, 25.2048, 11],
    ['Tel Aviv', 'Тель-Авив', 34.7818, 32.0853, 11], ['Cairo', 'Каир', 31.2357, 30.0444, 10],
    ['London', 'Лондон', -0.1276, 51.5072, 10], ['Paris', 'Париж', 2.3522, 48.8566, 11],
    ['Berlin', 'Берлин', 13.4050, 52.5200, 11], ['Munich', 'Мюнхен', 11.5820, 48.1351, 11],
    ['Amsterdam', 'Амстердам', 4.9041, 52.3676, 11], ['Rome', 'Рим', 12.4964, 41.9028, 11],
    ['Milan', 'Милан', 9.1900, 45.4642, 11], ['Madrid', 'Мадрид', -3.7038, 40.4168, 11],
    ['Barcelona', 'Барселона', 2.1734, 41.3851, 11], ['Lisbon', 'Лиссабон', -9.1393, 38.7223, 11],
    ['Vienna', 'Вена', 16.3738, 48.2082, 11], ['Prague', 'Прага', 14.4378, 50.0755, 11],
    ['Warsaw', 'Варшава', 21.0122, 52.2297, 11], ['Budapest', 'Будапешт', 19.0402, 47.4979, 11],
    ['Belgrade', 'Белград', 20.4489, 44.7866, 11], ['Athens', 'Афины', 23.7275, 37.9838, 11],
    ['Zurich', 'Цюрих', 8.5417, 47.3769, 11], ['Stockholm', 'Стокгольм', 18.0686, 59.3293, 11],
    ['Helsinki', 'Хельсинки', 24.9384, 60.1699, 11], ['Oslo', 'Осло', 10.7522, 59.9139, 11],
    ['Reykjavik', 'Рейкьявик', -21.9426, 64.1466, 11], ['New York', 'Нью-Йорк', -74.0060, 40.7128, 10],
    ['Washington, D.C.', 'Вашингтон', -77.0364, 38.8951, 11],
    ['Los Angeles', 'Лос-Анджелес', -118.2437, 34.0522, 10], ['San Francisco', 'Сан-Франциско', -122.4194, 37.7749, 11],
    ['Chicago', 'Чикаго', -87.6298, 41.8781, 10], ['Miami', 'Майами', -80.1918, 25.7617, 11],
    ['Toronto', 'Торонто', -79.3832, 43.6532, 10], ['Vancouver', 'Ванкувер', -123.1207, 49.2827, 11],
    ['Mexico City', 'Мехико', -99.1332, 19.4326, 10], ['Sao Paulo', 'Сан-Паулу', -46.6333, -23.5505, 10],
    ['Buenos Aires', 'Буэнос-Айрес', -58.3816, -34.6037, 10], ['Tokyo', 'Токио', 139.6917, 35.6895, 10],
    ['Osaka', 'Осака', 135.5023, 34.6937, 11], ['Seoul', 'Сеул', 126.9780, 37.5665, 10],
    ['Beijing', 'Пекин', 116.4074, 39.9042, 10], ['Shanghai', 'Шанхай', 121.4737, 31.2304, 10],
    ['Hong Kong', 'Гонконг', 114.1694, 22.3193, 11], ['Taipei', 'Тайбэй', 121.5654, 25.0330, 11],
    ['Singapore', 'Сингапур', 103.8198, 1.3521, 11], ['Bangkok', 'Бангкок', 100.5018, 13.7563, 10],
    ['Bali (Denpasar)', 'Бали (Денпасар)', 115.2126, -8.6705, 10], ['Delhi', 'Дели', 77.2090, 28.6139, 10],
    ['Mumbai', 'Мумбаи', 72.8777, 19.0760, 10], ['Sydney', 'Сидней', 151.2093, -33.8688, 10],
    ['Melbourne', 'Мельбурн', 144.9631, -37.8136, 10], ['Auckland', 'Окленд', 174.7633, -36.8485, 11],
    ['Cape Town', 'Кейптаун', 18.4241, -33.9249, 11], ['Nairobi', 'Найроби', 36.8219, -1.2921, 11],
  ];

  function stopKnowledgeDlPoll() {
    if (knDlTimer) { clearInterval(knDlTimer); knDlTimer = null; }
  }

  function startKnowledgeDlPoll() {
    if (knDlTimer) return;
    knDlTimer = setInterval(() => {
      if (document.hidden || !$('tab-knowledge') || !$('tab-knowledge').classList.contains('active')) return;
      refreshKnowledgePacks(true);
    }, 2000);
  }

  function cleanupKnowledgeMedia() {
    const vid = $('kn-lb-video');
    if (vid && !vid.paused) vid.pause();
    if (knMap) {
      try {
        const c = knMap.getCenter();
        knSavedView = { center: [c.lng, c.lat], zoom: knMap.getZoom(), mapId: knCurMapId };
        knMapMarkers.forEach((m) => m.remove()); knMapMarkers = [];
        knRulerMarkers.forEach((m) => m.remove()); knRulerMarkers = [];
        knMap.remove();
      } catch (_) {}
      knMap = null;
    }
  }

  function switchKnowledgeTab(name) {
    knTab = name;
    document.querySelectorAll('#kn-subtabs .subtab').forEach((b) => b.classList.toggle('active', b.dataset.knTab === name));
    document.querySelectorAll('#tab-knowledge .subpanel').forEach((p) => p.classList.toggle('active', p.id === `kn-pane-${name}`));
    if (name === 'wiki') refreshKnowledgeZims();
    if (name === 'map') { refreshKnowledgeMaps(); }
    if (name === 'lastbook') refreshKnowledgeLastbook();
    if (name === 'packs') refreshKnowledgePacks(false);
  }
  document.querySelectorAll('#kn-subtabs .subtab').forEach((b) => {
    b.onclick = () => switchKnowledgeTab(b.dataset.knTab);
  });

  async function refreshKnowledgeStatus() {
    const d = await api('/api/knowledge/status');
    if (!d || !d.ok) return;
    if ($('kn-kdir')) $('kn-kdir').value = d.knowledge_dir || '';
    if ($('kn-ldir')) $('kn-ldir').value = d.lastbook_dir || '';
    if ($('kn-status-pill')) {
      $('kn-status-pill').textContent = `${d.zim_count || 0} ZIM · ${d.map_count || 0} ${tr('maps', 'карт')}${d.lastbook && d.lastbook.installed ? ' · Lastbook ✓' : ''}`;
    }
    if (d.download && (d.download.state === 'downloading' || d.download.state === 'extracting' || (d.queue && d.queue.length))) {
      renderKnowledgeDlCard(d.download, d.queue || [], !!d.queue_paused, d.history || []);
      if (d.download.state === 'downloading' || d.download.state === 'extracting') startKnowledgeDlPoll();
    }
  }

  function initKnowledgeTab() {
    refreshKnowledgeStatus();
    switchKnowledgeTab(knTab);
  }

  $('btn-kn-cfg-toggle').onclick = () => { $('kn-cfg-wrap').classList.toggle('hidden'); };
  $('kn-cfg-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const res = await api('/api/knowledge/config', {
      method: 'POST',
      body: JSON.stringify({
        knowledge_dir: $('kn-kdir').value.trim(),
        lastbook_dir: $('kn-ldir').value.trim(),
      })
    });
    $('kn-cfg-msg').textContent = res.ok ? tr('Saved.', 'Сохранено.') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
    if (res.ok) { knLbLoaded = false; initKnowledgeTab(); }
  };

  // ---- ZIM Wiki ----
  function openZimArticle(zimId, urlPath, titleHint) {
    knCurZimId = zimId;
    const z = knZims.find((x) => x.id === zimId);
    const enc = (urlPath || '').split('/').map((seg) => encodeURIComponent(seg)).join('/');
    $('kn-zim-reader').classList.remove('hidden');
    const zName = z ? z.title : 'ZIM';
    $('kn-zim-cur-title').textContent = (titleHint && titleHint !== zName) ? `${titleHint} — ${zName}` : zName;
    $('kn-zim-frame').src = `/zim/${zimId}/${enc}`;
    $('kn-zim-hits').classList.add('hidden');
    $('kn-zim-reader').scrollIntoView({ behavior: 'smooth', block: 'nearest' });
  }
  // Nautilus stores its catalogue as data in database.js. Never execute archive scripts.
  async function loadZimPdfList(doc, z) {
    const list = doc.getElementById('doc-list');
    const loader = doc.getElementById('loader');
    const input = doc.getElementById('search_text');
    if (!list || !loader || !input || !input.form) return;
    const root = `/zim/${z.id}/`;
    try {
      const res = await fetch(root + 'database.js', { redirect: 'error' });
      if (!res.ok) throw new Error('catalogue');
      const rows = (await res.text()).trim().split(/\r?\n/);
      if (rows.shift() !== 'var DATABASE = [' || rows.pop() !== '];' || !rows.length) throw new Error('format');
      const entries = rows.map((line) => {
        const [, title, desc, author, file] = line.match(/^\{'_id': '\d+', 'ti': '([^']*)', 'dsc': '([^']*)', 'aut': '([^']*)', 'fp': \['([^'\/\\]+\.pdf)'\]\},?$/i);
        const url = root + 'files/' + encodeURIComponent(file);
        const li = doc.createElement('li');
        const btn = doc.createElement('button');
        btn.type = 'button';
        btn.className = 'list-group-item list-group-item-action';
        btn.innerHTML = `<strong class="text-primary">${escHtml(title)}</strong><br>${escHtml(desc)}<br><small>${escHtml(author)} · PDF</small>`;
        btn.onclick = () => openBookReader({ id: url, title, author, fmt: 'pdf', customUrl: url, readonly: true });
        li.appendChild(btn);
        return li;
      });
      list.className = 'list-unstyled mt-3';
      list.replaceChildren(...entries);
      loader.remove();
      const search = () => {
        const q = input.value.trim().toLowerCase();
        for (const li of entries) li.hidden = !li.textContent.toLowerCase().includes(q);
        doc.querySelector('.no-result').style.display = entries.every(li => li.hidden) ? 'block' : 'none';
      };
      input.oninput = search;
      input.form.querySelector('button').onclick = (ev) => { ev.preventDefault(); search(); };
      input.onkeydown = (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); search(); } };
      const about = doc.querySelector('.about-btn');
      if (about) about.onclick = (ev) => { ev.preventDefault(); alert(z.description); };
      search();
    } catch (_) {
      loader.className = 'alert alert-warning';
      loader.textContent = tr('Could not read the PDF catalogue.', 'Не удалось прочитать каталог PDF.');
    }
  }

  $('kn-zim-frame').addEventListener('load', () => {
    try {
      const doc = $('kn-zim-frame').contentDocument;
      const docTitle = (doc?.title || '').trim();
      if (docTitle) {
        const z = knZims.find((x) => x.id === knCurZimId);
        if (z?.filename.startsWith('zimgit-post-disaster_') && doc.location.pathname === `/zim/${z.id}/home`) {
          loadZimPdfList(doc, z);
        }
        const zName = z ? z.title : '';
        $('kn-zim-cur-title').textContent = (zName && docTitle !== zName) ? `${docTitle} — ${zName}` : docTitle;
      }
    } catch (_) {}
  });

  async function refreshKnowledgeZims() {
    const d = await api('/api/knowledge/zim/list');
    if (!d || !d.ok) return;
    knZims = d.zims || [];
    const sel = $('kn-zim-sel');
    const prevVal = sel.value;
    sel.textContent = '';
    const optAll = document.createElement('option');
    optAll.value = '';
    optAll.textContent = tr(`All installed ZIMs (${knZims.length})`, `Все ZIM-архивы (${knZims.length})`);
    sel.appendChild(optAll);
    knZims.forEach((z) => {
      const o = document.createElement('option');
      o.value = z.id;
      o.textContent = `${z.title}${z.source === 'lastbook' ? ' [Lastbook]' : ''} (${fmtBytes(z.size)})`;
      sel.appendChild(o);
    });
    if (prevVal && knZims.some((z) => z.id === prevVal)) sel.value = prevVal;

    const grid = $('kn-zim-grid');
    grid.textContent = '';
    if (!knZims.length) {
      const empty = document.createElement('div');
      empty.className = 'card';
      empty.style.cssText = 'grid-column:1/-1;text-align:center;padding:28px 18px';
      empty.innerHTML = `<div style="font-size:30px;margin-bottom:8px">📚</div>` +
        `<div style="font-weight:700;font-size:15px;margin-bottom:6px">${tr('No Offline ZIM Encyclopedias Installed', 'Офлайн-энциклопедии (ZIM) ещё не установлены')}</div>` +
        `<p class="muted" style="max-width:520px;margin:0 auto 14px">${tr('Download Russian/English Wikipedia, MDWiki Medical, iFixit Repair or Post-Disaster manuals directly to your SSD, or place .zim files into /mnt/data/Knowledge/ZIM/.', 'Скачайте Русскую/Английскую Википедию, медицинскую энциклопедию MDWiki, руководства iFixit или Post-Disaster прямо на SSD, либо скопируйте .zim файлы в /mnt/data/Knowledge/ZIM/.')}</p>`;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'btn primary sm';
      btn.textContent = tr('Browse Offline Packs →', 'Открыть каталог паков →');
      btn.onclick = () => switchKnowledgeTab('packs');
      empty.appendChild(btn);
      grid.appendChild(empty);
      return;
    }

    knZims.forEach((z) => {
      const card = document.createElement('div');
      card.className = 'card kn-card';
      const top = document.createElement('div');
      top.className = 'kn-card-top';
      if (z.has_icon) {
        const img = document.createElement('img');
        img.className = 'kn-icon';
        img.src = `/api/knowledge/zim/icon?id=${z.id}`;
        img.alt = '';
        img.loading = 'lazy';
        top.appendChild(img);
      } else {
        const ic = document.createElement('div');
        ic.className = 'kn-icon';
        ic.textContent = '📖';
        top.appendChild(ic);
      }
      const txt = document.createElement('div');
      txt.style.minWidth = '0';
      const ttl = document.createElement('div');
      ttl.className = 'kn-title';
      ttl.textContent = z.title || z.filename;
      const desc = document.createElement('div');
      desc.className = 'kn-desc';
      desc.textContent = z.description || z.filename;
      txt.append(ttl, desc);
      top.appendChild(txt);

      const meta = document.createElement('div');
      meta.className = 'kn-meta';
      if (z.source === 'lastbook') { const p = document.createElement('span'); p.className = 'pill'; p.textContent = 'Lastbook'; meta.appendChild(p); }
      if (z.language) { const p = document.createElement('span'); p.className = 'pill'; p.textContent = z.language.toUpperCase(); meta.appendChild(p); }
      const pSz = document.createElement('span'); pSz.className = 'pill mono'; pSz.textContent = fmtBytes(z.size); meta.appendChild(pSz);
      const pArt = document.createElement('span'); pArt.textContent = `${Number(z.articles || 0).toLocaleString()} ${tr('entries', 'записей')}`; meta.appendChild(pArt);
      if (z.date) { const pDt = document.createElement('span'); pDt.textContent = z.date; meta.appendChild(pDt); }

      const acts = document.createElement('div');
      acts.className = 'actions';
      acts.style.cssText = 'margin:4px 0 0;justify-content:space-between';
      const leftA = document.createElement('div');
      leftA.style.cssText = 'display:flex;gap:6px';
      const bOpen = document.createElement('button');
      bOpen.type = 'button';
      bOpen.className = 'btn primary sm';
      bOpen.textContent = tr('Open', 'Открыть');
      bOpen.onclick = () => openZimArticle(z.id, z.main_url || '', z.title);
      const bRand = document.createElement('button');
      bRand.type = 'button';
      bRand.className = 'btn ghost sm';
      bRand.textContent = '🎲';
      bRand.title = tr('Random article', 'Случайная статья');
      bRand.onclick = () => openRandomZim(z.id);
      leftA.append(bOpen, bRand);

      const bDel = document.createElement('button');
      bDel.type = 'button';
      bDel.className = 'btn ghost sm';
      bDel.textContent = '✕';
      bDel.title = tr('Delete ZIM file', 'Удалить ZIM-файл');
      bDel.onclick = async () => {
        if (!confirm(tr(`Delete "${z.filename}" (${fmtBytes(z.size)}) from SSD?`, `Удалить «${z.filename}» (${fmtBytes(z.size)}) с диска?`))) return;
        const r = await api('/api/knowledge/delete', { method: 'POST', body: JSON.stringify({ kind: 'zim', id: z.id }) });
        if (r.ok) {
          if (knCurZimId === z.id) { $('kn-zim-reader').classList.add('hidden'); $('kn-zim-frame').src = 'about:blank'; }
          refreshKnowledgeZims();
          refreshKnowledgeStatus();
        }
      };
      acts.append(leftA, bDel);
      card.append(top, meta, acts);
      grid.appendChild(card);
    });
  }

  async function runZimSearch() {
    const q = $('kn-zim-q').value.trim();
    const box = $('kn-zim-hits');
    if (q.length < 2) { box.classList.add('hidden'); box.textContent = ''; return; }
    const zid = $('kn-zim-sel').value;
    const url = `/api/knowledge/zim/search?q=${encodeURIComponent(q)}&limit=25${zid ? '&id=' + encodeURIComponent(zid) : ''}`;
    const d = await api(url);
    box.textContent = '';
    if (!d || !d.ok || !d.hits || !d.hits.length) {
      const m = document.createElement('div');
      m.className = 'muted';
      m.style.padding = '6px';
      m.textContent = tr('No matching articles.', 'Статьи не найдены.');
      box.appendChild(m);
      box.classList.remove('hidden');
      return;
    }
    d.hits.forEach((h) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'kn-hit';
      const t = document.createElement('div');
      t.className = 'kn-hit-t';
      const sp = document.createElement('span');
      sp.textContent = h.title || h.url;
      t.appendChild(sp);
      if (h.zim_title) {
        const tag = document.createElement('span');
        tag.className = 'pill';
        tag.textContent = h.zim_title;
        t.appendChild(tag);
      }
      b.appendChild(t);
      b.onclick = () => openZimArticle(h.zim_id, h.url, h.title);
      box.appendChild(b);
    });
    box.classList.remove('hidden');
  }

  async function openRandomZim(zimId) {
    let id = zimId || $('kn-zim-sel').value;
    if (!id && knZims.length) {
      id = knZims[Math.floor(Math.random() * knZims.length)].id;
    }
    if (!id) return;
    const d = await api(`/api/knowledge/zim/random?id=${encodeURIComponent(id)}`);
    if (d && d.ok && d.url) openZimArticle(id, d.url, d.title);
  }

  $('kn-zim-q').oninput = () => { clearTimeout(knZimSearchDeb); knZimSearchDeb = setTimeout(runZimSearch, 180); };
  $('kn-zim-q').onkeydown = (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); runZimSearch(); } };
  $('kn-zim-sel').onchange = () => { if ($('kn-zim-q').value.trim().length >= 2) runZimSearch(); };
  $('btn-kn-zim-rand').onclick = () => openRandomZim('');
  $('btn-kn-zim-ref').onclick = () => { refreshKnowledgeZims(); refreshKnowledgeStatus(); };
  $('kn-zim-back').onclick = () => { try { $('kn-zim-frame').contentWindow.history.back(); } catch (_) {} };
  $('kn-zim-fwd').onclick = () => { try { $('kn-zim-frame').contentWindow.history.forward(); } catch (_) {} };
  $('kn-zim-home').onclick = () => {
    const z = knZims.find((x) => x.id === knCurZimId);
    if (z) openZimArticle(z.id, z.main_url || '', z.title);
  };
  $('kn-zim-rand2').onclick = () => openRandomZim(knCurZimId);
  $('kn-zim-fs').onclick = () => { $('kn-zim-reader').classList.toggle('fullscreen'); };
  $('kn-zim-close').onclick = () => {
    $('kn-zim-reader').classList.remove('fullscreen');
    $('kn-zim-reader').classList.add('hidden');
    $('kn-zim-frame').src = 'about:blank';
  };

  // ---- World Offline Map (MapLibre GL JS CSP + PMTiles) ----
  function loadScriptOnce(src) {
    return new Promise((resolve, reject) => {
      const s = document.createElement('script');
      s.src = src;
      s.onload = resolve;
      s.onerror = () => reject(new Error(`Failed to load ${src}`));
      document.head.appendChild(s);
    });
  }

  function ensureMapLibre() {
    if (window.maplibregl && window.pmtiles) return Promise.resolve();
    if (!knMapLibrePromise) {
      knMapLibrePromise = (async () => {
        if (!document.querySelector('link[href="/maplibre-gl.css"]')) {
          const lnk = document.createElement('link');
          lnk.rel = 'stylesheet';
lnk.href = '/maplibre-gl.css';
document.head.appendChild(lnk);
}
await loadScriptOnce('/maplibre-gl-csp.js');
if (window.maplibregl) window.maplibregl.setWorkerUrl('/maplibre-gl-csp-worker.js');
await loadScriptOnce('/pmtiles.min.js');
if (!knPmtilesProto && window.pmtiles && window.maplibregl) {
knPmtilesProto = new window.pmtiles.Protocol();
window.maplibregl.addProtocol('pmtiles', knPmtilesProto.tile);
}
})().catch((e) => { knMapLibrePromise = null; throw e; });
}
return knMapLibrePromise;
}

function buildOfflineMapStyle(mapInfo, dark) {
const pmUrl = `pmtiles://${location.origin}/api/knowledge/maps/pmtiles?id=${mapInfo.id}`;
const glyphsUrl = `${location.origin}/api/knowledge/maps/glyphs/{fontstack}/{range}.pbf`;
const labelExpr = lang === 'ru'
? ['coalesce', ['get', 'name:ru'], ['get', 'name'], ['get', 'name:en']]
: ['coalesce', ['get', 'name:en'], ['get', 'name'], ['get', 'name:ru']];

if (mapInfo.schema === 'raster' || mapInfo.tile_type !== 1) {
return {
version: 8,
glyphs: glyphsUrl,
sources: { base: { type: 'raster', url: pmUrl, tileSize: 256 } },
layers: [{ id: 'bg', type: 'background', paint: { 'background-color': dark ? '#0b1220' : '#dbeafe' } },
{ id: 'raster', type: 'raster', source: 'base' }]
};
}

const c = dark ? {
bg: '#0d1624', earth: '#151f2e', water: '#0c2340', park: '#162d26',
land: '#1a2433', bldg: '#212e42', bldgOut: '#2b3c54',
border: '#475569', minor: '#263449', major: '#3b4e6b', hwy: '#b45309', hwyCase: '#1e293b',
rail: '#475569', txt: '#e2e8f0', txtSub: '#94a3b8', halo: '#0b1220'
} : {
bg: '#cfe4f7', earth: '#f3f1ea', water: '#a8d1f0', park: '#d4e8c8',
land: '#e8e5dc', bldg: '#dcd8ce', bldgOut: '#c7c2b6',
border: '#94a3b8', minor: '#ffffff', major: '#fde68a', hwy: '#f59e0b', hwyCase: '#d97706',
rail: '#94a3b8', txt: '#1e293b', txtSub: '#475569', halo: '#ffffff'
};

if (mapInfo.schema === 'openmaptiles') {
return {
version: 8,
glyphs: glyphsUrl,
sources: { omt: { type: 'vector', url: pmUrl } },
layers: [
{ id: 'bg', type: 'background', paint: { 'background-color': c.earth } },
{ id: 'landcover', type: 'fill', source: 'omt', 'source-layer': 'landcover', paint: { 'fill-color': c.park, 'fill-opacity': 0.55 } },
{ id: 'park', type: 'fill', source: 'omt', 'source-layer': 'park', paint: { 'fill-color': c.park } },
{ id: 'water', type: 'fill', source: 'omt', 'source-layer': 'water', paint: { 'fill-color': c.water } },
{ id: 'waterway', type: 'line', source: 'omt', 'source-layer': 'waterway', paint: { 'line-color': c.water, 'line-width': 1.5 } },
{ id: 'building', type: 'fill', source: 'omt', 'source-layer': 'building', minzoom: 13, paint: { 'fill-color': c.bldg, 'fill-outline-color': c.bldgOut } },
{ id: 'roads-minor', type: 'line', source: 'omt', 'source-layer': 'transportation', filter: ['!in', 'class', 'motorway', 'trunk', 'primary', 'rail'], paint: { 'line-color': c.minor, 'line-width': ['interpolate', ['linear'], ['zoom'], 10, 0.5, 15, 3] } },
{ id: 'roads-major', type: 'line', source: 'omt', 'source-layer': 'transportation', filter: ['in', 'class', 'primary', 'secondary', 'trunk'], paint: { 'line-color': c.major, 'line-width': ['interpolate', ['linear'], ['zoom'], 6, 0.8, 14, 4] } },
{ id: 'roads-hwy', type: 'line', source: 'omt', 'source-layer': 'transportation', filter: ['==', 'class', 'motorway'], paint: { 'line-color': c.hwy, 'line-width': ['interpolate', ['linear'], ['zoom'], 5, 1, 14, 5] } },
{ id: 'boundary', type: 'line', source: 'omt', 'source-layer': 'boundary', filter: ['<=', 'admin_level', 4], paint: { 'line-color': c.border, 'line-width': 1.2, 'line-dasharray': [3, 2] } },
{ id: 'road-lbl', type: 'symbol', source: 'omt', 'source-layer': 'transportation_name', minzoom: 13, layout: { 'symbol-placement': 'line', 'text-field': labelExpr, 'text-font': ['Noto Sans Regular'], 'text-size': 11 }, paint: { 'text-color': c.txtSub, 'text-halo-color': c.halo, 'text-halo-width': 1.5 } },
{ id: 'place-lbl', type: 'symbol', source: 'omt', 'source-layer': 'place', layout: { 'text-field': labelExpr, 'text-font': ['Noto Sans Regular'], 'text-size': ['interpolate', ['linear'], ['zoom'], 2, 10, 8, 13, 13, 15] }, paint: { 'text-color': c.txt, 'text-halo-color': c.halo, 'text-halo-width': 1.8 } }
]
};
}

/* Protomaps v4 vector basemap schema (Full World Planet default) */
return {
version: 8,
glyphs: glyphsUrl,
sources: { protomaps: { type: 'vector', url: pmUrl } },
layers: [
{ id: 'bg', type: 'background', paint: { 'background-color': c.water } },
{ id: 'earth', type: 'fill', source: 'protomaps', 'source-layer': 'earth', paint: { 'fill-color': c.earth } },
{ id: 'landcover', type: 'fill', source: 'protomaps', 'source-layer': 'landcover', paint: { 'fill-color': c.park, 'fill-opacity': 0.45 } },
{ id: 'landuse', type: 'fill', source: 'protomaps', 'source-layer': 'landuse', paint: { 'fill-color': ['match', ['get', 'kind'], ['park', 'forest', 'nature_reserve', 'grass', 'wood', 'garden'], c.park, c.land], 'fill-opacity': 0.55 } },
{ id: 'water', type: 'fill', source: 'protomaps', 'source-layer': 'water', paint: { 'fill-color': c.water } },
{ id: 'water-line', type: 'line', source: 'protomaps', 'source-layer': 'water', filter: ['==', '$type', 'LineString'], paint: { 'line-color': c.water, 'line-width': ['interpolate', ['linear'], ['zoom'], 6, 0.7, 14, 3] } },
{ id: 'buildings', type: 'fill', source: 'protomaps', 'source-layer': 'buildings', minzoom: 13, paint: { 'fill-color': c.bldg, 'fill-outline-color': c.bldgOut } },
{ id: 'roads-minor', type: 'line', source: 'protomaps', 'source-layer': 'roads', filter: ['in', 'kind', 'minor_road', 'other', 'path'], minzoom: 11, paint: { 'line-color': c.minor, 'line-width': ['interpolate', ['linear'], ['zoom'], 11, 0.6, 15, 3.2] } },
{ id: 'roads-rail', type: 'line', source: 'protomaps', 'source-layer': 'roads', filter: ['==', 'kind', 'rail'], minzoom: 9, paint: { 'line-color': c.rail, 'line-width': 1, 'line-dasharray': [4, 3] } },
{ id: 'roads-major', type: 'line', source: 'protomaps', 'source-layer': 'roads', filter: ['==', 'kind', 'major_road'], paint: { 'line-color': c.major, 'line-width': ['interpolate', ['linear'], ['zoom'], 6, 0.7, 14, 4.2] } },
{ id: 'roads-hwy', type: 'line', source: 'protomaps', 'source-layer': 'roads', filter: ['==', 'kind', 'highway'], paint: { 'line-color': c.hwy, 'line-width': ['interpolate', ['linear'], ['zoom'], 4, 0.9, 14, 5.5] } },
{ id: 'boundaries', type: 'line', source: 'protomaps', 'source-layer': 'boundaries', paint: { 'line-color': c.border, 'line-width': ['interpolate', ['linear'], ['zoom'], 2, 0.8, 8, 1.5], 'line-dasharray': [3, 2] } },
{ id: 'roads-lbl', type: 'symbol', source: 'protomaps', 'source-layer': 'roads', minzoom: 13, layout: { 'symbol-placement': 'line', 'text-field': labelExpr, 'text-font': ['Noto Sans Regular'], 'text-size': 11, 'text-max-angle': 30 }, paint: { 'text-color': c.txtSub, 'text-halo-color': c.halo, 'text-halo-width': 1.5 } },
{ id: 'pois-lbl', type: 'symbol', source: 'protomaps', 'source-layer': 'pois', minzoom: 14, layout: { 'text-field': labelExpr, 'text-font': ['Noto Sans Regular'], 'text-size': 10.5, 'text-offset': [0, 0.8] }, paint: { 'text-color': c.txtSub, 'text-halo-color': c.halo, 'text-halo-width': 1.4 } },
{ id: 'places-lbl', type: 'symbol', source: 'protomaps', 'source-layer': 'places', layout: { 'text-field': labelExpr, 'text-font': ['Noto Sans Regular'], 'text-size': ['interpolate', ['linear'], ['zoom'],
4, ['match', ['get', 'kind'], 'country', 14, 'region', 12.5, 'locality', 10, 11],
10, ['match', ['get', 'kind'], 'country', 14, 'region', 12.5, 'locality', 14, 11]], 'text-max-width': 8 }, paint: { 'text-color': c.txt, 'text-halo-color': c.halo, 'text-halo-width': 1.8 } }
]
};
}

function haversineMeters(a, b) {
const R = 6371000;
const toRad = (d) => d * Math.PI / 180;
const dLat = toRad(b[1] - a[1]);
const dLon = toRad(b[0] - a[0]);
const s = Math.sin(dLat / 2) ** 2 + Math.cos(toRad(a[1])) * Math.cos(toRad(b[1])) * Math.sin(dLon / 2) ** 2;
return 2 * R * Math.asin(Math.min(1, Math.sqrt(s)));
}

function updateRulerOverlay() {
knRulerMarkers.forEach((m) => m.remove());
knRulerMarkers = [];
const hud = $('kn-map-ruler-hud');
if (!knMap || !knRulerMode) { hud.classList.add('hidden'); return; }
if (knMap.getSource('kn-ruler-src')) {
knMap.getSource('kn-ruler-src').setData({
type: 'Feature',
geometry: { type: 'LineString', coordinates: knRulerPts }
});
}
knRulerPts.forEach((pt) => {
const el = document.createElement('div');
el.style.cssText = 'width:10px;height:10px;border-radius:50%;background:#38bdf8;border:2px solid #0f172a';
knRulerMarkers.push(new window.maplibregl.Marker({ element: el }).setLngLat(pt).addTo(knMap));
});
let totalM = 0;
for (let i = 1; i < knRulerPts.length; i++) totalM += haversineMeters(knRulerPts[i - 1], knRulerPts[i]);
const distStr = totalM >= 1000 ? `${(totalM / 1000).toFixed(2)} km` : `${Math.round(totalM)} m`;
hud.textContent = '';
const sp = document.createElement('span');
sp.textContent = knRulerPts.length < 2
? tr('Click points on map to measure distance', 'Нажимайте точки на карте для измерения расстояния')
: `${tr('Distance', 'Расстояние')}: ${distStr} (${knRulerPts.length} pts)`;
const clr = document.createElement('button');
clr.type = 'button';
clr.className = 'btn ghost sm';
clr.style.padding = '2px 7px';
clr.textContent = tr('Clear', 'Сброс');
clr.onclick = () => { knRulerPts = []; updateRulerOverlay(); };
hud.append(sp, clr);
hud.classList.remove('hidden');
}

function addRulerLayerToMap() {
if (!knMap || knMap.getSource('kn-ruler-src')) return;
knMap.addSource('kn-ruler-src', {
type: 'geojson',
data: { type: 'Feature', geometry: { type: 'LineString', coordinates: knRulerPts } }
});
knMap.addLayer({
id: 'kn-ruler-line',
type: 'line',
source: 'kn-ruler-src',
paint: { 'line-color': '#38bdf8', 'line-width': 3, 'line-dasharray': [2, 1.5] }
});
}

function renderMapPins() {
$('kn-pins-cnt').textContent = String(knPins.length);
const list = $('kn-pins-list');
list.textContent = '';
if (!knPins.length) {
const m = document.createElement('div');
m.className = 'muted';
m.style.padding = '8px';
m.textContent = tr('No saved pins yet. Click 📌 Pin then tap the map.', 'Нет сохранённых меток. Нажмите 📌 Метка и кликните на карту.');
list.appendChild(m);
} else {
knPins.forEach((p) => {
const it = document.createElement('div');
it.className = 'kn-pin-item';
const info = document.createElement('div');
const nm = document.createElement('div');
nm.style.fontWeight = '600';
nm.style.fontSize = '13px';
nm.textContent = p.name || 'Pin';
const sub = document.createElement('div');
sub.className = 'muted mono';
sub.style.fontSize = '11px';
sub.textContent = `${Number(p.lat).toFixed(4)}, ${Number(p.lon).toFixed(4)}${p.note ? ' · ' + p.note : ''}`;
info.append(nm, sub);
info.onclick = () => { if (knMap) knMap.flyTo({ center: [p.lon, p.lat], zoom: Math.max(knMap.getZoom(), 12) }); };
const del = document.createElement('button');
del.type = 'button';
del.className = 'btn ghost sm';
del.textContent = '✕';
del.onclick = async (ev) => {
ev.stopPropagation();
knPins = knPins.filter((x) => x.id !== p.id);
await saveMapPins();
renderMapPins();
};
it.append(info, del);
list.appendChild(it);
});
}

knMapMarkers.forEach((m) => m.remove());
knMapMarkers = [];
if (!knMap || !window.maplibregl) return;
knPins.forEach((p) => {
const popup = new window.maplibregl.Popup({ offset: 20 }).setText(`${p.name}${p.note ? ' — ' + p.note : ''}`);
const mk = new window.maplibregl.Marker({ color: '#3b82f6' })
.setLngLat([p.lon, p.lat])
.setPopup(popup)
.addTo(knMap);
knMapMarkers.push(mk);
});
}

async function loadMapPins() {
const d = await api('/api/knowledge/maps/pins');
knPins = (d && d.ok && Array.isArray(d.pins)) ? d.pins : [];
renderMapPins();
}

async function saveMapPins() {
await api('/api/knowledge/maps/pins', {
method: 'POST',
body: JSON.stringify({ pins: knPins.slice(0, 200) })
});
}

async function mountOfflineMap(mapInfo) {
if (!mapInfo) return;
knCurMapId = mapInfo.id;
await ensureMapLibre();
const style = buildOfflineMapStyle(mapInfo, knMapDark);
$('btn-kn-map-theme').textContent = knMapDark ? '☀️' : '🌙';

if (knMap) {
knMap.setStyle(style);
knMap.once('styledata', () => { addRulerLayerToMap(); updateRulerOverlay(); });
knMap.resize();
return;
}

const useSaved = knSavedView && knSavedView.mapId === mapInfo.id;
const startCenter = useSaved ? knSavedView.center
: ((mapInfo.center && (mapInfo.center[0] !== 0 || mapInfo.center[1] !== 0)) ? mapInfo.center : [37.6173, 48.0]);
const startZoom = useSaved ? knSavedView.zoom
: Math.max(mapInfo.min_zoom || 1, Math.min(mapInfo.center_zoom || 3, 12));

knMap = new window.maplibregl.Map({
container: 'kn-map-canvas',
style,
center: startCenter,
zoom: startZoom,
minZoom: mapInfo.min_zoom || 0,
maxZoom: Math.max(mapInfo.max_zoom || 15, 16),
attributionControl: false,
});
knMap.addControl(new window.maplibregl.NavigationControl(), 'top-left');
knMap.addControl(new window.maplibregl.ScaleControl({ unit: 'metric' }), 'bottom-right');

const updateHud = () => {
const c = knMap.getCenter();
$('kn-map-hud').textContent = `${c.lat.toFixed(4)}, ${c.lng.toFixed(4)} · z${knMap.getZoom().toFixed(1)}`;
};
knMap.on('move', updateHud);
knMap.on('load', () => {
updateHud();
addRulerLayerToMap();
renderMapPins();
});
knMap.on('click', async (ev) => {
if (knRulerMode) {
knRulerPts.push([ev.lngLat.lng, ev.lngLat.lat]);
updateRulerOverlay();
return;
}
if (knPinMode) {
knPinMode = false;
$('btn-kn-map-pin').classList.remove('primary');
const name = prompt(tr('Pin name:', 'Название метки:'), tr('Waypoint', 'Точка'));
if (!name || !name.trim()) return;
const note = prompt(tr('Note (optional):', 'Заметка (необязательно):'), '') || '';
knPins.push({
id: `${Date.now().toString(36)}`,
name: name.trim().slice(0, 80),
note: note.trim().slice(0, 140),
lat: Number(ev.lngLat.lat.toFixed(6)),
lon: Number(ev.lngLat.lng.toFixed(6)),
});
await saveMapPins();
renderMapPins();
}
});
}

async function refreshKnowledgeMaps() {
const d = await api('/api/knowledge/maps/list');
if (!d || !d.ok) return;
knMaps = d.maps || [];
if (!knMaps.length) {
$('kn-map-empty').classList.remove('hidden');
$('kn-map-wrap').classList.add('hidden');
return;
}
$('kn-map-empty').classList.add('hidden');
$('kn-map-wrap').classList.remove('hidden');
const sel = $('kn-map-sel');
sel.textContent = '';
knMaps.forEach((m) => {
const o = document.createElement('option');
o.value = m.id;
o.textContent = `${m.name} (${fmtBytes(m.size)})`;
sel.appendChild(o);
});
const chosen = knMaps.find((m) => m.id === knCurMapId) || knMaps[0];
sel.value = chosen.id;
await loadMapPins();
await mountOfflineMap(chosen);
setTimeout(() => { if (knMap) knMap.resize(); }, 80);
}

$('kn-map-sel').onchange = () => {
const m = knMaps.find((x) => x.id === $('kn-map-sel').value);
if (m) mountOfflineMap(m);
};
$('btn-kn-map-theme').onclick = () => {
knMapDark = !knMapDark;
localStorage.setItem('korra_map_theme', knMapDark ? 'dark' : 'light');
const m = knMaps.find((x) => x.id === knCurMapId);
if (m) mountOfflineMap(m);
};
$('btn-kn-map-pin').onclick = () => {
knPinMode = !knPinMode;
if (knPinMode) { knRulerMode = false; $('btn-kn-map-ruler').classList.remove('primary'); updateRulerOverlay(); }
$('btn-kn-map-pin').classList.toggle('primary', knPinMode);
};
$('btn-kn-map-ruler').onclick = () => {
knRulerMode = !knRulerMode;
if (knRulerMode) { knPinMode = false; $('btn-kn-map-pin').classList.remove('primary'); knRulerPts = []; }
$('btn-kn-map-ruler').classList.toggle('primary', knRulerMode);
updateRulerOverlay();
};
$('btn-kn-map-pins-toggle').onclick = () => { $('kn-pins-drawer').classList.toggle('hidden'); };
$('btn-kn-pins-close').onclick = () => { $('kn-pins-drawer').classList.add('hidden'); };
$('btn-kn-map-fs').onclick = () => {
$('kn-map-wrap').classList.toggle('fullscreen');
setTimeout(() => { if (knMap) knMap.resize(); }, 60);
};
$('btn-kn-map-gps').onclick = () => {
if (!navigator.geolocation || !knMap) return;
navigator.geolocation.getCurrentPosition((pos) => {
knMap.flyTo({ center: [pos.coords.longitude, pos.coords.latitude], zoom: 13 });
}, () => {}, { enableHighAccuracy: true, timeout: 8000 });
};
$('btn-kn-open-packs-map').onclick = () => { knPackCat = 'maps'; switchKnowledgeTab('packs'); };
$('btn-kn-dl-world').onclick = async () => {
await startKnowledgePackDownload('protomaps-world');
switchKnowledgeTab('packs');
};

$('kn-map-q').oninput = () => {
const q = $('kn-map-q').value.trim().toLowerCase();
const ac = $('kn-map-ac');
ac.textContent = '';
if (!q) { ac.classList.add('hidden'); return; }
const hits = [];
knPins.forEach((p) => {
if ((p.name || '').toLowerCase().includes(q) || (p.note || '').toLowerCase().includes(q)) {
hits.push({ label: `★ ${p.name}`, sub: 'Pin', lon: p.lon, lat: p.lat, z: 13 });
}
});
KN_WORLD_CITIES.forEach(([en, ru, lon, lat, z]) => {
if (en.toLowerCase().includes(q) || ru.toLowerCase().includes(q)) {
hits.push({ label: lang === 'ru' ? `${ru} (${en})` : `${en} (${ru})`, sub: `${lat.toFixed(1)}, ${lon.toFixed(1)}`, lon, lat, z });
}
});
/* Also allow raw "lat, lon" jump */
const coord = q.match(/^(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)$/);
if (coord) {
const la = parseFloat(coord[1]), lo = parseFloat(coord[2]);
if (Math.abs(la) <= 90 && Math.abs(lo) <= 180) {
hits.unshift({ label: `📍 ${la.toFixed(4)}, ${lo.toFixed(4)}`, sub: 'GPS', lon: lo, lat: la, z: 12 });
}
}
if (!hits.length) { ac.classList.add('hidden'); return; }
hits.slice(0, 12).forEach((h) => {
const d = document.createElement('div');
d.className = 'kn-map-ac-item';
const s1 = document.createElement('span'); s1.textContent = h.label;
const s2 = document.createElement('span'); s2.className = 'muted mono'; s2.textContent = h.sub;
d.append(s1, s2);
d.onclick = () => {
ac.classList.add('hidden');
$('kn-map-q').value = '';
if (knMap) knMap.flyTo({ center: [h.lon, h.lat], zoom: h.z });
};
ac.appendChild(d);
});
ac.classList.remove('hidden');
};

// ---- Lastbook Survival Library ----
let lbNavList = [];
let lbNavIdx = -1;
let lbNavLoadMore = null;
let lbNavHasMore = null;
let lbExpectedPath = '';

function encodeRelPath(relPath) {
return String(relPath || '').split('/').map((s) => encodeURIComponent(s)).join('/');
}

function lbIsReaderExt(relPath) {
const ext = (String(relPath || '').split('.').pop() || '').toLowerCase();
return ['html', 'htm', 'png', 'jpg', 'jpeg', 'gif', 'webp', 'svg', 'txt', 'md', 'vtt', 'srt', 'csv', 'log'].includes(ext);
}

function lbUpdateNavButtons() {
const hasList = lbNavList.length > 0 && lbNavIdx >= 0;
const prevBtn = $('kn-lb-back');
const nextBtn = $('kn-lb-fwd');
prevBtn.classList.toggle('hidden', !hasList);
nextBtn.classList.toggle('hidden', !hasList);
if (!hasList) return;
let hasPrev = false;
for (let i = lbNavIdx - 1; i >= 0; i--) {
if (lbIsReaderExt(lbNavList[i].path)) { hasPrev = true; break; }
}
let hasNext = !!(lbNavHasMore && lbNavHasMore());
for (let i = lbNavIdx + 1; i < lbNavList.length; i++) {
if (lbIsReaderExt(lbNavList[i].path)) { hasNext = true; break; }
}
prevBtn.disabled = !hasPrev;
nextBtn.disabled = !hasNext;
prevBtn.title = tr('Previous article (←)', 'Предыдущая статья (←)');
nextBtn.title = tr('Next article (→)', 'Следующая статья (→)');
}

async function lbStepReader(delta) {
if (!lbNavList.length || lbNavIdx < 0) return;
let i = lbNavIdx + delta;
while (i >= 0 && i < lbNavList.length && !lbIsReaderExt(lbNavList[i].path)) i += delta;
if (i >= lbNavList.length && delta > 0 && typeof lbNavLoadMore === 'function' && (!lbNavHasMore || lbNavHasMore())) {
const prevLen = lbNavList.length;
await lbNavLoadMore();
i = prevLen;
while (i < lbNavList.length && !lbIsReaderExt(lbNavList[i].path)) i++;
}
if (i < 0 || i >= lbNavList.length) return;
const doc = lbNavList[i];
openLastbookFile(doc.path, doc.title, doc.collection || doc.category || 'Lastbook', doc.page || 1, {
list: lbNavList, index: i, loadMore: lbNavLoadMore, hasMore: lbNavHasMore
});
}

function closeLastbookReader() {
if (document.fullscreenElement === $('kn-lb-reader')) document.exitFullscreen().catch(() => {});
$('kn-lb-reader').classList.add('hidden');
lbExpectedPath = '';
try { $('kn-lb-frame').contentWindow.location.replace('about:blank'); } catch (_) { $('kn-lb-frame').src = 'about:blank'; }
$('kn-lb-pre').textContent = '';
$('kn-lb-pre').classList.add('hidden');
document.body.style.overflow = '';
}

async function openLastbookFile(relPath, title, collection, page, navCtx) {
const ext = (relPath.split('.').pop() || '').toLowerCase();
const apiUrl = `/api/knowledge/lastbook/file?path=${encodeURIComponent(relPath)}`;
const viewUrl = `/lastbook/${encodeRelPath(relPath)}`;
const dispTitle = title || relPath.split('/').pop();
const dispSubBase = collection || 'Lastbook';
if (navCtx && Array.isArray(navCtx.list)) {
lbNavList = navCtx.list;
lbNavIdx = typeof navCtx.index === 'number' ? navCtx.index : -1;
lbNavLoadMore = typeof navCtx.loadMore === 'function' ? navCtx.loadMore : null;
lbNavHasMore = typeof navCtx.hasMore === 'function' ? navCtx.hasMore : null;
} else {
lbNavList = [];
lbNavIdx = -1;
lbNavLoadMore = null;
lbNavHasMore = null;
}
const posStr = (lbNavList.length > 1 && lbNavIdx >= 0) ? ` · ${lbNavIdx + 1} / ${lbNavList.length}` : '';
const dispSub = `${dispSubBase}${posStr}`;

if (ext === 'pdf') {
openBookReader({
id: 'lastbook-pdf',
title: dispTitle,
author: dispSubBase,
fmt: 'pdf',
customUrl: apiUrl,
readonly: true,
progress: { page: Math.max(1, Number(page) || 1) }
});
} else if (['mp4', 'webm', 'mkv', 'm4v', 'mov'].includes(ext)) {
closeLastbookReader();
$('kn-lb-video-title').textContent = dispTitle;
$('kn-lb-video-err').classList.add('hidden');
$('kn-lb-video-err').textContent = '';
$('kn-lb-video').src = apiUrl;
$('kn-lb-video-wrap').classList.remove('hidden');
$('kn-lb-video-wrap').scrollIntoView({ behavior: 'smooth', block: 'nearest' });
$('kn-lb-video').play().catch(() => {});
} else if (['html', 'htm', 'png', 'jpg', 'jpeg', 'gif', 'webp', 'svg'].includes(ext)) {
$('kn-lb-video').pause();
$('kn-lb-video-wrap').classList.add('hidden');
$('kn-lb-cur-title').textContent = dispTitle;
$('kn-lb-cur-sub').textContent = dispSub;
$('kn-lb-dl').href = apiUrl;
$('kn-lb-pre').classList.add('hidden');
$('kn-lb-frame').classList.remove('hidden');
lbExpectedPath = viewUrl;
lbUpdateNavButtons();
$('kn-lb-reader').classList.remove('hidden');
document.body.style.overflow = 'hidden';
try {
$('kn-lb-frame').contentWindow.location.replace(viewUrl);
} catch (_) {
$('kn-lb-frame').src = viewUrl;
}
} else if (['txt', 'md', 'vtt', 'srt', 'csv', 'log'].includes(ext)) {
$('kn-lb-video').pause();
$('kn-lb-video-wrap').classList.add('hidden');
$('kn-lb-cur-title').textContent = dispTitle;
$('kn-lb-cur-sub').textContent = dispSub;
$('kn-lb-dl').href = apiUrl;
lbExpectedPath = '';
try { $('kn-lb-frame').contentWindow.location.replace('about:blank'); } catch (_) { $('kn-lb-frame').src = 'about:blank'; }
$('kn-lb-frame').classList.add('hidden');
lbUpdateNavButtons();
$('kn-lb-pre').textContent = tr('Loading…', 'Загрузка…');
$('kn-lb-pre').classList.remove('hidden');
$('kn-lb-reader').classList.remove('hidden');
document.body.style.overflow = 'hidden';
try {
const r = await fetch(apiUrl, { credentials: 'same-origin' });
$('kn-lb-pre').textContent = r.ok ? await r.text() : `${tr('Failed to load', 'Не удалось загрузить')} (${r.status})`;
} catch (e) {
$('kn-lb-pre').textContent = String(e && e.message ? e.message : e);
}
} else {
const a = document.createElement('a');
a.href = apiUrl;
a.download = relPath.split('/').pop() || 'document';
document.body.appendChild(a);
a.click();
a.remove();
}
}

$('kn-lb-video').addEventListener('error', () => {
if (!$('kn-lb-video').getAttribute('src')) return;
$('kn-lb-video-err').textContent = tr(
'Unable to load video (file may still be extracting from Lastbook archive or codec is unsupported).',
'Не удалось загрузить видео (возможно, файл ещё распаковывается из архива Lastbook или кодек не поддерживается).'
);
$('kn-lb-video-err').classList.remove('hidden');
});
$('btn-kn-lb-video-close').onclick = () => {
$('kn-lb-video').pause();
$('kn-lb-video').removeAttribute('src');
$('kn-lb-video-err').classList.add('hidden');
$('kn-lb-video-wrap').classList.add('hidden');
};
$('kn-lb-close').onclick = closeLastbookReader;
document.addEventListener('keydown', (e) => {
if ($('kn-lb-reader').classList.contains('hidden')) return;
if (e.target && (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA')) return;
if (e.key === 'Escape') closeLastbookReader();
else if (e.key === 'ArrowLeft') lbStepReader(-1);
else if (e.key === 'ArrowRight') lbStepReader(1);
});
$('kn-lb-back').onclick = () => lbStepReader(-1);
$('kn-lb-fwd').onclick = () => lbStepReader(1);
$('kn-lb-fs').onclick = () => {
const el = $('kn-lb-reader');
if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
else if (el.requestFullscreen) el.requestFullscreen().catch(() => {});
};
$('kn-lb-frame').addEventListener('load', () => {
try {
const frame = $('kn-lb-frame');
const doc = frame.contentDocument;
if (!doc || !frame.contentWindow) return;
const curPath = frame.contentWindow.location.pathname || '';
if (!curPath || curPath === 'blank' || curPath === '/blank' || frame.contentWindow.location.href === 'about:blank') return;

/* Make NCHFP pages with huge <aside class="section__aside"> immediately readable on the first screen */
if (doc.querySelector('.section__inner > .section__aside') && doc.querySelector('.section__content') && !doc.getElementById('korra-lb-fix')) {
const st = doc.createElement('style');
st.id = 'korra-lb-fix';
st.textContent =
'body{max-width:1280px!important;padding:16px 22px!important}' +
'.section__inner{display:flex;gap:28px;align-items:flex-start}' +
'.section__aside{width:270px;flex-shrink:0;max-height:78vh;overflow-y:auto;font-size:13.5px;line-height:1.45;padding:10px 12px;border-radius:8px;background:rgba(0,0,0,.04)}' +
'.section__aside ul{margin:0;padding-left:16px}' +
'.section__aside li{margin:4px 0}' +
'.section__content{flex:1;min-width:0}' +
'.hero__title{margin:8px 0 12px!important}' +
'@media(max-width:860px){.section__inner{flex-direction:column-reverse}.section__aside{width:100%;max-height:none}}';
(doc.head || doc.documentElement).appendChild(st);
}

/* If user navigated via an internal link inside the HTML, sync title, download link & list index */
if (lbExpectedPath && curPath !== lbExpectedPath) {
lbExpectedPath = curPath;
const rel = curPath.startsWith('/lastbook/') ? decodeURIComponent(curPath.slice(10)) : '';
if (rel) {
$('kn-lb-dl').href = `/api/knowledge/lastbook/file?path=${encodeURIComponent(rel)}`;
const foundIdx = lbNavList.findIndex((x) => x.path === rel);
if (foundIdx >= 0) {
lbNavIdx = foundIdx;
$('kn-lb-cur-title').textContent = lbNavList[foundIdx].title || rel;
const base = lbNavList[foundIdx].collection || lbNavList[foundIdx].category || 'Lastbook';
$('kn-lb-cur-sub').textContent = `${base} · ${lbNavIdx + 1} / ${lbNavList.length}`;
lbUpdateNavButtons();
return;
}
}
const h2 = doc.querySelector('.section__content-title, main h1, article h1, h2, h1');
const best = (h2 && h2.textContent && h2.textContent.trim()) || (doc.title && doc.title.trim()) || '';
if (best) $('kn-lb-cur-title').textContent = best;
}
} catch (_) {}
});

function appendHighlightedSnippet(parent, text) {
const parts = String(text || '').split(/(\[[^\]]+\])/g);
parts.forEach((p) => {
if (p.startsWith('[') && p.endsWith(']') && p.length > 2) {
const m = document.createElement('mark');
m.textContent = p.slice(1, -1);
parent.appendChild(m);
} else {
parent.appendChild(document.createTextNode(p));
}
});
}

async function runLastbookSearch() {
const q = $('kn-lb-q').value.trim();
const box = $('kn-lb-hits');
box.textContent = '';
if (q.length < 2) { box.classList.add('hidden'); return; }
const d = await api(`/api/knowledge/lastbook/search?q=${encodeURIComponent(q)}&limit=30`);
if (!d || !d.ok || !d.hits || !d.hits.length) {
const m = document.createElement('div');
m.className = 'muted';
m.style.padding = '6px';
m.textContent = tr('No matches in Lastbook FTS5 index.', 'Ничего не найдено в индексе Lastbook FTS5.');
box.appendChild(m);
box.classList.remove('hidden');
return;
}
d.hits.forEach((h, hIdx) => {
const btn = document.createElement('button');
btn.type = 'button';
btn.className = 'kn-hit';
const head = document.createElement('div');
head.className = 'kn-hit-t';
const t = document.createElement('span');
t.textContent = h.title || h.path;
const meta = document.createElement('span');
meta.className = 'pill mono';
meta.textContent = `${h.category || h.collection || 'doc'}${h.page > 0 ? ' · p.' + h.page : ''}`;
head.append(t, meta);
const sn = document.createElement('div');
sn.className = 'kn-hit-s';
appendHighlightedSnippet(sn, h.snippet || h.path);
btn.append(head, sn);
btn.onclick = () => openLastbookFile(h.path, h.title, h.collection, h.page, { list: d.hits, index: hIdx });
box.appendChild(btn);
});
box.classList.remove('hidden');
}

$('btn-kn-lb-search').onclick = runLastbookSearch;
$('kn-lb-q').onkeydown = (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); runLastbookSearch(); } };

async function refreshKnowledgeLastbook() {
const st = await api('/api/knowledge/lastbook/status');
const badge = $('kn-lb-badge');
const grid = $('kn-lb-topics');
const det = $('kn-lb-topic-detail');
det.classList.add('hidden');
grid.textContent = '';

if (!st || !st.ok || !st.installed) {
badge.textContent = tr('Not Installed', 'Не установлен');
badge.className = 'pill';
const empty = document.createElement('div');
empty.className = 'card';
empty.style.cssText = 'grid-column:1/-1;text-align:center;padding:26px 18px';
empty.innerHTML = `<div style="font-size:30px;margin-bottom:8px">🧭</div>` +
`<div style="font-weight:700;font-size:15px;margin-bottom:6px">${tr('LastbookData Pack Not Found', 'Пак LastbookData не найден')}</div>` +
`<p class="muted" style="max-width:540px;margin:0 auto 14px">${tr('Download Lastbook All (Complete Library, 388 GB) in Packs & Downloads — KorraOS automatically unzips it and indexes search.sqlite with native SQLite FTS5.', 'Скачайте Lastbook All (Complete Library, 388 GB) во вкладке «Паки и загрузки» — KorraOS автоматически распакует архив и подключит полнотекстовый поиск SQLite FTS5.')}</p>`;
const b = document.createElement('button');
b.type = 'button';
b.className = 'btn primary sm';
b.textContent = tr('Open Lastbook Packs →', 'Открыть паки Lastbook →');
b.onclick = () => { knPackCat = 'lastbook'; switchKnowledgeTab('packs'); };
empty.appendChild(b);
grid.appendChild(empty);
return;
}

const itemSuffix = st.catalog_items ? ` · ${st.catalog_items.toLocaleString()} ${tr('items', 'матер.')}` : '';
badge.textContent = st.has_search_db
? `${tr('FTS5 Ready', 'FTS5 готов')} · ${st.topic_count || 0} ${tr('topics', 'тем')}${itemSuffix}`
: `${tr('Installed', 'Установлен')} · ${st.topic_count || 0} ${tr('topics', 'тем')}${itemSuffix}`;
badge.className = 'pill kn-badge-ok';

const td = await api('/api/knowledge/lastbook/topics');
const topics = (td && td.ok && Array.isArray(td.topics)) ? td.topics : [];

async function openLastbookCatalogCategory(tp) {
let curKind = '';
let curQ = '';
let curOffset = 0;
let curTotal = 0;
const pageLim = 50;

det.textContent = '';
const h = document.createElement('div');
h.style.cssText = 'display:flex;justify-content:space-between;align-items:center;gap:8px;margin-bottom:10px;flex-wrap:wrap';
const hLeft = document.createElement('div');
hLeft.style.cssText = 'display:flex;align-items:center;gap:8px;flex-wrap:wrap';
const ht = document.createElement('strong');
ht.textContent = tp.title || tp.category;
const hCnt = document.createElement('span');
hCnt.className = 'pill mono';
hCnt.textContent = `${tp.count || 0}`;
hLeft.append(ht, hCnt);
const hc = document.createElement('button');
hc.type = 'button'; hc.className = 'btn ghost sm'; hc.textContent = '✕';
hc.onclick = () => det.classList.add('hidden');
h.append(hLeft, hc);
det.appendChild(h);

const bar = document.createElement('div');
bar.style.cssText = 'display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-bottom:10px';
const kinds = [
['', tr('All', 'Все'), tp.count || 0],
['pdf', 'PDF', tp.pdf_count || 0],
['html', 'HTML', tp.html_count || 0],
['video', tr('Video', 'Видео'), tp.video_count || 0]
];
const kindBtns = [];
kinds.forEach(([kv, kl, kc]) => {
if (kv && !kc) return;
const b = document.createElement('button');
b.type = 'button';
b.className = kv === '' ? 'btn sm primary' : 'btn sm ghost';
b.textContent = `${kl} (${kc})`;
b.onclick = () => {
curKind = kv;
kindBtns.forEach(([bk, btn]) => {
btn.classList.toggle('primary', bk === curKind);
btn.classList.toggle('ghost', bk !== curKind);
});
loadCatItems(true);
};
kindBtns.push([kv, b]);
bar.appendChild(b);
});
const qWrap = document.createElement('label');
qWrap.className = 'field';
qWrap.style.cssText = 'flex:1;min-width:180px;margin:0';
const qIn = document.createElement('input');
qIn.type = 'search';
qIn.placeholder = tr('Filter inside topic…', 'Фильтр внутри темы…');
let qTimer = null;
qIn.oninput = () => {
clearTimeout(qTimer);
qTimer = setTimeout(() => { curQ = qIn.value.trim(); loadCatItems(true); }, 220);
};
qWrap.appendChild(qIn);
bar.appendChild(qWrap);
det.appendChild(bar);

const listWrap = document.createElement('div');
listWrap.className = 'kn-hits';
det.appendChild(listWrap);

const moreWrap = document.createElement('div');
moreWrap.className = 'hidden';
moreWrap.style.cssText = 'text-align:center;margin-top:10px';
const moreBtn = document.createElement('button');
moreBtn.type = 'button';
moreBtn.className = 'btn sm';
moreBtn.textContent = tr('Load more', 'Загрузить ещё');
moreBtn.onclick = () => loadCatItems(false);
moreWrap.appendChild(moreBtn);
det.appendChild(moreWrap);

let catDocs = [];
async function loadCatItems(reset) {
if (reset) { curOffset = 0; catDocs = []; listWrap.textContent = ''; }
const p = new URLSearchParams({ category: tp.category, offset: String(curOffset), limit: String(pageLim) });
if (curKind) p.set('kind', curKind);
if (curQ) p.set('q', curQ);
const res = await api(`/api/knowledge/lastbook/items?${p.toString()}`);
if (!res || !res.ok) return;
curTotal = res.total || 0;
hCnt.textContent = `${curTotal}`;
const items = res.items || [];
if (reset && !items.length) {
const em = document.createElement('div');
em.className = 'muted';
em.style.padding = '8px';
em.textContent = tr('No matching documents in this topic.', 'Нет подходящих материалов в этой теме.');
listWrap.appendChild(em);
}
items.forEach((doc) => {
const docIdx = catDocs.length;
catDocs.push(doc);
const b = document.createElement('button');
b.type = 'button';
b.className = 'kn-hit';
const head = document.createElement('div');
head.className = 'kn-hit-t';
const t = document.createElement('span');
t.textContent = doc.title || doc.path;
const badgeBits = [(doc.kind || 'doc').toUpperCase()];
if (doc.pages > 0) badgeBits.push(`${doc.pages} p.`);
if (doc.duration > 0) {
const m = Math.floor(doc.duration / 60), s = doc.duration % 60;
badgeBits.push(`${m}:${String(s).padStart(2, '0')}`);
}
if (doc.bytes > 0) badgeBits.push(fmtBytes(doc.bytes));
const meta = document.createElement('span');
meta.className = 'pill mono';
meta.textContent = badgeBits.join(' · ');
head.append(t, meta);
const sub = document.createElement('div');
sub.className = 'kn-hit-s';
sub.textContent = [doc.collection, doc.publisher].filter(Boolean).join(' — ') || doc.path;
b.append(head, sub);
b.onclick = () => openLastbookFile(doc.path, doc.title, doc.collection || tp.title, 1, {
list: catDocs,
index: docIdx,
hasMore: () => curOffset < curTotal,
loadMore: () => (curOffset < curTotal ? loadCatItems(false) : Promise.resolve())
});
listWrap.appendChild(b);
});
curOffset += items.length;
moreWrap.classList.toggle('hidden', curOffset >= curTotal);
}

det.classList.remove('hidden');
det.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
loadCatItems(true);
}

topics.forEach((tp) => {
const card = document.createElement('div');
card.className = 'card kn-card';
card.style.cursor = 'pointer';
const titleRow = document.createElement('div');
titleRow.style.cssText = 'display:flex;justify-content:space-between;align-items:flex-start;gap:10px';
const title = document.createElement('div');
title.className = 'kn-title';
title.style.minWidth = '0';
title.textContent = tp.title || tp.name || tp.id || 'Topic';
titleRow.appendChild(title);
if (tp.count > 0) {
const cnt = document.createElement('span');
cnt.className = 'pill mono';
cnt.textContent = String(tp.count);
titleRow.appendChild(cnt);
}
const desc = document.createElement('div');
desc.className = 'kn-desc';
desc.textContent = tp.summary || tp.subtitle || tp.description || '';
card.append(titleRow, desc);
card.onclick = () => {
if (tp.source === 'catalog') {
openLastbookCatalogCategory(tp);
return;
}
det.textContent = '';
const h = document.createElement('div');
h.style.cssText = 'display:flex;justify-content:space-between;align-items:center;gap:8px;margin-bottom:8px';
const ht = document.createElement('strong');
ht.textContent = tp.title || tp.name || 'Topic';
const hc = document.createElement('button');
hc.type = 'button'; hc.className = 'btn ghost sm'; hc.textContent = '✕';
hc.onclick = () => det.classList.add('hidden');
h.append(ht, hc);
det.appendChild(h);
if (tp.summary || tp.subtitle) {
const p = document.createElement('p');
p.className = 'muted';
p.textContent = tp.summary || tp.subtitle;
det.appendChild(p);
}
const steps = tp.steps || tp.immediate || tp.actions || [];
if (Array.isArray(steps) && steps.length) {
const ol = document.createElement('ol');
ol.className = 'kn-topic-steps';
steps.forEach((s) => {
const li = document.createElement('li');
li.textContent = typeof s === 'string' ? s : (s.text || s.title || s.step || JSON.stringify(s));
ol.appendChild(li);
});
det.appendChild(ol);
}
const docs = tp.documents || tp.items || tp.sources || [];
if (Array.isArray(docs) && docs.length) {
const dwrap = document.createElement('div');
dwrap.className = 'kn-hits';
docs.forEach((doc) => {
if (!doc || !doc.path) return;
const b = document.createElement('button');
b.type = 'button'; b.className = 'kn-hit';
b.textContent = `${doc.title || doc.path}${doc.page ? ' · p.' + doc.page : ''}`;
b.onclick = () => openLastbookFile(doc.path, doc.title, tp.title, doc.page || 1);
dwrap.appendChild(b);
});
if (dwrap.childElementCount) det.appendChild(dwrap);
}
det.classList.remove('hidden');
det.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
};
grid.appendChild(card);
});
knLbLoaded = true;
}

// ---- Packs & Resumable Downloader + Queue ----
let knLastQueue = [];
let knLastQueuePaused = false;
let knLastHist = [];

async function knowledgeQueueAction(payload) {
await api('/api/knowledge/queue', { method: 'POST', body: JSON.stringify(payload) });
refreshKnowledgePacks(false);
}

function renderKnowledgeDlCard(dl, queue, queuePaused, history) {
const card = $('kn-dl-card');
const actBox = $('kn-dl-active');
const qWrap = $('kn-queue-wrap');
const qList = $('kn-queue-list');
const hWrap = $('kn-hist-wrap');
const q = Array.isArray(queue) ? queue : [];
const hist = Array.isArray(history) ? history : [];
knLastQueue = q;
knLastQueuePaused = !!queuePaused;
knLastHist = hist;

const hasActive = dl && dl.state !== 'idle';
if (!hasActive && !q.length && !hist.length) {
card.classList.add('hidden');
stopKnowledgeDlPoll();
return;
}
card.classList.remove('hidden');

if (!hasActive) {
actBox.classList.add('hidden');
} else {
actBox.classList.remove('hidden');
const pct = dl.expected_bytes > 0 ? Math.min(100, (dl.bytes_done / dl.expected_bytes) * 100) : 0;
$('kn-dl-bar').style.width = `${pct.toFixed(1)}%`;
const isBusy = dl.state === 'downloading' || dl.state === 'extracting';
$('btn-kn-dl-skip').classList.toggle('hidden', !(isBusy && q.length > 0));
if (dl.state === 'downloading') {
$('kn-dl-title').textContent = `${tr('Downloading', 'Загрузка')}: ${dl.filename}`;
$('kn-dl-speed').textContent = dl.speed_bps > 0 ? `${fmtBytes(dl.speed_bps)}/s` : '…';
let eta = '';
if (dl.speed_bps > 0 && dl.expected_bytes > dl.bytes_done) {
const sec = Math.round((dl.expected_bytes - dl.bytes_done) / dl.speed_bps);
const h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60);
eta = ` · ETA ${h > 0 ? h + 'h ' : ''}${m}m`;
}
$('kn-dl-meta').textContent = `${fmtBytes(dl.bytes_done)}${dl.expected_bytes ? ' / ' + fmtBytes(dl.expected_bytes) + ' (' + pct.toFixed(1) + '%)' : ''}${eta}`;
$('btn-kn-dl-cancel').classList.remove('hidden');
startKnowledgeDlPoll();
} else if (dl.state === 'extracting') {
$('kn-dl-title').textContent = `${tr('Extracting archive', 'Распаковка архива')}: ${dl.filename}`;
$('kn-dl-speed').textContent = 'unzip';
$('kn-dl-bar').style.width = '100%';
$('kn-dl-meta').textContent = tr('Unpacking LastbookData on SSD...', 'Распаковка LastbookData на SSD...');
$('btn-kn-dl-cancel').classList.remove('hidden');
startKnowledgeDlPoll();
} else if (dl.state === 'done') {
$('kn-dl-title').textContent = `✓ ${tr('Completed', 'Готово')}: ${dl.filename}`;
$('kn-dl-speed').textContent = '100%';
$('kn-dl-bar').style.width = '100%';
$('kn-dl-meta').textContent = fmtBytes(dl.bytes_done);
$('btn-kn-dl-cancel').classList.add('hidden');
if (!q.length || queuePaused) stopKnowledgeDlPoll();
refreshKnowledgeStatus();
} else {
$('kn-dl-title').textContent = `${dl.state === 'cancelled' ? tr('Paused', 'Приостановлено') : tr('Download Error', 'Ошибка загрузки')}: ${dl.filename}`;
$('kn-dl-speed').textContent = dl.state === 'cancelled' ? tr('Paused', 'Пауза') : tr('Error', 'Ошибка');
const errTxt = dl.error ? ` — ${dl.error}` : '';
const partNote = dl.has_part ? ` ${tr('saved (.part resumable)', 'сохранено (доступна докачка)')}` : '';
$('kn-dl-meta').textContent = `${fmtBytes(dl.bytes_done)}${partNote}${errTxt}`;
$('btn-kn-dl-cancel').classList.add('hidden');
if (!q.length || queuePaused) stopKnowledgeDlPoll();
}
}

if (q.length > 0) {
qWrap.classList.remove('hidden');
const totalQ = q.reduce((acc, x) => acc + (x.expected_bytes || 0), 0);
const isBusy = dl && (dl.state === 'downloading' || dl.state === 'extracting');
$('kn-queue-title').textContent = `${tr('Download Queue', 'Очередь загрузки')} (${q.length}${totalQ ? ' · ' + fmtBytes(totalQ) : ''})${queuePaused ? ' · ' + tr('Paused', 'Пауза') : ''}`;
$('btn-kn-q-resume').classList.toggle('hidden', isBusy || !queuePaused);
qList.textContent = '';
q.forEach((it, idx) => {
const row = document.createElement('div');
row.className = 'kn-q-row';
const info = document.createElement('div');
info.className = 'kn-q-info';
const num = document.createElement('span');
num.className = 'pill mono';
num.textContent = `#${idx + 1}`;
const nm = document.createElement('span');
nm.className = 'kn-q-name';
nm.textContent = it.filename;
nm.title = it.filename;
const sz = document.createElement('span');
sz.className = 'muted mono';
sz.textContent = it.expected_bytes ? fmtBytes(it.expected_bytes) : it.target;
info.append(num, nm, sz);

const acts = document.createElement('div');
acts.className = 'kn-q-acts';
if (idx > 0) {
const up = document.createElement('button');
up.type = 'button'; up.className = 'btn ghost sm'; up.textContent = '↑'; up.title = tr('Move up', 'Выше');
up.onclick = () => knowledgeQueueAction({ action: 'move_up', qid: it.qid });
acts.appendChild(up);
}
if (idx + 1 < q.length) {
const dn = document.createElement('button');
dn.type = 'button'; dn.className = 'btn ghost sm'; dn.textContent = '↓'; dn.title = tr('Move down', 'Ниже');
dn.onclick = () => knowledgeQueueAction({ action: 'move_down', qid: it.qid });
acts.appendChild(dn);
}
const rm = document.createElement('button');
rm.type = 'button'; rm.className = 'btn ghost sm'; rm.textContent = '✕'; rm.title = tr('Remove from queue', 'Удалить из очереди');
rm.onclick = () => knowledgeQueueAction({ action: 'remove', qid: it.qid });
acts.appendChild(rm);
row.append(info, acts);
qList.appendChild(row);
});
} else {
qWrap.classList.add('hidden');
}

if (hist.length > 0) {
hWrap.classList.remove('hidden');
hWrap.textContent = '';
hist.slice(-5).reverse().forEach((h) => {
const sp = document.createElement('span');
sp.className = `pill ${h.state === 'done' ? 'kn-badge-ok' : 'kn-badge-part'}`;
sp.textContent = `${h.state === 'done' ? '✓' : '!'} ${h.filename}`;
if (h.error) sp.title = h.error;
hWrap.appendChild(sp);
});
} else {
hWrap.classList.add('hidden');
}
}

async function startKnowledgePackDownload(packId) {
const r = await api('/api/knowledge/download', {
method: 'POST',
body: JSON.stringify({ pack_id: packId })
});
if (!r.ok) {
alert(`${tr('Error', 'Ошибка')}: ${r.error || 'failed'}`);
return;
}
refreshKnowledgePacks(false);
startKnowledgeDlPoll();
}

function renderKnowledgePacksGrid(dl) {
document.querySelectorAll('#kn-pack-filters button').forEach((b) => {
const act = b.dataset.knCat === knPackCat;
b.classList.toggle('primary', act);
b.classList.toggle('ghost', !act);
});
const grid = $('kn-packs-grid');
grid.textContent = '';
const busy = dl && (dl.state === 'downloading' || dl.state === 'extracting');
const items = knPacks.filter((p) => knPackCat === 'all' || p.category === knPackCat);
items.forEach((p) => {
const card = document.createElement('div');
card.className = 'card kn-card';
const top = document.createElement('div');
top.className = 'kn-card-top';
const ic = document.createElement('div');
ic.className = 'kn-icon';
ic.textContent = p.category === 'maps' ? '🌍' : (p.category === 'lastbook' ? '🧭' : '📚');
const txt = document.createElement('div');
txt.style.minWidth = '0';
const ttl = document.createElement('div');
ttl.className = 'kn-title';
ttl.textContent = p.title;
const desc = document.createElement('div');
desc.className = 'kn-desc';
desc.textContent = p.description;
txt.append(ttl, desc);
top.append(ic, txt);

const meta = document.createElement('div');
meta.className = 'kn-meta';
const pSz = document.createElement('span'); pSz.className = 'pill mono'; pSz.textContent = fmtBytes(p.size_bytes); meta.appendChild(pSz);
const pLang = document.createElement('span'); pLang.className = 'pill'; pLang.textContent = (p.lang || 'mul').toUpperCase(); meta.appendChild(pLang);
if (p.downloading) {
const ac = document.createElement('span'); ac.className = 'pill kn-badge-q'; ac.textContent = tr('Downloading…', 'Загрузка…'); meta.appendChild(ac);
} else if (p.queue_pos > 0) {
const qb = document.createElement('span'); qb.className = 'pill kn-badge-q'; qb.textContent = `${tr('Queued', 'В очереди')} #${p.queue_pos}`; meta.appendChild(qb);
} else if (p.installed) {
const ok = document.createElement('span'); ok.className = 'pill kn-badge-ok'; ok.textContent = tr('Installed ✓', 'Установлен ✓'); meta.appendChild(ok);
} else if (p.partial_bytes > 0) {
const pt = document.createElement('span'); pt.className = 'pill kn-badge-part mono';
pt.textContent = `${tr('Partial', 'Часть')} ${fmtBytes(p.partial_bytes)}`;
meta.appendChild(pt);
}

const acts = document.createElement('div');
acts.className = 'actions';
acts.style.cssText = 'margin:4px 0 0;justify-content:space-between';
const btn = document.createElement('button');
btn.type = 'button';
if (p.downloading) {
btn.className = 'btn ghost sm';
btn.disabled = true;
btn.textContent = tr('Downloading…', 'Скачивается…');
} else if (p.queue_pos > 0) {
btn.className = 'btn ghost sm';
btn.textContent = `${tr('In Queue', 'В очереди')} #${p.queue_pos} ✕`;
const qItem = knLastQueue.find((x) => x.filename === p.filename && x.target === p.target);
btn.onclick = () => { if (qItem) knowledgeQueueAction({ action: 'remove', qid: qItem.qid }); };
} else if (!p.installed || !busy) {
btn.className = p.installed ? 'btn ghost sm' : 'btn primary sm';
btn.textContent = p.installed ? tr('Re-download', 'Перекачать')
: busy ? tr('+ Add to Queue', '+ В очередь')
: p.partial_bytes > 0 ? tr('Resume Download', 'Докачать') : tr('Download to SSD', 'Скачать на SSD');
btn.onclick = () => startKnowledgePackDownload(p.id);
}
const fn = document.createElement('span');
fn.className = 'muted mono';
fn.style.cssText = 'font-size:11px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:150px';
fn.textContent = p.filename;
fn.title = p.filename;
if (btn.textContent) acts.append(btn);
acts.append(fn);
card.append(top, meta, acts);
grid.appendChild(card);
});
}

let knPrevDlFile = '';
async function refreshKnowledgePacks(pollOnly) {
const d = await api('/api/knowledge/packs');
if (!d || !d.ok) return;
if ($('kn-free-pill')) $('kn-free-pill').textContent = `${tr('Free SSD', 'Свободно')}: ${fmtBytes(d.free_bytes || 0)}`;
const curFile = (d.download && d.download.filename) || '';
const changed = curFile !== knPrevDlFile || (d.queue || []).length !== knLastQueue.length;
knPrevDlFile = curFile;
renderKnowledgeDlCard(d.download, d.queue || [], !!d.queue_paused, d.history || []);
if (!pollOnly || !knPacks.length || changed || (d.download && (d.download.state === 'done' || d.download.state === 'error'))) {
knPacks = d.packs || [];
renderKnowledgePacksGrid(d.download);
}
}

document.querySelectorAll('#kn-pack-filters button').forEach((b) => {
b.onclick = () => { knPackCat = b.dataset.knCat; refreshKnowledgePacks(false); };
});
$('btn-kn-packs-ref').onclick = () => refreshKnowledgePacks(false);
$('btn-kn-dl-skip').onclick = () => knowledgeQueueAction({ action: 'skip', remove_partial: 0 });
$('btn-kn-q-resume').onclick = () => { knowledgeQueueAction({ action: 'resume' }); startKnowledgeDlPoll(); };
$('btn-kn-q-clear').onclick = () => {
if (confirm(tr('Clear all waiting items from queue?', 'Очистить все ожидающие загрузки из очереди?'))) {
knowledgeQueueAction({ action: 'clear_queue' });
}
};
$('btn-kn-dl-cancel').onclick = async () => {
const drop = confirm(tr('Pause active download? Partial .part file is kept for resume later.', 'Остановить текущую загрузку? Недокачанный .part файл сохранится для докачки позже.'));
if (!drop) return;
await knowledgeQueueAction({ action: 'pause', remove_partial: 0 });
};
$('kn-custom-form').onsubmit = async (ev) => {
ev.preventDefault();
const res = await api('/api/knowledge/download', {
method: 'POST',
body: JSON.stringify({
url: $('kn-c-url').value.trim(),
target: $('kn-c-target').value,
filename: $('kn-c-fname').value.trim(),
})
});
$('kn-c-msg').textContent = res.ok ? tr('Started!', 'Запущено!') : `${tr('Error', 'Ошибка')}: ${res.error || 'failed'}`;
if (res.ok) { refreshKnowledgePacks(false); startKnowledgeDlPoll(); }
};

/* ================= PHOTOS & ZERO-COPY CAMERA RAW ================= */
let phTab = 'timeline';
let phItems = [];
let phCursorTs = 0, phCursorId = 0, phHasMore = false, phLoading = false;
let phFolder = '', phRawOnly = false, phAbort = null, phScanTimer = null;
let phLbIdx = -1, phZebraOn = false, phLastDay = '';
let phInited = false;
let phRotMap = {};
try { phRotMap = JSON.parse(localStorage.getItem('korra_ph_rot') || '{}') || {}; } catch (_) { phRotMap = {}; }

function phSrcQs(prefix) { return phSource === 'sd' ? `${prefix}source=sd` : ''; }
function phRotKey(id) { return phSource === 'sd' ? `sd:${id}` : String(id); }

function phGetRot(id) {
return ((Number(phRotMap[phRotKey(id)]) || 0) % 360 + 360) % 360;
}

function phSaveRot(id, deg) {
const norm = ((deg % 360) + 360) % 360;
const key = phRotKey(id);
if (norm === 0) delete phRotMap[key];
else phRotMap[key] = norm;
try { localStorage.setItem('korra_ph_rot', JSON.stringify(phRotMap)); } catch (_) {}
return norm;
}

async function switchPhotosSource(nextSrc) {
if (nextSrc === 'sd' && !sdState.mounted) {
const ok = await mountSdCard();
if (!ok) return;
}
phSource = nextSrc;
if (phScanTimer) { clearTimeout(phScanTimer); phScanTimer = null; }
phFolder = '';
phRawOnly = false;
if ($('ph-folder-pill')) $('ph-folder-pill').classList.add('hidden');
if ($('btn-ph-raw')) {
$('btn-ph-raw').setAttribute('aria-pressed', 'false');
$('btn-ph-raw').classList.remove('primary');
$('btn-ph-raw').classList.add('ghost');
}
if ($('ph-camera')) $('ph-camera').value = '';
if ($('ph-search')) $('ph-search').value = '';
if ($('ph-cfg-card')) $('ph-cfg-card').classList.add('hidden');
renderSdBars();
await refreshPhotosStatus();
loadPhotosBuckets();
loadPhotosList(true);
}

function phApplyLbRotation(deg) {
const wrap = $('ph-lb-imgwrap');
const img = $('ph-lb-img');
const stage = $('ph-lb-stage');
if (!wrap || !img || !stage) return;
wrap.style.transform = deg ? `rotate(${deg}deg)` : '';
const sw = Math.max(200, stage.clientWidth - 24);
const sh = Math.max(200, stage.clientHeight - 24);
if (deg === 90 || deg === 270) {
img.style.maxWidth = `${sh}px`;
img.style.maxHeight = `${sw}px`;
} else {
img.style.maxWidth = `${sw}px`;
img.style.maxHeight = `${sh}px`;
}
}

function phRotateCurrent(delta) {
if (phLbIdx < 0 || phLbIdx >= phItems.length) return;
const it = phItems[phLbIdx];
const deg = phSaveRot(it.id, phGetRot(it.id) + delta);
phApplyLbRotation(deg);
const cardImg = $('ph-grid').querySelector(`.ph-card[data-pid="${it.id}"] img`);
if (cardImg) cardImg.style.transform = deg ? `rotate(${deg}deg)` : '';
}

function phFmtShutter(us) {
if (!us) return '';
if (us >= 500000) return `${(us / 1e6).toFixed(us % 1e6 ? 1 : 0)}s`;
return `1/${Math.max(1, Math.round(1e6 / us))}s`;
}

function phDayStr(ts) {
if (!ts) return '';
const d = new Date(ts * 1000);
return d.toLocaleDateString(lang === 'ru' ? 'ru-RU' : 'en-US', { year: 'numeric', month: 'long', day: 'numeric' });
}

async function refreshPhotosStatus() {
const reqSrc = phSource;
try {
const d = await api(`/api/photos/status${reqSrc === 'sd' ? '?source=sd' : ''}`);
if (reqSrc !== phSource || !d || !d.ok) return d;
if (reqSrc === 'sd' && d.sd_mounted === false) {
sdState.mounted = false;
switchPhotosSource('ssd');
return d;
}
if (reqSrc === 'ssd' && $('ph-roots-in') && $('ph-cfg-card').classList.contains('hidden')) {
$('ph-roots-in').value = d.roots || '';
}
const parts = [];
if (reqSrc === 'sd') parts.push(`SD (${tr('RO', 'чтение')})`);
parts.push(`${d.total} ${tr('photos', 'фото')}`);
if (d.raw_count) parts.push(`${d.raw_count} RAW`);
if (d.gps_count) parts.push(`${d.gps_count} GPS`);
if (d.scanning) parts.push(tr('scanning…', 'сканирование…'));
$('ph-stats').textContent = parts.join(' · ');
if (d.scanning && !phScanTimer) {
phScanTimer = setTimeout(async () => {
phScanTimer = null;
const s = await refreshPhotosStatus();
if (s && !s.scanning && reqSrc === phSource) { loadPhotosBuckets(); loadPhotosList(true); }
}, 1800);
}
return d;
} catch (_) { return null; }
}

async function loadPhotosBuckets() {
const reqSrc = phSource;
const srcQs = reqSrc === 'sd' ? '&source=sd' : '';
try {
const d = await api(`/api/photos/buckets${reqSrc === 'sd' ? '?source=sd' : ''}`);
if (reqSrc !== phSource || !d || !d.ok) return;
const sel = $('ph-camera');
const prevCam = sel.value;
sel.textContent = '';
const optAll = document.createElement('option');
optAll.value = '';
optAll.textContent = tr('All cameras', 'Все камеры');
sel.appendChild(optAll);
(d.cameras || []).forEach((c) => {
const o = document.createElement('option');
o.value = c.camera;
o.textContent = `${c.camera} (${c.count})`;
sel.appendChild(o);
});
if (prevCam) sel.value = prevCam;

const mEl = $('ph-months');
mEl.textContent = '';
if ((d.months || []).length > 1) {
mEl.classList.remove('hidden');
const allBtn = document.createElement('button');
allBtn.type = 'button';
allBtn.className = 'ph-mchip active';
allBtn.textContent = tr('Latest', 'Новые');
allBtn.onclick = () => {
mEl.querySelectorAll('.ph-mchip').forEach((b) => b.classList.remove('active'));
allBtn.classList.add('active');
loadPhotosList(true);
};
mEl.appendChild(allBtn);
d.months.forEach((m) => {
const b = document.createElement('button');
b.type = 'button';
b.className = 'ph-mchip';
b.textContent = `${m.ym} (${m.count})`;
b.onclick = () => {
mEl.querySelectorAll('.ph-mchip').forEach((x) => x.classList.remove('active'));
b.classList.add('active');
loadPhotosList(true, m.max_ts + 1, 9007199254740991);
};
mEl.appendChild(b);
});
} else {
mEl.classList.add('hidden');
}

const fEl = $('ph-folders');
fEl.textContent = '';
const allFolders = d.folders || [];
allFolders.forEach((f) => {
const card = document.createElement('div');
card.className = 'ph-fcard';
const iw = document.createElement('div');
iw.className = 'ph-fcard-img';
const img = document.createElement('img');
img.loading = 'lazy';
img.src = `/api/photos/thumb?id=${f.cover_id}${srcQs}`;
img.alt = f.folder;
iw.appendChild(img);
const meta = document.createElement('div');
meta.className = 'ph-fcard-meta';
const nm = document.createElement('div');
nm.className = 'ph-fcard-name';
nm.textContent = f.folder || '/';
nm.title = f.folder || '/';
const foot = document.createElement('div');
foot.className = 'book-foot';
const sub = document.createElement('div');
sub.className = 'muted';
sub.style.fontSize = '12px';
sub.textContent = `${f.count} ${tr('photos', 'фото')}${f.raw_count ? ` · ${f.raw_count} RAW` : ''}`;
foot.appendChild(sub);
if (f.folder && reqSrc !== 'sd') {
const delBtn = document.createElement('button');
delBtn.type = 'button';
delBtn.className = 'btn ghost sm';
delBtn.textContent = '×';
delBtn.title = tr('Delete folder', 'Удалить папку');
delBtn.onclick = async (ev) => {
ev.stopPropagation();
const hasSub = allFolders.some((x) => x.folder && x.folder.startsWith(`${f.folder}/`));
const subNote = hasSub ? tr(' and its subfolders', ' и все вложенные подпапки') : '';
const msg = tr(
`Are you sure you want to permanently delete folder "${f.folder}" (${f.count} photos)${subNote} from disk?`,
`Вы точно хотите безвозвратно удалить папку "${f.folder}" (${f.count} фото)${subNote} с диска?`
);
if (!confirm(msg)) return;
const r = await api('/api/photos/delete-folder', { method: 'POST', body: JSON.stringify({ folder: f.folder }) });
if (!r || !r.ok) {
alert(tr('Failed to delete folder: ', 'Не удалось удалить папку: ') + ((r && r.error) || 'error'));
return;
}
if (phFolder && (phFolder === f.folder || phFolder.startsWith(`${f.folder}/`))) {
phFolder = '';
$('ph-folder-pill').classList.add('hidden');
}
refreshPhotosStatus();
loadPhotosBuckets();
loadPhotosList(true);
};
foot.appendChild(delBtn);
}
meta.appendChild(nm);
meta.appendChild(foot);
card.appendChild(iw);
card.appendChild(meta);
card.onclick = () => {
phFolder = f.folder;
$('ph-folder-lbl').textContent = phFolder || '/';
$('ph-folder-pill').classList.remove('hidden');
switchPhotosSubtab('timeline');
loadPhotosList(true);
};
fEl.appendChild(card);
});
} catch (_) {}
}

function renderPhotoCard(item, idx) {
const card = document.createElement('div');
card.className = 'ph-card';
card.dataset.pid = String(item.id);
const img = document.createElement('img');
img.loading = 'lazy';
img.decoding = 'async';
img.src = `/api/photos/thumb?id=${item.id}${phSrcQs('&')}`;
img.alt = item.name;
const deg = phGetRot(item.id);
if (deg) img.style.transform = `rotate(${deg}deg)`;
card.appendChild(img);

if (item.is_raw) {
const b = document.createElement('span');
b.className = 'ph-badge-tl raw';
b.textContent = item.fmt.toUpperCase();
card.appendChild(b);
}
if (item.lat != null) {
const g = document.createElement('span');
g.className = 'ph-badge-tr';
g.textContent = 'GPS';
card.appendChild(g);
}
card.onclick = () => openPhotoLightbox(idx);
return card;
}

async function loadPhotosList(reset, jumpTs, jumpId) {
if (phLoading && !reset) return;
if (phAbort) { try { phAbort.abort(); } catch (_) {} }
phAbort = new AbortController();
phLoading = true;
try {
if (reset) {
phItems = [];
phCursorTs = jumpTs || 0;
phCursorId = jumpId || 0;
phLastDay = '';
$('ph-grid').textContent = '';
}
const reqSrc = phSource;
const params = new URLSearchParams({ limit: '96' });
if (reqSrc === 'sd') params.set('source', 'sd');
if (phCursorTs > 0 && phCursorId > 0) {
params.set('cursor_ts', String(phCursorTs));
params.set('cursor_id', String(phCursorId));
}
if (phFolder) params.set('folder', phFolder);
if (phRawOnly) params.set('raw_only', '1');
if ($('ph-camera').value) params.set('camera', $('ph-camera').value);
const q = $('ph-search').value.trim();
if (q) params.set('q', q);

const resp = await fetch(`/api/photos/list?${params.toString()}`, { signal: phAbort.signal });
const d = await resp.json();
if (reqSrc !== phSource || !d || !d.ok) return;
const list = d.items || [];
const frag = document.createDocumentFragment();
list.forEach((it) => {
const day = phDayStr(it.taken_at);
if (day && day !== phLastDay) {
phLastDay = day;
const dh = document.createElement('div');
dh.className = 'ph-day-hdr';
dh.textContent = day;
frag.appendChild(dh);
}
const idx = phItems.length;
phItems.push(it);
frag.appendChild(renderPhotoCard(it, idx));
});
$('ph-grid').appendChild(frag);
phHasMore = !!d.has_more;
phCursorTs = d.next_cursor_ts || 0;
phCursorId = d.next_cursor_id || 0;
$('ph-empty').classList.toggle('hidden', phItems.length > 0);
$('ph-more-wrap').classList.toggle('hidden', !phHasMore);
} catch (e) {
if (e && e.name !== 'AbortError') console.error(e);
} finally {
phLoading = false;
}
}

function phDrawHistogramAndZebra(imgEl) {
const hcv = $('ph-hist-cv');
const zcv = $('ph-zebra-cv');
if (!hcv || !imgEl || !imgEl.naturalWidth) return;
try {
const maxDim = 320;
const scale = Math.min(1, maxDim / Math.max(imgEl.naturalWidth, imgEl.naturalHeight));
const sw = Math.max(1, Math.round(imgEl.naturalWidth * scale));
const sh = Math.max(1, Math.round(imgEl.naturalHeight * scale));
const off = document.createElement('canvas');
off.width = sw; off.height = sh;
const octx = off.getContext('2d', { willReadFrequently: true });
octx.drawImage(imgEl, 0, 0, sw, sh);
const px = octx.getImageData(0, 0, sw, sh).data;

const rH = new Uint32Array(256), gH = new Uint32Array(256), bH = new Uint32Array(256);
let clipped = 0;
const totalPx = sw * sh;
for (let i = 0; i < px.length; i += 4) {
const r = px[i], g = px[i + 1], b = px[i + 2];
rH[r]++; gH[g]++; bH[b]++;
if (r >= 250 && g >= 250 && b >= 250) clipped++;
}
let peak = 1;
for (let i = 4; i < 252; i++) {
if (rH[i] > peak) peak = rH[i];
if (gH[i] > peak) peak = gH[i];
if (bH[i] > peak) peak = bH[i];
}
const ctx = hcv.getContext('2d');
ctx.clearRect(0, 0, 256, 80);
ctx.globalCompositeOperation = 'screen';
const drawCh = (arr, col) => {
ctx.fillStyle = col;
ctx.beginPath();
ctx.moveTo(0, 80);
for (let x = 0; x < 256; x++) {
const h = Math.min(78, (arr[x] / peak) * 76);
ctx.lineTo(x, 80 - h);
}
ctx.lineTo(255, 80);
ctx.closePath();
ctx.fill();
};
drawCh(rH, 'rgba(239,68,68,.75)');
drawCh(gH, 'rgba(34,197,94,.75)');
drawCh(bH, 'rgba(59,130,246,.75)');
ctx.globalCompositeOperation = 'source-over';
$('ph-clip-pct').textContent = `${tr('Clip', 'Пересвет')}: ${((clipped * 100) / totalPx).toFixed(1)}%`;

if (phZebraOn && zcv) {
zcv.width = sw; zcv.height = sh;
const zctx = zcv.getContext('2d');
const zd = zctx.createImageData(sw, sh);
const out = zd.data;
for (let y = 0; y < sh; y++) {
for (let x = 0; x < sw; x++) {
const p = (y * sw + x) * 4;
if (px[p] >= 250 && px[p + 1] >= 250 && px[p + 2] >= 250) {
const stripe = ((x + y) >> 2) & 1;
out[p] = 255; out[p + 1] = stripe ? 40 : 210; out[p + 2] = 0; out[p + 3] = 200;
}
}
}
zctx.putImageData(zd, 0, 0);
zcv.classList.remove('hidden');
} else if (zcv) {
zcv.classList.add('hidden');
}
} catch (_) {}
}

function renderLightboxMeta(it) {
$('ph-lb-name').textContent = it.name;
$('ph-lb-badge').textContent = it.is_raw ? `RAW · ${it.fmt.toUpperCase()}` : it.fmt.toUpperCase();
$('ph-lb-idx').textContent = `${phLbIdx + 1} / ${phItems.length}`;
$('ph-lb-dl').href = `/api/photos/original?id=${it.id}${phSrcQs('&')}`;
$('ph-lb-dl').textContent = it.is_raw ? `↓ RAW (${fmtBytes(it.size)})` : `↓ ${fmtBytes(it.size)}`;
if ($('ph-lb-del')) $('ph-lb-del').classList.toggle('hidden', phSource === 'sd');
const kv = $('ph-exif-kv');
kv.textContent = '';
const rows = [
[tr('Date', 'Дата'), it.taken_at ? new Date(it.taken_at * 1000).toLocaleString(lang === 'ru' ? 'ru-RU' : 'en-US') : '—'],
[tr('Folder', 'Папка'), it.folder || '/'],
[tr('Dimensions', 'Размер'), (it.w && it.h) ? `${it.w} × ${it.h}` : '—'],
[tr('File size', 'Объём'), fmtBytes(it.size)],
[tr('Camera', 'Камера'), it.camera || '—'],
[tr('Lens', 'Объектив'), it.lens || '—'],
[tr('Focal', 'Фокусное'), it.focal_x10 ? `${(it.focal_x10 / 10).toFixed(it.focal_x10 % 10 ? 1 : 0)} mm` : '—'],
[tr('Aperture', 'Диафрагма'), it.f_num_x10 ? `f/${(it.f_num_x10 / 10).toFixed(1)}` : '—'],
[tr('Shutter', 'Выдержка'), phFmtShutter(it.expo_us) || '—'],
['ISO', it.iso ? String(it.iso) : '—']
];
if (it.lat != null && it.lon != null) {
rows.push(['GPS', `${it.lat.toFixed(5)}, ${it.lon.toFixed(5)}`]);
}
rows.forEach(([k, v]) => {
if (v === '—' && (k === tr('Lens', 'Объектив') || k === tr('Focal', 'Фокусное'))) return;
const kd = document.createElement('div'); kd.className = 'k'; kd.textContent = k;
const vd = document.createElement('div'); vd.className = 'v'; vd.textContent = v;
kv.appendChild(kd); kv.appendChild(vd);
});
}

function openPhotoLightbox(idx) {
if (idx < 0 || idx >= phItems.length) return;
phLbIdx = idx;
const it = phItems[idx];
$('ph-lb').classList.remove('hidden');
renderLightboxMeta(it);
const img = $('ph-lb-img');
phApplyLbRotation(phGetRot(it.id));
img.onload = () => {
phApplyLbRotation(phGetRot(it.id));
phDrawHistogramAndZebra(img);
};
img.src = `/api/photos/preview?id=${it.id}${phSrcQs('&')}`;
/* Prefetch neighbor previews in background */
[idx + 1, idx - 1].forEach((ni) => {
if (ni >= 0 && ni < phItems.length) {
const pre = new Image();
pre.src = `/api/photos/preview?id=${phItems[ni].id}${phSrcQs('&')}`;
}
});
}

function switchPhotosSubtab(name) {
phTab = name;
document.querySelectorAll('#ph-subtabs .subtab').forEach((b) => b.classList.toggle('active', b.dataset.phTab === name));
$('ph-view-timeline').classList.toggle('hidden', name !== 'timeline');
$('ph-view-folders').classList.toggle('hidden', name !== 'folders');
}

function initPhotosTab() {
if (!phInited) {
phInited = true;
document.querySelectorAll('#ph-subtabs .subtab').forEach((b) => {
b.onclick = () => switchPhotosSubtab(b.dataset.phTab);
});
$('btn-ph-rescan').onclick = async () => {
await api(`/api/photos/rescan${phSrcQs('?')}`, { method: 'POST', body: '{}' });
refreshPhotosStatus();
};
if ($('ph-src-ssd')) $('ph-src-ssd').onclick = () => switchPhotosSource('ssd');
if ($('ph-src-sd')) $('ph-src-sd').onclick = () => switchPhotosSource('sd');
if ($('btn-ph-sd-unmount')) $('btn-ph-sd-unmount').onclick = () => unmountSdCard();
$('btn-ph-cfg').onclick = () => {
const card = $('ph-cfg-card');
card.classList.toggle('hidden');
if (!card.classList.contains('hidden')) refreshPhotosStatus();
};
$('btn-ph-cfg-close').onclick = () => $('ph-cfg-card').classList.add('hidden');
$('btn-ph-cfg-save').onclick = async () => {
await api('/api/photos/config', {
method: 'POST',
body: JSON.stringify({ roots: $('ph-roots-in').value.trim() })
});
$('ph-cfg-card').classList.add('hidden');
refreshPhotosStatus();
};
$('btn-ph-raw').onclick = () => {
phRawOnly = !phRawOnly;
$('btn-ph-raw').setAttribute('aria-pressed', phRawOnly ? 'true' : 'false');
$('btn-ph-raw').classList.toggle('primary', phRawOnly);
$('btn-ph-raw').classList.toggle('ghost', !phRawOnly);
loadPhotosList(true);
};
$('btn-ph-folder-clr').onclick = () => {
phFolder = '';
$('ph-folder-pill').classList.add('hidden');
loadPhotosList(true);
};
$('ph-camera').onchange = () => loadPhotosList(true);
let phSearchT = null;
$('ph-search').oninput = () => {
clearTimeout(phSearchT);
phSearchT = setTimeout(() => loadPhotosList(true), 240);
};
$('btn-ph-more').onclick = () => loadPhotosList(false);
if ('IntersectionObserver' in window) {
const io = new IntersectionObserver((entries) => {
if (entries[0] && entries[0].isIntersecting && phHasMore && !phLoading) loadPhotosList(false);
}, { rootMargin: '300px' });
io.observe($('ph-more-wrap'));
}

function closePhotoLightbox() {
$('ph-lb').classList.add('hidden');
const img = $('ph-lb-img');
if (img) { img.onload = null; img.removeAttribute('src'); }
const zcv = $('ph-zebra-cv');
if (zcv) { zcv.width = 0; zcv.height = 0; zcv.classList.add('hidden'); }
}

/* Lightbox controls, rotation & keyboard shortcuts */
$('ph-lb-close').onclick = closePhotoLightbox;
$('ph-lb-prev').onclick = () => openPhotoLightbox(phLbIdx - 1);
$('ph-lb-next').onclick = () => openPhotoLightbox(phLbIdx + 1);
$('ph-lb-rotl').onclick = () => phRotateCurrent(-90);
$('ph-lb-rotr').onclick = () => phRotateCurrent(90);
$('ph-lb-info').onclick = () => {
$('ph-lb-side').classList.toggle('hidden');
if (phLbIdx >= 0 && phLbIdx < phItems.length) phApplyLbRotation(phGetRot(phItems[phLbIdx].id));
};
$('ph-lb-zebra').onclick = () => {
phZebraOn = !phZebraOn;
$('ph-lb-zebra').classList.toggle('primary', phZebraOn);
$('ph-lb-zebra').classList.toggle('ghost', !phZebraOn);
phDrawHistogramAndZebra($('ph-lb-img'));
};
$('ph-lb-del').onclick = async () => {
if (phSource === 'sd') return;
if (phLbIdx < 0 || phLbIdx >= phItems.length) return;
const it = phItems[phLbIdx];
if (!confirm(`${tr('Delete photo from disk?', 'Удалить фото с диска?')}\n${it.name}`)) return;
const r = await api('/api/photos/delete', { method: 'POST', body: JSON.stringify({ id: it.id }) });
if (r && r.ok) {
phItems.splice(phLbIdx, 1);
const card = $('ph-grid').querySelector(`.ph-card[data-pid="${it.id}"]`);
if (card) card.remove();
if (!phItems.length) closePhotoLightbox();
else openPhotoLightbox(Math.min(phLbIdx, phItems.length - 1));
refreshPhotosStatus(); loadPhotosBuckets();
}
};
window.addEventListener('resize', () => {
if (!$('ph-lb').classList.contains('hidden') && phLbIdx >= 0 && phLbIdx < phItems.length) {
phApplyLbRotation(phGetRot(phItems[phLbIdx].id));
}
});
let sx = 0, sy = 0, multiTouch = false;
$('ph-lb-stage').addEventListener('touchstart', (e) => {
multiTouch = e.touches.length > 1;
if (!multiTouch) { sx = e.touches[0].clientX; sy = e.touches[0].clientY; }
}, { passive: true });
$('ph-lb-stage').addEventListener('touchmove', (e) => {
if (e.touches.length > 1) multiTouch = true;
}, { passive: true });
$('ph-lb-stage').addEventListener('touchend', (e) => {
if (multiTouch) return;
const dx = e.changedTouches[0].clientX - sx;
const dy = e.changedTouches[0].clientY - sy;
if (Math.abs(dx) > 50 && Math.abs(dx) > Math.abs(dy) * 1.5) {
openPhotoLightbox(dx < 0 ? phLbIdx + 1 : phLbIdx - 1);
}
}, { passive: true });
document.addEventListener('keydown', (e) => {
if ($('ph-lb').classList.contains('hidden')) return;
if (e.target && (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA')) return;
if (e.key === 'Escape') closePhotoLightbox();
else if (e.key === 'ArrowRight') openPhotoLightbox(phLbIdx + 1);
else if (e.key === 'ArrowLeft') openPhotoLightbox(phLbIdx - 1);
else if (e.key === 'l' || e.key === 'L' || e.key === '[') phRotateCurrent(-90);
else if (e.key === 'r' || e.key === 'R' || e.key === ']') phRotateCurrent(90);
else if (e.key === 'h' || e.key === 'H') $('ph-lb-info').click();
else if (e.key === 'z' || e.key === 'Z') $('ph-lb-zebra').click();
});
}
refreshSdStatus();
refreshPhotosStatus();
loadPhotosBuckets();
if (!phItems.length) loadPhotosList(true);
}

$('btn-reboot').onclick = async () => {
if (confirm('Reboot KorraOS?')) await api('/api/system/power', { method: 'POST', body: JSON.stringify({ action: 'reboot' }) });
};
$('btn-poweroff').onclick = async () => {
if (confirm('Power off KorraOS?')) await api('/api/system/power', { method: 'POST', body: JSON.stringify({ action: 'poweroff' }) });
};

// ---- Remote Access (Tailscale & Cloudflare Quick Tunnel) + Telegram + 2FA ----
let cfCountdownTimer = null;
let tfaSetupCid = '';
let tfaSetupPoll = null;
let login2faCid = '';
let login2faPoll = null;
let login2faRem = 0;

function stopLogin2faPoll() {
if (login2faPoll) { clearInterval(login2faPoll); login2faPoll = null; }
}
function stopTfaSetupPoll() {
if (tfaSetupPoll) { clearInterval(tfaSetupPoll); tfaSetupPoll = null; }
}
function showLoginPasswordStep() {
stopLogin2faPoll();
login2faCid = '';
if ($('login-2fa-form')) $('login-2fa-form').classList.add('hidden');
if ($('login-form')) $('login-form').classList.remove('hidden');
if ($('login-2fa-err')) $('login-2fa-err').classList.add('hidden');
}

function renderTailscale(d) {
if (!d) return;
const warn = $('remote-defpw-warn');
if (warn) warn.classList.toggle('hidden', !d.default_password_blocked);
const stTxt = !d.installed ? tr('Not installed', 'Не установлен')
: d.paused_on_battery ? tr('Paused on battery', 'Пауза (от батареи)')
: d.running ? `${d.backend_state || 'Running'}${d.online ? ' · Online' : ''}`
: tr('Stopped', 'Остановлен');
const fnTxt = d.funnel_active
? (d.funnel_expires_at > 0
? `${tr('Active', 'Активна')} (${fmtRemSec(d.funnel_remaining_sec || 0)})`
: tr('Active (No timeout)', 'Активна (без таймера)'))
: tr('Off', 'Выключена');
fillKv($('ts-detail'), [
[tr('Status', 'Статус'), stTxt, d.running && d.backend_state === 'Running' ? 'ok-txt' : ''],
['Tailscale IP', d.ip || '—', ''],
['MagicDNS', d.dns_name || '—', ''],
[tr('Public Funnel', 'Публичный Funnel'), fnTxt, d.funnel_active ? 'ok-txt' : ''],
[tr('Relay / Peers', 'Релей / Узлы'), `${d.relay || 'direct'} · ${d.peers_online || 0}/${d.peers_total || 0}`, ''],
]);
if ($('ts-hostname') && d.hostname) $('ts-hostname').value = d.hostname;
if ($('ts-pause-bat')) $('ts-pause-bat').checked = !!d.pause_on_battery;
if ($('ts-allow-dav')) $('ts-allow-dav').checked = d.allow_webdav !== false;
if ($('ts-allow-media')) $('ts-allow-media').checked = d.allow_media !== false;
if ($('ts-allow-admin')) $('ts-allow-admin').checked = !!d.allow_admin_ops;

const ubox = $('ts-url-box'), ulink = $('ts-url-link');
if (ubox && ulink) {
if (d.running && d.serve_url) {
ulink.href = d.serve_url; ulink.textContent = d.serve_url;
ubox.classList.remove('hidden');
} else ubox.classList.add('hidden');
}
const abox = $('ts-auth-box'), alink = $('ts-auth-link');
if (abox && alink) {
if (d.running && d.auth_url && d.backend_state !== 'Running') {
alink.href = d.auth_url; alink.textContent = d.auth_url;
abox.classList.remove('hidden');
} else abox.classList.add('hidden');
}
const fubox = $('ts-funnel-url-box'), fulink = $('ts-funnel-url-link');
if (fubox && fulink) {
if (d.running && d.funnel_active && d.funnel_url) {
fulink.href = d.funnel_url; fulink.textContent = d.funnel_url;
fubox.classList.remove('hidden');
} else fubox.classList.add('hidden');
}
const fabox = $('ts-funnel-auth-box'), falink = $('ts-funnel-auth-link');
if (fabox && falink) {
if (d.running && !d.funnel_active && d.funnel_auth_url) {
falink.href = d.funnel_auth_url; falink.textContent = d.funnel_auth_url;
fabox.classList.remove('hidden');
} else fabox.classList.add('hidden');
}
const tsReady = !!(d.running && d.backend_state === 'Running');
if ($('btn-ts-funnel-on')) $('btn-ts-funnel-on').disabled = !tsReady;
if ($('btn-ts-funnel-off')) $('btn-ts-funnel-off').disabled = !tsReady && !d.funnel_active;
}

function fmtRemSec(s) {
if (!s || s <= 0) return tr('No auto-stop', 'Без таймера');
const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
return h > 0 ? `${h}h ${m}m` : `${m}m ${String(sec).padStart(2, '0')}s`;
}

function renderCloudflare(d) {
if (!d) return;
if (cfCountdownTimer) { clearInterval(cfCountdownTimer); cfCountdownTimer = null; }
const warn = $('remote-defpw-warn');
if (warn && d.default_password_blocked) warn.classList.remove('hidden');
let rem = d.remaining_sec || 0;
const provLbl = d.active_provider === 'pinggy'
? tr('Pinggy Free (fallback)', 'Pinggy Free (авто-fallback)')
: d.active_provider === 'cloudflare'
? 'Cloudflare'
: (d.provider === 'pinggy' ? 'Pinggy Free' : d.provider === 'cloudflare' ? 'Cloudflare' : 'Auto (CF → Pinggy)');
const renderRows = () => {
fillKv($('cf-detail'), [
[tr('Status', 'Статус'), !d.installed ? tr('Not installed', 'Не установлен')
: d.running ? tr('Active (Public HTTPS)', 'Активен (публичный HTTPS)') : tr('Stopped', 'Остановлен'),
d.running ? 'ok-txt' : ''],
[tr('Provider', 'Провайдер'), provLbl, ''],
[tr('Time remaining', 'Осталось'), d.running ? (d.expires_at > 0 ? fmtRemSec(rem) : tr('Manual stop', 'Ручная остановка')) : '—', ''],
[tr('Protocol', 'Протокол'), d.active_provider === 'pinggy' ? 'SSH / TCP 443' : (d.protocol || 'http2').toUpperCase(), ''],
[tr('Last error', 'Последняя ошибка'), d.last_error || '—', d.last_error ? 'err-txt' : ''],
]);
};
renderRows();
if (d.running && d.expires_at > 0 && rem > 0) {
cfCountdownTimer = setInterval(() => {
rem = Math.max(0, rem - 1);
renderRows();
if (rem <= 0) { clearInterval(cfCountdownTimer); cfCountdownTimer = null; refreshCloudflare(); }
}, 1000);
}
if ($('cf-provider') && d.provider) $('cf-provider').value = d.provider;
if ($('cf-proto') && d.protocol) $('cf-proto').value = d.protocol;
if ($('cf-pause-bat')) $('cf-pause-bat').checked = !!d.pause_on_battery;
if ($('cf-allow-dav')) $('cf-allow-dav').checked = d.allow_webdav !== false;
if ($('cf-allow-media')) $('cf-allow-media').checked = d.allow_media !== false;
if ($('cf-allow-admin')) $('cf-allow-admin').checked = !!d.allow_admin_ops;

const ubox = $('cf-url-box'), ulink = $('cf-url-link');
if (ubox && ulink) {
if (d.running && d.url) {
ulink.href = d.url; ulink.textContent = d.url;
ubox.classList.remove('hidden');
} else ubox.classList.add('hidden');
}
}

async function refreshTailscale() {
try { renderTailscale(await api('/api/remote/tailscale/status')); } catch (_) {}
}
async function refreshCloudflare() {
try { renderCloudflare(await api('/api/remote/cloudflare/status')); } catch (_) {}
}
function refreshRemoteAll() { refreshTailscale(); refreshCloudflare(); }

document.querySelectorAll('#net-subtabs .subtab').forEach((btn) => {
btn.onclick = () => {
document.querySelectorAll('#net-subtabs .subtab').forEach((b) => b.classList.remove('active'));
document.querySelectorAll('#tab-network .subpanel').forEach((p) => p.classList.remove('active'));
btn.classList.add('active');
const k = btn.dataset.netTab;
const pane = $(`net-pane-${k}`);
if (pane) pane.classList.add('active');
if (k === 'wifi') refreshNetwork();
if (k === 'remote') refreshRemoteAll();
};
});

if ($('btn-remote-goto-pw')) {
$('btn-remote-goto-pw').onclick = () => {
const sb = document.querySelector('#nav button[data-tab="system"]');
if (sb) sb.click();
const sec = document.querySelector('#sys-subtabs [data-sys-tab="security"]');
if (sec) sec.click();
};
}
if ($('btn-ts-refresh')) $('btn-ts-refresh').onclick = refreshTailscale;
if ($('btn-ts-copy')) $('btn-ts-copy').onclick = () => navigator.clipboard && navigator.clipboard.writeText($('ts-url-link').textContent);
if ($('btn-ts-funnel-copy')) $('btn-ts-funnel-copy').onclick = () => navigator.clipboard && navigator.clipboard.writeText($('ts-funnel-url-link').textContent);
async function runTsAction(payload, busyText) {
$('ts-msg').textContent = busyText || tr('Working...', 'Выполняется...');
try {
const d = await api('/api/remote/tailscale/action', { method: 'POST', body: JSON.stringify(payload) });
if (d.ok) { renderTailscale(d); $('ts-msg').textContent = tr('Done', 'Готово'); }
else {
if (d.funnel_auth_url && $('ts-funnel-auth-box') && $('ts-funnel-auth-link')) {
$('ts-funnel-auth-link').href = d.funnel_auth_url;
$('ts-funnel-auth-link').textContent = d.funnel_auth_url;
$('ts-funnel-auth-box').classList.remove('hidden');
}
$('ts-msg').textContent = d.detail ? `${d.error}: ${d.detail}` : (d.error || 'Error');
}
} catch (e) { $('ts-msg').textContent = e.message || 'Error'; }
}
if ($('btn-ts-funnel-on')) $('btn-ts-funnel-on').onclick = () => runTsAction(
{ action: 'funnel_on', ttl_min: parseInt($('ts-funnel-ttl') ? $('ts-funnel-ttl').value : '0', 10) || 0 },
tr('Opening Tailscale Funnel...', 'Открытие Tailscale Funnel...')
);
if ($('btn-ts-funnel-off')) $('btn-ts-funnel-off').onclick = () => runTsAction(
{ action: 'funnel_off' },
tr('Closing Funnel...', 'Закрытие Funnel...')
);
if ($('btn-ts-up')) $('btn-ts-up').onclick = () => runTsAction({ action: 'up' }, tr('Starting Tailscale...', 'Запуск Tailscale...'));
if ($('btn-ts-disable')) $('btn-ts-disable').onclick = () => runTsAction({ action: 'disable' }, tr('Stopping...', 'Остановка...'));
if ($('btn-ts-logout')) $('btn-ts-logout').onclick = () => {
if (confirm(tr('Logout and clear Tailscale device state?', 'Выйти из Tailscale и очистить ключи устройства?')))
runTsAction({ action: 'logout' }, tr('Logging out...', 'Выход...'));
};
if ($('ts-authkey-form')) {
$('ts-authkey-form').onsubmit = async (ev) => {
ev.preventDefault();
const k = ($('ts-authkey').value || '').trim();
if (!k) return;
$('ts-authkey').value = '';
await runTsAction({ action: 'up', authkey: k }, tr('Authenticating...', 'Авторизация...'));
};
}
if ($('ts-cfg-form')) {
$('ts-cfg-form').onsubmit = async (ev) => {
ev.preventDefault();
$('ts-msg').textContent = tr('Saving...', 'Сохранение...');
try {
const d = await api('/api/remote/tailscale/config', {
method: 'POST',
body: JSON.stringify({
hostname: $('ts-hostname').value.trim(),
pause_on_battery: $('ts-pause-bat').checked,
allow_webdav: $('ts-allow-dav').checked,
allow_media: $('ts-allow-media').checked,
allow_admin_ops: $('ts-allow-admin').checked
})
});
if (d.ok) { renderTailscale(d); $('ts-msg').textContent = tr('Saved', 'Сохранено'); }
else $('ts-msg').textContent = d.error || 'Error';
} catch (e) { $('ts-msg').textContent = e.message || 'Error'; }
};
}

if ($('btn-cf-refresh')) $('btn-cf-refresh').onclick = refreshCloudflare;
if ($('btn-cf-copy')) $('btn-cf-copy').onclick = () => navigator.clipboard && navigator.clipboard.writeText($('cf-url-link').textContent);
if ($('btn-cf-start')) {
$('btn-cf-start').onclick = async () => {
$('cf-msg').textContent = tr('Creating temporary Cloudflare link (4-10s)...', 'Создание временной ссылки Cloudflare (4–10 сек)...');
try {
const ttl_min = parseInt($('cf-ttl-sel').value, 10);
const d = await api('/api/remote/cloudflare/start', { method: 'POST', body: JSON.stringify({ ttl_min }) });
if (d.ok) { renderCloudflare(d); $('cf-msg').textContent = tr('Tunnel active!', 'Туннель запущен!'); }
else $('cf-msg').textContent = d.detail ? `${d.error}: ${d.detail}` : (d.error || 'Error');
} catch (e) { $('cf-msg').textContent = e.message || 'Error'; }
};
}
if ($('btn-cf-stop')) {
$('btn-cf-stop').onclick = async () => {
$('cf-msg').textContent = tr('Stopping...', 'Остановка...');
try {
const d = await api('/api/remote/cloudflare/stop', { method: 'POST', body: '{}' });
renderCloudflare(d);
$('cf-msg').textContent = tr('Stopped', 'Остановлен');
} catch (e) { $('cf-msg').textContent = e.message || 'Error'; }
};
}
if ($('btn-cf-send-tg')) {
$('btn-cf-send-tg').onclick = async () => {
$('cf-msg').textContent = tr('Sending to Telegram...', 'Отправка в Telegram...');
try {
const d = await api('/api/remote/cloudflare/send-tg', { method: 'POST', body: '{}' });
$('cf-msg').textContent = d.ok ? tr('Link sent to Telegram', 'Ссылка отправлена в Telegram') : (d.error || 'Error');
} catch (e) { $('cf-msg').textContent = e.message || 'Error'; }
};
}
if ($('cf-cfg-form')) {
$('cf-cfg-form').onsubmit = async (ev) => {
ev.preventDefault();
$('cf-msg').textContent = tr('Saving...', 'Сохранение...');
try {
const d = await api('/api/remote/cloudflare/config', {
method: 'POST',
body: JSON.stringify({
default_ttl_min: parseInt($('cf-ttl-sel').value, 10),
provider: $('cf-provider') ? $('cf-provider').value : 'auto',
protocol: $('cf-proto').value,
pause_on_battery: $('cf-pause-bat').checked,
allow_webdav: $('cf-allow-dav').checked,
allow_media: $('cf-allow-media').checked,
allow_admin_ops: $('cf-allow-admin').checked
})
});
if (d.ok) { renderCloudflare(d); $('cf-msg').textContent = tr('Saved', 'Сохранено'); }
else $('cf-msg').textContent = d.error || 'Error';
} catch (e) { $('cf-msg').textContent = e.message || 'Error'; }
};
}

function renderTelegram(d) {
if (!d) return;
const dm = d.daemon || {};
fillKv($('tg-status-kv'), [
[tr('Daemon (korra-tgd)', 'Демон (korra-tgd)'), dm.running ? tr('Running', 'Работает') : tr('Stopped', 'Остановлен'), dm.running ? 'ok-txt' : 'err-txt'],
[tr('Bot Token', 'Токен бота'), d.has_token ? d.token_hint : tr('Not set', 'Не задан'), d.has_token ? 'ok-txt' : ''],
[tr('Sent / Failed / Queue', 'Отправлено / Ошибок / Очередь'), `${dm.sent_total || 0} / ${dm.failed_total || 0} / ${dm.queue_len || 0}`, ''],
[tr('Last Error', 'Последняя ошибка'), dm.last_error || '—', dm.last_error ? 'err-txt' : ''],
]);
$('tg-en').checked = !!d.enabled;
if (d.chat_id && d.chat_id !== '0') $('tg-chat').value = d.chat_id;
if ($('tg-channel')) $('tg-channel').value = (d.channel_id && d.channel_id !== '0') ? d.channel_id : '';
$('tg-cmds').checked = d.bot_commands !== false;
$('tg-poll-bat').checked = !!d.poll_on_battery;
$('tg-a-power').checked = d.alert_power !== false;
$('tg-a-thermal').checked = d.alert_thermal !== false;
$('tg-a-storage').checked = d.alert_storage !== false;
$('tg-a-security').checked = d.alert_security !== false;
$('tg-a-services').checked = d.alert_services !== false;
$('tg-a-import').checked = d.alert_import !== false;
if (d.thresh_ssd_temp) $('tg-th-ssd').value = d.thresh_ssd_temp;
if (d.thresh_cpu_temp) $('tg-th-cpu').value = d.thresh_cpu_temp;
if (d.thresh_disk_free_pct) $('tg-th-disk').value = d.thresh_disk_free_pct;
if (d.thresh_bat_low) $('tg-th-bat').value = d.thresh_bat_low;
const rec = dm.recent || [];
$('tg-recent-wrap').classList.toggle('hidden', rec.length === 0);
if (rec.length) {
fillKv($('tg-recent-list'), rec.slice(-6).reverse().map((r) => [
new Date((r.ts || 0) * 1000).toLocaleTimeString(), r.text || ''
]));
}
}
async function refreshTelegram() {
try { renderTelegram(await api('/api/telegram/status')); } catch (_) {}
}
if ($('tg-form')) {
$('tg-form').onsubmit = async (ev) => {
ev.preventDefault();
$('tg-msg').textContent = tr('Saving...', 'Сохранение...');
try {
const body = {
enabled: $('tg-en').checked,
chat_id: ($('tg-chat').value || '').trim(),
channel_id: ($('tg-channel') ? $('tg-channel').value : '').trim(),
bot_commands: $('tg-cmds').checked,
poll_on_battery: $('tg-poll-bat').checked,
alert_power: $('tg-a-power').checked,
alert_thermal: $('tg-a-thermal').checked,
alert_storage: $('tg-a-storage').checked,
alert_security: $('tg-a-security').checked,
alert_services: $('tg-a-services').checked,
alert_import: $('tg-a-import').checked,
thresh_ssd_temp: parseInt($('tg-th-ssd').value, 10) || 60,
thresh_cpu_temp: parseInt($('tg-th-cpu').value, 10) || 78,
thresh_disk_free_pct: parseInt($('tg-th-disk').value, 10) || 5,
thresh_bat_low: parseInt($('tg-th-bat').value, 10) || 15
};
const tok = ($('tg-token').value || '').trim();
if (tok) body.bot_token = tok;
const d = await api('/api/telegram/config', { method: 'POST', body: JSON.stringify(body) });
if (d.ok) {
$('tg-token').value = '';
renderTelegram(d);
refresh2fa();
$('tg-msg').textContent = tr('Saved', 'Сохранено');
} else $('tg-msg').textContent = d.error || 'Error';
} catch (e) { $('tg-msg').textContent = e.message || 'Error'; }
};
}
if ($('btn-tg-detect')) {
$('btn-tg-detect').onclick = async () => {
$('tg-msg').textContent = tr('Checking recent bot messages...', 'Поиск последнего сообщения боту...');
try {
const d = await api('/api/telegram/detect-chat', {
method: 'POST',
body: JSON.stringify({ bot_token: ($('tg-token').value || '').trim() })
});
if (d.ok && d.chat_id) {
$('tg-chat').value = d.chat_id;
$('tg-msg').textContent = `${tr('Found', 'Найден')}: ${d.chat_id} (${d.username ? '@' + d.username : d.first_name || 'chat'})`;
} else {
$('tg-msg').textContent = d.error === 'no_messages_yet'
? tr('Send /start to your bot in Telegram first, then click again.', 'Сначала напишите боту /start в Telegram, затем нажмите снова.')
: (d.error || 'Error');
}
} catch (e) { $('tg-msg').textContent = e.message || 'Error'; }
};
}
if ($('btn-tg-test')) {
$('btn-tg-test').onclick = async () => {
$('tg-msg').textContent = tr('Sending test message...', 'Отправка теста...');
try {
const d = await api('/api/telegram/test', {
method: 'POST',
body: JSON.stringify({
bot_token: ($('tg-token').value || '').trim(),
chat_id: ($('tg-chat').value || '').trim()
})
});
$('tg-msg').textContent = d.ok ? tr('Test message delivered!', 'Тестовое сообщение доставлено!') : (d.error || 'Error');
} catch (e) { $('tg-msg').textContent = e.message || 'Error'; }
};
}

function render2fa(d) {
if (!d) return;
fillKv($('tfa-status-kv'), [
[tr('Status', 'Статус'), d.enabled ? tr('Enabled', 'Включено') : tr('Disabled', 'Отключено'), d.enabled ? 'ok-txt' : ''],
[tr('Telegram Bot', 'Бот Telegram'), d.telegram_ready ? tr('Ready', 'Настроен') : tr('Configure bot first', 'Сначала настройте бота'), d.telegram_ready ? 'ok-txt' : 'err-txt'],
[tr('Offline Backup Codes', 'Офлайн резервные коды'), d.enabled ? `${d.backup_remaining} / 8` : '—', d.enabled && d.backup_remaining <= 2 ? 'err-txt' : ''],
[tr('Trusted Browsers', 'Доверенные браузеры'), String(d.trusted_count || 0), ''],
]);
if ($('tfa-policy')) $('tfa-policy').value = d.policy || 'remote_only';
if ($('tfa-trust-days')) $('tfa-trust-days').value = String(d.trust_days ?? 7);
$('btn-tfa-begin').classList.toggle('hidden', !!d.enabled);
$('btn-tfa-save-cfg').classList.toggle('hidden', !d.enabled);
$('tfa-active-box').classList.toggle('hidden', !d.enabled);

const tl = $('tfa-trusted-list');
tl.textContent = '';
const devs = d.trusted_devices || [];
if (!devs.length) {
tl.textContent = tr('No trusted browsers', 'Нет доверенных браузеров');
} else {
devs.forEach((dev) => {
const row = document.createElement('div'); row.className = 'kv-row';
const k = document.createElement('span'); k.className = 'kv-k';
k.textContent = `${dev.label || 'Browser'} · ${dev.ip}`;
const v = document.createElement('span'); v.className = 'kv-v';
const b = document.createElement('button'); b.type = 'button'; b.className = 'btn sm ghost';
b.textContent = tr('Revoke', 'Отозвать');
b.onclick = async () => {
const r = await api('/api/2fa/trusted/revoke', { method: 'POST', body: JSON.stringify({ id: dev.id }) });
render2fa(r);
};
v.appendChild(b);
row.append(k, v);
tl.appendChild(row);
});
}
}
async function refresh2fa() {
try { render2fa(await api('/api/2fa/status')); } catch (_) {}
}
function showBackupCodes(codes) {
if (!codes || !codes.length) return;
$('tfa-codes-pre').textContent = codes.join('\n');
$('tfa-codes-box').classList.remove('hidden');
}
if ($('btn-tfa-copy-codes')) {
$('btn-tfa-copy-codes').onclick = () => navigator.clipboard && navigator.clipboard.writeText($('tfa-codes-pre').textContent);
}
async function confirm2faSetup(code) {
const d = await api('/api/2fa/setup/confirm', {
method: 'POST',
body: JSON.stringify({
challenge_id: tfaSetupCid,
code: code || '',
policy: $('tfa-policy').value,
trust_days: parseInt($('tfa-trust-days').value, 10) || 0
})
});
if (d.ok) {
stopTfaSetupPoll();
tfaSetupCid = '';
$('tfa-verify-box').classList.add('hidden');
showBackupCodes(d.backup_codes);
$('tfa-msg').textContent = tr('Telegram 2FA enabled!', 'Telegram 2FA включён!');
refresh2fa();
} else {
$('tfa-msg').textContent = d.error || 'Error';
}
}
if ($('btn-tfa-begin')) {
$('btn-tfa-begin').onclick = async () => {
$('tfa-msg').textContent = tr('Sending verification to Telegram...', 'Отправка проверки в Telegram...');
try {
const d = await api('/api/2fa/setup/begin', { method: 'POST', body: '{}' });
if (!d.ok) { $('tfa-msg').textContent = d.error || 'Error'; return; }
tfaSetupCid = d.challenge_id;
$('tfa-verify-code').value = '';
$('tfa-verify-status').textContent = tr('Tap "✅ Approve" in Telegram or enter the 6-digit code below:', 'Нажмите «✅ Approve» в Telegram или введите 6-значный код ниже:');
$('tfa-verify-box').classList.remove('hidden');
$('tfa-msg').textContent = '';
stopTfaSetupPoll();
tfaSetupPoll = setInterval(async () => {
if (!tfaSetupCid) { stopTfaSetupPoll(); return; }
try {
const p = await api('/api/2fa/setup/poll', { method: 'POST', body: JSON.stringify({ challenge_id: tfaSetupCid }) });
if (p.status === 'approved') {
stopTfaSetupPoll();
await confirm2faSetup('');
} else if (p.status === 'denied' || p.status === 'expired') {
stopTfaSetupPoll();
$('tfa-verify-box').classList.add('hidden');
$('tfa-msg').textContent = tr('Verification canceled/expired', 'Проверка отменена или истекла');
}
} catch (_) { stopTfaSetupPoll(); }
}, 2000);
} catch (e) { $('tfa-msg').textContent = e.message || 'Error'; }
};
}
if ($('btn-tfa-confirm')) $('btn-tfa-confirm').onclick = () => confirm2faSetup($('tfa-verify-code').value.trim());
if ($('btn-tfa-cancel')) $('btn-tfa-cancel').onclick = () => { stopTfaSetupPoll(); tfaSetupCid = ''; $('tfa-verify-box').classList.add('hidden'); };
if ($('btn-tfa-save-cfg')) {
$('btn-tfa-save-cfg').onclick = async () => {
const pw = ($('tfa-admin-pw') && $('tfa-admin-pw').value) || '';
const d = await api('/api/2fa/config', {
method: 'POST',
body: JSON.stringify({ policy: $('tfa-policy').value, trust_days: parseInt($('tfa-trust-days').value, 10) || 0, current_password: pw })
});
if (d && d.ok) {
if ($('tfa-admin-pw')) $('tfa-admin-pw').value = '';
render2fa(d);
$('tfa-msg').textContent = tr('Saved', 'Сохранено');
} else {
$('tfa-msg').textContent = (d && d.error === 'wrong_current_password')
? tr('Enter current admin password above to change 2FA settings', 'Введите текущий пароль администратора выше для изменения 2FA')
: `${tr('Error', 'Ошибка')}: ${(d && d.error) || 'failed'}`;
}
};
}
if ($('btn-tfa-revoke-all')) {
$('btn-tfa-revoke-all').onclick = async () => {
render2fa(await api('/api/2fa/trusted/revoke', { method: 'POST', body: JSON.stringify({ all: true }) }));
};
}
if ($('btn-tfa-regen')) {
$('btn-tfa-regen').onclick = async () => {
const pw = $('tfa-admin-pw').value;
if (!pw) { $('tfa-msg').textContent = tr('Enter current password', 'Введите текущий пароль'); return; }
const d = await api('/api/2fa/backup/regenerate', { method: 'POST', body: JSON.stringify({ current_password: pw }) });
$('tfa-admin-pw').value = '';
if (d.ok) { showBackupCodes(d.backup_codes); refresh2fa(); $('tfa-msg').textContent = tr('Backup codes regenerated', 'Коды обновлены'); }
else $('tfa-msg').textContent = d.error || 'Error';
};
}
if ($('btn-tfa-disable')) {
$('btn-tfa-disable').onclick = async () => {
const pw = $('tfa-admin-pw').value;
if (!pw) { $('tfa-msg').textContent = tr('Enter current password', 'Введите текущий пароль'); return; }
if (!confirm(tr('Disable Telegram 2FA?', 'Отключить Telegram 2FA?'))) return;
const d = await api('/api/2fa/disable', { method: 'POST', body: JSON.stringify({ current_password: pw }) });
$('tfa-admin-pw').value = '';
if (d.ok) { $('tfa-codes-box').classList.add('hidden'); render2fa(d); $('tfa-msg').textContent = tr('2FA disabled', '2FA отключено'); }
else $('tfa-msg').textContent = d.error || 'Error';
};
}

function enterLogin2faStep(d) {
login2faCid = d.challenge_id;
login2faRem = d.expires_in || 120;
$('login-form').classList.add('hidden');
$('login-2fa-form').classList.remove('hidden');
$('login-2fa-err').classList.add('hidden');
$('login-2fa-code').value = '';
$('login-2fa-status').textContent = d.tg_sent
? tr(`Telegram approval sent (${d.source || 'Remote'}). Tap Approve in Telegram or enter the 6-digit / backup code:`,
`Запрос отправлен в Telegram (${d.source || 'Remote'}). Нажмите «Approve» в чате или введите 6-значный / резервный код:`)
: tr('Telegram unreachable — enter an offline backup recovery code:', 'Telegram недоступен — введите одноразовый офлайн резервный код:');
const tw = $('login-2fa-trust-wrap');
if (tw) {
tw.classList.toggle('hidden', !d.allow_trust);
if (d.allow_trust) {
$('login-2fa-trust').checked = true;
$('login-2fa-trust-lbl').textContent = tr(`Trust this browser for ${d.trust_days} days`, `Запомнить этот браузер на ${d.trust_days} дн.`);
}
}
const updTimer = () => {
const m = Math.floor(login2faRem / 60), s = login2faRem % 60;
$('login-2fa-timer').textContent = `${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
};
updTimer();
stopLogin2faPoll();
let tick = 0;
login2faPoll = setInterval(async () => {
login2faRem = Math.max(0, login2faRem - 1);
updTimer();
tick++;
if (login2faRem <= 0) {
stopLogin2faPoll();
$('login-2fa-err').textContent = tr('2FA request expired. Sign in again.', 'Время запроса истекло. Войдите снова.');
$('login-2fa-err').classList.remove('hidden');
return;
}
if (tick % 2 !== 0) return;
try {
const r = await fetch('/api/auth/2fa/poll', {
method: 'POST',
headers: { 'Content-Type': 'application/json' },
body: JSON.stringify({ challenge_id: login2faCid, trust_device: !!($('login-2fa-trust') && $('login-2fa-trust').checked) })
});
const p = await r.json();
if (r.ok && p.status === 'approved') {
showLoginPasswordStep();
showApp();
} else if (p.status === 'denied' || r.status === 403) {
stopLogin2faPoll();
$('login-2fa-err').textContent = tr('Login denied in Telegram.', 'Вход отклонён в Telegram.');
$('login-2fa-err').classList.remove('hidden');
} else if (p.status === 'expired' || r.status === 410) {
stopLogin2faPoll();
$('login-2fa-err').textContent = tr('2FA request expired.', 'Срок запроса 2FA истёк.');
$('login-2fa-err').classList.remove('hidden');
}
} catch (_) {}
}, 1000);
}

if ($('login-2fa-back')) $('login-2fa-back').onclick = showLoginPasswordStep;
if ($('login-2fa-form')) {
$('login-2fa-form').onsubmit = async (ev) => {
ev.preventDefault();
const code = ($('login-2fa-code').value || '').trim();
if (!code || !login2faCid) return;
const r = await fetch('/api/auth/2fa/verify', {
method: 'POST',
headers: { 'Content-Type': 'application/json' },
body: JSON.stringify({
challenge_id: login2faCid,
code,
trust_device: !!($('login-2fa-trust') && $('login-2fa-trust').checked)
})
});
const d = await r.json();
if (r.ok && d.ok) {
showLoginPasswordStep();
showApp();
} else {
$('login-2fa-err').textContent = r.status === 429
? tr('Too many invalid codes. IP temporarily blocked.', 'Слишком много неверных кодов. IP временно заблокирован.')
: tr('Invalid or expired code', 'Неверный или просроченный код');
$('login-2fa-err').classList.remove('hidden');
}
};
}

/* ---- Cloud Backup (Multi-provider, rclone crypt, zero-idle-RAM) ---- */
let clTimer = null, clAuthTimer = null, clData = null, clAuthAcc = '', clSnPath = '', clPkPath = '', clPkParent = '', clDefInit = false, clAuthPop = null;
const clFmtTs = (t) => (t ? new Date(t * 1000).toLocaleString() : '—');
const clMsg = (t, err) => { const e = $('cl-msg'); if (e) { e.textContent = t || ''; e.className = err ? 'err-msg' : 'muted'; } };
function stopCloudAuto() {
if (clTimer) { clearInterval(clTimer); clTimer = null; }
if (clAuthTimer) { clearInterval(clAuthTimer); clAuthTimer = null; }
}
function clSyncPoll(running) {
if (running && $('tab-cloud') && $('tab-cloud').classList.contains('active') && !clTimer) {
clTimer = setInterval(() => {
if (!document.hidden && $('tab-cloud').classList.contains('active')) refreshCloudStatus();
}, 2000);
} else if (!running && clTimer) { clearInterval(clTimer); clTimer = null; }
}
function clSwitchTab(name) {
document.querySelectorAll('#cl-subtabs .subtab').forEach((b) => b.classList.toggle('active', b.dataset.clTab === name));
['jobs', 'snaps', 'accs'].forEach((k) => { const p = $(`cl-pane-${k}`); if (p) p.classList.toggle('active', k === name); });
if (name === 'snaps') clLoadSnaps();
}
function clFmtStatus(s) {
const k = String(s || '').toLowerCase();
const map = {
uploading: tr('Uploading', 'Загрузка'),
scanning: tr('Scanning', 'Сканирование'),
preparing: tr('Preparing', 'Подготовка'),
restoring: tr('Restoring', 'Восстановление'),
restored: tr('Restored', 'Восстановлено'),
running: tr('Running', 'Выполняется'),
paused: tr('Paused', 'Пауза'),
error: tr('Error', 'Ошибка'),
ok: tr('OK', 'ОК'),
idle: tr('Idle', 'Ожидание'),
sync: tr('Syncing', 'Синхронизация'),
skipped_battery: tr('Skipped (battery)', 'Пропущено (батарея)'),
skipped_wifi: tr('Skipped (Wi-Fi)', 'Пропущено (Wi-Fi)')
};
return map[k] || (k ? k.charAt(0).toUpperCase() + k.slice(1) : '');
}
async function refreshCloudStatus() {
try {
const d = await api('/api/cloud/status');
if (!d || !d.ok) return;
clData = d;
const w = d.worker || {}, run = !!w.running;
$('cl-badge').textContent = run ? tr('Running', 'Выполняется') : (w.phase === 'error' ? tr('Error', 'Ошибка') : tr('Idle', 'Ожидание'));
$('cl-badge').className = `pill ${run ? 'ok-txt' : (w.phase === 'error' ? 'warn-txt' : '')}`;
$('cl-val-ram').textContent = run && w.speed_bps > 0 ? `${fmtBytes(w.speed_bps)}/s` : tr('0 B idle', '0 Б в простое');
$('cl-val-jobs').textContent = `${(d.jobs || []).length} ${tr('jobs', 'зад.')}`;
$('cl-val-accs').textContent = `${(d.accounts || []).length} ${tr('accounts', 'акк.')}`;
$('cl-stop').classList.toggle('hidden', !run);
const pc = $('cl-prog-card');
if (run || w.phase === 'error') {
pc.classList.remove('hidden');
const rj = (d.jobs || []).find((x) => x.id === w.job_id);
$('cl-prog-phase').textContent = `${clFmtStatus(w.phase || 'sync')} · ${rj ? rj.name : (w.job_id || '')}`;
$('cl-prog-file').textContent = w.error || w.file || '';
const pct = w.bytes_total > 0 ? Math.min(100, Math.round((w.bytes_done * 100) / w.bytes_total)) : (w.files_total > 0 ? Math.round((w.files_done * 100) / w.files_total) : (run ? 5 : 0));
$('cl-prog-bar').style.width = `${pct}%`;
$('cl-prog-meta').textContent = `${w.files_done || 0}/${w.files_total || 0} · ${fmtBytes(w.bytes_done || 0)} / ${fmtBytes(w.bytes_total || 0)}`;
} else {
pc.classList.add('hidden');
}
clRenderProviders();
clRenderAccounts();
clRenderJobs();
clFillSnapJobs();
clSyncPoll(run);
} catch (_) {}
}
function clRenderProviders() {
const sel = $('cl-acc-prov');
if (!sel || !clData) return;
const prev = sel.value || 'gdrive';
sel.innerHTML = (clData.providers || []).map((p) => `<option value="${escHtml(p.id)}">${escHtml(p.name)}</option>`).join('');
if ([...sel.options].some((o) => o.value === prev)) sel.value = prev;
}
function clRenderAccounts() {
const list = $('cl-accs-list');
if (!list || !clData) return;
const cbs = clData.callback_urls || [];
const cbBox = $('cl-cb-box');
if (cbBox) {
cbBox.classList.toggle('hidden', !cbs.length);
if (cbs.length) $('cl-cb-url').textContent = cbs[0];
}
const def = (clData.oauth_defaults && clData.oauth_defaults.gdrive) || {};
const defNote = $('cl-def-note');
if (defNote) {
defNote.classList.toggle('hidden', !def.configured);
if (def.configured) defNote.textContent = `${tr('Default OAuth client active', 'Активен OAuth-клиент по умолчанию')} (${def.source === 'builtin' ? tr('built-in', 'встроенный') : def.client_id_hint || 'saved'})`;
}
if (!clDefInit && $('cl-acc-adv')) {
$('cl-acc-adv').open = !def.configured;
clDefInit = true;
}
const accs = clData.accounts || [];
if (!accs.length) {
list.innerHTML = `<div class="muted" style="font-size:13px">${tr('No cloud accounts added yet. Configure one below.', 'Аккаунты не добавлены. Добавьте ниже.')}</div>`;
return;
}
const hasCb = cbs.length > 0;
list.innerHTML = accs.map((a) => {
const pct = a.quota_total > 0 ? Math.min(100, Math.round((a.quota_used * 100) / a.quota_total)) : 0;
return `<div class="cl-row"><div class="cl-row-main">
        <div class="cl-meta"><strong>${escHtml(a.name)}</strong><span class="pill">${escHtml(a.provider)}</span>
          <span class="pill ${a.has_token ? 'ok-txt' : 'warn-txt'}">${a.has_token ? tr('Authorized', 'Подключён') : tr('Needs Auth', 'Нужен вход')}</span>
          ${a.use_default_client ? `<span class="pill">${tr('Default OAuth', 'По умолч.')}</span>` : ''}
          ${a.email ? `<span class="muted">${escHtml(a.email)}</span>` : ''}</div>
        ${a.quota_total > 0 ? `<div style="max-width:340px"><div class="cl-bar"><i style="width:${pct}%"></i></div><div class="muted" style="font-size:11px;margin-top:2px">${fmtBytes(a.quota_used)} / ${fmtBytes(a.quota_total)} (${pct}%)</div></div>` : ''}
      </div><div class="actions">
        ${hasCb ? `<button type="button" class="btn sm primary" data-cl-auth="callback" data-id="${escHtml(a.id)}">${tr('Sign in', 'Войти')}</button>` : ''}
        <button type="button" class="btn sm ${hasCb ? '' : 'primary'}" data-cl-auth="device" data-id="${escHtml(a.id)}">${tr('QR / Code', 'QR / Код')}</button>
        <button type="button" class="btn sm" data-cl-auth="pkce" data-id="${escHtml(a.id)}">PKCE</button>
        ${a.has_token ? `<button type="button" class="btn sm" data-cl-quota="${escHtml(a.id)}">${tr('Quota', 'Квота')}</button>` : ''}
        <button type="button" class="btn sm" data-cl-aedit="${escHtml(a.id)}">${tr('Edit', 'Изм.')}</button>
        <button type="button" class="btn sm danger" data-cl-adel="${escHtml(a.id)}">${tr('Delete', 'Удал.')}</button>
      </div></div>`;
}).join('');
list.querySelectorAll('[data-cl-auth]').forEach((b) => { b.onclick = () => clStartAuth(b.dataset.id, b.dataset.clAuth); });
list.querySelectorAll('[data-cl-quota]').forEach((b) => { b.onclick = async () => {
clMsg(tr('Refreshing quota...', 'Обновление квоты...'));
const r = await api('/api/cloud/quota', { method: 'POST', body: JSON.stringify({ account_id: b.dataset.clQuota }) });
clMsg(r.ok ? `${fmtBytes(r.quota_used)} / ${fmtBytes(r.quota_total)}` : (r.error || 'error'), !r.ok);
refreshCloudStatus();
}; });
list.querySelectorAll('[data-cl-aedit]').forEach((b) => { b.onclick = () => {
const a = (clData.accounts || []).find((x) => x.id === b.dataset.clAedit);
if (!a) return;
$('cl-acc-id').value = a.id; $('cl-acc-prov').value = a.provider;
$('cl-acc-name').value = a.name; $('cl-acc-cid').value = a.client_id || '';
$('cl-acc-csec').value = ''; $('cl-acc-cancel').classList.remove('hidden');
if ($('cl-acc-adv') && a.client_id) $('cl-acc-adv').open = true;
}; });
list.querySelectorAll('[data-cl-adel]').forEach((b) => { b.onclick = async () => {
if (!confirm(tr('Delete this cloud account?', 'Удалить этот облачный аккаунт?'))) return;
const r = await api('/api/cloud/accounts/delete', { method: 'POST', body: JSON.stringify({ id: b.dataset.clAdel }) });
clMsg(r.ok ? tr('Deleted', 'Удалено') : (r.error || 'error'), !r.ok);
refreshCloudStatus();
}; });
}
async function clStartAuth(aid, mode) {
clAuthAcc = aid;
if (clAuthTimer) { clearInterval(clAuthTimer); clAuthTimer = null; }
$('cl-auth-box').classList.remove('hidden');
$('cl-auth-status').textContent = tr('Starting OAuth...', 'Запуск OAuth...');
const isPkce = mode === 'pkce', isCb = mode === 'callback';
$('cl-auth-dev-row').classList.toggle('hidden', isPkce || isCb);
$('cl-auth-qr').classList.toggle('hidden', isPkce || isCb);
$('cl-pkce-row').classList.toggle('hidden', !isPkce);
if ($('cl-cb-wait')) $('cl-cb-wait').classList.toggle('hidden', !isCb);
const payload = { account_id: aid, mode };
if (isCb && clData && (clData.callback_urls || []).length) payload.redirect_uri = clData.callback_urls[0];
const r = await api('/api/cloud/auth/start', { method: 'POST', body: JSON.stringify(payload) });
if (!r || !r.ok) { $('cl-auth-status').textContent = r && r.error ? r.error : 'oauth_start_failed'; return; }
if (isCb) {
if ($('cl-cb-open')) $('cl-cb-open').href = r.auth_url;
try { clAuthPop = window.open(r.auth_url, 'korra_oauth', 'width=560,height=720'); } catch (_) { clAuthPop = null; }
$('cl-auth-status').textContent = tr('Approve in the Google window — KorraOS will connect automatically.', 'Подтвердите доступ в окне Google — KorraOS подключится автоматически.');
const stKey = r.state;
clAuthTimer = setInterval(async () => {
const p = await api(`/api/cloud/auth/callback-status?state=${encodeURIComponent(stKey)}`);
if (p && p.ok && p.status === 'authorized') {
clearInterval(clAuthTimer); clAuthTimer = null;
if (clAuthPop) { try { clAuthPop.close(); } catch (_) {} clAuthPop = null; }
$('cl-auth-status').textContent = `${tr('Authorized', 'Подключено')}: ${p.email || ''}`;
refreshCloudStatus();
} else if (p && (!p.ok || p.status === 'error')) {
clearInterval(clAuthTimer); clAuthTimer = null;
$('cl-auth-status').textContent = (p && p.error) || 'auth_failed';
}
}, 1500);
} else if (isPkce) {
$('cl-pkce-url').href = r.auth_url;
$('cl-pkce-in').value = '';
$('cl-auth-status').textContent = tr('Open consent page, approve, then paste redirected URL or code.', 'Откройте страницу, подтвердите и вставьте URL или код.');
} else {
$('cl-auth-code').textContent = r.user_code;
$('cl-auth-url').href = r.verification_url;
$('cl-auth-qr').innerHTML = makeQrSvg(r.verification_url, 148);
$('cl-auth-status').textContent = tr('Waiting for approval...', 'Ожидание подтверждения...');
const iv = Math.max(4, Number(r.interval) || 5) * 1000;
clAuthTimer = setInterval(async () => {
const p = await api('/api/cloud/auth/poll', { method: 'POST', body: JSON.stringify({ account_id: clAuthAcc }) });
if (p && p.ok && p.status === 'authorized') {
clearInterval(clAuthTimer); clAuthTimer = null;
$('cl-auth-status').textContent = `${tr('Authorized', 'Подключено')}: ${p.email || ''}`;
refreshCloudStatus();
} else if (p && !p.ok) {
clearInterval(clAuthTimer); clAuthTimer = null;
$('cl-auth-status').textContent = p.error || 'auth_failed';
}
}, iv);
}
}
function clRenderJobs() {
const list = $('cl-jobs-list');
if (!list || !clData) return;
const jobs = clData.jobs || [], accMap = {};
(clData.accounts || []).forEach((a) => { accMap[a.id] = a; });
if (!jobs.length) {
list.innerHTML = `<div class="muted" style="font-size:13px">${tr('No backup jobs yet. Add an account, then click "+ New Backup Job".', 'Заданий нет. Добавьте аккаунт и нажмите «+ Новое задание».')}</div>`;
return;
}
const w = clData.worker || {};
list.innerHTML = jobs.map((j) => {
const a = accMap[j.account_id];
const isRun = !!w.running && w.job_id === j.id;
const stTxt = isRun ? clFmtStatus('running') : clFmtStatus(j.last_status);
const stCls = (isRun || j.last_status === 'ok') ? 'ok-txt' : (j.last_status === 'error' ? 'warn-txt' : '');
return `<div class="cl-row"><div class="cl-row-main">
        <div class="cl-meta"><strong>${escHtml(j.name)}</strong>
          <span class="pill">${escHtml(a ? a.name : j.account_id)}</span>
          <span class="pill">${escHtml(j.sync_mode)}</span>
          <span class="pill ${j.encrypt_mode === 'rclone_crypt' ? 'ok-txt' : ''}">${j.encrypt_mode === 'rclone_crypt' ? 'E2E Crypt' : tr('Plain', 'Без шифр.')}</span>
          ${j.exclude_hidden ? `<span class="pill">${tr('No .*', 'Без .*')}</span>` : ''}
          ${stTxt ? `<span class="pill ${stCls}">${escHtml(stTxt)}</span>` : ''}</div>
        <div class="muted" style="font-size:12px;word-break:break-all">${escHtml(j.local_path)} → ${escHtml(j.remote_prefix)} · ${j.tracked_files} ${tr('files', 'ф.')} (${fmtBytes(j.tracked_bytes)}) · ${j.snapshot_count} ${tr('snaps', 'сн.')} (${fmtBytes(j.versions_bytes)}) · ${escHtml(j.schedule)} · ${clFmtTs(j.last_run_at)}</div>
        ${(!isRun && j.last_error) ? `<div class="err-msg" style="font-size:11px">${escHtml(j.last_error)}</div>` : ''}
      </div><div class="actions">
        <button type="button" class="btn sm primary" data-cl-run="${escHtml(j.id)}">${tr('Sync Now', 'Синк')}</button>
        <button type="button" class="btn sm" data-cl-browse="${escHtml(j.id)}">${tr('Browse', 'Снимки')}</button>
        <a class="btn sm" href="/api/cloud/recovery-config?job_id=${encodeURIComponent(j.id)}">rclone.conf</a>
        <button type="button" class="btn sm" data-cl-jedit="${escHtml(j.id)}">${tr('Edit', 'Изм.')}</button>
        <button type="button" class="btn sm danger" data-cl-jdel="${escHtml(j.id)}">${tr('Delete', 'Удал.')}</button>
      </div></div>`;
}).join('');
list.querySelectorAll('[data-cl-run]').forEach((b) => { b.onclick = async () => {
const r = await api('/api/cloud/jobs/run', { method: 'POST', body: JSON.stringify({ job_id: b.dataset.clRun }) });
clMsg(r.ok ? tr('Sync started', 'Синхронизация запущена') : (r.error || 'error'), !r.ok);
refreshCloudStatus();
}; });
list.querySelectorAll('[data-cl-browse]').forEach((b) => { b.onclick = () => {
clFillSnapJobs(b.dataset.clBrowse); clSnPath = ''; clSwitchTab('snaps');
}; });
list.querySelectorAll('[data-cl-jedit]').forEach((b) => { b.onclick = () => clOpenJobModal(b.dataset.clJedit); });
list.querySelectorAll('[data-cl-jdel]').forEach((b) => { b.onclick = async () => {
if (!confirm(tr('Delete this job config? (Cloud files remain intact.)', 'Удалить задание? (Файлы в облаке останутся.)'))) return;
const r = await api('/api/cloud/jobs/delete', { method: 'POST', body: JSON.stringify({ id: b.dataset.clJdel }) });
clMsg(r.ok ? tr('Deleted', 'Удалено') : (r.error || 'error'), !r.ok);
refreshCloudStatus();
}; });
}
function clFillSnapJobs(forceId) {
const sel = $('cl-sn-job');
if (!sel || !clData) return;
const prev = forceId || sel.value;
const jobs = clData.jobs || [];
sel.innerHTML = jobs.map((j) => `<option value="${escHtml(j.id)}">${escHtml(j.name)}</option>`).join('');
if (prev && [...sel.options].some((o) => o.value === prev)) sel.value = prev;
}
async function clLoadSnaps() {
const jid = $('cl-sn-job').value;
const ssel = $('cl-sn-sel');
if (!jid) { ssel.innerHTML = ''; $('cl-sn-body').innerHTML = ''; return; }
const r = await api(`/api/cloud/snapshots?job_id=${encodeURIComponent(jid)}`);
if (!r || !r.ok) return;
const prev = ssel.value || 'current';
let opts = `<option value="current">${tr('Current', 'Текущие')} (${r.current_files} · ${fmtBytes(r.current_bytes)})</option>`;
(r.snapshots || []).forEach((s) => {
opts += `<option value="${s.id}">${escHtml(s.ts_label)} (+${s.files_added} ~${s.files_modified} -${s.files_deleted} · ${fmtBytes(s.bytes_versions)})</option>`;
});
ssel.innerHTML = opts;
if ([...ssel.options].some((o) => o.value === prev)) ssel.value = prev;
clLoadTree();
}
async function clLoadTree() {
const jid = $('cl-sn-job').value, snap = $('cl-sn-sel').value || 'current';
if (!jid) return;
const r = await api(`/api/cloud/tree?job_id=${encodeURIComponent(jid)}&snapshot=${encodeURIComponent(snap)}&path=${encodeURIComponent(clSnPath)}`);
if (!r || !r.ok) return;
const parts = clSnPath ? clSnPath.split('/') : [];
const jobObj = clData && (clData.jobs || []).find((x) => x.id === jid);
const rootLbl = (jobObj && jobObj.name) || tr('Root', 'Корень');
let acc = '', ch = `<button type="button" class="cl-crumb${parts.length ? '' : ' cur'}" data-cl-cp="">☁ ${escHtml(rootLbl)}</button>`;
parts.forEach((pt, idx) => {
acc = acc ? `${acc}/${pt}` : pt;
const isLast = idx === parts.length - 1;
ch += `<span class="cl-csep">›</span><button type="button" class="cl-crumb${isLast ? ' cur' : ''}" data-cl-cp="${escHtml(acc)}">${escHtml(pt)}</button>`;
});
$('cl-sn-crumbs').innerHTML = ch;
$('cl-sn-crumbs').querySelectorAll('[data-cl-cp]').forEach((b) => { b.onclick = () => { if (!b.classList.contains('cur')) { clSnPath = b.dataset.clCp; clLoadTree(); } }; });
const rows = [];
(r.dirs || []).forEach((d) => {
rows.push(`<tr><td><button type="button" class="cl-dir-btn" data-cl-dir="${escHtml(d.path)}">📁 ${escHtml(d.name)}</button></td><td>—</td><td>—</td><td style="text-align:right"><button type="button" class="btn sm" data-cl-rst="${escHtml(d.path)}">${tr('Restore', 'Восст.')}</button></td></tr>`);
});
(r.files || []).forEach((f) => {
const rsn = f.reason ? ` <span class="pill">${escHtml(f.reason)}</span>` : '';
const dl = `/api/cloud/download?job_id=${encodeURIComponent(jid)}&snapshot=${encodeURIComponent(snap)}&path=${encodeURIComponent(f.path)}`;
rows.push(`<tr><td style="word-break:break-all">${escHtml(f.name)}${rsn}</td><td>${fmtBytes(f.size)}</td><td class="muted">${clFmtTs(f.mtime)}</td><td style="text-align:right;white-space:nowrap"><button type="button" class="btn sm" data-cl-rst="${escHtml(f.path)}">${tr('Restore', 'Восст.')}</button> <a class="btn sm" href="${dl}">${tr('Download', 'Скачать')}</a></td></tr>`);
});
$('cl-sn-body').innerHTML = rows.length ? rows.join('') : `<tr><td colspan="4" class="muted">${tr('Empty', 'Пусто')}</td></tr>`;
$('cl-sn-body').querySelectorAll('[data-cl-dir]').forEach((b) => { b.onclick = () => { clSnPath = b.dataset.clDir; clLoadTree(); }; });
$('cl-sn-body').querySelectorAll('[data-cl-rst]').forEach((b) => { b.onclick = () => clDoRestore(b.dataset.clRst); });
}
async function clDoRestore(path) {
const jid = $('cl-sn-job').value, snap = $('cl-sn-sel').value || 'current';
if (!jid) return;
const ow = confirm(tr('OK = Safe restore to /mnt/data/Restored/...\nCancel = Choose overwrite?', 'OK = Безопасно в /mnt/data/Restored/...\nОтмена = Перезаписать?'));
let mode = 'safe';
if (!ow) {
if (!confirm(tr('OVERWRITE original files in job folder?', 'ПЕРЕЗАПИСАТЬ исходные файлы в папке задания?'))) return;
mode = 'overwrite';
}
const r = await api('/api/cloud/restore', { method: 'POST', body: JSON.stringify({ job_id: jid, snapshot: snap, path, mode }) });
clMsg(r.ok ? tr('Restore started', 'Восстановление запущено') : (r.error || 'error'), !r.ok);
refreshCloudStatus();
}
function clOpenJobModal(editId) {
const accs = (clData && clData.accounts) || [];
if (!accs.length) { clSwitchTab('accs'); clMsg(tr('Add an account first.', 'Сначала добавьте аккаунт.'), true); return; }
$('cl-j-acc').innerHTML = accs.map((a) => `<option value="${escHtml(a.id)}">${escHtml(a.name)}</option>`).join('');
const j = editId ? (clData.jobs || []).find((x) => x.id === editId) : null;
$('cl-jm-title').textContent = j ? tr('Edit Backup Job', 'Изменить задание') : tr('New Backup Job', 'Новое задание');
$('cl-j-id').value = j ? j.id : '';
$('cl-j-name').value = j ? j.name : '';
$('cl-j-acc').value = j ? j.account_id : accs[0].id;
$('cl-j-lpath').value = j ? j.local_path : '/mnt/data';
$('cl-j-rpref').value = j ? j.remote_prefix : 'KorraOS-Backup';
$('cl-j-smode').value = j ? j.sync_mode : 'versioned';
$('cl-j-sched').value = j ? j.schedule : 'manual';
$('cl-j-shour').value = j ? j.sched_hour : 3;
$('cl-j-rdays').value = j ? j.retain_days : 30;
$('cl-j-maxs').value = j ? j.max_snapshots : 30;
$('cl-j-bw').value = j ? j.bwlimit_kbps : 0;
$('cl-j-ssids').value = j ? j.trusted_ssids : '';
$('cl-j-epat').value = j ? j.exclude_patterns : '';
$('cl-j-exhid').checked = j ? !!j.exclude_hidden : true;
$('cl-j-pguard').checked = j ? !!j.power_guard : true;
$('cl-j-en').checked = j ? !!j.enabled : true;
$('cl-j-emode').value = j ? j.encrypt_mode : 'rclone_crypt';
$('cl-j-pw').value = ''; $('cl-j-salt').value = '';
$('cl-j-crypt-row').classList.toggle('hidden', $('cl-j-emode').value !== 'rclone_crypt');
if ($('cl-j-ver-row')) $('cl-j-ver-row').classList.toggle('hidden', $('cl-j-smode').value !== 'versioned');
$('cl-j-err').classList.add('hidden');
$('cl-j-picker').classList.add('hidden');
$('cl-job-modal').classList.remove('hidden');
}
async function clLoadPicker(rel) {
const r = await api(`/api/cloud/folders?path=${encodeURIComponent(rel || '')}`);
if (!r || !r.ok) return;
clPkPath = r.abs_path; clPkParent = r.parent || '';
$('cl-j-pk-cur').textContent = r.abs_path;
$('cl-j-pk-list').innerHTML = (r.folders || []).length
? r.folders.map((f) => `<div class="cl-pk-item" data-cl-pf="${escHtml(f.rel_path)}">📁 ${escHtml(f.name)}</div>`).join('')
: `<div class="muted" style="font-size:12px;padding:4px">${tr('No subfolders', 'Нет подпапок')}</div>`;
$('cl-j-pk-list').querySelectorAll('[data-cl-pf]').forEach((el) => { el.onclick = () => clLoadPicker(el.dataset.clPf); });
}
document.querySelectorAll('#cl-subtabs .subtab').forEach((b) => { b.onclick = () => clSwitchTab(b.dataset.clTab); });
if ($('cl-refresh')) $('cl-refresh').onclick = () => refreshCloudStatus();
if ($('cl-stop')) $('cl-stop').onclick = async () => { await api('/api/cloud/jobs/stop', { method: 'POST' }); clMsg(tr('Stopping...', 'Остановка...')); };
if ($('cl-add-job')) $('cl-add-job').onclick = () => clOpenJobModal('');
if ($('cl-jm-close')) $('cl-jm-close').onclick = () => $('cl-job-modal').classList.add('hidden');
if ($('cl-jm-cancel')) $('cl-jm-cancel').onclick = () => $('cl-job-modal').classList.add('hidden');
if ($('cl-j-emode')) $('cl-j-emode').onchange = () => $('cl-j-crypt-row').classList.toggle('hidden', $('cl-j-emode').value !== 'rclone_crypt');
if ($('cl-j-smode')) $('cl-j-smode').onchange = () => { if ($('cl-j-ver-row')) $('cl-j-ver-row').classList.toggle('hidden', $('cl-j-smode').value !== 'versioned'); };
if ($('cl-j-pick-btn')) $('cl-j-pick-btn').onclick = () => {
const p = $('cl-j-picker'); p.classList.toggle('hidden');
if (!p.classList.contains('hidden')) clLoadPicker($('cl-j-lpath').value || '');
};
if ($('cl-j-pk-up')) $('cl-j-pk-up').onclick = () => clLoadPicker(clPkParent);
if ($('cl-j-pk-sel')) $('cl-j-pk-sel').onclick = () => { $('cl-j-lpath').value = clPkPath; $('cl-j-picker').classList.add('hidden'); };
if ($('cl-sn-job')) $('cl-sn-job').onchange = () => { clSnPath = ''; clLoadSnaps(); };
if ($('cl-sn-sel')) $('cl-sn-sel').onchange = () => { clSnPath = ''; clLoadTree(); };
if ($('cl-sn-restore-dir')) $('cl-sn-restore-dir').onclick = () => clDoRestore(clSnPath);
if ($('cl-sn-import')) $('cl-sn-import').onclick = async () => {
const jid = $('cl-sn-job').value; if (!jid) return;
clMsg(tr('Rebuilding index...', 'Пересборка индекса...'));
const r = await api('/api/cloud/import-tree', { method: 'POST', body: JSON.stringify({ job_id: jid }) });
clMsg(r.ok ? `${tr('Imported', 'Импортировано')}: ${r.imported}` : (r.error || 'error'), !r.ok);
clLoadSnaps(); refreshCloudStatus();
};
if ($('cl-sn-prune')) $('cl-sn-prune').onclick = async () => {
const jid = $('cl-sn-job').value; if (!jid) return;
const d = await api('/api/cloud/jobs/prune', { method: 'POST', body: JSON.stringify({ job_id: jid, dry_run: true }) });
if (!d || !d.ok) { clMsg(d && d.error ? d.error : 'prune_failed', true); return; }
if (!d.deleted_snapshots) { clMsg(tr('Nothing to prune', 'Нечего удалять')); return; }
if (!confirm(`${tr('Delete', 'Удалить')} ${d.deleted_snapshots} ${tr('old snapshot(s)', 'старых снимков')} (${fmtBytes(d.freed_bytes)})?`)) return;
const r = await api('/api/cloud/jobs/prune', { method: 'POST', body: JSON.stringify({ job_id: jid, dry_run: false }) });
clMsg(r.ok ? `${tr('Pruned', 'Удалено')}: ${r.deleted_snapshots} (${fmtBytes(r.freed_bytes)})` : (r.error || 'error'), !r.ok);
clLoadSnaps(); refreshCloudStatus();
};
if ($('cl-auth-close')) $('cl-auth-close').onclick = () => {
if (clAuthTimer) { clearInterval(clAuthTimer); clAuthTimer = null; }
$('cl-auth-box').classList.add('hidden');
};
if ($('cl-pkce-submit')) $('cl-pkce-submit').onclick = async () => {
const code = $('cl-pkce-in').value.trim(); if (!code || !clAuthAcc) return;
const r = await api('/api/cloud/auth/exchange', { method: 'POST', body: JSON.stringify({ account_id: clAuthAcc, code }) });
$('cl-auth-status').textContent = r.ok ? `${tr('Authorized', 'Подключено')}: ${r.email || ''}` : (r.error || 'exchange_failed');
if (r.ok) refreshCloudStatus();
};
if ($('cl-acc-cancel')) $('cl-acc-cancel').onclick = () => {
$('cl-acc-form').reset(); $('cl-acc-id').value = ''; $('cl-acc-cancel').classList.add('hidden');
};
if ($('cl-cb-copy')) $('cl-cb-copy').onclick = () => {
const t = $('cl-cb-url').textContent;
if (t && navigator.clipboard) navigator.clipboard.writeText(t).then(() => clMsg(tr('Copied', 'Скопировано'))).catch(() => {});
};
if ($('cl-acc-form')) $('cl-acc-form').onsubmit = async (ev) => {
ev.preventDefault();
const r = await api('/api/cloud/accounts', { method: 'POST', body: JSON.stringify({
id: $('cl-acc-id').value, provider: $('cl-acc-prov').value,
name: $('cl-acc-name').value.trim(), client_id: $('cl-acc-cid').value.trim(),
client_secret: $('cl-acc-csec').value.trim(),
save_as_default: !!($('cl-acc-def') && $('cl-acc-def').checked)
}) });
$('cl-acc-msg').textContent = r.ok ? tr('Saved', 'Сохранено') : (r.error || 'save_failed');
if (r.ok) { clDefInit = false; $('cl-acc-form').reset(); $('cl-acc-id').value = ''; $('cl-acc-cancel').classList.add('hidden'); refreshCloudStatus(); }
};
if ($('cl-job-form')) $('cl-job-form').onsubmit = async (ev) => {
ev.preventDefault();
const r = await api('/api/cloud/jobs', { method: 'POST', body: JSON.stringify({
id: $('cl-j-id').value, name: $('cl-j-name').value.trim(), account_id: $('cl-j-acc').value,
local_path: $('cl-j-lpath').value.trim(), remote_prefix: $('cl-j-rpref').value.trim(),
sync_mode: $('cl-j-smode').value, encrypt_mode: $('cl-j-emode').value,
crypt_password: $('cl-j-pw').value, crypt_salt: $('cl-j-salt').value,
exclude_hidden: $('cl-j-exhid').checked, exclude_patterns: $('cl-j-epat').value.trim(),
retain_days: Number($('cl-j-rdays').value) || 0, max_snapshots: Number($('cl-j-maxs').value) || 0,
schedule: $('cl-j-sched').value, sched_hour: Number($('cl-j-shour').value) || 0,
power_guard: $('cl-j-pguard').checked, trusted_ssids: $('cl-j-ssids').value.trim(),
bwlimit_kbps: Number($('cl-j-bw').value) || 0, enabled: $('cl-j-en').checked
}) });
if (r && r.ok) { $('cl-job-modal').classList.add('hidden'); clMsg(tr('Job saved', 'Задание сохранено')); refreshCloudStatus(); }
else { $('cl-j-err').textContent = (r && r.error) || 'save_failed'; $('cl-j-err').classList.remove('hidden'); }
};

const vSDf={sz:22,pos:6,col:'#ffffff',ow:2,oc:'#000000',bo:0,bc:'#000000',pad:8,b:1,f:'sans'};
const vFnt={sans:"system-ui,-apple-system,'Segoe UI',Roboto,'Noto Sans',Arial,sans-serif",rubik:"'KorraRubik',sans-serif",golos:"'KorraGolos',sans-serif",opensans:"'KorraOpenSans',sans-serif",nunito:"'KorraNunito',sans-serif",cond:"'KorraCond',sans-serif",serif:"'KorraLiterata',Georgia,serif",mono:"'KorraMono',ui-monospace,monospace"};
let vFL=0;
const vLFnt=()=>{if(vFL)return;vFL=1;const l=document.createElement('link');l.rel='stylesheet';l.href='/fonts/sub.css';document.head.appendChild(l);};
let vD='',vI=[],vP=null,vM='',vC=null,vO=0,vDur=0,vSA=null,vSubA=null,vU=null,vSB=null,vQ=[],vQB=0,vWkr=null,vNR=0,vEof=0,vST=null,vLS=0,vCues=[],vSO=0,vSS={...vSDf},vCA=null,vCS='off',vSD=0,vSchT=null,vIn=0,vFT=0,vTok=null,vRO=0,vSvB=0,vCT=null,vOT=null,vSST=null,vSOT=null;
try{Object.assign(vSS,JSON.parse(localStorage.getItem('korra_vsub')||'{}'));}catch(_){}
const G=i=>$('vid-'+i),vEl=()=>G('el'),vE=encodeURIComponent,vH=(i,f)=>G(i).classList.toggle('hidden',!!f),vTx=(i,s)=>{G(i).textContent=s;},vMk=(t,c,x)=>{const n=document.createElement(t);if(c)n.className=c;if(x!=null)n.textContent=x;return n;},vAb=a=>{if(a)try{a.abort();}catch(_){}return null;},vAC=a=>!a?'':a.codec==='flac'?'flac':a.codec==='mp3'?'mp3':a.codec==='aac'?'mp4a.40.2':'',vFTm=s=>{s=Math.max(0,s|0);const h=s/3600|0,m=s%3600/60|0,x=s%60,p=n=>(n<10?'0':'')+n;return h?`${h}:${p(m)}:${p(x)}`:`${m}:${p(x)}`;},vET=()=>{const e=vEl();return(vM==='remux'?vO:0)+(e&&e.currentTime||0);},vBA=e=>{const t=e.currentTime||0,b=e.buffered;for(let i=0;i<b.length;i++)if(t>=b.start(i)-.2&&t<=b.end(i)+.1)return b.end(i)-t;return 0;},vMS=()=>window.MediaSource||window.ManagedMediaSource,vPs=(p,b)=>api('/api/video/'+p,b?{method:'POST',body:JSON.stringify(b)}:{method:'POST'}),vSC=k=>{clearTimeout(vCT);const s=G('stage'),e=vEl();if(s)s.classList.remove('vid-idle');if(!k&&e&&!e.paused)vCT=setTimeout(()=>{if(e&&!e.paused&&!G('ctrl').matches(':hover,:focus-within')&&G('sub-pop').classList.contains('hidden'))s&&s.classList.add('vid-idle');},5e3);},vSv=(im,ka,fz)=>{if(!vC||!vC.path||vSvB)return;const nw=Date.now();if(!im&&nw-vLS<5e3)return;const c=fz?0:vET(),e=vEl(),d=vDur||(e&&isFinite(e.duration)?e.duration:0);if(!fz&&!im&&c<.5)return;const o={path:vC.path,pos:(!fz&&d>60&&c>=d*.97)?0:Math.round(c*100)/100,dur:Math.round(d*100)/100,aud:vCA?vCA.id:'',sub:vCS||'off',sub_off:vSO};vLS=nw;if(ka)try{fetch('/api/video/state',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(o),keepalive:1}).catch(()=>{});}catch(_){}else{vSvB=1;vPs('state',o).finally(()=>{vSvB=0;}).catch(()=>{});}},vWk=()=>{if(vWkr){const f=vWkr;vWkr=null;f();}},vCl=ks=>{if(vST){clearTimeout(vST);vST=null;}vSA=vAb(vSA);if(!ks){clearTimeout(vSOT);vSC(1);vH('sub-pop',1);vH('osd',1);vSubA=vAb(vSubA);vTx('sub-box','');}vQ=[];vQB=0;vWk();vSB=null;vNR=vEof=0;const e=vEl();if(e)try{e.pause();e.removeAttribute('src');e.load();}catch(_){}if(vU){try{URL.revokeObjectURL(vU);}catch(_){}vU=null;}vH('spinner',1);},stopVideoPlayback=cl=>{const h=!!vC,D=document;if(h)vSv(1,1,0);vCl(0);if(h)vPs('stop').catch(()=>{});if(cl||!G('modal').classList.contains('hidden')){vH('modal',1);vH('ext-menu',1);if(D.fullscreenElement)D.exitFullscreen().catch(()=>{});vC=vP=null;vM='';if(cl)vLD(vD);}},vWn=m=>{vTx('warn-txt',m);vH('warn',0);};
const vCp=p=>{const v=p&&p.video;if(!v||!v.present)return{ok:1,w:''};const w=v.browser_warn;if(w==='hi10p')return{ok:0,w:tr('H.264 10-bit needs external player.','H.264 10-bit требует внешний плеер.')};if(w==='dovi5')return{ok:0,w:tr('Dolby Vision P5 unsupported in browser.','Dolby Vision P5 не поддерживается.')};if(w==='unsupported_codec')return{ok:0,w:tr('Codec unsupported. Open externally.','Кодек не поддерживается.')};const cs=v.codec_string,MS=vMS(),e=vEl();if(cs){const t=`video/mp4; codecs="${cs}${p.audio&&p.audio.length?', mp4a.40.2':''}"`;if(!(MS&&MS.isTypeSupported&&MS.isTypeSupported(t))&&!(e&&e.canPlayType&&e.canPlayType(t)))return{ok:0,w:tr(`No decoder for ${v.codec.toUpperCase()} (${cs}).`,`Нет декодера ${v.codec.toUpperCase()} (${cs}).`)};}return{ok:1,w:''};};
const vSU=(t,ac)=>{const a=vCA,q=[`path=${vE(vC.path)}`,`t=${t.toFixed(2)}`];if(a&&a.external)q.push(`ext_a=${vE(a.external)}`);else if(a&&a.rel_idx>=0)q.push(`a=${a.rel_idx}`,`acopy=${ac?1:0}`);else q.push('a=-1');if(vP&&vP.video&&vP.video.codec==='hevc')q.push('hevc=1');return'/api/video/stream?'+q.join('&');};
const vHexA=(h,p)=>{const x=(h||'#000000').replace('#',''),n=parseInt(x.length===3?x.split('').map(c=>c+c).join(''):x,16)||0;return`rgba(${n>>16&255},${n>>8&255},${n&255},${(p/100).toFixed(2)})`;},vShd=(w,c)=>{if(!w)return'none';const a=[];for(const[x,y]of[[-w,-w],[0,-w],[w,-w],[-w,0],[w,0],[-w,w],[0,w],[w,w]])a.push(`${x}px ${y}px 0 ${c}`);a.push(`0 ${w}px ${w*2+2}px rgba(0,0,0,.7)`);return a.join(',');},vOsd=m=>{vTx('osd',m);vH('osd',0);clearTimeout(vOT);vOT=setTimeout(()=>vH('osd',1),1400);},vSetSO=(val,osd,ns)=>{vSO=Math.round(Math.max(-60,Math.min(60,val))*10)/10;const s=(vSO>=0?'+':'')+vSO.toFixed(1)+'s';vTx('sc-ov',s);const r=G('sc-or');if(r)r.value=String(Math.max(-10,Math.min(10,vSO)));vTx('sub-cfg',vSO?'Aa '+s:'Aa');vRS();if(osd)vOsd(`${tr('Sub sync','Сдвиг субт.')}: ${s}`);if(!ns&&vC){clearTimeout(vSOT);vSOT=setTimeout(()=>vSv(1,0,0),600);}},vSyncSP=()=>{const fn=vFnt[vSS.f]?vSS.f:'sans';if(vSS.f!==fn)vSS.f=fn;G('sc-fn').value=fn;G('sc-sz').value=vSS.sz;vTx('sc-szv',vSS.sz+'px');G('sc-pos').value=vSS.pos;vTx('sc-posv',vSS.pos+'%');G('sc-col').value=vSS.col;G('sc-ow').value=vSS.ow;vTx('sc-owv',vSS.ow+'px');G('sc-oc').value=vSS.oc;G('sc-bo').value=vSS.bo;vTx('sc-bov',vSS.bo+'%');G('sc-bc').value=vSS.bc;G('sc-pad').value=vSS.pad;vTx('sc-padv',vSS.pad+'px');G('sc-b').checked=!!vSS.b;document.querySelectorAll('[data-vsc]').forEach(b=>b.classList.toggle('act',b.dataset.vsc.toLowerCase()===vSS.col.toLowerCase()));},vSaveSS=nn=>{try{localStorage.setItem('korra_vsub',JSON.stringify(vSS));}catch(_){}vSyncSP();vRS();if(!nn){clearTimeout(vSST);vSST=setTimeout(()=>vPs('sub-style',vSS).catch(()=>{}),600);}};
const vPT=s=>{const m=s.trim().match(/(?:(\d+):)?(\d{1,2}):(\d{1,2})[.,](\d{1,3})/);return m?(+m[1]||0)*3600+m[2]*60+(+m[3])+m[4].padEnd(3,'0')/1e3:-1;},vPC=(tx,out)=>{for(const b of tx.split(/\r?\n\r?\n/)){const l=b.split(/\r?\n/),i=l.findIndex(x=>x.includes('-->'));if(i<0)continue;const p=l[i].split('-->'),s=vPT(p[0]),e=vPT(p[1]||'');if(s<0||e<=s)continue;const t=l.slice(i+1).join('\n').replace(/\{\\[^}]*\}/g,'').replace(/<[^>]+>/g,'').trim();if(t)out.push({s,e,t});}},vRS=()=>{const st=G('stage'),b=G('sub-box'),D=document;if(st)st.style.setProperty('--vs-pos',vSS.pos+'%');const n=vET()+vSO,pv=!G('sub-pop').classList.contains('hidden'),act=vCS!=='off'?vCues.filter(c=>n>=c.s&&n<=c.e):[];if(!act.length&&!pv){b.textContent='';return;}b.textContent='';const sp=vMk('span','vid-sub-txt'),ss=sp.style;if(vSS.f&&vSS.f!=='sans')vLFnt();ss.fontFamily=vFnt[vSS.f]||vFnt.sans;ss.fontSize=vSS.sz+'px';ss.color=vSS.col;ss.fontWeight=vSS.b?'600':'400';ss.textShadow=vShd(vSS.ow,vSS.oc);ss.background=vSS.bo>0?vHexA(vSS.bc,vSS.bo):'transparent';ss.padding=vSS.bo>0?`${Math.round(vSS.pad/2)}px ${vSS.pad}px`:'0';ss.lineHeight=vSS.bo>0?'1.6':'1.35';const list=act.length?act:[{t:tr('Subtitle preview — Sample text','Пример субтитров — Образец текста')}];list.forEach((c,i)=>{if(i)sp.appendChild(D.createElement('br'));c.t.split('\n').forEach((ln,j)=>{if(j)sp.appendChild(D.createElement('br'));sp.appendChild(D.createTextNode(ln));});});b.appendChild(sp);};
const vLSb=async(val,st)=>{vSubA=vAb(vSubA);vCues=[];vCS=val;vSD=0;vRS();const s=val&&val!=='off'&&vP&&(vP.subtitles||[]).find(x=>x.id===val);if(!s)return;const u=s.external?`/api/video/subtitle?ext=${vE(s.external)}`:`/api/video/subtitle?path=${vE(vC.path)}&s=${s.stream_idx}&t=${(st!=null?st:vET()).toFixed(2)}`,ac=new AbortController();vSubA=ac;try{const r=await fetch(u,{signal:ac.signal});if(!r.ok||!r.body)return;const rd=r.body.getReader(),dc=new TextDecoder();let buf='';for(;;){const{done,value}=await rd.read();if(done){if(buf.trim())vPC(buf,vCues);vSD=1;vRS();break;}buf+=dc.decode(value,{stream:1});const k=buf.lastIndexOf('\n\n');if(k>0){vPC(buf.slice(0,k),vCues);buf=buf.slice(k+2);vRS();}}}catch(_){}};
const vPp=()=>{if(!vSB||vSB.updating||!vQ.length)return;let n=0,sz=0;while(n<vQ.length&&(!n||sz+vQ[n].byteLength<=2097152)){sz+=vQ[n].byteLength;n++;}let c;if(n===1)c=vQ.shift();else{c=new Uint8Array(sz);let o=0;for(let i=0;i<n;i++){const x=vQ.shift();c.set(x,o);o+=x.byteLength;}}vQB=Math.max(0,vQB-c.byteLength);try{vSB.appendBuffer(c);}catch(er){if(er&&er.name==='QuotaExceededError'){vQ.unshift(c);vQB+=c.byteLength;const e=vEl();if(!vSB.updating&&e&&e.currentTime>18)try{vSB.remove(0,e.currentTime-15);}catch(_){}if(!vSB.updating)setTimeout(vPp,500);}}},vRx=async st=>{vCl(1);vM='remux';vO=Math.max(0,st||0);if(vCS!=='off'&&!vSD)vLSb(vCS,vO);vTx('m-mode',tr('Remux','Ремукс'));vH('spinner',0);const e=vEl(),MS=vMS(),cs=(vP&&vP.video&&vP.video.codec_string)||'avc1.640028',acS=vAC(vCA),cMt=vCA&&vCA.can_copy&&acS&&!vCA.external?`video/mp4; codecs="${cs}, ${acS}"`:'',useAc=!!(cMt&&MS&&MS.isTypeSupported&&MS.isTypeSupported(cMt)),mt=useAc?cMt:`video/mp4; codecs="${cs}${vCA?', mp4a.40.2':''}"`,u=vSU(vO,useAc);if(!(MS&&(!MS.isTypeSupported||MS.isTypeSupported(mt)))){e.src=u;e.play().catch(()=>{});return;}const ms=new MS(),ac=new AbortController();vU=URL.createObjectURL(ms);if(!window.MediaSource&&window.ManagedMediaSource)e.disableRemotePlayback=true;e.src=vU;vSA=ac;ms.addEventListener('sourceopen',async()=>{let sb,pl=0;try{sb=ms.addSourceBuffer(mt);}catch(_){vCl(1);e.src=u;e.play().catch(()=>{});return;}vSB=sb;sb.mode='segments';sb.addEventListener('updateend',()=>{if(vQ.length)vPp();else if(vEof&&ms.readyState==='open'&&!sb.updating)try{ms.endOfStream();}catch(_){}if(vQB<4194304)vWk();if(!pl){if(e.buffered.length&&e.currentTime<e.buffered.start(0))e.currentTime=e.buffered.start(0);if(vBA(e)>=2||vEof){pl=1;e.play().catch(()=>{});}}});try{const r=await fetch(u,{signal:ac.signal});if(!r.ok||!r.body){vEof=1;vH('spinner',1);return;}const xs=parseFloat(r.headers.get('X-Video-Start'));if(isFinite(xs)&&xs>=0)vO=xs;const rd=r.body.getReader();for(;!ac.signal.aborted;){if(!sb.updating&&e.currentTime>45&&e.buffered.length&&e.buffered.start(0)<e.currentTime-45)try{sb.remove(0,e.currentTime-25);}catch(_){}if(vBA(e)>45){await new Promise(x=>setTimeout(x,200));continue;}if(vQB>8388608){await new Promise(x=>{vWkr=x;});continue;}const{done,value}=await rd.read();if(done){vEof=1;if(e.paused)vNR=1;if(!pl){pl=1;e.play().catch(()=>{});}if(!sb.updating&&!vQ.length&&ms.readyState==='open')try{ms.endOfStream();}catch(_){}break;}if(value&&value.byteLength){vQ.push(value);vQB+=value.byteLength;vPp();}}}catch(_){}vH('spinner',1);},{once:1});};
const vPS=st=>{vH('warn',1);const e=vEl(),da=(vP.audio||[]).find(a=>a.default)||(vP.audio||[])[0],sm=!vCA||(da&&vCA.id===da.id&&!vCA.external);if(vP.direct_play_possible&&sm){vCl(1);vM='direct';vO=0;vTx('m-mode',tr('Direct Play','Прямая'));e.src=`/api/video/direct?path=${vE(vC.path)}`;if(st>3)e.addEventListener('loadedmetadata',()=>{try{e.currentTime=st;}catch(_){}},{once:1});e.play().catch(()=>{});}else if(vP.ffmpeg_available)vRx(st||0);else{vM='ext';vTx('m-mode',tr('External','Внешний'));vWn(tr('FFmpeg unavailable.','FFmpeg недоступен.'));}if(vM!=='remux'&&vCS!=='off'&&!vSD)vLSb(vCS,st||0);};
const vSk=tg=>{const e=vEl(),d=vDur||(e&&isFinite(e.duration)?e.duration:0),t=Math.max(0,d>1?Math.min(tg,d-1):tg);if(vM==='direct'){try{e.currentTime=t;}catch(_){}vSv(1,0,0);}else if(vM==='remux'){clearTimeout(vST);vST=setTimeout(()=>{vRx(t);vSv(1,0,0);},180);}};
const vRP=pos=>{const p=G('resume-pill'),b=vMk('button','btn sm ghost',tr('↺ Start','↺ Сначала'));p.textContent='';b.type='button';b.onclick=()=>{vH('resume-pill',1);vSv(1,0,1);vSk(0);};p.append(vMk('span','',`${tr('From','С')} ${vFTm(pos)}`),b);vH('resume-pill',0);setTimeout(()=>vH('resume-pill',1),8e3);};
const vEx=async k=>{vH('ext-menu',1);if(!vC)return;if(!vTok||vTok.p!==vC.path){const r=await vPs('token',{path:vC.path});if(!r||!r.ok)return toast(tr('Token error','Ошибка токена'),'err');vTok={p:vC.path,u:location.origin+r.url,m:location.origin+r.m3u_url};}const u=vTok.u;if(k==='m3u')location.href=vTok.m;else if(k==='vlc')location.href='vlc://'+u;else if(k==='iina')location.href='iina://weblink?url='+vE(u);else if(k==='infuse')location.href='infuse://x-callback-url/play?url='+vE(u);else try{await navigator.clipboard.writeText(u);toast(tr('Copied','Скопировано'));}catch(_){prompt('URL',u);}};
const vOp=async it=>{vCl(0);vC=it;vP=vTok=null;vFT=vRO=vSD=0;vCS='off';vCues=[];vSetSO(0,0,1);vTx('m-title',it.name||it.path);vTx('m-meta',fmtBytes(it.size||0));vTx('m-mode','…');vH('warn',1);vH('resume-pill',1);vH('modal',0);vH('spinner',0);const ix=vI.findIndex(x=>x.path===it.path);G('prev').disabled=ix<=0;G('next').disabled=ix<0||ix>=vI.length-1;const p=await api(`/api/video/probe?path=${vE(it.path)}`);if(!vC||vC.path!==it.path)return;vH('spinner',1);if(!p||!p.ok)return vWn(tr('Probe failed.','Ошибка анализа.'));vP=p;vDur=+p.duration||+it.dur||0;if(p.sub_style&&typeof p.sub_style==='object'){Object.assign(vSS,vSDf,p.sub_style);vSaveSS(1);}const v=p.video||{},as=G('aud-sel'),ao=(t,vl,ds)=>{const o=vMk('option','',t);o.value=vl;if(ds)o.disabled=1;return o;};vTx('m-meta',[v.height?v.height+'p':'',v.codec?v.codec.toUpperCase():'',v.bit_depth>=10?'10-bit':'',fmtBytes(p.size||0)].filter(Boolean).join(' · '));as.textContent='';(p.audio||[]).forEach(a=>as.appendChild(ao([a.title||a.lang||a.codec.toUpperCase(),a.channels?a.channels+'ch':'',a.external?tr('ext','внеш.'):''].filter(Boolean).join(' · ')||a.id,a.id)));const rA=p.resume&&p.resume.aud;vCA=(rA&&(p.audio||[]).find(a=>a.id===rA))||(p.audio||[]).find(a=>a.default)||(p.audio||[])[0]||null;if(vCA)as.value=vCA.id;vH('aud-sel',!(p.audio&&p.audio.length));const ss=G('sub-sel');ss.textContent='';ss.appendChild(ao(tr('Subs: Off','Субт: выкл'),'off'));(p.subtitles||[]).forEach(s=>ss.appendChild(ao([s.title||s.lang||s.codec.toUpperCase(),s.external?tr('ext','внеш.'):'',!s.text_based?'(img)':''].filter(Boolean).join(' · '),s.id,!s.text_based)));const rS=p.resume&&p.resume.sub;vCS=(rS&&rS!=='off'&&(p.subtitles||[]).some(s=>s.id===rS&&s.text_based))?rS:'off';ss.value=vCS;vSetSO((p.resume&&isFinite(+p.resume.sub_off))?+p.resume.sub_off:0,0,1);const cs=G('chap-sel'),cw=G('seek-chaps'),chs=p.chapters||[];cs.textContent=cw.textContent='';vH('chap-sel',!chs.length);if(chs.length){cs.appendChild(ao(tr('Chapters','Главы'),''));chs.forEach(c=>{cs.appendChild(ao(`${vFTm(c.start)} ${c.title||''}`,''+c.start));if(vDur>0){const m=vMk('div');m.style.left=Math.min(100,c.start/vDur*100)+'%';cw.appendChild(m);}});}const rp=(p.resume&&+p.resume.pos>3&&(!vDur||+p.resume.pos<vDur*.97))?+p.resume.pos:0,cp=vCp(p),go=()=>{vPS(rp);if(rp>3&&!vRO){vRO=1;vRP(rp);}};if(!cp.ok&&!vFT){vTx('m-mode',tr('External','Внешний'));vWn(cp.w);G('try-anyway').onclick=()=>{vFT=1;go();};return;}go();};
const vCr=(d,q)=>{const el=G('crumbs');el.textContent='';if(q){const b=vMk('button','books-crumb-btn',tr('✕ Clear','✕ Сброс'));b.type='button';b.onclick=()=>{G('search').value='';vLD(vD);};el.append(vMk('span','muted',tr('Search','Поиск')),b);return;}const rt=vMk('button','books-crumb-btn','~/Videos');rt.type='button';rt.onclick=()=>vLD('');el.appendChild(rt);let ac='';(d||'').split('/').filter(Boolean).forEach(s=>{ac=ac?ac+'/'+s:s;const p=ac,b=vMk('button','books-crumb-btn',s);b.type='button';b.onclick=()=>vLD(p);el.append(vMk('span','muted','/'),b);});};
const vLD=async dir=>{const q=(G('search').value||'').trim();if(!q)vD=dir||'';vCr(vD,q);const r=await api(`/api/video/list?dir=${vE(vD)}&q=${vE(q)}`);if(!r||!r.ok)return;vH('remux-badge',!r.remux_active);const cr=G('cont-row'),cw=r.continue_watching&&r.continue_watching.length&&!q;cr.textContent='';vH('cont-wrap',!cw);if(cw)r.continue_watching.forEach(it=>{const c=vMk('div','vid-card'),x=vMk('button','vid-card-x','×'),br=vMk('div','vid-prog'),bf=vMk('div');c.onclick=()=>vOp(it);x.type='button';x.onclick=ev=>{ev.stopPropagation();vPs('state',{path:it.path,pos:0,dur:it.dur||0}).then(()=>vLD(vD));};bf.style.width=(it.dur>0?Math.min(100,Math.round(it.pos/it.dur*100)):10)+'%';br.appendChild(bf);c.append(vMk('div','vid-card-t',it.name),x,br,vMk('div','muted',vFTm(it.pos)+(it.dur>0?' / '+vFTm(it.dur):'')));cr.appendChild(c);});const fd=G('folders');fd.textContent='';(r.folders||[]).forEach(f=>{const c=vMk('div','vid-fcard'),po=vMk('div','vid-fposter'),fm=vMk('div','vid-fmeta');c.onclick=()=>vLD(f.path);if(f.poster)po.appendChild(Object.assign(vMk('img'),{loading:'lazy',src:`/api/video/poster?path=${vE(f.poster)}`}));else po.textContent='🎬';fm.append(vMk('div','vid-fname',f.name),vMk('div','muted',f.video_count+' '+tr('videos','видео')));c.append(po,fm);fd.appendChild(c);});const ls=G('list');ls.textContent='';vI=r.items||[];vI.forEach(it=>{const rw=vMk('div','vid-row'),mn=vMk('div','vid-row-main');rw.onclick=()=>vOp(it);mn.append(vMk('div','vid-row-name',it.name),vMk('div','muted',fmtBytes(it.size||0)+(it.pos>3?' · '+vFTm(it.pos):'')));if(it.pos>3&&it.dur>0){const br=vMk('div','vid-prog'),bf=vMk('div');br.style.maxWidth='180px';bf.style.width=Math.min(100,it.pos/it.dur*100)+'%';br.appendChild(bf);mn.appendChild(br);}rw.append(vMk('span','',it.bdmv?'💿':'▶'),mn);ls.appendChild(rw);});vH('empty',(r.folders&&r.folders.length)||vI.length);};
const initVideoTab=()=>{if(!vIn){vIn=1;const e=vEl(),sw=G('seek-wrap'),tp=G('seek-tip'),on=(i,ev,f)=>G(i).addEventListener(ev,f),D=document,fOf=ev=>{const r=sw.getBoundingClientRect();return Math.max(0,Math.min(1,(ev.clientX-r.left)/r.width));},bl=ev=>{ev.target.blur();vSC();};vSyncSP();vSetSO(0,0,1);$('btn-vid-refresh').onclick=()=>vLD(vD);G('search').oninput=()=>{clearTimeout(vSchT);vSchT=setTimeout(()=>vLD(vD),250);};G('close').onclick=()=>stopVideoPlayback(1);G('prev').onclick=()=>{const i=vI.findIndex(x=>vC&&x.path===vC.path);if(i>0)vOp(vI[i-1]);};G('next').onclick=()=>{const i=vI.findIndex(x=>vC&&x.path===vC.path);if(i>=0&&i<vI.length-1)vOp(vI[i+1]);};G('ext-btn').onclick=()=>G('ext-menu').classList.toggle('hidden');D.querySelectorAll('[data-ve]').forEach(b=>{b.onclick=()=>vEx(b.dataset.ve);});G('play').onclick=()=>vNR?vRx(vET()):(e.paused?e.play().catch(()=>{}):e.pause());G('el').onclick=()=>{if(!G('sub-pop').classList.contains('hidden')){vH('sub-pop',1);vRS();vSC();return;}G('play').click();vSC();};G('el').ondblclick=()=>G('fs').click();G('rw').onclick=()=>vSk(vET()-10);G('ff').onclick=()=>vSk(vET()+10);G('mute').onclick=()=>{e.muted=!e.muted;vTx('mute',e.muted?'🔇':'🔊');};G('vol').oninput=ev=>{e.volume=+ev.target.value;e.muted=!e.volume;vTx('mute',e.muted?'🔇':'🔊');};G('spd').onchange=ev=>{e.playbackRate=+ev.target.value||1;bl(ev);};G('aud-sel').onchange=ev=>{const a=(vP&&vP.audio||[]).find(x=>x.id===ev.target.value);if(a){vCA=a;vPS(vET());vSv(1,0,0);}bl(ev);};G('sub-sel').onchange=ev=>{vLSb(ev.target.value);vSv(1,0,0);bl(ev);};G('sub-cfg').onclick=()=>{vLFnt();G('sub-pop').classList.toggle('hidden');vSyncSP();vRS();vSC();};G('sc-x').onclick=()=>{vH('sub-pop',1);vRS();vSC();};G('sc-rst').onclick=()=>{Object.assign(vSS,vSDf);vSaveSS();vSetSO(0,0);};D.querySelectorAll('[data-vso]').forEach(b=>{b.onclick=()=>{const v=+b.dataset.vso;vSetSO(v===0?0:vSO+v,1);};});G('sc-or').oninput=ev=>vSetSO(+ev.target.value,0);G('sc-sz').oninput=ev=>{vSS.sz=+ev.target.value;vSaveSS();};G('sc-fn').onchange=ev=>{vSS.f=vFnt[ev.target.value]?ev.target.value:'sans';if(vSS.f!=='sans')vLFnt();vSaveSS();bl(ev);};G('sc-pos').oninput=ev=>{vSS.pos=+ev.target.value;vSaveSS();};G('sc-col').oninput=ev=>{vSS.col=ev.target.value;vSaveSS();};D.querySelectorAll('[data-vsc]').forEach(b=>{b.onclick=()=>{vSS.col=b.dataset.vsc;vSaveSS();};});G('sc-ow').oninput=ev=>{vSS.ow=+ev.target.value;vSaveSS();};G('sc-oc').oninput=ev=>{vSS.oc=ev.target.value;vSaveSS();};G('sc-bo').oninput=ev=>{vSS.bo=+ev.target.value;vSaveSS();};G('sc-bc').oninput=ev=>{vSS.bc=ev.target.value;if(!vSS.bo)vSS.bo=65;vSaveSS();};G('sc-pad').oninput=ev=>{vSS.pad=+ev.target.value;vSaveSS();};G('sc-b').oninput=ev=>{vSS.b=ev.target.checked?1:0;vSaveSS();};G('chap-sel').onchange=ev=>{if(ev.target.value!==''){vSk(+ev.target.value);ev.target.value='';}bl(ev);};G('fs').onclick=()=>{const st=G('stage');D.fullscreenElement?D.exitFullscreen().catch(()=>{}):st.requestFullscreen&&st.requestFullscreen().catch(()=>{});};['mousemove','pointerdown','touchstart'].forEach(ev=>on('stage',ev,()=>vSC()));on('ctrl','mouseleave',()=>vSC());sw.onmousemove=ev=>{if(vDur>0){const f=fOf(ev);tp.textContent=vFTm(f*vDur);tp.style.left=f*100+'%';vH('seek-tip',0);}};sw.onmouseleave=()=>vH('seek-tip',1);sw.onclick=ev=>{if(vDur>0)vSk(fOf(ev)*vDur);};on('el','play',()=>{vTx('play','⏸');vSC();});on('el','pause',()=>{vTx('play','▶');vSC(1);vSv(1,0,0);});on('el','waiting',()=>{if(vM==='remux'){const b=e.buffered,t=e.currentTime;for(let i=0;i<b.length;i++)if(b.start(i)>t+.01&&b.start(i)<=t+.5){e.currentTime=b.start(i)+.01;return;}}vH('spinner',0);});on('el','playing',()=>{vH('spinner',1);vSC();});on('el','canplay',()=>vH('spinner',1));on('el','ended',()=>vSv(1,0,1));on('el','error',()=>{if(vC){vH('spinner',1);vWn(tr('Playback error.','Ошибка воспроизведения.'));}});on('el','timeupdate',()=>{if(!e.paused&&e.readyState>=3)vH('spinner',1);const c=vET(),d=vDur||(isFinite(e.duration)?e.duration:0);if(d>vDur&&vM==='direct')vDur=d;vTx('time',`${vFTm(c)} / ${vFTm(d)}`);if(d>0){G('seek-fill').style.width=Math.min(100,c/d*100)+'%';if(e.buffered.length)G('seek-buf').style.width=Math.min(100,((vM==='remux'?vO:0)+e.buffered.end(e.buffered.length-1))/d*100)+'%';}vRS();if(!e.paused)vSv(0,0,0);});D.addEventListener('keydown',ev=>{if(G('modal').classList.contains('hidden'))return;const k=ev.key;if(k==='Escape'){if(!G('sub-pop').classList.contains('hidden')){vH('sub-pop',1);vRS();vSC();}else stopVideoPlayback(1);return;}if(ev.target&&/^(INPUT|TEXTAREA|SELECT)$/.test(ev.target.tagName))return;vSC();if(k===' '||k==='k'){ev.preventDefault();G('play').click();}else if(k==='ArrowLeft')vSk(vET()-10);else if(k==='ArrowRight')vSk(vET()+10);else if(k==='f')G('fs').click();else if(k==='m')G('mute').click();else if(k==='g'||k==='G'||k==='[')vSetSO(vSO-(ev.shiftKey?.5:.1),1);else if(k==='h'||k==='H'||k===']')vSetSO(vSO+(ev.shiftKey?.5:.1),1);});window.addEventListener('beforeunload',()=>{if(vC){vSv(1,1,0);try{navigator.sendBeacon&&navigator.sendBeacon('/api/video/stop');}catch(_){}}});}vLD(vD);};

  $('login-form').onsubmit = async (ev) => {
    ev.preventDefault();
    const r = await fetch('/api/auth/login', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: $('login-user').value, password: $('login-pass').value })
    });
    const d = await r.json();
    if (d.ok && d.requires_2fa) {
      $('login-err').classList.add('hidden');
      enterLogin2faStep(d);
    } else if (d.ok) { $('login-err').classList.add('hidden'); showApp(); }
    else {
      $('login-err').textContent = r.status === 429
        ? tr('Too many failed attempts. Wait 60 seconds.', 'Слишком много попыток. Подождите 60 секунд.')
        : tr('Invalid credentials', 'Неверные учётные данные');
      $('login-err').classList.remove('hidden');
    }
  };

  if ($('sec-default-dismiss')) {
    $('sec-default-dismiss').onclick = () => {
      secBannerDismissed = true;
      $('sec-default-banner').classList.add('hidden');
    };
  }
  applyI18n();
  fetch('/api/auth/status').then((r) => r.json()).then((d) => {
    if (d.authenticated) showApp(d);
    else showLogin();
  }).catch(showLogin);
})();
