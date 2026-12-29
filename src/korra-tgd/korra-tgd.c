/*
 * korra-tgd — Lightweight native C Telegram notification, health-alert,
 * interactive ChatOps bot, and 2FA push-approval daemon for KorraOS.
 *
 * Security & resource invariants:
 * - Runs unprivileged (uid=korra) — never reads auth.hash, 2fa.conf, or wifi.conf.
 * - Strictly authorizes incoming bot messages and callback queries by numeric CHAT_ID.
 * - Zero SSD writes during idle; health checks read existing RAM files under /run and /proc.
 * - Non-blocking IPC over /run/korra-tgd.sock (0660) with ring-buffer delivery queue,
 *   deduplication/cooldown, exponential backoff for offline resilience, and on-demand
 *   2FA long-polling.
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <stdlib.h>
#ifndef KORRA_TGD_HTTP_FALLBACK
#include <curl/curl.h>
#else
typedef struct { int dummy; } CURL;
static inline void curl_global_init(long f) { (void)f; }
static inline void curl_global_cleanup(void) {}
static inline CURL *curl_easy_init(void) { return (CURL *)calloc(1, sizeof(CURL)); }
static inline void curl_easy_cleanup(CURL *c) { free(c); }
#define CURL_GLOBAL_DEFAULT 0
#endif
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define TG_QUEUE_MAX        48
#define TG_DEDUP_MAX        64
#define TG_RECENT_MAX       12
#define TG_2FA_SLOTS        16
#define TG_TEXT_MAX         2048
#define TG_REQ_MAX          8192
#define TG_RESP_MAX         (256 * 1024)

typedef struct {
    bool    enabled;
    bool    lang_ru;
    char    bot_token[160];
    int64_t chat_id;
    int64_t channel_id; /* optional private channel (-100...) for status alerts */
    bool    bot_commands;
    bool    poll_on_battery;
    bool    alert_power;
    bool    alert_thermal;
    bool    alert_storage;
    bool    alert_security;
    bool    alert_services;
    bool    alert_import;
    bool    alert_tasks;
    int     thresh_ssd_temp;
    int     thresh_cpu_temp;
    int     thresh_disk_free_pct;
    int     thresh_bat_low;
} tg_cfg_t;

typedef enum {
    JOB_NOTIFY = 0,
    JOB_2FA_SEND,
    JOB_2FA_EDIT
} job_type_t;

typedef struct {
    job_type_t type;
    char       text[TG_TEXT_MAX];
    char       challenge_id[96];
    int64_t    message_id;
    time_t     created_at;
    time_t     expires_at; /* 0 = no expiry */
    int        attempts;
    time_t     next_try_at;
} tg_job_t;

typedef struct {
    char   key[96];
    time_t last_sent;
} dedup_entry_t;

typedef struct {
    time_t ts;
    char   severity[16];
    char   category[24];
    char   summary[256];
} recent_alert_t;

typedef struct {
    char    challenge_id[96];
    int64_t message_id;
    char    base_text[1024];
    time_t  expires_at;
    bool    resolved;
} tfa_msg_t;

static volatile sig_atomic_t g_running = 1;

static char g_cfg_path[PATH_MAX]      = "/config/korraos/telegram/telegram.conf";
static char g_lang_path[PATH_MAX]     = "";
static char g_sock_path[PATH_MAX]     = "/run/korra-tgd.sock";
static char g_webd_ctl_path[PATH_MAX] = "/run/korra-webd-ctl.sock";
static char g_hwd_path[PATH_MAX]      = "/run/korra-hwd.json";
static char g_smart_path[PATH_MAX]    = "/run/korra-smart-history";
static char g_import_path[PATH_MAX]   = "/run/korra-import.json";
static char g_data_root[PATH_MAX]     = "/mnt/data";
static char g_bat_flag[PATH_MAX]      = "/run/korra-on-battery";
static char g_api_base[256]           = "https://api.telegram.org";
static char g_run_user[64]            = "";
static int  g_health_interval         = 30;
static int  g_poll_timeout_cmd        = 20;
static int  g_poll_timeout_2fa        = 8;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_sender_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t  g_poller_cv = PTHREAD_COND_INITIALIZER;

static tg_cfg_t       g_cfg;
static tg_job_t       g_queue[TG_QUEUE_MAX];
static int            g_q_len = 0;
static dedup_entry_t  g_dedup[TG_DEDUP_MAX];
static recent_alert_t g_recent[TG_RECENT_MAX];
static int            g_recent_cnt = 0;
static tfa_msg_t      g_2fa_msgs[TG_2FA_SLOTS];

static time_t         g_2fa_poll_until = 0;
static int64_t        g_last_update_id = 0;
static time_t         g_start_ts = 0;
static uint64_t       g_sent_total = 0;
static uint64_t       g_failed_total = 0;
static time_t         g_last_ok_ts = 0;
static char           g_last_err[160] = "";

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

/* ---- String & JSON Helpers ---- */

static bool valid_bot_token(const char *t) {
    if (!t || !t[0]) return false;
    size_t len = strlen(t);
    if (len < 10 || len >= 150) return false;
    bool has_colon = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)t[i];
        if (c == ':') { has_colon = true; continue; }
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    }
    return has_colon;
}

static bool valid_hex_id(const char *s, size_t min_len, size_t max_len) {
    if (!s) return false;
    size_t n = strlen(s);
    if (n < min_len || n > max_len) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

static size_t json_escape(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return 0;
    size_t j = 0;
    if (!src) { dst[0] = '\0'; return 0; }
    for (size_t i = 0; src[i] && j + 7 < dst_sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"')       { dst[j++] = '\\'; dst[j++] = '"'; }
        else if (c == '\\') { dst[j++] = '\\'; dst[j++] = '\\'; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if (c == '\t') { dst[j++] = '\\'; dst[j++] = 't'; }
        else if (c < 0x20)  {
            j += (size_t)snprintf(dst + j, dst_sz - j, "\\u%04x", c);
        } else {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
    return j;
}

/* Locate a top-level (depth 1) key inside a JSON object string [obj, obj_end). */
static const char *json_find_key_obj(const char *obj, const char *obj_end, const char *key) {
    if (!obj || !obj_end || obj >= obj_end) return NULL;
    size_t klen = strlen(key);
    const char *p = obj;
    while (p < obj_end && *p != '{') p++;
    if (p >= obj_end) return NULL;
    p++;
    int depth = 1;
    while (p < obj_end && depth > 0) {
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
        if (p >= obj_end) break;
        if (*p == '}') { depth--; p++; continue; }
        if (*p == '{' || *p == '[') {
            int sub = 1;
            char open_c = *p, close_c = (*p == '{') ? '}' : ']';
            p++;
            while (p < obj_end && sub > 0) {
                if (*p == '"') {
                    p++;
                    while (p < obj_end && *p != '"') {
                        if (*p == '\\' && p + 1 < obj_end) p += 2;
                        else p++;
                    }
                    if (p < obj_end) p++;
                } else {
                    if (*p == open_c) sub++;
                    else if (*p == close_c) sub--;
                    p++;
                }
            }
            continue;
        }
        if (*p == '"') {
            const char *ks = p + 1;
            p++;
            while (p < obj_end && *p != '"') {
                if (*p == '\\' && p + 1 < obj_end) p += 2;
                else p++;
            }
            const char *ke = p;
            if (p < obj_end) p++;
            while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
            if (p < obj_end && *p == ':') {
                p++;
                while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
                if (depth == 1 && (size_t)(ke - ks) == klen && memcmp(ks, key, klen) == 0) {
                    return p;
                }
                /* Skip value */
                if (p < obj_end && *p == '"') {
                    p++;
                    while (p < obj_end && *p != '"') {
                        if (*p == '\\' && p + 1 < obj_end) p += 2;
                        else p++;
                    }
                    if (p < obj_end) p++;
                } else if (p < obj_end && (*p == '{' || *p == '[')) {
                    int sub = 1;
                    char open_c = *p, close_c = (*p == '{') ? '}' : ']';
                    p++;
                    while (p < obj_end && sub > 0) {
                        if (*p == '"') {
                            p++;
                            while (p < obj_end && *p != '"') {
                                if (*p == '\\' && p + 1 < obj_end) p += 2;
                                else p++;
                            }
                            if (p < obj_end) p++;
                        } else {
                            if (*p == open_c) sub++;
                            else if (*p == close_c) sub--;
                            p++;
                        }
                    }
                } else {
                    while (p < obj_end && *p != ',' && *p != '}' && *p != ']') p++;
                }
            }
            continue;
        }
        p++;
    }
    return NULL;
}

static bool json_parse_str_at(const char *p, const char *end, char *out, size_t out_sz) {
    if (!p || p >= end || *p != '"' || !out || out_sz == 0) return false;
    p++;
    size_t j = 0;
    while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
            p++;
            char c = *p++;
            if (j + 1 >= out_sz) continue;
            if (c == 'n') out[j++] = '\n';
            else if (c == 'r') out[j++] = '\r';
            else if (c == 't') out[j++] = '\t';
            else if (c == '"' || c == '\\' || c == '/') out[j++] = c;
            else if (c == 'u' && p + 4 <= end) {
                unsigned code = 0;
                if (sscanf(p, "%4x", &code) == 1) {
                    if (code < 0x80 && j + 1 < out_sz) out[j++] = (char)code;
                    else if (code < 0x800 && j + 2 < out_sz) {
                        out[j++] = (char)(0xC0 | (code >> 6));
                        out[j++] = (char)(0x80 | (code & 0x3F));
                    } else if (j + 3 < out_sz) {
                        out[j++] = (char)(0xE0 | (code >> 12));
                        out[j++] = (char)(0x80 | ((code >> 6) & 0x3F));
                        out[j++] = (char)(0x80 | (code & 0x3F));
                    }
                }
                p += 4;
            } else {
                out[j++] = c;
            }
        } else {
            if (j + 1 < out_sz) out[j++] = *p;
            p++;
        }
    }
    out[j] = '\0';
    return (p < end && *p == '"');
}

static bool json_obj_get_str(const char *obj, const char *end, const char *key, char *out, size_t out_sz) {
    const char *v = json_find_key_obj(obj, end, key);
    return json_parse_str_at(v, end, out, out_sz);
}

static bool json_obj_get_i64(const char *obj, const char *end, const char *key, int64_t *out) {
    const char *v = json_find_key_obj(obj, end, key);
    if (!v || v >= end) return false;
    if (*v == '"') v++;
    if (!(*v == '-' || isdigit((unsigned char)*v))) return false;
    char *ep = NULL;
    long long val = strtoll(v, &ep, 10);
    if (ep == v) return false;
    *out = (int64_t)val;
    return true;
}

static bool json_obj_get_bool(const char *obj, const char *end, const char *key, bool *out) {
    const char *v = json_find_key_obj(obj, end, key);
    if (!v || v >= end) return false;
    if (end - v >= 4 && memcmp(v, "true", 4) == 0)  { *out = true;  return true; }
    if (end - v >= 5 && memcmp(v, "false", 5) == 0) { *out = false; return true; }
    if (*v == '1') { *out = true; return true; }
    if (*v == '0') { *out = false; return true; }
    return false;
}

static bool json_obj_get_subobj(const char *obj, const char *end, const char *key,
                                const char **sub_start, const char **sub_end) {
    const char *v = json_find_key_obj(obj, end, key);
    if (!v || v >= end || (*v != '{' && *v != '[')) return false;
    char open_c = *v, close_c = (*v == '{') ? '}' : ']';
    const char *p = v + 1;
    int depth = 1;
    while (p < end && depth > 0) {
        if (*p == '"') {
            p++;
            while (p < end && *p != '"') {
                if (*p == '\\' && p + 1 < end) p += 2;
                else p++;
            }
            if (p < end) p++;
        } else {
            if (*p == open_c) depth++;
            else if (*p == close_c) depth--;
            p++;
        }
    }
    if (depth != 0) return false;
    *sub_start = v;
    *sub_end = p;
    return true;
}

static bool read_file_buf(const char *path, char *buf, size_t sz) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, sz - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return true;
}

/* ---- Configuration ---- */

static void cfg_defaults(tg_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    c->enabled = false;
    c->bot_commands = true;
    c->poll_on_battery = false;
    c->alert_power = true;
    c->alert_thermal = true;
    c->alert_storage = true;
    c->alert_security = true;
    c->alert_services = true;
    c->alert_import = true;
    c->alert_tasks = true;
    c->thresh_ssd_temp = 60;
    c->thresh_cpu_temp = 78;
    c->thresh_disk_free_pct = 5;
    c->thresh_bat_low = 15;
}

static void cfg_load_locked(void) {
    tg_cfg_t c;
    cfg_defaults(&c);
    int fd = open(g_cfg_path, O_RDONLY | O_NOFOLLOW);
    if (fd >= 0) {
        FILE *f = fdopen(fd, "r");
        if (f) {
            char line[384];
            while (fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\r\n")] = '\0';
                char *eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                const char *k = line, *v = eq + 1;
                if (!strcmp(k, "ENABLED")) c.enabled = (atoi(v) != 0);
                else if (!strcmp(k, "BOT_TOKEN")) snprintf(c.bot_token, sizeof(c.bot_token), "%.159s", v);
                else if (!strcmp(k, "CHAT_ID")) c.chat_id = strtoll(v, NULL, 10);
                else if (!strcmp(k, "CHANNEL_ID")) c.channel_id = strtoll(v, NULL, 10);
                else if (!strcmp(k, "BOT_COMMANDS")) c.bot_commands = (atoi(v) != 0);
                else if (!strcmp(k, "POLL_ON_BATTERY")) c.poll_on_battery = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_POWER")) c.alert_power = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_THERMAL")) c.alert_thermal = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_STORAGE")) c.alert_storage = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_SECURITY")) c.alert_security = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_SERVICES")) c.alert_services = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_IMPORT")) c.alert_import = (atoi(v) != 0);
                else if (!strcmp(k, "ALERT_TASKS")) c.alert_tasks = (atoi(v) != 0);
                else if (!strcmp(k, "THRESH_SSD_TEMP")) c.thresh_ssd_temp = atoi(v);
                else if (!strcmp(k, "THRESH_CPU_TEMP")) c.thresh_cpu_temp = atoi(v);
                else if (!strcmp(k, "THRESH_DISK_FREE_PCT")) c.thresh_disk_free_pct = atoi(v);
                else if (!strcmp(k, "THRESH_BAT_LOW")) c.thresh_bat_low = atoi(v);
            }
            fclose(f);
        } else {
            close(fd);
        }
    }
    if (c.thresh_ssd_temp < 40) c.thresh_ssd_temp = 40;
    if (c.thresh_ssd_temp > 85) c.thresh_ssd_temp = 85;
    if (c.thresh_cpu_temp < 50) c.thresh_cpu_temp = 50;
    if (c.thresh_cpu_temp > 95) c.thresh_cpu_temp = 95;
    if (c.thresh_disk_free_pct < 1) c.thresh_disk_free_pct = 1;
    if (c.thresh_disk_free_pct > 50) c.thresh_disk_free_pct = 50;
    if (c.thresh_bat_low < 6) c.thresh_bat_low = 6;
    if (c.thresh_bat_low > 50) c.thresh_bat_low = 50;
    if (!valid_bot_token(c.bot_token)) c.bot_token[0] = '\0';

    /* Load persistent UI/device language (default: English) */
    char lp[PATH_MAX];
    if (g_lang_path[0]) {
        snprintf(lp, sizeof(lp), "%s", g_lang_path);
    } else {
        /* Derive <cfg_root>/lang from <cfg_root>/telegram/telegram.conf */
        char tmp[PATH_MAX];
        snprintf(tmp, sizeof(tmp), "%s", g_cfg_path);
        char *s1 = strrchr(tmp, '/');
        if (s1) {
            *s1 = '\0';
            char *s2 = strrchr(tmp, '/');
            if (s2) {
                *s2 = '\0';
                snprintf(lp, sizeof(lp), "%.4080s/lang", tmp);
            } else {
                snprintf(lp, sizeof(lp), "/config/korraos/lang");
            }
        } else {
            snprintf(lp, sizeof(lp), "/config/korraos/lang");
        }
    }
    char lbuf[16] = "";
    if (read_file_buf(lp, lbuf, sizeof(lbuf))) {
        c.lang_ru = (strncmp(lbuf, "ru", 2) == 0 && (lbuf[2] == '\0' || lbuf[2] == '\n' || lbuf[2] == '\r'));
    } else {
        c.lang_ru = false;
    }

    g_cfg = c;
}

