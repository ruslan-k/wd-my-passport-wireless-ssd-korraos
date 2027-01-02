# Changelog

All notable changes to KorraOS are documented here.

## [1.10.0] — 2027-01-02 (Debrid IMDb Recommendations, Auto Taste Profile, AI Consensus & Re-Rank, Subgenre Filters & Human-Readable Uptime)

- **Debrid Recommendations (`src/korra-webd/korra_debrid_recs.inc`, `webui/debrid/recommended.{js,css}`):**
  - Hidden **`Recommended`** subtab shown **only when configured** in `Debrid → Settings` (lazy-loaded outside the `1 MiB` core WebUI budget).
  - **Direct `api.graphql.imdb.com` 3-Source Pipeline:**
    - **IMDb Similar (`imdb_similar`):** batched `moreLikeThisTitles(first: 10)` with rich metadata (`interests`, `keywords`, `productionBudget`, `metacritic`, `director`), documentary-seed filtering, negative 1–3★ penalties, and **seed–candidate genre-coherence filtering** (17 genre families; drops language-only and generic `Drama`-only cross-genre leaks while preserving same-director shifts).
    - **Auto Taste Profile:** fetches up to 3,000 IMDb `userRatings` (`interests` + `principalCredits` directors), excludes all rated titles across every source, excludes IMDb language/country tags from profile lift & Discovery, and computes empirical-Bayes lift for interests (`n>=3, k=5`) and directors (`n>=2, k=2`).
    - **IMDb Discovery (`imdb_discovery`):** `advancedTitleSearch` on up to 5 pinned or top-lift IMDb interest IDs (`in...`) constrained to `movie`/`tvSeries`/`tvMiniSeries` with niche-adapted vote ranges.
  - **Optional AI Consensus & Re-Rank:** supports 11 providers (`opencode-go`, `opencode-zen`, `openai`, `anthropic`, `gemini`, `openrouter`, `deepseek`, `groq`, `mistral`, `xai`, and `custom`/Ollama with RFC 1918 LAN allowlist), live model listing (`POST /api/debrid/recs/ai/models`) and connectivity test (`POST /api/debrid/recs/ai/test`), OpenCode Go/Zen reasoning budget tuning, **IMDb GraphQL verification of every AI proposal** (hallucinations dropped), and AI re-ranking of the top 60 candidates (`0..10` + short reason).
  - **Unified Consensus, Tuning & UI:** consensus tiers (`3/3 → 2/3 → 1/3`), RRF, taste lift, niche/budget adjustment, Watchlist boost & badge (`+0.35`), universal neutral defaults with Presets, Niche slider, Budget preference, Min Rating/Metascore, clickable Auto Taste Profile chips, pinned/blocked interests, and free-text Taste Notes.
  - **Subgenre Chips, Local Library Awareness & Storage:** multi-line wrapped top-50 IMDb subgenre filter chips sorted by title count (no horizontal scrolling; 3-state `include → exclude (−) → clear`, `localStorage`-persisted) + clickable card genre pills, `~/Videos` scanner (`Hide already downloaded`), atomic `0600` SSD cache (`.korraos/debrid/recs-cache.json`) and dismissed list (`recs-dismissed.txt`) excluded from backups, and 1-click `Search` / `Orig` search in Debrid.
- **Recommendation Quality Tuning (`korra_debrid_recs.inc`):** priority + timeline-strided seed selection (`10★ → 9★ → pinned 8★`, up to 200 movie / 65 series seeds so older favorites are never starved), IMDb Discovery now searches the full taste profile (up to 7 targets, 1 auto-slot per genre family, non-narrative tags such as Documentary/Concert/Stand-Up/Musical excluded from auto-slots unless pinned), junk filtering of concert films, talk/game shows and unwatched-language regional titles, 45-minute candidate runtime floor and a 500-vote floor at niche ≥ 75 (live test: strict anime 6 → 46).
- **Debrid Reliability (`korra-debridd`, `S66korra-debridd`):** full TorBox failure reasons (e.g. SABnzbd `Aborted, cannot be completed`) with delayed re-poll and 160-byte state buffers; 12 s graceful stop in the init script plus `(st_dev, st_ino)`-guarded socket `unlink()` fixing `daemon_not_running` in Search Indexers after restarts.
- **HTTP Client Hardening (`src/korra-webd/korra_music.{h,c}`):**
  - Added `korra_http_req_ex(..., int timeout_sec, bool allow_lan)` with 10s connect timeout, configurable `5..120s` socket/TLS timeout, `EINTR` retry loops on `write()`/`read()` for timed sockets under `SIGCHLD`, and RFC 1918 LAN opt-in for custom local AI servers (keeping loopback, `0/8`, link-local/metadata `169.254/16`, `::1`, and `fe80::/10` blocked).
- **Human-Readable Uptime (`webui/app.js`, `src/korra-webd/korra_remote.inc`):**
  - Formatted uptime as `Xd Yh Zm` (`Xд Yч Zм` in RU) in both the Web UI top bar and Telegram `/status`.
- **CI Coverage:** added `tests/test_korra_debrid_recs.py` to both normal and ASan/UBSan GitHub Actions jobs.

## [1.9.0] — 2027-01-02 (Lightweight Videos Player, Zero-Reencode CMAF Remux, Stremio-Style Subtitles & Self-Hosted Offline Fonts)

- **Dedicated `Videos` Tab (`korra_video.inc`, strictly jailed to `/mnt/data/Videos` / `~/Videos`):**
  - Folder posters, natural episode sorting, live search, Continue Watching strip, chapter markers, and external player handoff (`M3U`, `VLC`, `IINA`, `Infuse`, Copy URL with short-lived single-file tokens).
  - **Direct Play + Zero-Reencode CMAF/fMP4 Remux:** direct playback for browser-native MP4/WebM and live zero-reencode remux (`-c:v copy`, FLAC/AAC/MP3 audio copy when supported or lightweight AAC stereo fallback, `-frag_duration 1000000`, keyframe-aligned seeking via `video_find_keyframe_time()` + `X-Video-Start`, `SO_SNDBUF=512 KiB`, single-contiguous write buffer, single-active-PID process manager, and hardened MSE buffering/eviction).
- **Slim LGPL-Only Buildroot FFmpeg `6.1.5` (`ffmpeg` + `ffprobe`, `3.47 MiB` stripped ARMv7 total):**
  - Built with `--enable-small --disable-network --disable-avdevice --disable-hwaccels --disable-autodetect --disable-gnutls` and H.264/HEVC/VP9/AV1 parsers/decoders for accurate 10-bit/codec metadata and zero DTS monotonicity warnings.
  - Added `0001-matroska-skip-attachments.patch` to skip embedded CJK font attachments (dropping peak RSS from `~142 MiB` to `9–28 MiB`).
- **Subtitles, Stremio-Style Styling, Persistence & 7 Offline Fonts:**
  - External sidecar audio & subtitle auto-discovery (same folder + `Sound*`/`Audio*`/`Subs*`/`Subtitles*`), streaming WebVTT extraction, 5s smooth auto-hiding controls, click-to-play/pause & double-click fullscreen.
  - Live Stremio-style Subtitle Settings & Sync popover (`Aa`): size, bottom position, text color, outline, background/padding, bold toggle, reset, `G`/`H`/`[`/`]` (`Shift` = ±0.5s) sync hotkeys, and top-center OSD pill.
  - Per-video audio track, subtitle track, and sync offset persisted in `.korraos/video/state.conf`; global subtitle appearance persisted across all videos and devices in `.korraos/video/sub-style.json` (`POST /api/video/sub-style` + `GET /api/video/probe`).
  - **7 Self-Hosted Offline Variable WOFF2 Subtitle Fonts (Cyrillic + Latin, weights `400–700`, SIL OFL 1.1, `425.8 KB` total):** `Rubik`, `Golos Text`, `Open Sans`, `Nunito`, `Roboto Condensed`, `Literata`, and `JetBrains Mono` (plus System Default `sans`), lazy-loaded via `/fonts/sub.css` with zero external CDN requests.
- **Soulseek → Last.fm Album Recommendations (`korra_slsk_recs.inc`):**
  - Hidden `Recommendations` subtab shown **only when Last.fm is authorized**; official Last.fm API 2.0 background worker (`user.getTopAlbums`, `user.getTopArtists`, `artist.getTopAlbums`, `artist.getSimilar`) with RAM status (`/run/korra-slsk-recs.status`), zero-I/O `?status=1` progress polling, and `0600` SSD cache/dismissed files (excluded from backup, zero secrets persisted).
  - 4-tier local owned deduplication (`Downloads/Soulseek`, `.incomplete`, `music.idx`, scrobbled albums) with Unicode NFD/diacritic/homoglyph/mixed-script/Cyrillic→Latin normalization, edition/year/bilingual-alt stripping, collaboration splitting, self-titled & artistless-folder guards, and pre-normalized 32-bit character-mask / bounded Levenshtein matching (`~11k` owned entries × 60 items in `<100 ms`).
- **Soulseek UI Polish (`webui/app.js`, `webui/app.css`):**
  - Persistent folder/file queue state (`slskQueuedDirs`, `slskQueuedFiles`, `slskTransferMap`) surviving 3-second search poll updates across Search, Wishlist, and Browse Shares, live `Queuing… i/N` progress, distinct green `✓ Queued (N)` / `✓ In queue` / `✓ Already exists` and retryable error states, transfer cancel/clear sync, and instant optimistic loading state on Recommendations refresh/period switches.
- **Browser-Side LGPL WASM Legacy Video Decoder (`src/korra-video-wasm/legacy_dec.c`, `webui/video/wasm-player.js`, `webui/video/legacy-dec.wasm`):**
  - Offloads legacy video codecs (`mpeg4`/XviD/DivX, `mpeg2video`, `mpeg1video`, `h263`, `mjpeg`, `vc1`, `wmv3`) to a `633 KiB` LGPL-2.1 FFmpeg `6.1.5` WASM Web Worker (zero server CPU video transcoding), including `delay_moov` / `dvc1` atom support and WebGL rendering for 1080p Blu-ray VC-1.
  - PTS-aligned `AudioContext` scheduling with gapless stitching, continuous background-tab playback (`src.onended` + worker pump + `250 ms` timer + `visibilitychange`), freeze/underrun re-anchor, fixed pause/resume/speed changes, and bounded MP4 demux backpressure (`<= 60` in-flight/queued frames).
- **Online Subtitles (`src/korra-webd/korra_video_subs.inc`, `webui/video/sub-tools.js`):**
  - Built-in online subtitle search & download via **OpenSubtitles.com REST API v1** with keyless **Stremio OpenSubtitles v3 / Cinemeta** fallback, homonym movie-match switcher pills, 2-layer deduplication, and `0600` credentials excluded from backups.
- **Multi-Point, Multi-Scale Auto Subtitle Sync (`src/korra-webd/korra_video_sync.inc`, `webui/video/tinyasr-sync.js`):**
  - **Auto (VAD):** native C 8 kHz dialogue-isolated center-channel extraction (5.1 `FC/(FC+surround)` with silent-FC fallback, stereo mid/side, mono fallback) + 50 Hz linear FFT correlation across 7 standard FPS scales (`±120 s` lag) and SDH cue filtering; enabled Buildroot FFmpeg `pcm_s16le` encoder/muxer + `wav` muxer.
  - **TinyASR (WASM, optional on-demand):** user-downloaded `EN/RU/UK` TinyASR packs (`TelegramMessenger/TinyASR`, not bundled in firmware) running in a browser Web Worker with IDF + bigram multi-scale alignment.
  - Live `offset` + `scale` preview, fixed `Apply offset` sign, `Save .srt`, `Cache-Control: no-store` on `/api/video/subtitle`, and widened `sub_off` clamp (`±300 s`).
- **Videos Remux & UX Polish (`korra_video.inc`, `webui/video/player.js`):**
  - `-threads 2` remux (`23.1 → 33.4 Mbps`, `+44%`) with `2 s` GOP-aligned fragments, proactive MSE `SourceBuffer` eviction in `updateend`, `4 s` start / `8 s` rebuffer hysteresis / `60 s` buffer-ahead, gap jump, and slow-link/tunnel toast.
  - Removed redundant `~/Videos` prefix/badge from Videos navigation (`Films`, `TV Shows` start at root with `← Back`) and replaced static subtitle preview sample text with real active subtitles.
- **Wi-Fi AP Passphrase Control & Smart Warning (`korra-net`, `korra-webd.c`, `webui/index.html`, `webui/app.js`):**
  - Added `korra-net set-ap-pass`, `POST /api/network/ap-pass`, and a matching `.field`/`.actions` form in `Network → Wi-Fi & AP` to change the fallback AP passphrase (8–63 chars).
  - `is_default_ap_pass()` suppresses the default-AP warning when STA home Wi-Fi uplink is connected or local `hostapd` is inactive.