static bool cfg_ready(const tg_cfg_t *c) {
    return c->bot_token[0] != '\0' && (c->chat_id != 0 || c->channel_id != 0);
}

static int64_t cfg_alert_chat_id(const tg_cfg_t *c) {
    return (c->channel_id != 0) ? c->channel_id : c->chat_id;
}

static int64_t cfg_2fa_chat_id(const tg_cfg_t *c) {
    return (c->chat_id != 0) ? c->chat_id : c->channel_id;
}

static bool category_enabled(const tg_cfg_t *c, const char *cat) {
    if (!cat || !cat[0]) return true;
    if (!strcmp(cat, "2fa") || !strcmp(cat, "test")) return true;
    if (!c->enabled) return false;
    if (!strcmp(cat, "power"))    return c->alert_power;
    if (!strcmp(cat, "thermal"))  return c->alert_thermal;
    if (!strcmp(cat, "storage"))  return c->alert_storage;
    if (!strcmp(cat, "security")) return c->alert_security;
    if (!strcmp(cat, "services")) return c->alert_services;
    if (!strcmp(cat, "import"))   return c->alert_import;
    if (!strcmp(cat, "tasks"))    return c->alert_tasks;
    return true;
}

/* ---- HTTP Client (libcurl) ---- */

#ifndef KORRA_TGD_HTTP_FALLBACK
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} mem_buf_t;

static size_t curl_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata) {
    mem_buf_t *m = (mem_buf_t *)userdata;
    size_t n = size * nmemb;
    if (m->len + n >= m->cap) {
        size_t allow = (m->cap > m->len + 1) ? (m->cap - m->len - 1) : 0;
        if (allow > 0) {
            memcpy(m->data + m->len, ptr, allow);
            m->len += allow;
            m->data[m->len] = '\0';
        }
        return n; /* drain cleanly */
    }
    memcpy(m->data + m->len, ptr, n);
    m->len += n;
    m->data[m->len] = '\0';
    return n;
}

static bool tg_api_call(CURL *curl, const char *token, const char *method,
                        const char *json_body, long timeout_s,
                        char *resp_buf, size_t resp_sz, char *err_out, size_t err_sz) {
    if (!curl || !valid_bot_token(token)) {
        if (err_out) snprintf(err_out, err_sz, "invalid_bot_token");
        return false;
    }
    char url[512];
    snprintf(url, sizeof(url), "%s/bot%s/%s", g_api_base, token, method);

    mem_buf_t mb = { .data = resp_buf, .len = 0, .cap = resp_sz };
    if (resp_buf && resp_sz > 0) resp_buf[0] = '\0';

    struct curl_slist *hdrs = NULL;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json; charset=utf-8");

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_body ? json_body : "{}");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &mb);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "KorraOS-tgd/1.0");
    if (strncmp(g_api_base, "https://", 8) == 0) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        if (access("/etc/ssl/certs/ca-certificates.crt", R_OK) == 0)
            curl_easy_setopt(curl, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
    }

    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(hdrs);

    if (rc != CURLE_OK) {
        if (err_out) snprintf(err_out, err_sz, "curl: %s", curl_easy_strerror(rc));
        return false;
    }
    bool ok = false;
    if (mb.len > 0) (void)json_obj_get_bool(resp_buf, resp_buf + mb.len, "ok", &ok);
    if (http_code != 200 || !ok) {
        char desc[128] = "";
        if (mb.len > 0) (void)json_obj_get_str(resp_buf, resp_buf + mb.len, "description", desc, sizeof(desc));
        if (err_out) {
            if (desc[0]) snprintf(err_out, err_sz, "tg_%ld: %.120s", http_code, desc);
            else snprintf(err_out, err_sz, "http_%ld", http_code);
        }
        return false;
    }
    return true;
}
#else
/* Host-test HTTP/1.1 loopback transport (used only when building host tests without libcurl-devel) */
static bool tg_api_call(CURL *curl, const char *token, const char *method,
                        const char *json_body, long timeout_s,
                        char *resp_buf, size_t resp_sz, char *err_out, size_t err_sz) {
    (void)curl;
    if (!valid_bot_token(token)) {
        if (err_out) snprintf(err_out, err_sz, "invalid_bot_token");
        return false;
    }
    if (strncmp(g_api_base, "http://", 7) != 0) {
        if (err_out) snprintf(err_out, err_sz, "http_fallback_requires_http_api_base");
        return false;
    }
    char host[128] = "127.0.0.1";
    int port = 80;
    const char *hp = g_api_base + 7;
    const char *col = strchr(hp, ':');
    const char *sl = strchr(hp, '/');
    size_t hlen = col ? (size_t)(col - hp) : (sl ? (size_t)(sl - hp) : strlen(hp));
    if (hlen > 0 && hlen < sizeof(host)) { memcpy(host, hp, hlen); host[hlen] = '\0'; }
    if (col) port = atoi(col + 1);

    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { if (err_out) snprintf(err_out, err_sz, "socket_failed"); return false; }
    struct timeval tv = { .tv_sec = timeout_s > 0 ? timeout_s : 10, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1 ||
        connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        if (err_out) snprintf(err_out, err_sz, "connect_failed");
        return false;
    }
    const char *body = json_body ? json_body : "{}";
    size_t blen = strlen(body);
    char hdr[1024];
    int hsz = snprintf(hdr, sizeof(hdr),
        "POST /bot%s/%s HTTP/1.1\r\nHost: %s:%d\r\nContent-Type: application/json\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        token, method, host, port, blen);
    if (write(fd, hdr, (size_t)hsz) != hsz || (blen > 0 && write(fd, body, blen) != (ssize_t)blen)) {
        close(fd);
        if (err_out) snprintf(err_out, err_sz, "write_failed");
        return false;
    }
    char *raw = malloc(resp_sz + 4096);
    if (!raw) { close(fd); return false; }
    size_t got = 0;
    while (got + 1 < resp_sz + 4096) {
        ssize_t n = read(fd, raw + got, (resp_sz + 4095) - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    raw[got] = '\0';
    int http_code = 0;
    (void)sscanf(raw, "HTTP/%*s %d", &http_code);
    char *sep = strstr(raw, "\r\n\r\n");
    size_t rlen = 0;
    if (sep && resp_buf && resp_sz > 0) {
        const char *b = sep + 4;
        rlen = strlen(b);
        if (rlen >= resp_sz) rlen = resp_sz - 1;
        memcpy(resp_buf, b, rlen);
        resp_buf[rlen] = '\0';
    }
    free(raw);
    bool ok = false;
    if (rlen > 0) (void)json_obj_get_bool(resp_buf, resp_buf + rlen, "ok", &ok);
    if (http_code != 200 || !ok) {
        if (err_out) snprintf(err_out, err_sz, "http_%d", http_code);
        return false;
    }
    return true;
}
#endif

/* ---- Local Control IPC to korra-webd (/run/korra-webd-ctl.sock) ---- */

static bool webd_ctl_call(const char *cmd_line, char *resp, size_t resp_sz, int timeout_ms) {
    if (resp && resp_sz > 0) resp[0] = '\0';
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    if (tv.tv_sec == 0 && tv.tv_usec < 100000) tv.tv_usec = 100000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un su;
    memset(&su, 0, sizeof(su));
    su.sun_family = AF_UNIX;
    snprintf(su.sun_path, sizeof(su.sun_path), "%.107s", g_webd_ctl_path);

    if (connect(fd, (struct sockaddr *)&su, sizeof(su)) != 0) {
        close(fd);
        return false;
    }
    size_t clen = strlen(cmd_line);
    ssize_t wn = write(fd, cmd_line, clen);
    if (wn != (ssize_t)clen) {
        close(fd);
        return false;
    }
    shutdown(fd, SHUT_WR);

    size_t got = 0;
    while (got + 1 < resp_sz) {
        ssize_t n = read(fd, resp + got, resp_sz - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    if (resp && resp_sz > 0) resp[got] = '\0';
    close(fd);
    return got > 0;
}

/* ---- Queue, Dedup & Recent Alert Helpers ---- */

static void record_recent_locked(const char *sev, const char *cat, const char *text) {
    if (g_recent_cnt >= TG_RECENT_MAX) {
        memmove(&g_recent[0], &g_recent[1], (TG_RECENT_MAX - 1) * sizeof(g_recent[0]));
        g_recent_cnt = TG_RECENT_MAX - 1;
    }
    recent_alert_t *r = &g_recent[g_recent_cnt++];
    memset(r, 0, sizeof(*r));
    r->ts = time(NULL);
    snprintf(r->severity, sizeof(r->severity), "%.15s", sev && sev[0] ? sev : "info");
    snprintf(r->category, sizeof(r->category), "%.23s", cat && cat[0] ? cat : "system");
    /* Compact first line for summary */
    size_t j = 0;
    for (size_t i = 0; text && text[i] && j + 1 < sizeof(r->summary); i++) {
        char c = text[i];
        if (c == '\n' || c == '\r') c = ' ';
        r->summary[j++] = c;
    }
    r->summary[j] = '\0';
}

static bool dedup_check_and_mark_locked(const char *key, int cooldown_s) {
    if (!key || !key[0] || cooldown_s <= 0) return true;
    time_t now = time(NULL);
    int free_i = -1, oldest_i = 0;
    for (int i = 0; i < TG_DEDUP_MAX; i++) {
        if (g_dedup[i].key[0] && strcmp(g_dedup[i].key, key) == 0) {
            if (now - g_dedup[i].last_sent < cooldown_s) return false;
            g_dedup[i].last_sent = now;
            return true;
        }
        if (!g_dedup[i].key[0] && free_i < 0) free_i = i;
        if (g_dedup[i].last_sent < g_dedup[oldest_i].last_sent) oldest_i = i;
    }
    int idx = (free_i >= 0) ? free_i : oldest_i;
    snprintf(g_dedup[idx].key, sizeof(g_dedup[idx].key), "%.95s", key);
    g_dedup[idx].last_sent = now;
    return true;
}

static bool queue_push_locked(const tg_job_t *job, bool priority) {
    if (g_q_len >= TG_QUEUE_MAX) {
        /* Drop oldest non-2FA item to make room */
        int drop = 0;
        for (int i = 0; i < g_q_len; i++) {
            if (g_queue[i].type == JOB_NOTIFY) { drop = i; break; }
        }
        memmove(&g_queue[drop], &g_queue[drop + 1], (size_t)(g_q_len - drop - 1) * sizeof(g_queue[0]));
        g_q_len--;
    }
    if (priority && g_q_len > 0) {
        memmove(&g_queue[1], &g_queue[0], (size_t)g_q_len * sizeof(g_queue[0]));
        g_queue[0] = *job;
        g_q_len++;
    } else {
        g_queue[g_q_len++] = *job;
    }
    pthread_cond_signal(&g_sender_cv);
    return true;
}

static bool enqueue_notify(const char *category, const char *severity,
                           const char *dedup_key, int cooldown_s, const char *text) {
    if (!text || !text[0]) return false;
    pthread_mutex_lock(&g_mu);
    if (!cfg_ready(&g_cfg) || !category_enabled(&g_cfg, category)) {
        pthread_mutex_unlock(&g_mu);
        return false;
    }
    if (!dedup_check_and_mark_locked(dedup_key, cooldown_s)) {
        pthread_mutex_unlock(&g_mu);
        return false;
    }
    record_recent_locked(severity, category, text);
    tg_job_t j;
    memset(&j, 0, sizeof(j));
    j.type = JOB_NOTIFY;
    snprintf(j.text, sizeof(j.text), "%.2040s", text);
    j.created_at = time(NULL);
    j.next_try_at = j.created_at;
    queue_push_locked(&j, false);
    pthread_mutex_unlock(&g_mu);
    return true;
}

static tfa_msg_t *tfa_find_locked(const char *cid) {
    for (int i = 0; i < TG_2FA_SLOTS; i++) {
        if (g_2fa_msgs[i].challenge_id[0] && strcmp(g_2fa_msgs[i].challenge_id, cid) == 0)
            return &g_2fa_msgs[i];
    }
    return NULL;
}

static tfa_msg_t *tfa_alloc_locked(const char *cid) {
    tfa_msg_t *ex = tfa_find_locked(cid);
    if (ex) return ex;
    int pick = 0;
    for (int i = 0; i < TG_2FA_SLOTS; i++) {
        if (!g_2fa_msgs[i].challenge_id[0]) { pick = i; break; }
        if (g_2fa_msgs[i].expires_at < g_2fa_msgs[pick].expires_at) pick = i;
    }
    memset(&g_2fa_msgs[pick], 0, sizeof(g_2fa_msgs[pick]));
    snprintf(g_2fa_msgs[pick].challenge_id, sizeof(g_2fa_msgs[pick].challenge_id), "%.95s", cid);
    return &g_2fa_msgs[pick];
}

/* ---- Sender Thread ---- */

static void *sender_thread_fn(void *arg) {
    (void)arg;
    CURL *curl = curl_easy_init();
    char *resp = malloc(TG_RESP_MAX);
    if (!curl || !resp) {
        if (curl) curl_easy_cleanup(curl);
        free(resp);
        return NULL;
    }

    while (g_running) {
        tg_job_t job;
        tg_cfg_t cfg_snap;
        bool have_job = false;

        pthread_mutex_lock(&g_mu);
        while (g_running) {
            time_t now = time(NULL);
            /* Purge expired jobs first */
            for (int i = g_q_len - 1; i >= 0; i--) {
                if (g_queue[i].expires_at > 0 && now > g_queue[i].expires_at) {
                    memmove(&g_queue[i], &g_queue[i + 1], (size_t)(g_q_len - i - 1) * sizeof(g_queue[0]));
                    g_q_len--;
                }
            }
            int pick = -1;
            time_t earliest = 0;
            if (cfg_ready(&g_cfg)) {
                for (int i = 0; i < g_q_len; i++) {
                    if (g_queue[i].next_try_at <= now) { pick = i; break; }
                    if (earliest == 0 || g_queue[i].next_try_at < earliest)
                        earliest = g_queue[i].next_try_at;
                }
            }
            if (pick >= 0) {
                job = g_queue[pick];
                memmove(&g_queue[pick], &g_queue[pick + 1], (size_t)(g_q_len - pick - 1) * sizeof(g_queue[0]));
                g_q_len--;
                cfg_snap = g_cfg;
                have_job = true;
                break;
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            if (earliest > now) ts.tv_sec = earliest;
            else ts.tv_sec += 2;
            pthread_cond_timedwait(&g_sender_cv, &g_mu, &ts);
        }
        pthread_mutex_unlock(&g_mu);
        if (!have_job || !g_running) break;

        char esc_text[TG_TEXT_MAX * 2];
        json_escape(job.text, esc_text, sizeof(esc_text));
        char payload[TG_TEXT_MAX * 2 + 1024];
        const char *method = "sendMessage";

        if (job.type == JOB_2FA_SEND) {
            char ecid[200];
            json_escape(job.challenge_id, ecid, sizeof(ecid));
            snprintf(payload, sizeof(payload),
                     "{\"chat_id\":%" PRId64 ",\"text\":\"%s\","
                     "\"reply_markup\":{\"inline_keyboard\":[[{\"text\":\"%s\",\"callback_data\":\"2fa:approve:%s\"},"
                     "{\"text\":\"%s\",\"callback_data\":\"2fa:deny:%s\"}]]}}",
                     cfg_2fa_chat_id(&cfg_snap), esc_text,
                     cfg_snap.lang_ru ? "✅ Подтвердить" : "✅ Approve", ecid,
                     cfg_snap.lang_ru ? "❌ Отклонить и блок" : "❌ Deny & Block", ecid);
        } else if (job.type == JOB_2FA_EDIT) {
            method = "editMessageText";
            snprintf(payload, sizeof(payload),
                     "{\"chat_id\":%" PRId64 ",\"message_id\":%" PRId64 ",\"text\":\"%s\",\"reply_markup\":{\"inline_keyboard\":[]}}",
                     cfg_2fa_chat_id(&cfg_snap), job.message_id, esc_text);
        } else {
            snprintf(payload, sizeof(payload),
                     "{\"chat_id\":%" PRId64 ",\"text\":\"%s\"}",
                     cfg_alert_chat_id(&cfg_snap), esc_text);
        }

        char err[160] = "";
        bool ok = tg_api_call(curl, cfg_snap.bot_token, method, payload, 15, resp, TG_RESP_MAX, err, sizeof(err));

        pthread_mutex_lock(&g_mu);
        if (ok) {
            g_sent_total++;
            g_last_ok_ts = time(NULL);
            g_last_err[0] = '\0';
            if (job.type == JOB_2FA_SEND) {
                const char *rs = NULL, *re = NULL;
                if (json_obj_get_subobj(resp, resp + strlen(resp), "result", &rs, &re)) {
                    int64_t mid = 0;
                    if (json_obj_get_i64(rs, re, "message_id", &mid) && mid > 0) {
                        tfa_msg_t *tm = tfa_find_locked(job.challenge_id);
                        if (tm) tm->message_id = mid;
                    }
                }
            }
        } else {
            g_failed_total++;
            snprintf(g_last_err, sizeof(g_last_err), "%.159s", err);
            /* Retry regular alerts (up to 6 attempts) and unexpired 2FA sends (up to 3) */
            job.attempts++;
            int max_att = (job.type == JOB_NOTIFY) ? 6 : (job.type == JOB_2FA_SEND ? 3 : 2);
            time_t now = time(NULL);
            if (job.attempts < max_att && (job.expires_at == 0 || now < job.expires_at)) {
                int delay = (job.type == JOB_2FA_SEND) ? 3 : (5 * (1 << (job.attempts > 4 ? 4 : job.attempts)));
                if (delay > 120) delay = 120;
                job.next_try_at = now + delay;
                queue_push_locked(&job, job.type == JOB_2FA_SEND);
            }
        }
        pthread_mutex_unlock(&g_mu);
    }

    curl_easy_cleanup(curl);
    free(resp);
    return NULL;
}

/* ---- Interactive Bot Command Formatting ---- */

static void build_local_status_text(bool ru, char *out, size_t out_sz) {
    char webd_resp[4096] = "";
    if (webd_ctl_call("BOT_STATUS\n", webd_resp, sizeof(webd_resp), 3000) && webd_resp[0]) {
        snprintf(out, out_sz, "%.*s", (int)(out_sz > 0 ? out_sz - 1 : 0), webd_resp);
        return;
    }
    /* Fallback directly from /run & /proc if korra-webd is unavailable */
    char hwd[1024] = "";
    int bat = -1;
    bool chg = false;
    if (read_file_buf(g_hwd_path, hwd, sizeof(hwd))) {
        int64_t bv = -1;
        if (json_obj_get_i64(hwd, hwd + strlen(hwd), "battery_percent", &bv)) bat = (int)bv;
        (void)json_obj_get_bool(hwd, hwd + strlen(hwd), "charging", &chg);
    }
    struct statvfs sv;
    double free_gib = 0.0, total_gib = 0.0;
    if (statvfs(g_data_root, &sv) == 0 && sv.f_blocks > 0) {
        double fr = (double)(sv.f_frsize ? sv.f_frsize : sv.f_bsize);
        total_gib = ((double)sv.f_blocks * fr) / (1024.0 * 1024.0 * 1024.0);
        free_gib  = ((double)sv.f_bavail * fr) / (1024.0 * 1024.0 * 1024.0);
    }
    snprintf(out, out_sz,
             ru ? "📊 Статус KorraOS (резервный — korra-webd недоступен)\n"
                  "🔋 Батарея: %d%% (%s)\n"
                  "💾 Диск: %.1f / %.1f GiB свободно"
                : "📊 KorraOS Status (fallback — korra-webd unreachable)\n"
                  "🔋 Battery: %d%% (%s)\n"
                  "💾 Storage: %.1f / %.1f GiB free",
             bat, chg ? (ru ? "USB/Зарядка" : "USB/Charging") : (ru ? "Батарея" : "Battery"),
             free_gib, total_gib);
}

static void send_bot_msg_to(CURL *curl, const tg_cfg_t *cfg, int64_t target_chat,
                            const char *text, const char *reply_markup_json) {
    char esc[TG_TEXT_MAX * 2];
    json_escape(text, esc, sizeof(esc));
    char body[TG_TEXT_MAX * 2 + 512];
    if (reply_markup_json && reply_markup_json[0]) {
        snprintf(body, sizeof(body),
                 "{\"chat_id\":%" PRId64 ",\"text\":\"%s\",\"reply_markup\":%s}",
                 target_chat, esc, reply_markup_json);
    } else {
        snprintf(body, sizeof(body), "{\"chat_id\":%" PRId64 ",\"text\":\"%s\"}", target_chat, esc);
    }
    char resp_buf[4096];
    char err[128] = "";
    (void)tg_api_call(curl, cfg->bot_token, "sendMessage", body, 12, resp_buf, sizeof(resp_buf), err, sizeof(err));
}

static int parse_cf_ttl_arg(const char *arg) {
    if (!arg || !arg[0]) return -1;
    while (*arg == ' ' || *arg == '\t') arg++;
    if (!isdigit((unsigned char)*arg)) return -1;
    char *ep = NULL;
    long v = strtol(arg, &ep, 10);
    if (ep == arg || v < 0) return -1;
    if (*ep == 'h' || *ep == 'H' || strncmp(ep, "ч", 2) == 0) v *= 60;
    if (v > 1440) v = 1440;
    return (int)v;
}

static void handle_bot_command(CURL *curl, const tg_cfg_t *cfg, int64_t target_chat, const char *text) {
    while (*text == ' ' || *text == '\t') text++;
    char cmd[64] = "";
    size_t i = 0;
    while (text[i] && !isspace((unsigned char)text[i]) && text[i] != '@' && i + 1 < sizeof(cmd)) {
        cmd[i] = (char)tolower((unsigned char)text[i]);
        i++;
    }
    cmd[i] = '\0';
    const char *arg = text + i;
    while (*arg && !isspace((unsigned char)*arg)) arg++; /* skip @botname */
    while (*arg == ' ' || *arg == '\t') arg++;

    bool ru = cfg->lang_ru;
    char reply[TG_TEXT_MAX] = "";
    const char *markup = NULL;
    if (!strcmp(cmd, "/start") || !strcmp(cmd, "/help")) {
        snprintf(reply, sizeof(reply), "%s",
                 ru ? "🤖 KorraOS Bot\n\n"
                      "/status — система, батарея, температуры, диск, сервисы\n"
                      "/funnel on [мин|ч] — публичная ссылка Tailscale без таймера и лимитов\n"
                      "/funnel off — закрыть публичную ссылку Tailscale Funnel\n"
                      "/funnel — статус Tailscale Funnel\n"
                      "/cf on [мин|ч] — временная ссылка Cloudflare (авто-fallback на Pinggy Free)\n"
                      "/cf off — остановить временную ссылку\n"
                      "/cf — статус временного туннеля\n"
                      "/ts [on|off] — управление приватным Tailscale (или /tunnel)\n"
                      "/logout — сбросить все веб-сессии и доверенные устройства\n"
                      "/alerts — последние уведомления"
                    : "🤖 KorraOS Bot\n\n"
                      "/status — system, battery, temperatures, storage, services\n"
                      "/funnel on [min|h] — public Tailscale link without timer or limits\n"
                      "/funnel off — close public Tailscale Funnel link\n"
                      "/funnel — Tailscale Funnel status\n"
                      "/cf on [min|h] — temporary Cloudflare link (auto-fallback to Pinggy Free)\n"
                      "/cf off — stop temporary link\n"
                      "/cf — temporary tunnel status\n"
                      "/ts [on|off] — manage private Tailscale (or /tunnel)\n"
                      "/logout — sign out all web sessions & revoke trusted devices\n"
                      "/alerts — recent notifications");
    } else if (!strcmp(cmd, "/status")) {
        build_local_status_text(ru, reply, sizeof(reply));
    } else if (!strcmp(cmd, "/cf") || !strcmp(cmd, "/quicktunnel")) {
        char resp[1536] = "";
        const char *cf_stop_markup = ru
            ? "{\"inline_keyboard\":[[{\"text\":\"🛑 Остановить временный туннель\",\"callback_data\":\"cf:stop\"}]]}"
            : "{\"inline_keyboard\":[[{\"text\":\"🛑 Stop Temporary Tunnel\",\"callback_data\":\"cf:stop\"}]]}";
        if (!strncasecmp(arg, "on", 2) || !strncasecmp(arg, "start", 5)) {
            const char *rest = arg + (!strncasecmp(arg, "start", 5) ? 5 : 2);
            int ttl = parse_cf_ttl_arg(rest);
            send_bot_msg_to(curl, cfg, target_chat,
                            ru ? "⏳ Запускаю временный туннель (Cloudflare → Pinggy fallback)..."
                               : "⏳ Starting temporary tunnel (Cloudflare → Pinggy fallback)...", NULL);
            char ctl_cmd[64];
            if (ttl >= 0) snprintf(ctl_cmd, sizeof(ctl_cmd), "BOT_CF_ON %d\n", ttl);
            else snprintf(ctl_cmd, sizeof(ctl_cmd), "BOT_CF_ON\n");
            if (webd_ctl_call(ctl_cmd, resp, sizeof(resp), 34000) && resp[0]) {
                snprintf(reply, sizeof(reply), "%s", resp);
                if (strstr(resp, "https://") && (strstr(resp, ".trycloudflare.com") || strstr(resp, ".pinggy.")))
                    markup = cf_stop_markup;
            } else {
                snprintf(reply, sizeof(reply), "%s",
                         ru ? "⚠️ Не удалось запустить временный туннель (таймаут или korra-webd недоступен)"
                            : "⚠️ Failed to start temporary tunnel (timeout or korra-webd unavailable)");
            }
        } else if (!strncasecmp(arg, "off", 3) || !strncasecmp(arg, "stop", 4)) {
            if (webd_ctl_call("BOT_CF_OFF\n", resp, sizeof(resp), 10000) && resp[0])
                snprintf(reply, sizeof(reply), "%s", resp);
            else
                snprintf(reply, sizeof(reply), "%s", ru ? "⚠️ Не удалось связаться с korra-webd" : "⚠️ Could not reach korra-webd");
        } else {
            if (webd_ctl_call("BOT_CF_STATUS\n", resp, sizeof(resp), 8000) && resp[0]) {
                snprintf(reply, sizeof(reply), "%s", resp);
                if (strstr(resp, "https://") && (strstr(resp, ".trycloudflare.com") || strstr(resp, ".pinggy.")))
                    markup = cf_stop_markup;
            } else {
                snprintf(reply, sizeof(reply), "%s",
                         ru ? "⚠️ Не удалось получить статус временного туннеля"
                            : "⚠️ Failed to get temporary tunnel status");
            }
        }
    } else if (!strcmp(cmd, "/funnel") || !strcmp(cmd, "/public")) {
        char resp[1536] = "";
        const char *fn_stop_markup = ru
            ? "{\"inline_keyboard\":[[{\"text\":\"🛑 Закрыть Tailscale Funnel\",\"callback_data\":\"ts:funnel_off\"}]]}"
            : "{\"inline_keyboard\":[[{\"text\":\"🛑 Close Tailscale Funnel\",\"callback_data\":\"ts:funnel_off\"}]]}";
        if (!strncasecmp(arg, "on", 2) || !strncasecmp(arg, "start", 5)) {
            const char *rest = arg + (!strncasecmp(arg, "start", 5) ? 5 : 2);
            int ttl = parse_cf_ttl_arg(rest);
            if (ttl < 0) ttl = 0;
            send_bot_msg_to(curl, cfg, target_chat,
                            ru ? "⏳ Открываю публичную ссылку Tailscale Funnel..."
                               : "⏳ Opening public Tailscale Funnel link...", NULL);
            char ctl_cmd[64];
            snprintf(ctl_cmd, sizeof(ctl_cmd), "BOT_FUNNEL_ON %d\n", ttl);
            if (webd_ctl_call(ctl_cmd, resp, sizeof(resp), 25000) && resp[0]) {
                snprintf(reply, sizeof(reply), "%s", resp);
                if (strstr(resp, "https://") && strstr(resp, ".ts.net") && !strstr(resp, "login.tailscale.com"))
                    markup = fn_stop_markup;
            } else {
                snprintf(reply, sizeof(reply), "%s",
                         ru ? "⚠️ Не удалось открыть Tailscale Funnel (таймаут или korra-webd недоступен)"
                            : "⚠️ Failed to open Tailscale Funnel (timeout or korra-webd unavailable)");
            }
        } else if (!strncasecmp(arg, "off", 3) || !strncasecmp(arg, "stop", 4)) {
            if (webd_ctl_call("BOT_FUNNEL_OFF\n", resp, sizeof(resp), 18000) && resp[0])
                snprintf(reply, sizeof(reply), "%s", resp);
            else
                snprintf(reply, sizeof(reply), "%s", ru ? "⚠️ Не удалось связаться с korra-webd" : "⚠️ Could not reach korra-webd");
        } else {
            if (webd_ctl_call("BOT_FUNNEL_STATUS\n", resp, sizeof(resp), 10000) && resp[0]) {
                snprintf(reply, sizeof(reply), "%s", resp);
                if (strstr(resp, "https://") && strstr(resp, ".ts.net") && !strstr(resp, "login.tailscale.com"))
                    markup = fn_stop_markup;
            } else {
                snprintf(reply, sizeof(reply), "%s",
                         ru ? "⚠️ Не удалось получить статус Tailscale Funnel"
                            : "⚠️ Failed to get Tailscale Funnel status");
            }
        }
    } else if (!strcmp(cmd, "/tunnel") || !strcmp(cmd, "/ts")) {
        char resp[1024] = "";
        if (!strncasecmp(arg, "on", 2)) {
            if (webd_ctl_call("BOT_TUNNEL_ON\n", resp, sizeof(resp), 15000) && resp[0])
                snprintf(reply, sizeof(reply), "%s", resp);
            else
                snprintf(reply, sizeof(reply), "%s", ru ? "⚠️ Не удалось связаться с korra-webd" : "⚠️ Could not reach korra-webd");
        } else if (!strncasecmp(arg, "off", 3)) {
            if (webd_ctl_call("BOT_TUNNEL_OFF\n", resp, sizeof(resp), 10000) && resp[0])
                snprintf(reply, sizeof(reply), "%s", resp);
            else
                snprintf(reply, sizeof(reply), "%s", ru ? "⚠️ Не удалось связаться с korra-webd" : "⚠️ Could not reach korra-webd");
        } else {
            if (webd_ctl_call("BOT_TUNNEL_STATUS\n", resp, sizeof(resp), 8000) && resp[0])
                snprintf(reply, sizeof(reply), "%s", resp);
            else
                snprintf(reply, sizeof(reply), "%s",
                         ru ? "⚠️ Не удалось получить статус Tailscale"
                            : "⚠️ Failed to get Tailscale status");
        }
    } else if (!strcmp(cmd, "/logout")) {
        char resp[512] = "";
        if (webd_ctl_call("BOT_LOGOUT_ALL\n", resp, sizeof(resp), 3000) && resp[0])
            snprintf(reply, sizeof(reply), "%s", resp);
        else
            snprintf(reply, sizeof(reply), "%s", ru ? "⚠️ Не удалось связаться с korra-webd" : "⚠️ Could not reach korra-webd");
    } else if (!strcmp(cmd, "/alerts")) {
        pthread_mutex_lock(&g_mu);
        if (g_recent_cnt == 0) {
            snprintf(reply, sizeof(reply), "%s", ru ? "✅ Недавних уведомлений нет" : "✅ No recent alerts");
        } else {
            size_t pos = (size_t)snprintf(reply, sizeof(reply), "%s",
                                          ru ? "🔔 Последние уведомления:\n" : "🔔 Recent alerts:\n");
            int start = g_recent_cnt > 6 ? g_recent_cnt - 6 : 0;
            for (int k = g_recent_cnt - 1; k >= start && pos + 64 < sizeof(reply); k--) {
                struct tm tmv;
                localtime_r(&g_recent[k].ts, &tmv);
                char tbuf[24];
                strftime(tbuf, sizeof(tbuf), "%m-%d %H:%M", &tmv);
                pos += (size_t)snprintf(reply + pos, sizeof(reply) - pos,
                                        "• [%s] %.140s\n", tbuf, g_recent[k].summary);
            }
        }
        pthread_mutex_unlock(&g_mu);
    } else {
        return; /* ignore non-commands */
    }

    send_bot_msg_to(curl, cfg, target_chat, reply, markup);
}

static void handle_cf_stop_callback(CURL *curl, const tg_cfg_t *cfg,
                                    const char *cb_id, int64_t msg_chat_id, int64_t msg_id) {
    bool ru = cfg->lang_ru;
    char ctl_resp[512] = "";
    bool ok = webd_ctl_call("BOT_CF_OFF\n", ctl_resp, sizeof(ctl_resp), 10000);
    const char *toast = ok ? (ru ? "🛑 Туннель остановлен" : "🛑 Tunnel stopped")
                           : (ru ? "⚠️ Ошибка остановки" : "⚠️ Stop failed");
    char ecb[160], etoast[128], ans_body[512], resp_buf[2048], err[128];
    json_escape(cb_id, ecb, sizeof(ecb));
    json_escape(toast, etoast, sizeof(etoast));
    snprintf(ans_body, sizeof(ans_body), "{\"callback_query_id\":\"%s\",\"text\":\"%s\"}", ecb, etoast);
    (void)tg_api_call(curl, cfg->bot_token, "answerCallbackQuery", ans_body, 8, resp_buf, sizeof(resp_buf), err, sizeof(err));
    if (msg_id > 0) {
        int64_t edit_cid = msg_chat_id != 0 ? msg_chat_id : cfg_alert_chat_id(cfg);
        char edit_body[512];
        snprintf(edit_body, sizeof(edit_body),
                 "{\"chat_id\":%" PRId64 ",\"message_id\":%" PRId64 ",\"text\":\"%s\",\"reply_markup\":{\"inline_keyboard\":[]}}",
                 edit_cid, msg_id, ru ? "🛑 Временный туннель остановлен" : "🛑 Temporary tunnel stopped");
        (void)tg_api_call(curl, cfg->bot_token, "editMessageText", edit_body, 8, resp_buf, sizeof(resp_buf), err, sizeof(err));
    }
}

static void handle_ts_funnel_off_callback(CURL *curl, const tg_cfg_t *cfg,
                                          const char *cb_id, int64_t msg_chat_id, int64_t msg_id) {
    bool ru = cfg->lang_ru;
    char ctl_resp[512] = "";
    bool ok = webd_ctl_call("BOT_FUNNEL_OFF\n", ctl_resp, sizeof(ctl_resp), 18000);
    const char *toast = ok ? (ru ? "🛑 Tailscale Funnel закрыт" : "🛑 Tailscale Funnel closed")
                           : (ru ? "⚠️ Ошибка остановки" : "⚠️ Stop failed");
    char ecb[160], etoast[128], ans_body[512], resp_buf[2048], err[128];
    json_escape(cb_id, ecb, sizeof(ecb));
    json_escape(toast, etoast, sizeof(etoast));
    snprintf(ans_body, sizeof(ans_body), "{\"callback_query_id\":\"%s\",\"text\":\"%s\"}", ecb, etoast);
    (void)tg_api_call(curl, cfg->bot_token, "answerCallbackQuery", ans_body, 8, resp_buf, sizeof(resp_buf), err, sizeof(err));
    if (msg_id > 0) {
        int64_t edit_cid = msg_chat_id != 0 ? msg_chat_id : cfg_alert_chat_id(cfg);
        char edit_body[512];
        snprintf(edit_body, sizeof(edit_body),
                 "{\"chat_id\":%" PRId64 ",\"message_id\":%" PRId64 ",\"text\":\"%s\",\"reply_markup\":{\"inline_keyboard\":[]}}",
                 edit_cid, msg_id,
                 ru ? "🛑 Публичный доступ Tailscale Funnel закрыт" : "🛑 Public Tailscale Funnel access closed");
        (void)tg_api_call(curl, cfg->bot_token, "editMessageText", edit_body, 8, resp_buf, sizeof(resp_buf), err, sizeof(err));
    }
}

static void handle_2fa_callback(CURL *curl, const tg_cfg_t *cfg,
                                const char *cb_id, int64_t msg_id, const char *data) {
    bool ru = cfg->lang_ru;
    bool approve = false;
    const char *cid = NULL;
    if (strncmp(data, "2fa:approve:", 12) == 0) {
        approve = true;
        cid = data + 12;
    } else if (strncmp(data, "2fa:deny:", 9) == 0) {
        approve = false;
        cid = data + 9;
    } else {
        return;
    }
    if (!valid_hex_id(cid, 8, 48)) return;

    char ctl_cmd[160], ctl_resp[256] = "";
    snprintf(ctl_cmd, sizeof(ctl_cmd), "2FA_DECISION %.80s %s\n", cid, approve ? "approve" : "deny");
    bool ok = webd_ctl_call(ctl_cmd, ctl_resp, sizeof(ctl_resp), 3000);

    const char *toast = ru ? "⌛ Срок запроса истёк" : "⌛ Request expired";
    const char *suffix = ru ? "\n\n⌛ Срок запроса истёк" : "\n\n⌛ Request expired";
    if (ok && strncmp(ctl_resp, "OK", 2) == 0) {
        toast = approve ? (ru ? "✅ Вход подтверждён" : "✅ Login approved")
                        : (ru ? "❌ Вход отклонён, IP заблокирован" : "❌ Login denied & IP blocked");
        suffix = approve ? (ru ? "\n\n✅ Вход подтверждён" : "\n\n✅ Login approved")
                         : (ru ? "\n\n❌ Вход отклонён, IP заблокирован" : "\n\n❌ Login denied, IP blocked");
    }

    /* Answer callback query to stop Telegram client spinner */
    char ecb[160], etoast[128], ans_body[512], resp_buf[2048], err[128];
    json_escape(cb_id, ecb, sizeof(ecb));
    json_escape(toast, etoast, sizeof(etoast));
    snprintf(ans_body, sizeof(ans_body), "{\"callback_query_id\":\"%s\",\"text\":\"%s\"}", ecb, etoast);
    (void)tg_api_call(curl, cfg->bot_token, "answerCallbackQuery", ans_body, 8, resp_buf, sizeof(resp_buf), err, sizeof(err));

    /* Edit original message to remove inline buttons */
    char base_text[1024];
    snprintf(base_text, sizeof(base_text), "%s", ru ? "🔐 Запрос входа в KorraOS" : "🔐 KorraOS Login Request");
    int64_t target_mid = msg_id;
    pthread_mutex_lock(&g_mu);
    tfa_msg_t *tm = tfa_find_locked(cid);
    if (tm) {
        if (tm->base_text[0]) snprintf(base_text, sizeof(base_text), "%s", tm->base_text);
        if (target_mid <= 0) target_mid = tm->message_id;
        tm->resolved = true;
    }
    pthread_mutex_unlock(&g_mu);

    if (target_mid > 0) {
        char final_txt[1400], esc_txt[2800], edit_body[3200];
        snprintf(final_txt, sizeof(final_txt), "%s%s", base_text, suffix);
        json_escape(final_txt, esc_txt, sizeof(esc_txt));
        snprintf(edit_body, sizeof(edit_body),
                 "{\"chat_id\":%" PRId64 ",\"message_id\":%" PRId64 ",\"text\":\"%s\",\"reply_markup\":{\"inline_keyboard\":[]}}",
                 cfg_2fa_chat_id(cfg), target_mid, esc_txt);
        (void)tg_api_call(curl, cfg->bot_token, "editMessageText", edit_body, 8, resp_buf, sizeof(resp_buf), err, sizeof(err));
    }
}

/* ---- Poller Thread (getUpdates for 2FA buttons + interactive bot commands) ---- */

static void process_updates_json(CURL *curl, const tg_cfg_t *cfg, const char *resp, size_t len, bool allow_cmds) {
    const char *arr_s = NULL, *arr_e = NULL;
    if (!json_obj_get_subobj(resp, resp + len, "result", &arr_s, &arr_e)) return;
    if (*arr_s != '[') return;

    const char *p = arr_s + 1;
    while (p < arr_e) {
        while (p < arr_e && *p != '{') p++;
        if (p >= arr_e) break;
        const char *os = p;
        int depth = 1;
        p++;
        while (p < arr_e && depth > 0) {
            if (*p == '"') {
                p++;
                while (p < arr_e && *p != '"') {
                    if (*p == '\\' && p + 1 < arr_e) p += 2;
                    else p++;
                }
                if (p < arr_e) p++;
            } else {
                if (*p == '{') depth++;
                else if (*p == '}') depth--;
                p++;
            }
        }
        const char *oe = p;
        if (depth != 0) break;

        int64_t uid = 0;
        if (json_obj_get_i64(os, oe, "update_id", &uid) && uid >= g_last_update_id) {
            g_last_update_id = uid + 1;
        }

        /* 1. Callback query (2FA Approve/Deny & cf:stop inline buttons) */
        const char *cbs = NULL, *cbe = NULL;
        if (json_obj_get_subobj(os, oe, "callback_query", &cbs, &cbe)) {
            const char *fs = NULL, *fe = NULL;
            int64_t from_id = 0;
            if (json_obj_get_subobj(cbs, cbe, "from", &fs, &fe))
                (void)json_obj_get_i64(fs, fe, "id", &from_id);
            if (cfg->chat_id != 0 && from_id == cfg->chat_id) {
                char cb_id[128] = "", data[256] = "";
                int64_t mid = 0, mchat = 0;
                (void)json_obj_get_str(cbs, cbe, "id", cb_id, sizeof(cb_id));
                (void)json_obj_get_str(cbs, cbe, "data", data, sizeof(data));
                const char *ms = NULL, *me = NULL;
                if (json_obj_get_subobj(cbs, cbe, "message", &ms, &me)) {
                    (void)json_obj_get_i64(ms, me, "message_id", &mid);
                    const char *cs = NULL, *ce = NULL;
                    if (json_obj_get_subobj(ms, me, "chat", &cs, &ce))
                        (void)json_obj_get_i64(cs, ce, "id", &mchat);
                }
                if (cb_id[0] && data[0]) {
                    if (strcmp(data, "cf:stop") == 0)
                        handle_cf_stop_callback(curl, cfg, cb_id, mchat, mid);
                    else if (strcmp(data, "ts:funnel_off") == 0)
                        handle_ts_funnel_off_callback(curl, cfg, cb_id, mchat, mid);
                    else
                        handle_2fa_callback(curl, cfg, cb_id, mid, data);
                }
            }
            continue;
        }

        /* 2. Interactive bot command message (private DM or authorized alert channel) */
        if (allow_cmds) {
            const char *ms = NULL, *me = NULL;
            if (json_obj_get_subobj(os, oe, "message", &ms, &me)) {
                int64_t from_id = 0, chat_id = 0;
                const char *fs = NULL, *fe = NULL, *cs = NULL, *ce = NULL;
                if (json_obj_get_subobj(ms, me, "from", &fs, &fe))
                    (void)json_obj_get_i64(fs, fe, "id", &from_id);
                if (json_obj_get_subobj(ms, me, "chat", &cs, &ce))
                    (void)json_obj_get_i64(cs, ce, "id", &chat_id);
                /* Strict authorization: both sender and chat must match configured owner CHAT_ID */
                if (cfg->chat_id != 0 && from_id == cfg->chat_id && chat_id == cfg->chat_id) {
                    int64_t msg_date = 0;
                    if (json_obj_get_i64(ms, me, "date", &msg_date) && msg_date > 0 &&
                        g_start_ts > 0 && msg_date + 90 < g_start_ts) {
                        /* Ignore stale queued commands sent before daemon startup */
                    } else {
                        char text[512] = "";
                        if (json_obj_get_str(ms, me, "text", text, sizeof(text)) && text[0] == '/') {
                            handle_bot_command(curl, cfg, chat_id, text);
                        }
                    }
                }
            } else if (cfg->channel_id != 0 && json_obj_get_subobj(os, oe, "channel_post", &ms, &me)) {
                int64_t chat_id = 0;
                const char *cs = NULL, *ce = NULL;
                if (json_obj_get_subobj(ms, me, "chat", &cs, &ce))
                    (void)json_obj_get_i64(cs, ce, "id", &chat_id);
                if (chat_id == cfg->channel_id) {
                    int64_t msg_date = 0;
                    if (json_obj_get_i64(ms, me, "date", &msg_date) && msg_date > 0 &&
                        g_start_ts > 0 && msg_date + 90 < g_start_ts) {
                        /* Ignore stale channel posts */
                    } else {
                        char text[512] = "";
                        if (json_obj_get_str(ms, me, "text", text, sizeof(text)) && text[0] == '/') {
                            handle_bot_command(curl, cfg, chat_id, text);
                        }
                    }
                }
            }
        }
    }
}

static void *poller_thread_fn(void *arg) {
    (void)arg;
    CURL *curl = curl_easy_init();
    char *resp = malloc(TG_RESP_MAX);
    if (!curl || !resp) {
        if (curl) curl_easy_cleanup(curl);
        free(resp);
        return NULL;
    }

    int err_backoff = 3;
    while (g_running) {
        tg_cfg_t cfg_snap;
        bool need_poll = false;
        bool tfa_active = false;
        bool allow_cmds = false;

        pthread_mutex_lock(&g_mu);
        while (g_running) {
            time_t now = time(NULL);
            tfa_active = (g_2fa_poll_until > now);
            bool on_bat = (access(g_bat_flag, F_OK) == 0);
            allow_cmds = (g_cfg.enabled && g_cfg.bot_commands && (!on_bat || g_cfg.poll_on_battery));
            if (cfg_ready(&g_cfg) && (tfa_active || allow_cmds)) {
                cfg_snap = g_cfg;
                need_poll = true;
                break;
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += 2;
            pthread_cond_timedwait(&g_poller_cv, &g_mu, &ts);
        }
        pthread_mutex_unlock(&g_mu);
        if (!need_poll || !g_running) break;

        int tmo = tfa_active ? g_poll_timeout_2fa : g_poll_timeout_cmd;
        char body[256];
        snprintf(body, sizeof(body),
                 "{\"offset\":%" PRId64 ",\"limit\":20,\"timeout\":%d,\"allowed_updates\":[\"message\",\"channel_post\",\"callback_query\"]}",
                 g_last_update_id, tmo);
        char err[160] = "";
        bool ok = tg_api_call(curl, cfg_snap.bot_token, "getUpdates", body, tmo + 10, resp, TG_RESP_MAX, err, sizeof(err));
        if (ok) {
            err_backoff = 3;
            pthread_mutex_lock(&g_mu);
            cfg_snap = g_cfg;
            pthread_mutex_unlock(&g_mu);
            process_updates_json(curl, &cfg_snap, resp, strlen(resp), allow_cmds);
        } else {
            /* Brief sleep before retry on network failure */
            for (int s = 0; s < err_backoff && g_running; s++) sleep(1);
            if (err_backoff < 30) err_backoff *= 2;
        }
    }

    curl_easy_cleanup(curl);
    free(resp);
    return NULL;
}

/* ---- Lightweight Health Monitor (0 extra SSD writes / SMART polls) ---- */

typedef struct {
    bool initialized;
    bool boot_sent;
    int  last_ac;             /* -1 unknown, 0 battery, 1 USB/AC */
    bool bat_low_alerted;
    bool bat_crit_alerted;
    bool cpu_hot_alerted;
    bool ssd_hot_alerted;
    bool mcu_hot_alerted;
    bool disk_low_alerted;
    bool disk_ro_alerted;
    bool smart_wear_alerted;
    bool smart_fail_alerted;
    char last_import_state[32];
    int  last_import_failed;
    int  last_sync_failed;
    char last_down_svcs[256];
    int  tick;
} health_state_t;

static health_state_t g_hs;

static bool check_mount_ro(const char *mnt_path, bool *mounted_out, bool *ro_out) {
    *mounted_out = false;
    *ro_out = false;
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return false;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char dev[256], mnt[256], fstype[64], opts[256];
        if (sscanf(line, "%255s %255s %63s %255s", dev, mnt, fstype, opts) == 4) {
            if (strcmp(mnt, mnt_path) == 0) {
                *mounted_out = true;
                if (strncmp(opts, "ro,", 3) == 0 || strstr(opts, ",ro,") != NULL ||
                    strcmp(opts, "ro") == 0 || (strlen(opts) >= 3 && strcmp(opts + strlen(opts) - 3, ",ro") == 0)) {
                    *ro_out = true;
                }
                break;
            }
        }
    }
    fclose(f);
    return true;
}

static void run_health_check(void) {
    tg_cfg_t cfg;
    pthread_mutex_lock(&g_mu);
    cfg = g_cfg;
    pthread_mutex_unlock(&g_mu);
    if (!cfg.enabled || !cfg_ready(&cfg)) return;

    bool ru = cfg.lang_ru;
    g_hs.tick++;

    /* 1. Hardware state (/run/korra-hwd.json) */
    char hwd[2048] = "";
    int bat_pct = -1;
    bool charging = false, ac_present = false, overheat = false;
    if (read_file_buf(g_hwd_path, hwd, sizeof(hwd))) {
        int64_t iv = -1;
        if (json_obj_get_i64(hwd, hwd + strlen(hwd), "battery_percent", &iv)) bat_pct = (int)iv;
        (void)json_obj_get_bool(hwd, hwd + strlen(hwd), "charging", &charging);
        (void)json_obj_get_bool(hwd, hwd + strlen(hwd), "ac_present", &ac_present);
        (void)json_obj_get_bool(hwd, hwd + strlen(hwd), "overheat_warn", &overheat);
        bool on_power = charging || ac_present || (access(g_bat_flag, F_OK) != 0);

        if (!g_hs.initialized) {
            g_hs.last_ac = on_power ? 1 : 0;
            g_hs.initialized = true;
        } else if (cfg.alert_power) {
            int cur_ac = on_power ? 1 : 0;
            if (g_hs.last_ac == 1 && cur_ac == 0) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🟠 KorraOS перешёл на батарею (заряд %d%%)"
                            : "🟠 KorraOS switched to battery (%d%%)", bat_pct);
                enqueue_notify("power", "warn", "power_source", 60, msg);
            } else if (g_hs.last_ac == 0 && cur_ac == 1) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🟢 USB-питание восстановлено (заряд %d%%)"
                            : "🟢 USB power restored (%d%%)", bat_pct);
                enqueue_notify("power", "info", "power_source", 60, msg);
            }
            g_hs.last_ac = cur_ac;
        }

        if (cfg.alert_power && bat_pct >= 0) {
            if (!on_power && bat_pct <= 5 && !g_hs.bat_crit_alerted) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🔴 Критический заряд батареи: %d%% — возможно выключение!"
                            : "🔴 Critical battery level: %d%% — shutdown imminent!", bat_pct);
                if (enqueue_notify("power", "crit", "bat_crit", 300, msg)) g_hs.bat_crit_alerted = true;
            } else if (!on_power && bat_pct <= cfg.thresh_bat_low && !g_hs.bat_low_alerted) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🟠 Низкий заряд батареи: %d%%"
                            : "🟠 Low battery: %d%%", bat_pct);
                if (enqueue_notify("power", "warn", "bat_low", 600, msg)) g_hs.bat_low_alerted = true;
            } else if (on_power || bat_pct >= cfg.thresh_bat_low + 5) {
                g_hs.bat_low_alerted = false;
                g_hs.bat_crit_alerted = false;
            }
        }

        if (cfg.alert_thermal) {
            if (overheat && !g_hs.mcu_hot_alerted) {
                if (enqueue_notify("thermal", "crit", "mcu_overheat", 600,
                                   ru ? "🔴 Перегрев устройства (сигнал MCU overheat_warn)!"
                                      : "🔴 Device overheating (MCU overheat_warn signal)!"))
                    g_hs.mcu_hot_alerted = true;
            } else if (!overheat && g_hs.mcu_hot_alerted) {
                enqueue_notify("thermal", "info", "mcu_overheat_ok", 300,
                               ru ? "✅ Температура платы вернулась в норму"
                                  : "✅ Board temperature back to normal");
                g_hs.mcu_hot_alerted = false;
            }
        }
    }

    /* 2. CPU temperature */
    if (cfg.alert_thermal) {
        char tbuf[64] = "";
        if (read_file_buf("/sys/class/thermal/thermal_zone0/temp", tbuf, sizeof(tbuf))) {
            long mc = atol(tbuf);
            int cpu_c = (mc > 1000) ? (int)(mc / 1000) : (int)mc;
            if (cpu_c >= cfg.thresh_cpu_temp && !g_hs.cpu_hot_alerted) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🔴 Высокая температура CPU: %d°C (порог %d°C)"
                            : "🔴 High CPU temperature: %d°C (threshold %d°C)", cpu_c, cfg.thresh_cpu_temp);
                if (enqueue_notify("thermal", "crit", "cpu_temp", 600, msg)) g_hs.cpu_hot_alerted = true;
            } else if (g_hs.cpu_hot_alerted && cpu_c <= cfg.thresh_cpu_temp - 5) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "✅ Температура CPU в норме: %d°C"
                            : "✅ CPU temperature normal: %d°C", cpu_c);
                enqueue_notify("thermal", "info", "cpu_temp_ok", 300, msg);
                g_hs.cpu_hot_alerted = false;
            }
        }
    }

    /* 3. SSD temp & wear from RAM /run/korra-smart-history (0 extra smartctl calls) */
    {
        FILE *sf = fopen(g_smart_path, "r");
        if (sf) {
            char line[256], last[256] = "";
            while (fgets(line, sizeof(line), sf)) {
                if (line[0] && isdigit((unsigned char)line[0])) snprintf(last, sizeof(last), "%s", line);
            }
            fclose(sf);
            long long ts = 0;
            int ssd_t = -1, wear = -1;
            if (last[0] && sscanf(last, "%lld %d %d", &ts, &ssd_t, &wear) >= 3) {
                if (cfg.alert_thermal && ssd_t > 0) {
                    if (ssd_t >= cfg.thresh_ssd_temp && !g_hs.ssd_hot_alerted) {
                        char msg[256];
                        snprintf(msg, sizeof(msg),
                                 ru ? "🔴 Высокая температура SSD: %d°C (порог %d°C)"
                                    : "🔴 High SSD temperature: %d°C (threshold %d°C)", ssd_t, cfg.thresh_ssd_temp);
                        if (enqueue_notify("thermal", "crit", "ssd_temp", 600, msg)) g_hs.ssd_hot_alerted = true;
                    } else if (g_hs.ssd_hot_alerted && ssd_t <= cfg.thresh_ssd_temp - 5) {
                        char msg[256];
                        snprintf(msg, sizeof(msg),
                                 ru ? "✅ Температура SSD в норме: %d°C"
                                    : "✅ SSD temperature normal: %d°C", ssd_t);
                        enqueue_notify("thermal", "info", "ssd_temp_ok", 300, msg);
                        g_hs.ssd_hot_alerted = false;
                    }
                }
                if (cfg.alert_storage && wear > 0 && wear <= 20 && !g_hs.smart_wear_alerted) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             ru ? "🔴 Низкий ресурс SSD (SMART Health Remaining): %d%%"
                                : "🔴 Low SSD health (SMART Health Remaining): %d%%", wear);
                    if (enqueue_notify("storage", "crit", "ssd_wear", 86400, msg)) g_hs.smart_wear_alerted = true;
                }
            }
        }
    }

    /* 4. Storage mount & free space */
    if (cfg.alert_storage) {
        bool mounted = false, is_ro = false;
        if (strcmp(g_data_root, "/mnt/data") == 0 && check_mount_ro(g_data_root, &mounted, &is_ro)) {
            if ((!mounted || is_ro) && !g_hs.disk_ro_alerted) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🔴 Проблема с диском %.64s: %s!"
                            : "🔴 Storage issue on %.64s: %s!",
                         g_data_root,
                         !mounted ? (ru ? "не смонтирован" : "not mounted")
                                  : (ru ? "перемонтирован в read-only" : "remounted read-only"));
                if (enqueue_notify("storage", "crit", "disk_mount", 900, msg)) g_hs.disk_ro_alerted = true;
            } else if (mounted && !is_ro && g_hs.disk_ro_alerted) {
                enqueue_notify("storage", "info", "disk_mount_ok", 300,
                               ru ? "✅ Диск /mnt/data снова доступен для записи"
                                  : "✅ Disk /mnt/data is writable again");
                g_hs.disk_ro_alerted = false;
            }
        }
        struct statvfs sv;
        if (statvfs(g_data_root, &sv) == 0 && sv.f_blocks > 0) {
            int free_pct = (int)(((uint64_t)sv.f_bavail * 100ULL) / (uint64_t)sv.f_blocks);
            double free_gib = ((double)sv.f_bavail * (double)(sv.f_frsize ? sv.f_frsize : sv.f_bsize)) / (1024.0 * 1024.0 * 1024.0);
            if (free_pct < cfg.thresh_disk_free_pct && !g_hs.disk_low_alerted) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🟠 Мало свободного места на %.64s: %d%% (%.1f GiB)"
                            : "🟠 Low free space on %.64s: %d%% (%.1f GiB)",
                         g_data_root, free_pct, free_gib);
                if (enqueue_notify("storage", "warn", "disk_space", 3600, msg)) g_hs.disk_low_alerted = true;
            } else if (g_hs.disk_low_alerted && free_pct >= cfg.thresh_disk_free_pct + 2) {
                g_hs.disk_low_alerted = false;
            }
        }
    }

    /* 5. SD/USB Import state (/run/korra-import.json) */
    if (cfg.alert_import) {
        char imp[1024] = "";
        if (read_file_buf(g_import_path, imp, sizeof(imp))) {
            char st[32] = "";
            int64_t copied = 0, skipped = 0, failed = 0;
            (void)json_obj_get_str(imp, imp + strlen(imp), "state", st, sizeof(st));
            (void)json_obj_get_i64(imp, imp + strlen(imp), "copied", &copied);
            (void)json_obj_get_i64(imp, imp + strlen(imp), "skipped", &skipped);
            (void)json_obj_get_i64(imp, imp + strlen(imp), "failed", &failed);
            if (g_hs.last_import_state[0]) {
                if (strcmp(st, "error") == 0 && strcmp(g_hs.last_import_state, "error") != 0) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             ru ? "🔴 Ошибка SD/USB импорта (скопировано %" PRId64 ", ошибок %" PRId64 ")"
                                : "🔴 SD/USB import error (copied %" PRId64 ", errors %" PRId64 ")", copied, failed);
                    enqueue_notify("import", "crit", "import_err", 60, msg);
                } else if ((strcmp(st, "done") == 0 || strcmp(st, "completed") == 0) &&
                           strcmp(g_hs.last_import_state, "running") == 0) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             ru ? "%s SD/USB импорт завершён: скопировано %" PRId64 ", пропущено %" PRId64 ", ошибок %" PRId64
                                : "%s SD/USB import finished: copied %" PRId64 ", skipped %" PRId64 ", errors %" PRId64,
                             failed > 0 ? "🟠" : "🟢", copied, skipped, failed);
                    enqueue_notify("import", failed > 0 ? "warn" : "info", "import_done", 15, msg);
                } else if (failed > g_hs.last_import_failed && strcmp(st, "running") == 0) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             ru ? "🟠 SD/USB импорт: ошибки копирования (%" PRId64 ")"
                                : "🟠 SD/USB import: copy errors (%" PRId64 ")", failed);
                    enqueue_notify("import", "warn", "import_fail_inc", 120, msg);
                }
            }
            snprintf(g_hs.last_import_state, sizeof(g_hs.last_import_state), "%.31s", st);
            g_hs.last_import_failed = (int)failed;
        }
    }

    /* 6. Services & Syncthing health via korra-webd control socket (every 2 ticks = ~60s) */
    if (cfg.alert_services && (g_hs.tick % 2 == 0)) {
        char resp[1024] = "";
        if (webd_ctl_call("HEALTH_SUMMARY\n", resp, sizeof(resp), 3000) && resp[0] == '{') {
            int64_t sf = 0;
            char down[256] = "";
            (void)json_obj_get_i64(resp, resp + strlen(resp), "syncthing_failed", &sf);
            (void)json_obj_get_str(resp, resp + strlen(resp), "down_services", down, sizeof(down));
            if (sf > 0 && sf != g_hs.last_sync_failed) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         ru ? "🟠 Syncthing: ошибки синхронизации (Failed Items: %" PRId64 ")"
                            : "🟠 Syncthing: sync errors (Failed Items: %" PRId64 ")", sf);
                enqueue_notify("services", "warn", "syncthing_failed", 600, msg);
            } else if (sf == 0 && g_hs.last_sync_failed > 0) {
                enqueue_notify("services", "info", "syncthing_ok", 120,
                               ru ? "✅ Syncthing: все ошибки синхронизации устранены"
                                  : "✅ Syncthing: all sync errors cleared");
            }
            g_hs.last_sync_failed = (int)sf;

            if (down[0] && strcmp(down, g_hs.last_down_svcs) != 0) {
                char msg[384];
                snprintf(msg, sizeof(msg),
                         ru ? "🔴 Остановлены включённые сервисы: %s"
                            : "🔴 Enabled services stopped: %s", down);
                enqueue_notify("services", "crit", "svc_down", 600, msg);
            } else if (!down[0] && g_hs.last_down_svcs[0]) {
                enqueue_notify("services", "info", "svc_up", 120,
                               ru ? "✅ Все включённые сервисы снова работают"
                                  : "✅ All enabled services are running again");
            }
            snprintf(g_hs.last_down_svcs, sizeof(g_hs.last_down_svcs), "%.255s", down);
        }
    }
}