- **Unified WebUI Form Styling (`webui/index.html`, `webui/app.css`, `webui/video/video.css`):**
  - Fixed unstyled `#vid-search` (`Search videos...`), `#cl-pkce-in` (Cloud Backup OAuth PKCE), and Online Subtitles API key (`cKey`); removed 19 redundant inline `<select>` styles; added a zero-specificity `:where(...)` safeguard (preserving compact `.fm-sel`/`.vid-sel`/`.br-sel`/`.ab-rate-sel` heights) and uniform `:focus` / `:focus-within` accent rings.
- **Files Dual Panel Mode (`webui/files/dual.{js,css}`):**
  - Solid Explorer-style split dual-pane manager (`Alt+2` toggle, independent left/right SSD/SD navigation, copy/move/swap between panes, lazy-loaded outside the core WebUI budget).
- **Debrid Additional Search Indexers (`src/korra-debridd/search.inc`, `src/korra-webd/korra-webd.c`, `webui/app.js`):**
  - Native direct JSON search & probe support for **Knaben**, **Torrents-CSV**, and **TheRARBG** with 64-bit sizes, UTF-8 `\uXXXX` decoding, category mapping, and infohash deduplication.
- **Debrid Direct IMDb Watchlist / Public Lists (`src/korra-webd/korra_debrid_imdb.inc`, `webui/debrid/watchlist.{js,css}`):**
  - Direct `api.graphql.imdb.com` integration (`ur...` watchlists and `ls...` public lists or IMDb URLs) configured in `Debrid → Settings`, hidden `Watchlist` subtab until configured, `0600` SSD cache with 30-day monthly auto-sync + manual `Refresh`, type/sort/live filters, and 1-click `Search` / `Orig` search in Debrid.
- **CI Coverage:** added `tests/test_korra_video.py` (with `ffmpeg` installed), `tests/test_korra_slsk_recs.py`, and `tests/test_korra_imdb_watchlist.py` to both normal and ASan/UBSan GitHub Actions jobs; raised lazy WebUI total budget to `6 MiB` (`core < 1 MiB`).

## [1.8.0] — 2026-12-29 (Remote Access: Tailscale + Funnel, Cloudflare/Pinggy Quick Tunnels, Telegram Alerts/ChatOps & Telegram 2FA)

- **Remote Access Without Public IP (`Network → Remote Access`):**
  - **Tailscale `1.106.6` (`userspace-networking`, `S68korra-tailscale` & `korra-tailscale`):** runs unprivileged (`uid=korra`, `GOMEMLIMIT=32MiB`) with zero kernel `TUN` requirement on vendor Linux `3.10.24-rtk-nas`. Supports interactive browser login (`AuthURL`), reusable/ephemeral `tskey-auth-...` key login, custom Tailnet hostname, MagicDNS HTTPS Serve (`unix:/run/korra-webd-tunnel.sock`), and optional pause-on-battery hook.
  - **Tailscale Funnel (Public HTTPS Without Timeout or Custom Domain):** on-demand free public HTTPS link (`https://<node>.<tailnet>.ts.net`) backed by Let's Encrypt with **no timeout by default** (or optional 1h–24h TTL), zero HTTP 429 rate limits, and zero 100 MiB upload cap. Controlled from Web UI or Telegram (`/funnel on [min|h]`, `/funnel off`, inline `🛑 Закрыть Tailscale Funnel` button). Detects `Tailscale-Funnel-Request` (stripping `Tailscale-User-Login` on public requests, reporting `remote_kind: "tailscale_funnel"`), preserves active Funnel across config saves, and validates `X-Forwarded-Host` (both Host allowlist and CSRF `Origin`/`Referer`) strictly on the private `0660 root:korra` Tailscale Unix socket.
  - **Quick Tunnels (`korra-cloudflared` + `S68korra-cloudflared`):** on-demand temporary public HTTPS links via **Cloudflare Quick Tunnel `2026.12.2`** (`*.trycloudflare.com` proxied to loopback `127.0.0.1:8088` with strict ephemeral `Host:` allowlist and inactive-`503` fail-closed guard) with **automatic Pinggy Free (`dbclient` SSH/443) fallback** when `trycloudflare.com` returns HTTP `429`, selectable provider (`auto` / `cloudflare` / `pinggy`), clean error extraction, configurable auto-stop TTL timer, and battery pause hook.
- **Native Telegram Alerts, Health Monitor & ChatOps Bot (`korra-tgd` & `S69korra-tgd`):**
  - Lightweight native C daemon (`libcurl`, unprivileged `uid=korra`, zero extra SSD writes during idle) with Unix IPC (`/run/korra-tgd.sock`), ring-buffer retry queue, deduplication/cooldown, and native CLI modes (`--send`, `--reload`, `--ctl`, `--status` — zero `netcat` dependency on BusyBox).
  - Real-time notifications across 7 configurable categories (Power/Battery, Thermal/Overheat, SSD/SMART/Space, Security/Logins/Bruteforce, Services/Syncthing, SD/USB Import, Tasks) plus optional dedicated `CHANNEL_ID` for status alerts.
  - Interactive owner-only ChatOps bot (`CHAT_ID`-locked): `/status`, `/funnel on|off`, `/cf on [min|h]`, `/cf off`, `/ts on|off` (`/tunnel`), `/logout` (kills all web sessions & trusted browsers), `/alerts`, and `/help`, with inline stop buttons (`ts:funnel_off`, `cf:stop`).