/* ---- Synchronous Helpers for UI (test & detect_chat) ---- */

static void ipc_write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        sent += (size_t)n;
    }
}

static void handle_ipc_test(int cfd, const char *req, size_t rlen) {
    char token[160] = "";
    int64_t chat_id = 0;
    (void)json_obj_get_str(req, req + rlen, "token", token, sizeof(token));
    (void)json_obj_get_i64(req, req + rlen, "chat_id", &chat_id);

    bool ru = false;
    pthread_mutex_lock(&g_mu);
    if (!token[0]) snprintf(token, sizeof(token), "%s", g_cfg.bot_token);
    if (chat_id == 0) chat_id = cfg_alert_chat_id(&g_cfg);
    ru = g_cfg.lang_ru;
    pthread_mutex_unlock(&g_mu);

    if (!valid_bot_token(token) || chat_id == 0) {
        const char *m = "{\"ok\":false,\"error\":\"missing_token_or_chat_id\"}\n";
        ipc_write_all(cfd, m, strlen(m));
        return;
    }

    CURL *curl = curl_easy_init();
    char *rbuf = malloc(8192);
    char err[160] = "";
    bool ok = false;
    if (curl && rbuf) {
        char body[512];
        snprintf(body, sizeof(body),
                 "{\"chat_id\":%" PRId64 ",\"text\":\"%s\"}",
                 chat_id,
                 ru ? "✅ KorraOS: тестовое уведомление Telegram работает!"
                    : "✅ KorraOS: Telegram test notification works!");
        ok = tg_api_call(curl, token, "sendMessage", body, 10, rbuf, 8192, err, sizeof(err));
    } else {
        snprintf(err, sizeof(err), "oom");
    }
    if (curl) curl_easy_cleanup(curl);
    free(rbuf);

    char out[320];
    if (ok) {
        snprintf(out, sizeof(out), "{\"ok\":true}\n");
    } else {
        char eerr[256];
        json_escape(err, eerr, sizeof(eerr));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}\n", eerr);
    }
    ipc_write_all(cfd, out, strlen(out));
}

static void handle_ipc_detect_chat(int cfd, const char *req, size_t rlen) {
    char token[160] = "";
    (void)json_obj_get_str(req, req + rlen, "token", token, sizeof(token));
    pthread_mutex_lock(&g_mu);
    if (!token[0]) snprintf(token, sizeof(token), "%s", g_cfg.bot_token);
    pthread_mutex_unlock(&g_mu);

    if (!valid_bot_token(token)) {
        const char *m = "{\"ok\":false,\"error\":\"invalid_bot_token\"}\n";
        ipc_write_all(cfd, m, strlen(m));
        return;
    }

    CURL *curl = curl_easy_init();
    char *rbuf = malloc(TG_RESP_MAX);
    char err[160] = "";
    bool ok = false;
    if (curl && rbuf) {
        ok = tg_api_call(curl, token, "getUpdates", "{\"limit\":20,\"timeout\":0}", 10,
                         rbuf, TG_RESP_MAX, err, sizeof(err));
    } else {
        snprintf(err, sizeof(err), "oom");
    }
    if (curl) curl_easy_cleanup(curl);

    if (!ok) {
        free(rbuf);
        char eerr[256], out[320];
        json_escape(err, eerr, sizeof(eerr));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}\n", eerr);
        ipc_write_all(cfd, out, strlen(out));
        return;
    }

    /* Scan result[] for the most recent private chat/message */
    int64_t found_cid = 0;
    char uname[96] = "", fname[96] = "";
    const char *as = NULL, *ae = NULL;
    if (json_obj_get_subobj(rbuf, rbuf + strlen(rbuf), "result", &as, &ae) && *as == '[') {
        const char *p = as + 1;
        while (p < ae) {
            while (p < ae && *p != '{') p++;
            if (p >= ae) break;
            const char *os = p;
            int depth = 1;
            p++;
            while (p < ae && depth > 0) {
                if (*p == '"') {
                    p++;
                    while (p < ae && *p != '"') {
                        if (*p == '\\' && p + 1 < ae) p += 2;
                        else p++;
                    }
                    if (p < ae) p++;
                } else {
                    if (*p == '{') depth++;
                    else if (*p == '}') depth--;
                    p++;
                }
            }
            const char *oe = p;
            const char *ms = NULL, *me = NULL;
            if (json_obj_get_subobj(os, oe, "message", &ms, &me)) {
                const char *cs = NULL, *ce = NULL;
                int64_t cid = 0;
                if (json_obj_get_subobj(ms, me, "chat", &cs, &ce) &&
                    json_obj_get_i64(cs, ce, "id", &cid) && cid != 0) {
                    found_cid = cid;
                    uname[0] = '\0'; fname[0] = '\0';
                    (void)json_obj_get_str(cs, ce, "username", uname, sizeof(uname));
                    (void)json_obj_get_str(cs, ce, "first_name", fname, sizeof(fname));
                }
            }
        }
    }
    free(rbuf);

    char out[512];
    if (found_cid != 0) {
        char eu[192], ef[192];
        json_escape(uname, eu, sizeof(eu));
        json_escape(fname, ef, sizeof(ef));
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"chat_id\":\"%" PRId64 "\",\"username\":\"%s\",\"first_name\":\"%s\"}\n",
                 found_cid, eu, ef);
    } else {
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"no_messages_yet\"}\n");
    }
    ipc_write_all(cfd, out, strlen(out));
}