- **Telegram Two-Factor Authentication (`System → Telegram & 2FA`):**
  - 1-tap Telegram Push **✅ Approve / ❌ Deny & Block** (128-bit 32-char hex `challenge_id` keeping `callback_data <= 44` bytes within Telegram's 64-byte limit; explicit Deny bans the offending client IP for 15 minutes) + 6-digit OTP fallback.
  - **8 offline single-use backup recovery codes** (salted SHA-256 stored in `0600` `/config/korraos/2fa.conf`), policy selector (`remote_only` vs `always`), **Trusted Browser** cookies (`HttpOnly; Secure; SameSite=Strict`, revocable individually or all-at-once), and hardware recovery integration (`korra-net-reset` clears `2fa.conf`/`2fa_trusted.conf` and disables internet tunnels before resetting the admin password).
- **Security, Hardening & UI Polish:**
  - **Remote Attack-Surface Controls:** per-tunnel policies (`ALLOW_WEBDAV`, `ALLOW_MEDIA`, `ALLOW_ADMIN_OPS=0` default blocking OTA/SSH/Firewall/Power/Backup/Remote config writes over internet tunnels), default-password guardrail refusing internet tunnels while `"korra"` is active, per-client `CF-Connecting-IP`/`X-Forwarded-For` brute-force lockout isolation, and strict exclusion of `telegram.conf`, `2fa.conf`, `2fa_trusted.conf`, `tailscale.conf`, and `cloudflare.conf` from `/api/system/backup`.
  - **Admin Password Confirmation:** added **Confirm New Password** (`#pw-new2` / `confirm_password`) field and server-side validation to **System → Security**.
  - **BusyBox Compatibility & CI:** replaced `timeout` calls in `korra-tailscale` with a POSIX `run_with_timeout` helper, ran `tailscale` CLI directly as root (`SO_PEERCRED uid==0`) while keeping `tailscaled` unprivileged (`uid=korra`), and added `tests/test_korra_remote_2fa.py` (`T1`–`T11` including 64-byte `callback_data` validation) to both normal and ASan/UBSan CI jobs.

## [1.7.0] — 2026-12-20 (OpenSubsonic 1.16.1, Offline Radio Engine, Homonym-Safe Enricher & ListenBrainz Scrobbling)

- **Music → Native OpenSubsonic 1.16.1 REST API (`/rest/*`) inside `korra-webd` (0 extra daemons, ~0 permanent RAM):**
  - Streams, browses, searches, stars, scrobbles, manages `.m3u8` playlists, and syncs/pins music strictly from the primary `Music` folder (`root_idx == 0`, excluding `Downloads/Soulseek`) for DAPs & OpenSubsonic clients (`fiio-m6-gabagoolOS`, Symfonium, Feishin, Tempo, Amperfy) directly over zero-copy mmap `music.idx` with forked HTTP `Range` streaming and embedded/folder cover art.
  - Added fast incremental sync manifest endpoint `GET /rest/korraSyncManifest.view` (`KSM1` TSV directly from mmap `music.idx`, optional subfolder `path` filter, strict traversal rejection) and album-level radio catalog sync endpoint `GET /rest/korraRadioCatalog.view` (`KRC1` TSV with `since=<ver>` conditional check, moods, Top-100 genres, and homonym-safe per-album styles/moods/similar artists) for full Wi-Fi library & offline radio sync to `fiio-m6-gabagoolOS`.
  - Fixed `music.idx` filename indexing to preserve track filenames longer than 128 bytes without truncation.
  - Strictly authenticated via revocable **`subsonic`** App Passwords (**System → Security → App Passwords → OpenSubsonic**), supporting OpenSubsonic `apiKeyAuthentication` (automatic `code 41` → `getOpenSubsonicExtensions` → `apiKey` negotiation over both LAN HTTP and HTTPS), `formPost`, `enc:<hex>` and Basic auth, without storing plaintext secrets on SSD.
- **Offline Radio Engine (`korra_radio.inc`) — Artist Radio, Style/Era Radio & Mood Radio (`Music` folder only):**
  - Extended `music.idx` (v2, automatic background migration on existing installs) to extract multi-value `Genre`/`Style`, `Mood` (`TMOO` / `MOOD` / `TXXX:MOOD`), and `BPM` (`TBPM` / `BPM` / `tmpo`) tags from MP3, FLAC, OGG/Opus, and M4A, decoding numeric ID3v1/Winamp genre IDs and keeping Mood Radio strictly mood-only.
  - **Artist Radio** (`getSimilarSongs2` / `getArtistInfo2` / `/api/music/radio?mode=artist`): scores artist similarity via TF-IDF cosine over multi-token genres/styles, Mood Jaccard overlap, Gaussian Era & BPM proximity, collaboration/shared-folder boost, starred boost, recent-play cooldown, and diversity-preserving interleaving (≥3-track artist separation), with instant search autocomplete across all Music artists in Web UI (no 400-artist cap).
  - **Style / Era Radio & Mood Radio**: curated Top 100 genres sorted alphabetically A–Z (filtering single-album/label/catalog noise on libraries ≥30 albums), era year range filter, and 10 built-in moods plus custom `TMOO`/`MOOD` stations exposed via `getRandomSongs?genre=Mood:<slug>` and virtual pinnable playlists `pl-mood-<slug>`.
- **Album-First Homonym-Safe Radio Metadata Enricher (`korra_music_enrich.inc`):**
  - Optional background enrichment (`POST /api/music/radio/enrich`, incremental cache `.korraos/music/radio-meta.tsv`, never modifies audio files) anchored per album (`folder_id` + `artist + album + year + tracklist`) using 100% free keyless sources (**Deezer Album/Related/BPM**, **MusicBrainz `release-group` & MBID Artist tags**, **ListenBrainz Similar Artists & keyless MBID tags**, **Bandcamp album tags** with location/format noise filter, **TheAudioDB** styles/moods/MBID fallback) plus optional free Discogs token.
  - Only splits artist profiles when `≥2` distinct MusicBrainz UUIDs exist for a name (avoiding duplicate entries while cleanly separating true homonyms such as `Celeste [Black Metal]` vs `Celeste [Soul]` and `Whitehorse [Sludge]` vs `Whitehorse [Indie Folk]`) and enforces a **Tag-Coherence Gate**.
  - Durable auto-resume across battery pauses, offline drops, and daemon reboots (`.enrich-want` marker + resumable `Re-enrich All` via `force_before_ts`), with volatile progress kept in RAM (`/run/korra-radio-enrich.status`, 0 SSD writes) and `radio-meta.tsv` saves batched every 25 albums (or 90s).
- **Instant Radio Tab Loading (`korra_radio.inc`, `korra_subsonic.inc`):**
  - Replaced `O(N²)` style/mood deduplication loops with `O(1)` open-addressing hash tables and per-album caches, added a stat-keyed RAM response cache (`< 1 ms` warm hit) for `/api/music/radio/options`, and added stale-while-revalidate `localStorage` rendering in Web UI for instant tab reload.
- **Read-Only SD Card Browsing & Unmount in Files & Photos + SD/USB Import Reliability (`korra-import`, `korra-webd`, `korra_photos.inc`):**
  - Added **SSD / SD Card** switcher, **Read-only** mode, and **⏏ Unmount SD** button to both **Files** (`?root=sd`) and **Photos** (`?source=sd`, zero-copy RAW/EXIF previews backed by an ephemeral RAM SQLite index at `/run/korra-sd-photos.sqlite` — 0 SSD/SD writes; write/delete endpoints blocked with `403`).
  - Guaranteed automatic unmount of `/mnt/sd` (and RAM index cleanup) whenever `korra-import` completes or exits, even if the card was mounted beforehand for browsing, while safely blocking manual unmount during an active import (`import_running`).
  - Fixed BusyBox `stat` omission (`ls -ln` O(1) size lookup), added explicit `tee` exit-code + exact byte-size + SHA-256 verification before atomic move, bounded SD helper exec timeouts, probed sector 0 before `ufsd` mount (avoiding unmounted `blkid` I/O), capped RTD1195 `rtksd` queue (`max_sectors_kb=64`, `read_ahead_kb=128`) with automatic remount recovery (`ufsd: media removed`), and skipped macOS/Windows junk files.
  - Added SHA-256-verified in-RAM `rtksd_mod.ko` compatibility patch in `S05korra-modules` (0 SSD writes, no vendor binary redistributed, opt-out via `/etc/korraos-sd-sdr104`): drops only `MMC_CAP_UHS_SDR104` (`0x80078007` → `0x80038007`) and caps `f_max` to `100 MHz` (keeping `1.8 V` `SDR50`, `PAD_DRIVE=0x3f`, and full 32×32 `CMD19` TX/RX phase tuning — rescuing 128 GB & 256 GB UHS-I SDXC cards that fail under stock `SDR104` at **28–36 MB/s** with 0 errors) and increases hotplug debounce in `rtk_crsd_plug_timer` from `1 ms` to **`400 ms`**.
- **Native ListenBrainz Scrobbling (`Music` folder only, excluding `Downloads/Soulseek`):**
  - Native GnuTLS/HTTP ListenBrainz API v1 client (`GET /1/validate-token`, `POST /1/submit-listens` for `playing_now`, `single`, and `import` batches up to 50) with `0600` token storage excluded from backups and wall-clock playback tracking in Web UI (works cleanly in background tabs and on short tracks).
  - Persistent `flock`-synchronized offline queue (`.korraos/music/lb-queue.tsv`, up to 2,000 listens) with non-blocking background auto-flush on reconnect, optional OpenSubsonic scrobble forwarding, and dedicated Settings card in Web UI (EN + RU).
- **Testing & UI Polish:**
  - Added `tests/test_korra_subsonic.py` (`T1`–`T6`: OpenSubsonic auth/streaming/manifest, Radio, Album-First homonym enrichment + auto-resume, ListenBrainz scrobbling & offline batch queue) to normal and ASan/UBSan CI jobs; fixed multi-digit track-number alignment (`tabular-nums`) in Music track tables.
- **Firmware Hardening, RAM/SSD/Battery Optimization & Buildroot Image Pruning:**
  - **Security & OS (Wave C Deep Audit):** isolated `korra (UID 200) ↔ root` privilege boundary (`3775 root:korra` sticky `/mnt/data`, `0711 root:root` `/mnt/data/.korraos`, `chown -Rh` symlink-safe init scripts, root-owned `0600` `/config/korraos/syncthing.conf`, `0755 root:root` `/run/korra-logs/`, `O_NOFOLLOW | O_NONBLOCK` regular-file config readers, `0710` `/config/korraos` preservation, `/bin/busybox` SUID stripped to `0755`, IPv6 redirects disabled, and Samba runtime `msg.sock` moved to `/run/samba`); enforced fail-closed Ed25519 OTA verification on Slot A (`SIG_OK=0`, static `/sbin/korra-ota-verify` synced via `korra-sync-slota`, pre-`mke2fs` archive checks, and HTTP unsigned OTA disabled); jailed all service directories (`Books`, `Knowledge`, `Photos`, `Soulseek`, `Debrid`, `Music`) inside `/mnt/data` with symlink-escape and dot-dir guards; stripped `Authorization` on `HTTPS → HTTP`/cross-port redirects, blocked loopback/link-local & public→LAN redirect SSRF in `debrid_http.c` (preserving direct LAN indexers) and enforced `--proto =https --proto-redir =https` on Knowledge `curl`; hardened browser `<form>`/`Sec-Fetch`/`Referer` CSRF, added HTTP CSP `sandbox` on `/zim/` and `.svg` photo previews, protected login lockouts & KOReader registration rate/count limits, and added RFC 6762 §11 same-subnet source filtering in `korra-mdnsd` (`tests/test_korra_security_v2.py`).
  - **Security & OS (System & Recovery):** eliminated root sourcing of `korra`-writable `slsk.conf` (`S65korra-slskd`), mounted `/config` with `nosuid,nodev,noexec,commit=30` (`S10korra-config`), restricted `/sys/kernel/debug` to `0700` (`S15korra-hwd`), added `/usr/sbin/korra-net-reset` for stock-style hardware button recovery (**Power + SD Copy ~10 s**, MCU `0x07` — resets Web UI password back to `korra`, unlocks STA firewall, and restores default AP `KorraOS` / `korraos1234` with zero loss of `/mnt/data`, SSH keys, App Passwords, or service configs; documented in `docs/UART_AND_RECOVERY.md`), added IPv6 `default-deny` firewall rules with stateless fallback for Linux `3.10.24-rtk-nas` (`korra-fw`), fixed `korra-zram` BusyBox `stat` omission & post-mount swapfile activation, and fixed `minify-webui.py` regex-inside-`${...}` template scanning.
  - **Native C Daemons & Streaming I/O:** fixed partial `write()` handling + 4 MiB `POSIX_FADV_DONTNEED` eviction in `korra-slskd` and `korra-ota-verify`, added POSIX `cfmakeraw`/`cfsetispeed`/`cfsetospeed` UART setup (glibc 2.41 compatibility), `SOCK_CLOEXEC`/`O_CLOEXEC`, `O(1)` Syncthing PID caching and CPU1 battery pinning in `korra-hwd`, added 64-bit SNTP nonce verification & Year-2038 guard (`korra-sntp`), fixed >64 KiB `.cbz`/`.cbr` page-size probing (`korra_books.c`), and reused persistent `ZSTD_DStream` in `korra_zim.c`.
  - **RAM, Battery & SSD Endurance:** dropped total system RAM from ~84 MiB → ~49 MiB and `korra-webd` `VmRSS` to ~3 MiB via `M_ARENA_MAX=2`, compact `g_radio_meta` arena + 180s idle reap, `<= 48 KiB` static gzip cache cap, single-process Syncthing (`STMONITORED=1`, `GOGC=40`, `ionice -c 3`, rotated 256 KiB log), `O(1)` FNV-1a Subsonic hash tables, persistent read-only photo thumbnail SQLite handle + 0-WAL-write incremental scans, non-blocking forked workers for Debrid/Music/RAW originals, 60s `fsync()` progress throttling, `poll(..., -1)` idle sleep in `korra-mdnsd`/`korra-debridd`, `S02klogd` removal, `noop` SSD queues + dampened `ondemand` governor, `smartctl -P ignore` + hourly battery SMART throttle, and isolated-AP empty `dhcp-option=3` (keeps smartphone 4G/5G active).
  - **Web UI & Buildroot Image (`44.1 MB → 41.3 MB`):** trimmed minified Web UI core under 1 MiB (`919 KiB`), closed reader/lightbox/MapLibre WebGL memory leaks, added keyed `AbortController`, visibility-change book progress flush, ListenBrainz `root === 0` guard, batched Soulseek browse rendering, and mobile zoom/player fixes; enabled `stat`/`fstrim`/`flock`/`ionice`/gzip-xz `tar` in BusyBox, wired `libcurl --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt`, slimmed Samba 4 and pruned unused CLI/daemon bloat (`parted`, `hdparm`, `smartd`, `nmbd`, `winbindd`, `rpcclient`, `smbclient`, docs/manpages) while keeping `rsync` and all active tools.

## [1.6.0] — 2026-12-19 (Native Photos & RAW Viewer, Lastbook Library, Disk Usage Analyzer & 24h Telemetry)

- Native Photos & Zero-Copy Camera RAW gallery (`SQLite` index, lightbox, lossless ±90° rotation, jailed folder delete), Baobab-style Storage Disk Usage Analyzer (Sunburst & Treemap with incremental cache), 24h multi-sensor Temperature & Network Speed RAM charts, native ZIP64 Lastbook extraction & inline HTML/PDF/ZIM reader with bounded ZIM LRU RAM eviction, Ed25519 OTA signing (`korra-ota-verify`) with downgrade guard, DNS rebinding protection, and SD/USB Import live polling.

## [1.5.0] — 2026-12-15 (Native indexer search, Debrid settings overhaul, durable Knowledge queue)

- **Passwords → Versions:** keep up to 30 previous encrypted KeePass files directly beside each database in `<folder>/.korra-vaults/<database>/<revision>.kdbx` (hidden from WebDAV and Files, readable by Syncthing in shared folders as `0750`/`0640`). Restore a snapshot with SHA-256 verification without losing the version it replaces. Changes from WebDAV, Files and external writes to discovered vaults are tracked.
- **Books → OPDS-PSE & Komga API:** added OPDS-PSE page streaming (`/opds`, `pse:count`, `pse:lastRead`, `/opds/stream/<id>/{pageNumber}`) and a Komga REST API subset (`/api/v1/*`, `/api/v2/*`) for Mihon, Koharia, CDisplayEx (with image dimensions), Komelia, and Lagrange Reader (including `?zero_based=true` page streaming and PDF catalog/download/progress support), backed by a revocable **Komga** app password (`Basic` + `X-API-Key`) and shared reading progress across Komga clients, OPDS-PSE, KOReader Sync (`partialMD5`) and the built-in web reader.
- **System → Security & TLS:** fixed the Firewall status card staying on `Loading…` (`renderFirewall` called undefined `renderKv` instead of `fillKv`).
- **Search indexers directly from Debrid → Downloads.** A native Torznab/Newznab/Apibay search built into `korra-debridd` (no extra daemon or port) fans out to all configured indexers with per-source limits, a shared deadline, deduplication and seed ordering. Results offer one-click *Download via Debrid*.
- **Add and manage indexers like Prowlarr, without Prowlarr.** A searchable catalog (direct YTS, Nyaa, AnimeTosho, generic Torznab/Newznab and 20+ usenet presets) with editable fields and a **Test** button that probes the exact feed before saving. Direct sources need no external service; existing Prowlarr proxy entries keep working.
- **RuTor and RuTracker:** search RuTor directly or add RuTracker for offline search. Its SQLite FTS5 cache checks Yandex Disk daily for a new CSV export, verifies the archive SHA-256 and keeps the last working index during updates. Allow 3 GiB free on the data drive for an import. The export does not include live seeder counts.
- **TorBox NZB downloads:** fetch Newznab grabs on the device and upload the NZB as a file instead of submitting a web link. Reject invalid responses and keep URL parameters out of filenames.
- **Search filters:** changing the sort order or filters now updates loaded results without another search. Reset restores the original list. Settings rows filter instantly by name/type/protocol and direct-vs-Prowlarr; saving always persists the full set.
- **Private by default:** the Torznab listener moved from a loopback TCP port to a mode-0600 Unix socket (`debrid.conf.sock`); the loopback-port setting is gone. Keys never leave the device; status exposes `has_key` only, and a blank key keeps the stored one.
- **Supported Debrid Services shows only configured services** with all eight providers still available through **Add**; removal moved to a confirmed **×** control aligned at phone and desktop widths.
- **Knowledge downloads survive restarts.** The active transfer is the first durable queue record, a supervisor owns an `fcntl` lock and survives `korra-webd` restarts and crashes, cold boots resume `.part` files via verified HTTP ranges, manual pause persists, and FIFO order is kept. Installed packs no longer show *Add to Queue*.
- **Apibay empty-search fix:** its `No results returned` placeholder row (all-zero info-hash) is no longer rendered as a downloadable result.
- **UI alignment pass:** buttons and fields share one 38px control height across Debrid, Files, Soulseek, Music, Vault, Knowledge and System, in EN and RU, from 360px to desktop; provider capability badges render uniformly active (TorBox shows Torrent/Magnet/Web/NZB all highlighted).
- Coverage: `test_korra_search.py`, extended debridd/knowledge suites (T12–T16, durable-queue scenarios) run in both normal and ASan/UBSan CI jobs.

## [1.4.0] — 2026-12-15 (Audiobookshelf clients)

- Connect compatible players directly to the Audiobooks library. Browse and search, fetch covers, stream with byte-range seeking and download individual audio files. No separate Audiobookshelf server is required.
- Create a separate **Audiobookshelf** app password for each client. Revoking it invalidates that client’s tokens. Admin, OPDS and WebDAV credentials do not grant access to this API.
- Share playback positions with the built-in web player. The API also syncs offline progress, completion status and bookmarks between clients.
- Read embedded chapters and audio metadata, including duration from WebM headers. Skip zero-byte tracks in both views without deleting files.
- This is a REST API subset for direct playback, not a full Audiobookshelf server. OpenID and transcoding are not supported.

## [1.2.0] — 2026-12-14 (Adaptive Battery Power Profile, Live Resource Telemetry, Boot Health Checks & Deferred TRIM)

### Added & Improved
- **Adaptive Battery Power Profile (`korra-hwd` + `korra-slskd` + `korra-debridd` + `korra-webd`):**
  - Automatically switches between **USB / normal** and **Battery saver** profiles via `/run/korra-on-battery` using physical VBUS state (`charging || ac_present`, fixed so STM32F0 `bat_protect_paused` above charge limit never masks battery discharge on unplug).
  - On battery: widens CPUfreq `ondemand` `sampling_rate` (`50 ms → 150 ms`), pins Syncthing worker threads to CPU 0 (keeping CPU 1 free) while reporting active local hashing (`local_scan`) so idle auto-poweroff does not interrupt a scan, defers background `inotify` Music/Books rescans until USB power, and lowers Soulseek concurrent connecting-peer cap (`16 → 4`).
  - Added opt-in **Hold new Debrid downloads and Soulseek requests at ≤20% on battery** (`/config/korraos/pause-low`, `/run/korra-pause-low`, included in config backups) exposed in **System → Power & Time** (`POST /api/system/resources`).
- **Live Telemetry & Diagnostics (Dashboard, Storage, Network, Syncthing & Soulseek):**
  - Added on-device 12h RAM battery history ring buffer (`/run/korra-battery-history` in `korra-hwd`, zero flash writes, auto-resets on USB ↔ battery switch, survives reloads & daemon restarts) exposed via `GET`/`POST /api/system/resources` alongside CPU ticks, per-process RSS/CPU, SoC temperature (`thermal_zone0`), SSD read/write counters, and power profile state, rendered on **Dashboard** with a compact `28px` area-filled battery trend sparkline, `Battery remaining` ETA (`≥3m & ≥2%` or `≥10m & ≥1%`), SSD throughput, and collapsible process list.
  - Added Wi-Fi link **RSSI / PHY bitrate / channel width** (`20/40/80 MHz` from `chbw_info`) and system **TCP retransmits** in **Network** (`korra-net status`).
  - Added hourly RAM-only SMART sampling (`korra-storage sample`, cron `:05`) showing **24h bytes written** and **6h temp/wear history** plus **Last successful TRIM** timestamp in **Storage**.
  - Added **Syncthing** 30s static-config caching on `?poll=1` auto-polls (keeping connection/transfer stats live), live `↓`/`↑` transfer rates, remaining bytes/files, opt-in `scanProgressIntervalS` hash progress (`FolderScanProgress`), `ignorePerms` folder toggle, and accurate `Out of Sync (XX% · peer offline)` / `Failed Items` folder badges instead of `Up to Date` when incomplete; exempted `/api/system/resources` and `/api/sync/status` from resetting battery idle auto-poweroff.
- **Boot Health Rollback Guard & Weekly Deferred TRIM (`S99korra-ready` + `korra-trim`):**
  - `S99korra-ready` now verifies `/config/korraos` writability, live `korra-hwd` & `korra-webd` PIDs + `/proc/<pid>/comm`, and HTTP(S) `/api/auth/status` before atomically writing `boot-ok` and clearing `boot-pending` (with `S99korra-ready check` CLI mode).
  - Upgraded `korra-trim` to weekly-cooldown with hourly catch-up (`--due`, `--check`, `flock`, boot +90s catch-up), running `nice -n 19 fstrim -v /mnt/data` strictly on external power when time is synced, SSD is unlocked (`das_locked:false`), `discard_max_bytes > 0`, and `fsck` is idle.
  - Added `tests/test_korra_maintenance.py` to GitHub Actions CI.
- **Reliability & Hardening (`korra-slskd`, `korra_music`, `S67korra-syncthing`, `korra-webd`):**
  - `korra-slskd`: bounded peer handshakes with 10s monotonic connect timeouts (`connecting_peers` / `connect_timeouts` telemetry), exponential download retry backoff (`15s/30s/60s`), atomic `sendmsg` CLI commands (fixing EPIPE), fixed `g_have_dparent` handling, strict CLI argument validation + single-instance `flock` lock preventing accidental duplicate daemons, `POLLIN`/`SO_ERROR`-first server event handling preserving exact rejection/connect errors, and ban-aware reconnect backoff (`5s → 80s → 300s → 1860s` on repeated rapid disconnects so the daemon never self-extends `vps.slsknet.org` 30-min IP-ban cooldowns).
  - `korra_music`: skips rewriting `music.idx` when unchanged (`memcmp`), filters `inotify` to audio/cover extensions, coalesces bursts up to 30s, validates `music.idx` payload size, checks `fsync`/`close`, and releases stale `mmap` after scan.
  - `S67korra-syncthing` & `korra_syncthing.c`: descriptor-walking `prepare_folder()` (`openat(..., O_NOFOLLOW)`) blocking symlinked parent traversal, one-time directory-only `g+rwx,g+s` migration preserving regular file permissions.
  - `korra-webd --no-auth` binds strictly to `127.0.0.1`.

## [1.1.0] — 2026-12-14 (Security Hardening, Ed25519 Signed OTA, Default-Deny Firewall & Non-Root Isolation)

### Security Hardening (Wave A & Wave B)
- **32-bit ARMv7 Binary Media Parser Integer-Overflow Fixes:**
  - Replaced addition-based bounds checks (`pos + len > max`, which wrap around `2^32` on 32-bit `size_t`) with subtraction-safe guards across JPEG EXIF (`src/korra-webd/korra_exif.h`), MP3 ID3v2.3 (read + tag rewrite), FLAC (`VORBIS_COMMENT` + `PICTURE`), OGG/OPUS, M4A/MP4 atoms (`korra_music.c`), and ZIP/EPUB central directory (`korra_books.c`).
  - Added dedicated 32-bit adversarial parser regression harness (`tests/test_parsers_32bit.c`) verified in CI under both `ASan + UBSan` and 32-bit `arm-linux-gnueabihf-gcc` + `qemu-arm`.
- **Ed25519 Signed OTA Verification (`korra-ota-verify` + `korra-ota` + Slot A `init.korra-selector`):**
  - Added zero-dependency RFC 8032 Ed25519 + SHA-256 verifier (`src/korra-ota-verify`, ~20 KiB, verified against official RFC 8032 test vectors on host, ASan/UBSan, and ARMv7 QEMU) plus signing tool (`scripts/korra-ota-sign.py`).
  - `korra-ota` now requires a valid Ed25519-signed `KORRAOS-OTA-V1` manifest (verifying signature, board ID `wd-korra-rtd1195`, exact size, and SHA-256), rejects special device/FIFO tar entries, serializes staging with a lock, and stages a static verifier so Slot A verifies signatures before formatting Slot B. Web UI System → OTA updated to attach `.manifest` files (`X-Korra-OTA-Manifest`).
- **Default-Deny `iptables` Firewall (`korra-fw` + `S35korra-fw`):**
  - Enabled `BR2_PACKAGE_IPTABLES=y` (leveraging Linux `3.10.24-rtk-nas` built-in `xt_state`, `xt_limit`, `ip_tables`), defaulting `INPUT` and `FORWARD` to `DROP`, with separate policies for AP (`br0`) vs upstream STA/LAN, automatic dynamic port gating for SSH/SMB/Soulseek/Syncthing, and Web UI controls (`GET`/`POST /api/system/firewall`).
- **Non-Root Service Isolation (`korra:korra`, UID/GID 200):**
  - Added dedicated unprivileged `korra` system user (`users_table.txt`), irreversible `--user korra` privilege drop (`setgroups` + `setgid` + `setuid` + re-escalation guard) in `korra-slskd` and `korra-debridd`, and `start-stop-daemon -c korra:korra` in `S67korra-syncthing`, with shared `korra` group permissions (`2775`, `force group = korra` in Samba).
- **Scoped Revocable App Passwords (`WebDAV` / `OPDS`):**
  - Added `GET /api/system/app-passwords`, `POST /api/system/app-passwords`, and `POST /api/system/app-passwords/revoke` backed by `0600` SHA-512 `crypt()` hashes in `/config/korraos/app_tokens.conf` (excluded from backups, instant cache invalidation on revoke). Scoped tokens (`opds`, `webdav`, `all`) never grant Admin UI access.
- **Allowlist Config Backup & Fail-Closed Auth:**
  - Replaced blacklist exclusions in `/api/system/backup` with a strict non-secret allowlist (fixes `network/wifi.conf` credential leak and permanently excludes `music/music.conf`, `app_tokens.conf`, `auth.hash`, and all private keys).
  - Hardened `verify_password()` with `O_NOFOLLOW` and strict fail-closed handling on `EACCES`/`EIO`/post-initialization missing `auth.hash` (never reverts to `"korra"`), plus authenticated Web UI default-credential warning banner.
- **HTTP/TLS Slowloris Deadlines, 503 Backpressure & Real WebDAV Locks:**
  - Enforced 10s `CLOCK_MONOTONIC` absolute deadlines on HTTP header reads and GnuTLS handshakes; saturated streaming worker pools (`MAX_STREAM_WORKERS=8`, PID-tracked) return `503 Service Unavailable` (`Retry-After: 5`) instead of blocking the main event loop.
  - Replaced stateless WebDAV `LOCK` stub (and `0x42` RNG fallback) with fail-closed RNG and a real 32-slot in-memory RFC 4918 lock table enforcing `423 Locked` on conflicting `LOCK`/`PUT`/`MKCOL`/`DELETE`/`MOVE`/`COPY` and `409 Conflict` on wrong `UNLOCK` tokens.
  - Switched Soulseek UPnP auto-mapping default to OFF (`SLSK_UPNP=0`, opt-in).
- **Buildroot ELF Hardening, Mount & Battery-Safety Tuning, and CI Hardening:**
  - Enabled `BR2_SSP_STRONG=y` and `BR2_FORTIFY_SOURCE_2=y` on top of existing `PIE`, `Full RELRO`, and `NX`.
  - Hardened `/mnt/data` mount (`nosuid,nodev,noexec,commit=15`), `/tmp` (`nosuid,nodev`), `/run` (`nosuid,nodev,noexec`), absolute `vm.dirty_background_bytes=8M` / `vm.dirty_bytes=24M`, and Samba bounds (`aio max threads=6`, `max smbd processes=8`).
  - Expanded GitHub Actions CI with `ASan + UBSan` daemon runs, 32-bit ARMv7 QEMU parser & Ed25519 tests, `ShellCheck`, and official RFC 9106 / RFC 8439 ChaCha20 / Salsa20 / RFC 4231 HMAC-SHA256 / RFC 6238 TOTP / KDBX 4.0 HMAC-tamper test vectors.

### Added (Web UI & Diagnostics)
- **System → Logs Viewer (`GET /api/system/logs`):**
  - Added **Logs** sub-tab inside **System** with strict source allowlist (**System Log** with rotated `/var/log/messages.2 → messages` merge, **Kernel (`dmesg`)** read directly via `klogctl` without forking, and **Samba (`smbd`)**), Realtek DVFS/I2C noise filter toggle (with hidden-line counter), case-insensitive text filter, line count selector (`100`–`1000`), visibility-aware 5s auto-refresh, Copy, and `.log` download.
  - Added `-l 7` to `S01syslogd` (`SYSLOGD_ARGS="-s 256 -b 2 -l 7"`) to prevent `kern.debug` PMIC spam from rotating out SSH/Wi-Fi/daemon syslog history.
- **Audiobooks Single-Track Delete (`POST /api/audiobooks/delete-track`):**
  - Added `×` delete button alongside `▶` in the track **Actions** column with confirmation dialog, strict audio-only/symlink/traversal guards, seamless queue/playback & saved-state adjustment, and scroll-position preservation on long audiobooks.
- **Browser Tab & Mobile Favicons:**
  - Added KorraOS `favicon.svg` (pre-compressed `gzip -9` RAM-cached), multi-size `favicon.ico` (`image/x-icon` MIME support), `apple-touch-icon.png` (`180×180`), and `theme-color` metadata.

## [1.0.13] — 2026-12-14 (Full 3-Wave Cortex-A7 Optimization, Thumb-2 + zlib-ng NEON, Incremental inotify Music & KDBX Worker)

### Performance & Toolchain (Waves 1–3)
- **ARMv7 `Thumb-2` + `-flto=auto` + `zlib-ng` (NEONv1/FMA):**
  - Rebuilt entire Buildroot toolchain & rootfs in `Thumb-2` (`BR2_ARM_INSTRUCTIONS_THUMB2=y`) and enabled `-flto=auto` across all 6 `korra-*` daemons, shrinking daemon code size by **31–44%** (`korra-webd` `338 → 233 KB`, `dropbear` `488 → 297 KB`, `rootfs.tar.gz` `38.32 → 36.98 MiB`) for higher Cortex-A7 32 KiB L1i cache hit rates.
  - Replaced scalar `libzlib` with drop-in NEON-accelerated **`zlib-ng 2.1.6`** (`BR2_PACKAGE_ZLIB_NG=y`): live Cortex-A7 benchmarks jumped **`+82%`** on `deflate -1` (`9.6 → 17.5 MiB/s`), **`+65%`** on `deflate -6`, and **`+50%`** on `inflate` (`40.7 → 61.2 MiB/s`).
  - Removed unused `wireless_tools`, skipped loading unused `squashfs.ko` (`S05korra-modules`), and remounted `/` with `noatime,nodiratime,commit=60` (`S10korra-config`).
- **Kernel, Networking, SSH, Samba & SSD Tuning (Wave 1):**
  - Tuned `ondemand` CPUfreq `sampling_rate` from `1.5s` to **`50 ms`** (`S99korra-ready`).
  - Disabled `BR2_PACKAGE_DROPBEAR_SMALL` (full-speed `libtomcrypt`/`libtommath`) and raised Dropbear window `-W 262144` (`+25%` live SSH throughput under load).
  - Tuned `sysctl.conf` & `korra-zram`: `vm.page-cluster=0`, ZRAM-only `swappiness=60`, `netdev_budget=600`, `tcp_slow_start_after_idle=0`, `tcp_tw_reuse=1`.
  - Tuned Samba 4 (`strict sync=no`, `store dos attributes=no`, `ea support=no`, `getwd cache=yes`, `kernel oplocks=no`, `aio max threads=16`).
  - Added weekly battery/fsck-safe SSD `fstrim` (`korra-trim`, Sunday 04:00) and adaptive Wi-Fi Power Save (`korra-hwd` + `korra-net`: PS OFF on USB power, ON on battery).
  - Upgraded `debrid_http.c`: removed 1 MiB `SO_RCVBUF` cap, added `fallocate(FALLOC_FL_KEEP_SIZE)`, 256 KiB write coalescing, and 8 MiB sliding `sync_file_range` + `POSIX_FADV_DONTNEED`.
- **Zero-Idle Daemons, RAM Gzip, mmap Indexes & Sendfile (Wave 2):**
  - `korra-webd`: build-time minified + `gzip -9` RAM-cached static UI (`89.3 KB` cold 3-file HTTPS load), dynamic API `gzip` (`>= 1 KiB`), keyed SHA-256 Basic Auth cache (60s TTL), `sendfile()` HTTP + 128 KiB HTTPS + `DONTNEED` + fork-offload (`MAX_STREAM_WORKERS=6`), `fstatat`/`d_type` walks, direct C `/api/import/status`, `SIGCHLD` self-pipe (**0.0 Hz idle**), and cached read-only `mmap` for `books.idx` & `music.idx` (with sorted O(log N) track lookup).
  - `S67korra-syncthing` + `korra_syncthing.c`: `GOGC=100`, `caseSensitiveFS: true`, `weakHashThresholdPct: 101`, `16 MiB`/`8 MiB` request/puller budgets, TCP-only in `LAN_ONLY=1`, cached worker PID, and loopback HTTP/1.1 Keep-Alive proxy.
  - `korra-debridd`: `pthread_cond_wait` + `poll(-1)`, lazy GnuTLS init + 8-slot TLS session cache, `AI_ADDRCONFIG`, reusable poll scratch buffer, fixed `DEBRID_PAUSE_ON_BATTERY`.
  - `korra-hwd`, `korra-mdnsd`, `korra-slskd`, `korra-net`, `korra-import`: `0.0 Hz` idle (`NETLINK_ROUTE`, self-pipe SIGTERM wake in `korra-slskd`, `sendfile` + `fallocate` + `mmap` `shares.idx`, zero-fork carrier check, single-pass `tee | sha256sum` SD/USB import).

### Added & Fixed (Web UI, Music, Books, Files & Passwords)
- **Incremental `inotify` Music & Books Scanners:**
  - `korra_music_scan_build()` and `korra_books_scan_build()` both `mmap`-reuse unchanged tracks/books by `(id, size, mtime)` via `fstatat()` without re-opening untouched files, paired with zero-idle `inotify` auto-watchers (2s debounce + overflow fallback) on `Music`, `Downloads/Soulseek`, and `Books`.
- **Files → Actions `Move to folder` Modal:** Added single-row `📁` (**Move to folder**) action button inside `.fm-row-acts` (`ℹ · 📁 · ✂ · ×`) plus bulk toolbar Move and `#fm-move-modal` with shell-style Tab directory autocomplete, auto-mkdir of missing destinations, and move-into-self guard.
- **Music Tag Editor & Renamer UX:**
  - Auto-persists `Rename Files & Folders by Tags` templates (`dir_fmt`/`file_fmt`) to both `/config/korraos/music/music.conf` and `localStorage`, and persists the `All / Music / Downloads/Soulseek` filter dropdown across reloads.
  - Added SSRF-hardened `GET /api/music/cover-proxy` (strict music CDN allowlist + magic-byte JPEG/PNG/WebP verification + fork-offload) so album covers display cleanly in **Online Metadata Lookup** (including Bandcamp `a<art_id>_16.jpg` cover fix) without relaxing `CSP: img-src 'self' data:`, plus a live `76×76` cover preview with dimensions in **Tag Editor**.
- **EXIF JPEG Thumbnails & Web UI Optimizations:**
  - Added `GET /api/files/thumb` (parses EXIF APP1 IFD1 thumbnail from first 128 KiB with `ETag`/`304` and `204` fallback) for fast **Files Grid View**, plus in-place selection toggling, `DocumentFragment` rendering, `content-visibility: auto`, visibility-aware pollers, idle backoff, TOTP 30s step caching, and QR SVG caching.
  - Build-time `minify-webui.py` minifier (`-17%` raw JS/CSS/HTML before `gzip -9`).
- **KeePass Vault (`kdbx.js`):**
  - Offloaded Argon2 `open()`/`save()` to a CSP `'self'`-compliant `new Worker('/kdbx.js')` (terminated immediately after use to zero-linger Argon2 buffers).
  - Fixed XML parsing of self-closing `<History/>` and `<Value Protected="True"/>` tags emitted by KeePassXC / KeePass 2 so all groups and nested subgroups appear reliably.
- **Audiobooks Player (`/mnt/data/Audiobooks/`):**
  - Added dedicated **Audiobooks** tab (EN/RU) with top-level folder library (plus standalone root audio files), recursive natural-order playback across subdirectories (`CD1/2.mp3 < CD1/10.mp3 < CD2/01.mp3`), forked HTTP `Range` streaming (`MP3`/`M4B`/`M4A`/`AAC`/`OGG`/`OPUS`/`FLAC`/`WAV`), automatic folder cover art with `ETag`/`304`, **`↻1 Repeat track`** single-track loop toggle, `−15s`/`+30s` skip, `0.75×`–`2.0×` playback speed, and server-side progress persistence (`/mnt/data/.korraos/audiobooks/state.conf`, `0600`) remembering the last played audiobook and exact track/second per book across reloads and devices.
  - Added `SA_RESTART` on `SIGCHLD` in `korra-webd` to prevent `EINTR` interruptions during concurrent forked streaming worker exits, and wired `tests/test_korra_audiobooks.py` (7/7) into CI.
- **Midnight Commander (`mc 4.8.33`) & SSH UTF-8 Locale:**
  - Switched `mc` from `ncurses` to native **`S-Lang 2.3.3`** (`BR2_PACKAGE_SLANG=y`), generated glibc **`C.UTF-8`** locale (`BR2_GENERATE_LOCALE="C.UTF-8"`), and hardened `/etc/profile.d/korra-mc.sh` with automatic unknown-`TERM` fallback to `xterm-256color` — fixing `RRRRR` bottom borders, SGR-1006 mouse artifacts, and Cyrillic filenames in SSH/MC.

## [1.0.12] — 2026-12-13 (Syncthing P2P Sync, Zero-Knowledge KeePass Vault, RFC 4918 WebDAV & UI Overhaul)

### Added
- **Lightweight, SSD-Safe Syncthing P2P Synchronization (`korra-syncthing` v2.2.0 + `S67korra-syncthing` + `korra_syncthing.c`):**
  - Packaged upstream ARMv7 `syncthing v2.2.0` (SHA-256 verified) managed via `S67korra-syncthing` with strict low-RAM and SSD-endurance defaults (`GOMEMLIMIT=96MiB`, `GOGC=40`, `GOMAXPROCS=1`, `nice 15`, `ionice -c 3`, `maxFolderConcurrency=1`, `copiers=1`, `hashers=1`, `rescanIntervalS=21600`, `fsWatcherDelayS=30`, `fs.inotify.max_user_watches=65536`; idle `VmRSS ~11.7 MiB` on live WD hardware).
  - **Flash protection:** refuses to start if `/mnt/data` is unmounted; stores SQLite `index-v2` strictly in `/mnt/data/.korra-syncthing`, keeps only static config/certs (`0600`, excluded from `/api/system/backup`) in `/config/korraos/syncthing`, and logs exclusively to RAM (`/tmp/syncthing.log`).
  - Native C loopback REST proxy (`/api/sync/*`) binds Syncthing's API strictly to `127.0.0.1:8384` with an internal 32-hex `X-API-Key` (never exposed to browser) and jails folder paths strictly inside `/mnt/data` (blocking `..` and `.korra-syncthing`).
  - Added **Sync (P2P)** Web UI tab (EN/RU) organized into 4 sub-tabs (**Folders**, **Devices & QR**, **Settings**, **Logs**) with an offline ISO/IEC 18004 SVG QR code generator for instant mobile pairing, 1-click pending device/folder approval, **Revert Local Changes** (`POST /rest/db/revert`) for `Receive Only` folders, accurate worker RAM telemetry, `.stignore` editor, live traffic metrics, and Internet P2P (UPnP/NAT-PMP + Relays) vs LAN-Only toggle.
  - Integrated active transfer-delta detection (`>= 32 KiB`) in `korra-hwd` (idle keepalives still permit battery idle auto-poweroff) and clean stop/restart in `korra-fsck`.
  - Added `tests/test_korra_syncthing.py` (7/7 tests wired into CI).
- **Native RFC 4918 WebDAV Server (`/dav/...`) inside `korra-webd` (0 extra RAM):**
  - Full WebDAV support (`OPTIONS`, `PROPFIND`, `GET`/`HEAD` with `Range 206` & `If-None-Match 304`, atomic `PUT` via temp+`fsync`+`rename` with `If-Match` / `ETag` conflict protection, `MKCOL`, `DELETE`, `MOVE`, `COPY`, `LOCK`/`UNLOCK`) for **KeePassium**, **Strongbox**, **KeePassDX**, **KeePassXC**, **macOS Finder**, and **FolderSync**.
  - Protected by HTTP Basic Auth (`admin` + KorraOS password + brute-force rate limiter), jailed inside `/mnt/data` (`.korra-syncthing` blocked `403`), with enable/disable toggle (`/api/system/webdav`).
- **Zero-Knowledge In-Browser KeePass Password Manager (`webui/kdbx.js` + Passwords Tab):**
  - Pure client-side **KDBX 3.1 & 4.x** crypto engine (`Argon2id`, `Argon2d`, `AES-KDF`, `AES-256-CBC`, `ChaCha20`, `Salsa20`, `HMAC-SHA256`, `Gzip`, RFC 6238 **2FA TOTP**, CSPRNG password generator) — master password never leaves the browser.
  - Auto-discovers `.kdbx` vaults on `/mnt/data` (`GET /api/vault/list`), supports creating/unlocking/searching/editing/saving vaults atomically via `/dav/` with `If-Match` conflict detection, keyfile support (`.keyx`/`.key`), 5-minute auto-lock, and 1-click open from the **Files** tab.
  - Added `tests/test_korra_webdav_vault.py` (8/8 tests wired into CI, including RFC 9106 Argon2d/Argon2id & RFC 6238 TOTP vectors and E2E KDBX 4.0 over WebDAV).

### Changed
- **Web UI Layout & Navigation Overhaul:**
  - Renamed **System & ZRAM** → **System** and organized it into 5 sub-tabs (**Power & Time**, **Memory & ZRAM**, **SSH, SMB & WebDAV**, **Security & TLS**, **Backup & OTA**).
  - Upgraded responsive grid spacing across all tabs (`auto-fit, minmax(360px, 1fr)`, `align-items: stretch` equal-height sibling cards, sticky sidebar, consistent form/button alignment, zero layout shift on Copy actions, and overflow-safe `.kv-row` wrapping).
  - Added shell-style **Tab path autocomplete** with live directory suggestions (`/api/files/list`) in **Debrid → Download Folder**, **Debrid → Default Download Folder**, and **Sync → Path on SSD**, while allowing arbitrary new folder paths to be created automatically.
- **Security & Kernel 3.10 Hardening:**
  - WebDAV: reject `Transfer-Encoding: chunked` / missing `Content-Length` on `PUT` (`411 Length Required`), block `COPY`/`MOVE` into self (`400`), extend `Origin` CSRF checks to all mutating methods, add `Content-Security-Policy: default-src 'none'; sandbox` on `GET /dav/`, and preserve literal `+` in RFC 3986 path decoding.
  - Pass Syncthing `API_KEY` via `STGUIAPIKEY` environment variable instead of CLI argv (`ps` hidden), tighten `/config/korraos/fsck-scratch` to `0700`.
  - Hardened `/etc/sysctl.conf` for Linux 3.10.24: disabled TCP SACK/DSACK (`net.ipv4.tcp_sack=0`, mitigating **CVE-2019-11477/11478/11479 SACK Panic**), tightened IP fragment limits (**CVE-2018-5391 FragmentSmack**), enabled full ASLR (`randomize_va_space=2`), `kptr_restrict=2`, `dmesg_restrict=1`, `protected_hardlinks=1`, and `protected_symlinks=1`.
- Fixed parallel-make race in `korra-hwd.mk` (`rm -f` before `make all`).

## [1.0.11] — 2026-12-13 (SNTPv4 + Zero-TZData Timezones & FileBrowser Quantum-Style Files Manager)

### Added
- **Date, Time, Timezone & SNTPv4 Sync (`korra-sntp` + `korra-timesync` + `/api/system/time`):**
  - Added native C `korra-sntp` (`9.4 KiB` ARMv7 binary, zero dependencies): RFC 4330 SNTPv4 client (UDP 123, stratum/epoch validation) + RFC 8536 TZif v2 `/etc/localtime` generator (`~130 B`, supporting both fixed offsets and DST transitions natively in glibc without installing `tzdata`).
  - Persistent `0600` `/config/korraos/time.conf` auto-applied early in `S10korra-config`, `/etc/profile.d/korra-tz.sh` for interactive SSH/MC shells, and automatic 6-hour sync via `/etc/cron/crontabs/root` (SNTP with HTTP `Date:` fallback).
  - Added **Date, Time & Timezone** card in the **System** tab (EN/RU) with live local/UTC clock, timezone picker (cities + `UTC-11..UTC+12`), NTP server config, **Sync Now (NTP)**, and **Use Browser Time** for offline travel.
  - Added `tests/test_korra_sntp.py` (4/4 unit tests wired into CI).
- **FileBrowser Quantum-Style Files Manager (`korra-webd` + Web UI, steady `VmRSS ~2.0 MiB`):**
  - 3-zone header with clickable breadcrumbs (`🏠 / ...`), scroll-position memory per folder, `List (☰)` / `Grid (⊞)` view toggle (with lazy photo thumbnails), sortable columns (`Name`, `Size`, `Modified`), and keyboard shortcuts (`/`, `Backspace`, `Esc`, `Delete`, `←/→`, `Ctrl+S`).
  - Fast bounded recursive search (`GET /api/files/search`, 2s cap, max 200 results, symlink-safe) with type filters (*All / Folders / Photos / Audio / Video / Docs / Archives*).
  - Multi-selection (checkboxes + `Shift+Click` range) with contextual action bar (**Rename**, **Copy** via `POST /api/files/copy`, **Cut**, **Paste** with confirmation & overwrite protection, **Info / Folder Size** via `GET /api/files/stat`, **Download**, recursive **Delete**) plus **Drag & Drop** multi-file upload with live progress bar.
  - Built-in **Preview Modal & Text Editor** (`GET /api/files/raw` with `fork()` + HTTP `Range` / `206 Partial Content`, `POST /api/files/write` atomic save up to `512 KiB`): photo gallery (`←/→`), HTML5 video/audio, PDF viewer (`X-Frame-Options: SAMEORIGIN`), and text/config editor (`.html`/`.svg`/`.js` forced to `text/plain` against XSS).
  - Expanded `tests/test_korra_webd.py` with Test `6b` verifying search, `Range 206`, `.svg` XSS guard, atomic text save, copy/copy-into-self guard, recursive folder stat, and recursive delete.

## [1.0.10] — 2026-12-13 (Native C mDNS / Bonjour `korraos.local` & Battery Idle Auto-Poweroff)

### Added
- **Native C mDNS / Bonjour Responder (`korra-mdnsd`, `18 KiB` binary, `~632 KiB` RAM, zero external dependencies):**
  - Advertises `korraos.local` (A & reverse PTR) with `IP_PKTINFO` per-interface IPv4 scoping (returns home LAN IP on `wlan0` and `192.168.60.1` on local AP `br0`) plus DNS-SD service discovery (`_https._tcp`, `_http._tcp`, `_ssh._tcp`, `_sftp-ssh._tcp`, and `_smb._tcp` when Samba is running).
  - Automatically tracks interface changes, sends RFC 6762 unsolicited announcements on startup/IP change, and emits TTL=0 goodbye packets on shutdown (`S45korra-mdns`).
  - Added `tests/test_korra_mdnsd.py` (5/5 protocol tests wired into CI) and surfaced `korraos.local` / `korra-mdnsd` status in the **Network** and **System** Web UI tabs.
- **Battery Idle Auto-Poweroff (`korra-hwd` + `POST /api/system/idle-poweroff` + System UI):**
  - Configurable idle timeout (**Disabled**, **15m**, **30m**, **60m**, **2h**) persisted `0600` in `/config/korraos/power.conf` alongside `BAT_PROTECT_MODE`.
  - Safely syncs, unmounts `/mnt/data`, clears the unclean-shutdown marker, and cuts power via MCU `0x19` only when running strictly on battery with zero active sessions (`SMB3`, `SSH/SFTP`, active `Web UI / Music / OPDS` requests, `Debrid`, `Soulseek`, `SD/USB Import`, or `korra-fsck`).
  - Never triggers while on USB wall power (including when Hardware Battery Protection `bat_protect_paused` is active) and guards against cold-boot NTP clock jumps.
  - Expanded `tests/test_korra_hwd.c` to **8/8** unit test groups.

## [1.0.9] — 2026-12-12 (EXT4 Filesystem Check, Fail-Safe AP Auto-Off, Midnight Commander & Music/Files UX)

### Added
- **Automatic Unclean-Shutdown Detection & Pre-Mount EXT4 Filesystem Check (`korra-fsck` + `e2fsck.conf` + Init Hooks):**
  - Added `/etc/e2fsck.conf` with `broken_system_clock = true` and `accept_time_fudge = true` (prevents `e2fsck -p` aborts on cold-boot 2017 RTC before `korra-timesync`) and `[scratch_files]` (`/config/korraos/fsck-scratch`, `numdirs_threshold = 2000`) so full 8 TB+ (`244M` inodes) checks stay safely within 512 MiB RAM.
  - Added `/usr/sbin/korra-fsck` supporting pre-mount recovery, online manual check, boot-time scheduling, persistent configuration (`0600` `/config/korraos/fsck.conf`), and JSON status reporting across all 3 EXT4 partitions (`/mnt/data`, `/config`, `/`).
  - Wired graceful-shutdown marker tracking (`/config/korraos/unclean-shutdown` → `/run/korra-unclean-boot`) and pre-mount dirty-superblock checking into `S10korra-config` (`/dev/sdb1`) and `S20korra-storage` (`/dev/sda2`, running after `S12korra-zram`). Automatically runs `e2fsck -p` (with safe `-y` fallback on exit code `>= 4`) after any unclean power loss or when scheduled on reboot.
  - Safe manual check without rebooting (`run-data quick` / `run-data full`): cleanly stops `korra-debridd`, `korra-slskd`, and `smbd`, unmounts `/mnt/data` (refusing to check if busy), runs `e2fsck`, remounts `/mnt/data`, and restarts services while keeping `korra-webd` and SSH online continuously.
- **Storage Filesystem Check API & Web UI:**
  - Added `GET /api/storage/fsck` and `POST /api/storage/fsck` (`run_quick`, `run_full`, `schedule`, `unschedule`, `config`) to `korra-webd`.
  - Added **Filesystem Check & Unclean Shutdown Recovery (EXT4)** card in the **Storage** tab (EN/RU) with unclean-shutdown alert banner, 3-partition health table, auto-check toggle, **Quick Check Now**, **Full Deep Check**, **Schedule Check on Next Reboot**, and live 2-second auto-refreshing log viewer.
- **Fail-Safe Auto-Disable Local AP When Connected to Home Wi-Fi (`korra-net` + `S40korra-network` + `POST /api/network/ap`):**
  - Added **Disable local Access Point when connected to home Wi-Fi** toggle (`AP_AUTO_OFF` persisted `0600` in `/config/korraos/network/wifi.conf`) in the **Network** tab.
  - Stops `hostapd` + `dnsmasq`, removes `br0`, and powers down the idle AP radio while home Wi-Fi STA is connected; automatically keeps/restores fallback AP (`192.168.60.1`) at boot or via background link watchdog (~30s) if home Wi-Fi drops so the device is never unreachable.
- **GNU Midnight Commander `4.8.33` for SSH Sessions (`mc`, `mcedit`, `mcview`, `mcdiff`):**
  - Enabled `BR2_PACKAGE_MC=y`, `BR2_PACKAGE_NCURSES=y`, `BR2_PACKAGE_NCURSES_WCHAR=y` (with `/usr/share/terminfo` including `xterm-256color`, `screen-256color`, `tmux-256color`) and `/etc/profile.d/korra-mc.sh` (`LANG=C.UTF-8` / `TERM` fallback) for crisp UTF-8 Cyrillic & mouse support over SSH with 64-bit `off_t`.
- **File Manager Cut & Paste (`Files` Tab + Overwrite Protection):**
  - Added **Cut (`✂`)** button next to Delete (`×`) in each row of the file list and a top-toolbar **Paste** button with confirmation dialog and cancel (`×`) for pasting into the current directory (including empty folders).
  - Hardened `POST /api/files/move` in `korra-webd` with `lstat()` overwrite protection (`409 Conflict` / `target_exists`) and self-folder recursion guard in UI.
- **Music Player Pagination:**
  - Added full numbered pagination (`« ← 1 … 4 5 [6] 7 8 … 15 → »`), page-jump input, range indicator, and persisted per-page selectors (`24/48/96` folders, `50/100/200` tracks) at both top and bottom of **Albums & Folders** and **All Tracks**.

### Changed
- **Music Player Controls & Renamer Cleanup:**
  - Added a cycling **Shuffle** button right after **Repeat** in the player transport bar (default **Off** → **Track Shuffle** icon → **Folder Shuffle** icon → **Off** without interrupting playback) and removed redundant top-bar shuffle buttons next to Rescan.
  - Removed the `Move Soulseek downloads into /mnt/data/Music` option across Web UI and `korra-webd` so tag-based renaming always stays strictly inside each source root.

## [1.0.8] — 2026-12-12 (Hardware STM32F0 Battery Protection via TI BQ2419x NVDC Power Path)

### Added
- **Hardware Battery Protection (`korra-hwd` + `korra-webd` + Web UI + STM32F051x8 Patcher):**
  - Reproducible Cortex-M0 Thumb-1 MCU patch builder & 11-scenario ARMv6-M emulator ([scripts/build-mcu-battery-protect.py](scripts/build-mcu-battery-protect.py)) for stock `MCU_STM32F0_Korra_D5_v5.19_20171116.bin` (416 bytes in free Flash `0x0800CB00`, only 3 surgical 4-byte hooks, preserving all stock thermal safety cutoffs and low-battery charging floors `< 20%`).
  - Controls TI **BQ2419x `REG01[4]` (`CHG_CONFIG`)** directly so Li-Ion charging stops cleanly at the target percentage while **USB NVDC Power Path stays active** (the device runs off USB wall power with zero trickle wear).
  - Supports **4 Samsung One UI 6.1-style modes**:
    - **Off (`0`)** — Charge to 100% (stock behavior)
    - **Basic (`1`)** — Stop at 100%, resume at 95%
    - **Maximum (`2`)** — Stop at 80%, resume at 75%
    - **Custom (`50..99`)** — Stop at `N%`, resume at `(N−5)%` (e.g., **60%** / **55%** optimal storage voltage for 24/7 plugged-in server operation)
  - Extended MCU UART protocol (`0x2E <mode>`, `0x2F 0x00`, RX `0x21 <mode, paused>`) documented in `docs/MCU_PROTOCOL.md`, with persistent `0600` `/config/korraos/power.conf` auto-applied by `korra-hwd` on boot and automatic MCU capability detection (`bat_protect_supported`).
  - New **POST `/api/system/battery-protect`** endpoint and **Battery Protection** card in **System** tab (EN/RU) plus live `Protected · USB` status on the **Overview** battery card.
  - Expanded `tests/test_korra_hwd.c` to **7/7** unit test groups covering RX `0x21`, TX `0x2E`/`0x2F`, and JSON telemetry.

## [1.0.7] — 2026-12-12 (Native Lightweight Music Player, Tag Editor, 6-Source Metadata Lookup & Tag-Based Renamer)

### Added
- **Native C Music Engine (`korra_music.c` inside `korra-webd`, `216 KiB` total ARMv7 binary, `2.0 MiB` steady-state RSS, zero new Buildroot dependencies):**
  - Forked background library indexer scanning both `/mnt/data/Music` and `/mnt/data/Downloads/Soulseek` into an on-disk binary index (`/mnt/data/.korraos/music/music.idx`) with deduplicated album cover cache (`/mnt/data/.korraos/music/covers/`), strictly excluding hidden files/folders (`.*`), `.incomplete`, OS junk, and symlinks.
  - Native C tag readers for **MP3** (ID3v2.2/2.3/2.4 UTF-8/UTF-16/CP1251 + ID3v1 + MPEG/Xing duration/bitrate + `APIC`), **FLAC** (`STREAMINFO` + `VORBIS_COMMENT` + `PICTURE`), **M4A/MP4**, and **OGG/OPUS**.
  - Atomic on-disk **Tag & Cover Art Writer** for **MP3** (ID3v2.4 UTF-8 + embedded `APIC`) and **FLAC** (`VORBIS_COMMENT` + embedded `PICTURE`) with `.tmp` → `fsync` → `rename`, supporting both single-track editing and batch album-folder editing without overwriting individual track titles/numbers.
  - **6 Online Metadata Lookup Sources** (native GnuTLS HTTPS/HTTP with Album/Track mode selector, query cleanup, and local relevance ranking):
    - **Bandcamp** (no key, 700×700 cover art + exact release year & genre tags)
    - **Deezer** (no key, 500×500 cover art + exact release year & genre)
    - **iTunes** (no key, 600×600 cover art + album deduplication)
    - **MusicBrainz** + Cover Art Archive (no key, `/ws/2/release` for albums, `/ws/2/recording` for tracks, structured Lucene queries + automatic `503` retry)
    - **FreeDB / GnuDB** (no key, classic CDDB lookup via `gnudb.gnudb.org`)
    - **Discogs** (optional Personal Access Token stored `0600` in `/config/korraos/music/music.conf`, excluded from backups, with structured artist/release search)
  - **Tag-Based File & Folder Renamer:** Customizable folder & filename templates (`{album_artist}`, `{artist}`, `{album}`, `{title}`, `{year}`, `{track}`, `{track:02d}`, `{disc}`, `{genre}`) with live preview, optional move from `Downloads/Soulseek` into `/mnt/data/Music`, and automatic pruning of empty source directories.
  - **Two Server-Side Shuffle Modes:** **Shuffle Tracks** (by files) and **Shuffle Folders** (by albums/folders, preserving track-number order within each folder).
  - **Non-Blocking Audio Streaming:** Forked child streaming with full HTTP `Range` / `206 Partial Content` + `Accept-Ranges: bytes` support.
- **Music Player Web UI Tab (EN/RU, total `webui` ~202 KiB):**
  - Sleek gradient hero player with album art (animated spinning vinyl fallback), seek bar, volume, repeat, **Shuffle Tracks** / **Shuffle Folders**, persistent playback across KorraOS tabs, and 4 sub-tabs (**Albums & Folders**, **All Tracks**, **Tag Editor & Rename**, **Settings**).
- **Automated Tests:** Added `tests/test_korra_music.py` (7/7 E2E tests covering dual-root scan, hidden/symlink exclusion, MP3/FLAC tag read/write & cover embed, HTTP Range streaming `200`/`206`/`416`, track & folder shuffle, all 6 metadata sources, tag-based rename/move/prune, and `0600` config / backup exclusion) wired into GitHub Actions CI.

### Fixed
- **`korra-webd` JSON Unicode Escape Decoding:** Added `\uXXXX` → UTF-8 decoding in `json_get_str()` for full Cyrillic/Unicode compatibility across all JSON API endpoints.

## [1.0.6] — 2026-12-12 (Native Debrid Client `korra-debridd` + Queue/Progress UI + Auto Clock Sync + Files Manager Enhancements)

### Added
- **Native C Debrid Client Daemon (`korra-debridd`, `~62 KiB` stripped ARMv7 binary, `~4 MiB` RSS with GnuTLS TLS 1.2/1.3, zero new Buildroot dependencies):**
  - Supports **8 popular Debrid providers**: **TorBox** (Torrent/Magnet/NZB/Web Downloads `webdl`), **Real-Debrid** (Torrent/Magnet/Web unrestrict), **AllDebrid** (Torrent/Magnet/Web unlock), **Premiumize** (Torrent/Magnet/NZB/Web), **Debrid-Link** (Torrent/Magnet/Web downloader), **Offcloud** (Torrent/Magnet/NZB/Web), **EasyDebrid**, and **Put.io**.
  - **2-Thread Parallel Cloud + Priority SSD Worker:** Cloud thread submits & caches new links in Debrid immediately in parallel while SSD worker streams ready releases one at a time in priority order, with live queue reordering (`↑` / `↓` via `POST /api/debrid/move`), queue position (`#1`, `#2`, ...), first-byte progress updates, speed (`MB/s`), ETA, current file tracking, and 3-attempt automatic retries.
  - Streams partial downloads into `/mnt/data/Downloads/Debrid/.incomplete` with **HTTP `Range` resume**, preserves multi-file folder hierarchies (up to 1,024 files per release), skips already-downloaded files, and moves atomically into per-download destination folders.
  - **Security:** `0600` `/config/korraos/debrid/debrid.conf` (`0700` dir), API keys never exposed on `GET /api/debrid/status` and excluded from `/api/system/backup` (`--exclude=debrid`), destination path jailed inside `/mnt/data`, `0600` `/run/korra-debridd.sock` IPC.
- **Debrid Web UI Tab (EN/RU):**
  - **Downloads** sub-tab: provider selector, per-download destination folder (pre-filled with `/mnt/data/Downloads/Debrid`, overridable to `/mnt/data/Movies`, `/mnt/data/Music`, `/mnt/data/Books`, etc.), universal **Link** input (Magnet, file hosters, direct HTTP/HTTPS URLs, NZB URLs) OR `.torrent`/`.nzb` file upload (up to 64 MiB staged on SSD with upload % progress), 2-second auto-refreshing queue with progress bars, **Retry (`↻`)**, **Cancel/Remove**, **Clear Finished**, and **Clear Failed**.
  - **Settings** sub-tab: default provider, download/incomplete directories, battery pause toggle, per-provider capability badges (`Torrent` / `Magnet` / `NZB`), masked API key fields, and live **Test / Проверить** account verification.
  - **Logs** sub-tab: live ring-buffer daemon log viewer.
- **Automatic HTTP Clock Sync (`korra-timesync`):** Syncs system UTC time from HTTP `Date:` headers on Wi-Fi connect, `S66korra-debridd` start, and before HTTPS TLS handshakes when the RTC is unset after cold boot, ensuring strict GnuTLS certificate verification always works without a battery-backed RTC.
- **Files Manager Enhancements:** Added **Show hidden files / Скрытые файлы** toggle (persisted in `localStorage`, hides dotfiles like `.incomplete` by default), **Refresh / Обновить** button, and increased directory listing limit to 500 entries.
- **Automated Tests:** Added `tests/test_korra_debridd.py` (9/9 E2E tests covering `0600` config & backup exclusion, account verify, magnet + custom destination + `.incomplete` HTTP `Range` resume + SHA-256, `.torrent` upload, `.nzb` Usenet upload + non-NZB rejection, path traversal guard, scoped clear, logs, arbitrary file-hoster/web URL downloads via TorBox `webdl`, 2-thread parallel cloud/SSD execution, and queue reordering) wired into GitHub Actions CI.

### Fixed
- **`korra-webd` HTTPS Hang on Stalled Downloads & Non-Blocking Large Downloads:** Fixed infinite `GNUTLS_E_AGAIN` retry loop in `net_write_all()` when a client stalls/drops an HTTPS download (`CLOSE-WAIT`), and offloaded large `/api/files/download` (>256 KiB) transfers to a forked child process so multi-GB browser downloads never block the Web UI.
- **HTTPS Large Upload `Connection reset by peer` (`korra-webd`):** Added RFC 7230 graceful half-close (`graceful_close_fd` with `shutdown(SHUT_WR)` + short drain), `GNUTLS_E_REHANDSHAKE` handling in `net_read()`, SSD `.incomplete` staging for `.torrent`/`.nzb` uploads up to 64 MiB (avoiding 32 MiB `/tmp` tmpfs exhaustion), and upload filename sanitization.
- **TorBox Cloud Finalizing, Verbose Errors & Multi-File Releases (`korra-debridd`):** Wait cleanly in `finalizing` state until `download_present: true` and `files[]` are populated by TorBox CDN, surface verbose `failed (...)` cloud errors immediately, resolve `requestdl` lazily per file, fix `run_cli_cmd` single-write `SIGPIPE`, and move Real-Debrid link list off the worker stack onto heap.

## [1.0.5] — 2026-12-12 (Native Books Library + OPDS 1.2 + KOReader Sync + Soulseek UPnP, Auto-Retries & Reliability)

### Added
- **Native C Books Library (`korra_books.c` inside `korra-webd`, ~2 MiB total RAM, zero new runtime deps):**
  - Forked background library indexer for **EPUB** (OPF metadata + cover), **FB2 / FB2.zip** (metadata + base64 cover), **CBZ** (first image cover), **PDF** (`/Title`, `/Author`), and **MOBI / AZW3 / DJVU**.
  - Compact on-disk binary index (`/mnt/data/.korraos/books/books.idx`) + cover cache, zip-bomb decompression caps, hidden-file & symlink exclusion.
  - **Books & OPDS** Web UI tab (EN/RU): cover bookshelf grid, instant search by title/author/series, format filter, A–Z / Recent sort, direct book upload & delete, and OPDS/KOReader endpoint card.
- **OPDS 1.2 Catalog (`/opds`):** Standards-compliant Atom XML catalog with navigation (All Books, Recently Added, By Author, By Format), pagination, OpenSearch (`/opds/opensearch.xml`), covers, and HTTP Basic Auth (`admin` + KorraOS password, brute-force rate-limited) for **KOReader, Moon+ Reader, PocketBook, KyBook, MapleRead, Panels**.
- **KOReader Progress Sync Server (`/koreader/*`):** Full `kosync` protocol (`users/create`, `users/auth`, `PUT/GET syncs/progress`) with salted SHA-512 `crypt()` user keys in `0600` `kosync_users.conf` (excluded from `/api/system/backup`).
- **Native C UPnP IGD Auto Port Forwarding (`SLSK_UPNP=1`):** Non-blocking SSDP discovery + SOAP `AddPortMapping` with 45-minute lease renewal, Settings toggle, live router mapping status, plus external port-forwarding self-check (`tools.slsknet.org`) and inbound peer counter (`inbound_peers`) in top bar & Settings.
- **Soulseek Auto-Retries, Live Transfer Auto-Refresh & Queue Position Polling:**
  - Automatic 3-attempt backoff retries (`15s` / `30s` / `45s`) for `upload_failed` (code 46), `connection_closed` (resuming `.part`), `connect_timeout` (>45s), and `peer_unreachable`, with full failure/retry/upload logging in **Logs**.
  - 2-second live auto-refresh on the Soulseek P2P tab, periodic `PlaceInQueueRequest (51)` polling, queue summary strip, visual progress bars, and 1-click **Retry (`↻`)**.
  - Automatic skip of already-downloaded files (`already_exists`) in both single-file and folder downloads.
- **Automated Tests:** Added `tests/test_korra_books.py` (EPUB/FB2/PDF indexing, covers, OPDS 1.2 XML + Basic Auth, KOReader Sync, upload/delete) and regression tests in `tests/test_korra_slskd.py` (multi-track same-album download, scoped Clear Finished, duplicate skip, UploadFailed retry/logging, hidden-file share filter, inbound peer tracking).

### Fixed
- **Critical FD Leak in `korra-webd` & `korra-slskd`:** Added `SOCK_CLOEXEC` / `FD_CLOEXEC` and child FD cleanup (`close_extra_fds()`) so restarting services from the Web UI (e.g. `smbd`) can never inherit ports `:80`/`:443` and block `korra-webd` restarts (`EADDRINUSE`).
- **Multi-Track Album Download `open_part_failed`:** Recreate `.incomplete/<Album>` parent directory on demand before opening each `.part` file so track #2+ never fails after track #1 cleans up the temporarily empty folder.
- **Scoped `Clear Finished`:** `Clear Finished` now removes only `completed` transfers per tab (`clear dl` / `clear ul`), with a separate **Clear Failed** button (`clear dl_failed` / `clear ul_failed`) so failed/queued/cancelled transfers are never wiped accidentally.
- **Shared Library Hidden-File Filter:** Explicitly skip dotfiles (`.*`) plus OS/NAS metadata (`lost+found`, `@eaDir`, `$RECYCLE.BIN`, `System Volume Information`, `Thumbs.db`, `desktop.ini`).

## [1.0.4] — 2026-12-12 (Native Lightweight Soulseek Daemon `korra-slskd` + Tabbed Web UI)

### Added
- **`korra-slskd` (Native C Soulseek P2P Daemon):** Ultra-lightweight event-driven C daemon (`~69 KiB` stripped ARMv7 binary, **~0.7–2 MiB RAM** even with a 20,000-file / ~500 GB FLAC library, zero extra Buildroot runtime dependencies beyond already-present `zlib`).
- **On-Disk Inverted Search Index & Streaming Shares:**
  - Builds compact binary `shares.idx` + pre-compressed streaming `shares.zlib` in a forked worker process (100% of temporary scan RAM returned to OS on exit; 0 MiB RAM spike on `SharesRequest`).
  - Zero-dependency audio header parser for FLAC (`STREAMINFO`), MP3 (MPEG/Xing/VBRI), and WAV metadata.
  - Sub-millisecond on-disk token search (`AND` + `-exclusions`), O(log N) exact virtual-path upload lookup (symlink & path-traversal immune), `AcceptChildren=0` leaf node, and **battery-aware upload auto-pause** via `/run/korra-hwd.json`.
- **Full Soulseek Wire Protocol & `.incomplete` Downloads:**
  - Server Login (MD5), `SetWaitPort`, `SharedFoldersFiles`, `FileSearch`, `GetPeerAddress`, `ConnectToPeer`, `PierceFirewall`, `PeerInit`, `SharesRequest`/`SharesResponse`, `FileSearchResponse`, `QueueUpload`, `TransferRequest`/`TransferResponse`, and P2P `F`-socket transfers with `uint64` `.part` resume.
  - Partial downloads are stored in `/mnt/data/Downloads/Soulseek/.incomplete` by default (configurable via `SLSK_INCOMPLETE_DIR`) and moved atomically into the completed download folder on finish.
- **Wishlist Search (`WishlistSearch 103` + `WishlistInterval 104`):** Persistent wishlist queries in `0600` `/config/korraos/slsk/wishlist.conf`, auto-polled round-robin respecting the server interval with deduplicated per-item hit lists.
- **Browse & Download User Shares (`SharesRequest 4` → `SharesResponse 5`):** Browse any peer's shared folders/files directly from search/wishlist results (or by username), filter locally, download individual files, or queue an entire album via **Download Folder**.
- **User-to-User Private Messages (`MessageUser 22` + `MessageAcked 23`):** Direct PM-only chat between users (no public chat rooms) with automatic server acknowledgement and 1-click **PM** from search results.
- **Tabbed Soulseek Web UI & REST API (`/api/slsk/*`):** Dedicated **Soulseek P2P** section (EN/RU) with top status pills and 8 client-style sub-tabs (**Search**, **Downloads**, **Uploads**, **Browse Shares**, **Wishlist**, **Messages**, **Logs**, **Settings**) with live count badges, **folder-grouped collapsible search & wishlist results** (1-click **Download Folder**, **Shares**, **PM**, and live result filter), server/port settings (`vps.slsknet.org:2271` default), and live daemon log viewer. Credentials are stored in `0600` `/config/korraos/slsk/slsk.conf`, excluded from `/api/system/backup`, and never returned in `GET` responses.
- **Automated Protocol E2E & 20K-File Scale Benchmark:** Added `tests/test_korra_slskd.py` (MD5 login, `.incomplete` + 64 KiB resume + atomic move, Wishlist Search, user share browse + Download Folder, PM recv/ack/send, upload, battery auto-pause, and 20,000-file scale benchmark) and wired into GitHub Actions CI.

## [1.0.3] — 2026-12-12 (SMB3 Enable/Disable Toggle)

### Added
- **SMB3 Service Control (`/usr/sbin/korra-smb`, `GET/POST /api/system/smb`):** Added persistent enable/disable control for Samba SMB2/SMB3 (`smbd`, port `445`) via `/config/korraos/services.conf` (`ENABLE_SMB=0|1`, `0600` permissions) — takes effect immediately and persists across reboots.
- **Web UI Card:** Added **SMB3 File Server (Samba)** card in **System & ZRAM** tab (EN/RU) with live running/boot status and toggle synced with the **System Services** card.
- **Hardened `S60korra-samba`:** Made `start` idempotent and ensured `stop` cleanly terminates all `smbd` workers and removes stale `/run/samba/smbd.pid`.
- **Automated Tests:** Added `GET/POST /api/system/smb` persistence, `0600` mode, and input-validation assertions in `tests/test_korra_webd.py`.

## [1.0.2] — 2026-12-12 (Native HTTPS / TLS 1.2 & 1.3)

### Added
- **Native GnuTLS HTTPS (`:443`)** in `korra-webd` (TLS 1.2 / 1.3 only, zero extra library bloat by reusing existing `libgnutls.so.30`).
- **Auto-generated ECDSA P-256 self-signed X.509v3 certificate** stored persistently in `/config/korraos/tls/` (`0700` dir, `0600` key, excluded from `/api/system/backup`) with SANs (`korraos.local`, `192.168.60.1`, `127.0.0.1`, active LAN IPv4); custom `cert.pem`/`key.pem` supported automatically.
- **Web UI & API (`GET/POST /api/system/tls`):** Displays HTTPS status & certificate SHA-256 fingerprint, plus persistent toggle to enforce **HTTP (:80) → HTTPS (:443) 301 redirect** with `Strict-Transport-Security` and `Secure` session cookies.
- **CI & Live Verification:** Added `libgnutls28-dev` to GitHub Actions CI to test full TLS 1.2/1.3 HTTPS, `Secure` cookie, 301 redirect, and HSTS automatically.

## [1.0.1] — 2026-12-12 (Security Hardening)

### Security Fixes & Hardening (see `docs/SECURITY_AUDIT.md`)
- **`korra-webd`:** Fixed dangling-symlink file-write bypass (`O_NOFOLLOW` + `lstat()` check), `Content-Disposition` filename header injection, config backup secret exposure (excluded `dropbear`, `samba`, `auth.hash`, moved temp archive to `0600` private dir), added per-IP login brute-force rate limiting (`429`), constant-time hash/token compare, fail-closed `/dev/urandom`, strict single-line `Cookie:` parser, `POST /api/auth/logout`, session invalidation on password change, `Origin` vs `Host` CSRF protection, strict `Content-Security-Policy` + `X-Frame-Options: DENY` + `Referrer-Policy`, duplicate/negative `Content-Length` & `413` oversized JSON guards, `%00` URL NUL-byte rejection, and `/run/korra-poweroff` handoff.
- **`korra-ota` & `korra-install.sh`:** Added tarball path-traversal (`..`) and absolute-path (`/`) rejection in both `korra-ota` and Slot A `init.korra-selector`, plus strict `0700`/`0600` OTA staging permissions.
- **Samba (`smb.conf`):** Disabled legacy NetBIOS port `139` (`smb ports = 445`, `disable netbios = yes`), disabled NTLMv1/LanMan (`ntlm auth = no`, `lanman auth = no`), enabled `smb encrypt = desired` & `server signing = auto`, and disabled symlinks/wide links (`follow symlinks = no`, `wide links = no`, `unix extensions = no`).
- **System & Daemons:** Tightened `/run/korra-hwd.sock` and `/run/hostapd-*.conf` to `0600`, `/config/korraos/*` dirs to `0700`, `umask 077` in `S50korra-webd`, strict SSH key base64 validation & empty-root-password guard in `korra-ssh`, moved script temp files to `/run/`, added Linux 3.10 network hardening sysctls, and expanded `tests/test_korra_webd.py` to 15 integration & security tests.

## [1.0.0] — 2026-12-12

### Added & Verified on Physical Hardware
- Native `/dev/gpio` physical button interrupt handling in `korra-hwd` (`gpio-78` SD Copy -> `SIGUSR2` -> `korra-import --button`, `gpio-77` Power -> `SIGUSR1`), automatic startup `chemical_id` (`0x28`) query, and coordinated `MCU_CMD_SW_POWEROFF` (`0x19`) in `S15korra-hwd` after clean `/mnt/data` unmount.
- exFAT / NTFS / HFS+ read-only fallback via `ufsd.ko` (`mount -t ufsd -o ro,nls=utf8`), live deduplication skip progress reporting, and clean `SIGTERM`/`SIGINT` lock/unmount cleanup in `korra-import`.
- Web UI config backup (`GET /api/system/backup`), HTTP OTA upload (`POST /api/system/ota` with `/config/korraos/ota/` staging and automatic SHA-256 calculation), SSH/SFTP management, AP+STA Wi-Fi client uplink, and full EN/RU human-readable cards/tables across all 6 tabs.
- Full physical acceptance verification on WD My Passport Wireless SSD with Samsung 870 QVO 8 TB:
  - 10/10 consecutive warm reboots + **10/10 physical cold power-off/power-on cycles** on battery (`20..21 MiB` RAM, `256 MiB` ZRAM, `7.2 TiB` EXT4 with 0 journal recovery, `MCU 5.19`, `chemical_id 0014`, HTTP `200`).
  - Live mounted EXT4 R/W + `drop_caches` SHA-256 verified up to **6.53 TiB** physical LBA (`14` files >2 TiB, `8` >4 TiB) and `2.5 TiB` 64-bit file offset.
  - Physical SD Copy button on 128 GB exFAT SDXC (42.8 MiB RAW SHA-256 match), 8 GB USB-A FAT32 flash import + deduplication (`copied: 2` / `skipped: 2`), and USB 3.0 Micro-B DAS hot-switch (`1058:2601` 7.3T EXT4 on host PC, SHA-256 match).
  - Live fail-safe auto-rollback drill (`boot-mode=try` + `boot-tried` without `boot-ok` -> auto `stock` -> KorraOS) and Web UI HTTP transactional OTA update.

### P0 — Hardware Baseline (Complete)
- Verified autonomous boot on WD My Passport Wireless SSD with unlocked Samsung 870 QVO 8 TB and patched ASM1151W bridge (`1007`).
- Verified SMART (`smartctl -d sat`) and ATA TRIM pass-through.
- Backed up SPI NOR (`/dev/mtd0`, 8 MiB), `/dev/sdc1` boot assets, and 4 GiB HiddenV1..3 privately with SHA-256 verification.
- Documented hardware architecture, multi-LUN storage layout, and stock firmware baseline metrics.

### P1–P5 — Live Hardware Bring-Up on WD My Passport Wireless SSD (2026-12-11)
- Installed KorraOS cleanly into Slot B (`/dev/sdd2`, 66 MiB used) with stock `/dev/sdd1` untouched and zero SPI NOR/bridge/MCU writes.
- Verified 3 consecutive zero-touch boots into KorraOS (`21 MiB` idle RAM / `477 MiB` total, `load average 0.03`).
- Verified live STM32F0 MCU telemetry via `korra-hwd` (`484 KiB` RSS: battery %, charging state, mV, 4x temperatures).
- Fixed dual-band Wi-Fi AP bring-up on upstream `hostapd 2.12` + vendor `8811au.ko` (`chbw_info` `40 1 2` after HT_SCAN): `KorraOS-5G` (ch 40 HT40) + `KorraOS-2G` (ch 6) on `br0`.
- Formatted 8 TB Samsung 870 QVO (`/dev/sda2`) to Linux 3.10.24-compatible EXT4 (`7.2 TiB`) with SSD-endurance tuning (`noatime,nodiratime,commit=60`, `vm.swappiness=20`, `dirty_writeback_centisecs=1500`, ZRAM 256 MiB ON, SSD disk swap OFF).
- Verified full-disk TRIM, backup superblocks at 2.40 TiB and 7.21 TiB, 64 MiB and >4 GiB SHA-256, live Web UI + File Manager 8 MiB SHA-256, SFTP SHA-256, and Samba 4.22.11 SMB3 8 MiB SHA-256 (with SMB1 and anonymous access rejected).

### P1–P5 — Initial System Implementation
- Added Buildroot 2025.02.20 LTS external tree (`korraos_defconfig`) targeting ARMv7 Cortex-A7 with glibc compiled against Linux 3.10 headers.
- Reverse engineered and documented the complete STM32F0 MCU UART1 (`/dev/ttyS1`) protocol (`docs/MCU_PROTOCOL.md`).
- Implemented native C event-driven hardware daemon (`korra-hwd`, ~23 KiB) with 6 host unit test groups.
- Implemented native C HTTP/REST backend (`korra-webd`, ~39 KiB) with 64-bit streaming file operations, canonical path jail, SHA-512 session auth, and 8 host integration tests.
- Created offline ZimaOS/CasaOS-inspired responsive Web UI (`webui/`, ~25 KiB total, EN/RU, light/dark, zero external CDN).
- Implemented `korra-zram` (safe ZRAM + SSD swap manager), `korra-import` (SD/USB deduplicating importer with MCU LED progress), `korra-net`, and `korra-storage`.
- Implemented safe A/B Slot B (`/dev/sdd2`) installer (`scripts/korra-install.sh`) with preflight, dry-run, and automatic rollback to stock WD OS (verified `--preflight` and `--dry-run` on live hardware).
- Added GitHub Actions CI workflow (passing).