/* ---- IPC Socket Request Handler ---- */

static void handle_ipc_client(int cfd) {
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char buf[TG_REQ_MAX];
    size_t got = 0;
    while (got + 1 < sizeof(buf)) {
        ssize_t n = read(cfd, buf + got, sizeof(buf) - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
        if (memchr(buf, '\n', got)) break;
    }
    if (got == 0) return;
    buf[got] = '\0';

    char op[32] = "";
    if (!json_obj_get_str(buf, buf + got, "op", op, sizeof(op))) {
        const char *m = "{\"ok\":false,\"error\":\"missing_op\"}\n";
        ipc_write_all(cfd, m, strlen(m));
        return;
    }

    if (!strcmp(op, "notify")) {
        char cat[32] = "system", sev[16] = "info", dk[96] = "", txt[TG_TEXT_MAX] = "";
        int64_t cd = 0;
        (void)json_obj_get_str(buf, buf + got, "category", cat, sizeof(cat));
        (void)json_obj_get_str(buf, buf + got, "severity", sev, sizeof(sev));
        (void)json_obj_get_str(buf, buf + got, "dedup_key", dk, sizeof(dk));
        (void)json_obj_get_i64(buf, buf + got, "cooldown", &cd);
        if (!json_obj_get_str(buf, buf + got, "text", txt, sizeof(txt)) || !txt[0]) {
            const char *m = "{\"ok\":false,\"error\":\"missing_text\"}\n";
            ipc_write_all(cfd, m, strlen(m));
            return;
        }
        bool queued = enqueue_notify(cat, sev, dk, (int)cd, txt);
        const char *m = queued ? "{\"ok\":true,\"queued\":true}\n" : "{\"ok\":true,\"queued\":false}\n";
        ipc_write_all(cfd, m, strlen(m));
    } else if (!strcmp(op, "2fa_send")) {
        char cid[96] = "", code[16] = "", src[64] = "", ip[64] = "", ts_user[128] = "", ua[128] = "";
        int64_t ttl = 120;
        (void)json_obj_get_str(buf, buf + got, "challenge_id", cid, sizeof(cid));
        (void)json_obj_get_str(buf, buf + got, "code", code, sizeof(code));
        (void)json_obj_get_str(buf, buf + got, "source", src, sizeof(src));
        (void)json_obj_get_str(buf, buf + got, "ip", ip, sizeof(ip));
        (void)json_obj_get_str(buf, buf + got, "ts_user", ts_user, sizeof(ts_user));
        (void)json_obj_get_str(buf, buf + got, "ua", ua, sizeof(ua));
        (void)json_obj_get_i64(buf, buf + got, "expires_in", &ttl);
        if (ttl < 30) ttl = 30;
        if (ttl > 300) ttl = 300;
        if (!valid_hex_id(cid, 8, 48) || !code[0]) {
            const char *m = "{\"ok\":false,\"error\":\"invalid_2fa_params\"}\n";
            ipc_write_all(cfd, m, strlen(m));
            return;
        }

        pthread_mutex_lock(&g_mu);
        if (!cfg_ready(&g_cfg)) {
            pthread_mutex_unlock(&g_mu);
            const char *m = "{\"ok\":false,\"error\":\"telegram_not_configured\"}\n";
            ipc_write_all(cfd, m, strlen(m));
            return;
        }
        time_t now = time(NULL);
        char msg[1024];
        char pretty_code[24];
        if (strlen(code) == 6) snprintf(pretty_code, sizeof(pretty_code), "%.3s %.3s", code, code + 3);
        else snprintf(pretty_code, sizeof(pretty_code), "%.20s", code);

        snprintf(msg, sizeof(msg),
                 g_cfg.lang_ru
                     ? "🔐 Вход в KorraOS (2FA)\n"
                       "Источник: %s%s%s\n"
                       "%s%s%s"
                       "Клиент: %s\n"
                       "Код: %s (действует %lld сек)"
                     : "🔐 KorraOS Login (2FA)\n"
                       "Source: %s%s%s\n"
                       "%s%s%s"
                       "Client: %s\n"
                       "Code: %s (valid %lld sec)",
                 src[0] ? src : "Remote",
                 ip[0] ? " · " : "", ip,
                 ts_user[0] ? "Tailscale: " : "", ts_user, ts_user[0] ? "\n" : "",
                 ua[0] ? ua : "Browser",
                 pretty_code, (long long)ttl);

        tfa_msg_t *tm = tfa_alloc_locked(cid);
        snprintf(tm->base_text, sizeof(tm->base_text), "%s", msg);
        tm->expires_at = now + ttl;
        tm->resolved = false;

        tg_job_t j;
        memset(&j, 0, sizeof(j));
        j.type = JOB_2FA_SEND;
        snprintf(j.challenge_id, sizeof(j.challenge_id), "%s", cid);
        snprintf(j.text, sizeof(j.text), "%s", msg);
        j.created_at = now;
        j.next_try_at = now;
        j.expires_at = now + ttl;
        queue_push_locked(&j, true);

        if (now + ttl + 10 > g_2fa_poll_until) g_2fa_poll_until = now + ttl + 10;
        pthread_cond_signal(&g_poller_cv);
        pthread_mutex_unlock(&g_mu);

        const char *m = "{\"ok\":true}\n";
        ipc_write_all(cfd, m, strlen(m));
    } else if (!strcmp(op, "2fa_resolve")) {
        char cid[96] = "", result[32] = "";
        (void)json_obj_get_str(buf, buf + got, "challenge_id", cid, sizeof(cid));
        (void)json_obj_get_str(buf, buf + got, "result", result, sizeof(result));
        pthread_mutex_lock(&g_mu);
        tfa_msg_t *tm = tfa_find_locked(cid);
        if (tm && !tm->resolved && tm->message_id > 0 && cfg_ready(&g_cfg)) {
            tm->resolved = true;
            bool ru = g_cfg.lang_ru;
            const char *suf = ru ? "\n\n✅ Вход подтверждён" : "\n\n✅ Login approved";
            if (!strcmp(result, "code_ok")) suf = ru ? "\n\n✅ Вход подтверждён кодом" : "\n\n✅ Login approved with code";
            else if (!strcmp(result, "backup_ok")) suf = ru ? "\n\n⚠️ Вход выполнен по резервному коду" : "\n\n⚠️ Login completed with backup code";
            else if (!strcmp(result, "denied")) suf = ru ? "\n\n❌ Вход отклонён" : "\n\n❌ Login denied";
            else if (!strcmp(result, "expired")) suf = ru ? "\n\n⌛ Срок запроса истёк" : "\n\n⌛ Request expired";
            tg_job_t j;
            memset(&j, 0, sizeof(j));
            j.type = JOB_2FA_EDIT;
            j.message_id = tm->message_id;
            snprintf(j.text, sizeof(j.text), "%s%s", tm->base_text, suf);
            j.created_at = time(NULL);
            j.next_try_at = j.created_at;
            j.expires_at = j.created_at + 60;
            queue_push_locked(&j, false);
        }
        pthread_mutex_unlock(&g_mu);
        const char *m = "{\"ok\":true}\n";
        ipc_write_all(cfd, m, strlen(m));
    } else if (!strcmp(op, "reload")) {
        pthread_mutex_lock(&g_mu);
        cfg_load_locked();
        pthread_cond_signal(&g_sender_cv);
        pthread_cond_signal(&g_poller_cv);
        pthread_mutex_unlock(&g_mu);
        const char *m = "{\"ok\":true}\n";
        ipc_write_all(cfd, m, strlen(m));
    } else if (!strcmp(op, "status")) {
        char out[4096];
        pthread_mutex_lock(&g_mu);
        char eerr[320];
        json_escape(g_last_err, eerr, sizeof(eerr));
        size_t pos = (size_t)snprintf(out, sizeof(out),
            "{\"ok\":true,\"running\":true,\"enabled\":%s,\"configured\":%s,"
            "\"bot_commands\":%s,\"queue_len\":%d,\"sent_total\":%" PRIu64 ","
            "\"failed_total\":%" PRIu64 ",\"last_ok_ts\":%lld,\"last_error\":\"%s\",\"recent\":[",
            g_cfg.enabled ? "true" : "false",
            cfg_ready(&g_cfg) ? "true" : "false",
            g_cfg.bot_commands ? "true" : "false",
            g_q_len, g_sent_total, g_failed_total, (long long)g_last_ok_ts, eerr);
        for (int i = 0; i < g_recent_cnt && pos + 320 < sizeof(out); i++) {
            char esum[512];
            json_escape(g_recent[i].summary, esum, sizeof(esum));
            pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
                "%s{\"ts\":%lld,\"severity\":\"%s\",\"category\":\"%s\",\"text\":\"%s\"}",
                i ? "," : "", (long long)g_recent[i].ts,
                g_recent[i].severity, g_recent[i].category, esum);
        }
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}\n");
        pthread_mutex_unlock(&g_mu);
        ipc_write_all(cfd, out, pos);
    } else if (!strcmp(op, "test")) {
        handle_ipc_test(cfd, buf, got);
    } else if (!strcmp(op, "detect_chat")) {
        handle_ipc_detect_chat(cfd, buf, got);
    } else {
        const char *m = "{\"ok\":false,\"error\":\"unknown_op\"}\n";
        ipc_write_all(cfd, m, strlen(m));
    }
}

static int open_ipc_socket(const char *path, uid_t uid, gid_t gid) {
    unlink(path);
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return -1;
    struct sockaddr_un su;
    memset(&su, 0, sizeof(su));
    su.sun_family = AF_UNIX;
    snprintf(su.sun_path, sizeof(su.sun_path), "%.107s", path);
    mode_t old_um = umask(0117);
    int rc = bind(sfd, (struct sockaddr *)&su, sizeof(su));
    umask(old_um);
    if (rc < 0 || listen(sfd, 16) < 0) {
        close(sfd);
        return -1;
    }
    if (geteuid() == 0 && (uid != (uid_t)-1 || gid != (gid_t)-1)) {
        if (chown(path, uid, gid) != 0) {}
    }
    (void)chmod(path, 0660);
    return sfd;
}

static int run_unix_client_send(const char *sock_path, const char *payload, bool print_resp) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 1;
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_un su;
    memset(&su, 0, sizeof(su));
    su.sun_family = AF_UNIX;
    snprintf(su.sun_path, sizeof(su.sun_path), "%.107s", sock_path);
    if (connect(fd, (struct sockaddr *)&su, sizeof(su)) != 0) {
        close(fd);
        return 1;
    }
    ipc_write_all(fd, payload, strlen(payload));
    shutdown(fd, SHUT_WR);
    char rbuf[4096];
    ssize_t n;
    while ((n = read(fd, rbuf, sizeof(rbuf))) > 0) {
        if (print_resp) ipc_write_all(STDOUT_FILENO, rbuf, (size_t)n);
    }
    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    /* Fast client modes (no external netcat dependency needed on BusyBox) */
    if (argc >= 2 && strcmp(argv[1], "--reload") == 0) {
        const char *sp = (argc >= 3 && argv[2][0]) ? argv[2] : g_sock_path;
        return run_unix_client_send(sp, "{\"op\":\"reload\"}\n", false);
    }
    if (argc >= 2 && strcmp(argv[1], "--status") == 0) {
        const char *sp = (argc >= 3 && argv[2][0]) ? argv[2] : g_sock_path;
        return run_unix_client_send(sp, "{\"op\":\"status\"}\n", true);
    }
    if (argc >= 3 && strcmp(argv[1], "--ctl") == 0) {
        char cmd[512] = "";
        size_t pos = 0;
        for (int i = 2; i < argc && pos + 2 < sizeof(cmd); i++) {
            pos += (size_t)snprintf(cmd + pos, sizeof(cmd) - pos, "%s%s", i > 2 ? " " : "", argv[i]);
        }
        if (pos + 1 < sizeof(cmd)) { cmd[pos++] = '\n'; cmd[pos] = '\0'; }
        return run_unix_client_send(g_webd_ctl_path, cmd, true);
    }
    if (argc >= 7 && strcmp(argv[1], "--send") == 0) {
        /* korra-tgd --send <cat> <sev> <dedup_key> <cooldown_s> <msg...> */
        const char *env_sock = getenv("KORRA_TGD_SOCK");
        const char *sp = (env_sock && env_sock[0]) ? env_sock : g_sock_path;
        char msg[TG_TEXT_MAX] = "";
        size_t pos = 0;
        for (int i = 6; i < argc && pos + 2 < sizeof(msg); i++) {
            pos += (size_t)snprintf(msg + pos, sizeof(msg) - pos, "%s%s", i > 6 ? " " : "", argv[i]);
        }
        char ec[64], es[32], ed[192], et[TG_TEXT_MAX * 2];
        json_escape(argv[2], ec, sizeof(ec));
        json_escape(argv[3], es, sizeof(es));
        json_escape(argv[4], ed, sizeof(ed));
        json_escape(msg, et, sizeof(et));
        int cd = atoi(argv[5]);
        if (cd < 0) cd = 0;
        char payload[TG_TEXT_MAX * 2 + 512];
        snprintf(payload, sizeof(payload),
                 "{\"op\":\"notify\",\"category\":\"%s\",\"severity\":\"%s\",\"dedup_key\":\"%s\",\"cooldown\":%d,\"text\":\"%s\"}\n",
                 ec, es, ed, cd, et);
        return run_unix_client_send(sp, payload, false);
    }

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) snprintf(g_cfg_path, sizeof(g_cfg_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--lang-file") && i + 1 < argc) snprintf(g_lang_path, sizeof(g_lang_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--sock") && i + 1 < argc) snprintf(g_sock_path, sizeof(g_sock_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--webd-ctl") && i + 1 < argc) snprintf(g_webd_ctl_path, sizeof(g_webd_ctl_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--hwd-state") && i + 1 < argc) snprintf(g_hwd_path, sizeof(g_hwd_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--smart-hist") && i + 1 < argc) snprintf(g_smart_path, sizeof(g_smart_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--import-state") && i + 1 < argc) snprintf(g_import_path, sizeof(g_import_path), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--data-root") && i + 1 < argc) snprintf(g_data_root, sizeof(g_data_root), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--bat-flag") && i + 1 < argc) snprintf(g_bat_flag, sizeof(g_bat_flag), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--api-base") && i + 1 < argc) snprintf(g_api_base, sizeof(g_api_base), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) snprintf(g_run_user, sizeof(g_run_user), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--health-interval") && i + 1 < argc) g_health_interval = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--poll-timeout") && i + 1 < argc) {
            int pt = atoi(argv[++i]);
            if (pt >= 1 && pt <= 30) { g_poll_timeout_cmd = pt; g_poll_timeout_2fa = pt < 8 ? pt : 8; }
        }
    }
    if (g_health_interval < 1) g_health_interval = 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    uid_t drop_uid = (uid_t)-1;
    gid_t drop_gid = (gid_t)-1;
    if (g_run_user[0] && geteuid() == 0) {
        struct passwd *pw = getpwnam(g_run_user);
        if (pw) {
            drop_uid = pw->pw_uid;
            drop_gid = pw->pw_gid;
        }
    }

    int sfd = open_ipc_socket(g_sock_path, drop_uid, drop_gid);
    if (sfd < 0) {
        perror("open_ipc_socket");
        return 1;
    }

    /* Drop privileges permanently before loading config or touching network */
    if (drop_uid != (uid_t)-1 && geteuid() == 0) {
        if (setgroups(1, &drop_gid) != 0 || setgid(drop_gid) != 0 || setuid(drop_uid) != 0) {
            perror("drop privileges");
            close(sfd);
            unlink(g_sock_path);
            return 1;
        }
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);
    g_start_ts = time(NULL);

    pthread_mutex_lock(&g_mu);
    cfg_load_locked();
    pthread_mutex_unlock(&g_mu);

    pthread_t th_sender, th_poller;
    if (pthread_create(&th_sender, NULL, sender_thread_fn, NULL) != 0 ||
        pthread_create(&th_poller, NULL, poller_thread_fn, NULL) != 0) {
        fprintf(stderr, "[korra-tgd] pthread_create failed\n");
        close(sfd);
        unlink(g_sock_path);
        return 1;
    }

    fprintf(stderr, "[korra-tgd] Listening on %s (uid=%u)\n", g_sock_path, (unsigned)getuid());

    time_t last_health = 0;
    while (g_running) {
        struct pollfd pfd = { .fd = sfd, .events = POLLIN };
        int rc = poll(&pfd, 1, 1000);
        if (!g_running) break;
        if (rc > 0 && (pfd.revents & POLLIN)) {
            int cfd = accept4(sfd, NULL, NULL, SOCK_CLOEXEC);
            if (cfd >= 0) {
                handle_ipc_client(cfd);
                close(cfd);
            }
        }
        time_t now = time(NULL);
        if (now - last_health >= g_health_interval) {
            last_health = now;
            run_health_check();
        }
    }

    pthread_mutex_lock(&g_mu);
    pthread_cond_broadcast(&g_sender_cv);
    pthread_cond_broadcast(&g_poller_cv);
    pthread_mutex_unlock(&g_mu);

    pthread_join(th_sender, NULL);
    pthread_join(th_poller, NULL);
    close(sfd);
    unlink(g_sock_path);
    curl_global_cleanup();
    return 0;
}
