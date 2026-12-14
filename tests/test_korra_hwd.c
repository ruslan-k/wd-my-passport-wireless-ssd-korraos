/* Host unit tests for korra-hwd MCU UART protocol parser & safety guards */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "korra-hwd.c"

typedef struct {
    uint8_t tx[128];
    size_t  tx_len;
    char    events[8][64];
    int     event_count;
} mock_ctx_t;

static int mock_send(void *vctx, const uint8_t *buf, size_t len) {
    mock_ctx_t *m = (mock_ctx_t *)vctx;
    assert(m->tx_len + len <= sizeof(m->tx));
    memcpy(m->tx + m->tx_len, buf, len);
    m->tx_len += len;
    return 0;
}

static void mock_event(void *vctx, const char *ev, const korra_hw_state_t *st) {
    (void)st;
    mock_ctx_t *m = (mock_ctx_t *)vctx;
    assert(m->event_count < 8);
    snprintf(m->events[m->event_count++], 64, "%s", ev);
}

int main(void) {
    mock_ctx_t m;
    memset(&m, 0, sizeof(m));
    korra_hw_state_t st;
    memset(&st, 0, sizeof(st));
    korra_hw_ops_t ops = { .send_bytes = mock_send, .on_event = mock_event, .ctx = &m };

    /* 1. Safety guard: MCU flash update and factory commands must be rejected */
    assert(korra_mcu_send_cmd(&ops, 0x1B, 0) == -EPERM);
    assert(korra_mcu_send_cmd(&ops, 0x1C, 0) == -EPERM);
    assert(korra_mcu_send_cmd(&ops, 0x22, 0) == -EPERM);
    assert(m.tx_len == 0);

    /* 2. Valid TX frame encoding */
    assert(korra_mcu_send_cmd(&ops, MCU_CMD_GET_BATTERY, 0) == 0);
    assert(m.tx_len == 3 && m.tx[0] == 0xB0 && m.tx[1] == 0x0C && m.tx[2] == 0x00);

    /* 3. RX Version 5.19 + Battery charging 72% + Voltage 4120mV AC on + 4 Temps + Cycles 42 */
    const uint8_t pkt[] = {
        0xA0, 0x04, 5, 19, 0,
        0xA0, 0x05, 0x80 | 72,
        0xA0, 0x11, 0x80 | ((4120 >> 8) & 0x7F), (4120 & 0xFF),
        0xA0, 0x0F, 39, 43, 27, 29,
        0xA0, 0x0D, 0x00, 42,
        0xA0, 0x15, 0x01
    };
    size_t consumed = korra_mcu_parse_rx(&st, &ops, pkt, sizeof(pkt));
    assert(consumed == sizeof(pkt));
    assert(strcmp(st.mcu_version, "5.19") == 0);
    assert(st.charging == true && st.battery_percent == 72);
    assert(st.ac_present == true && st.battery_mv == 4120);
    assert(st.temp_c[0] == 39 && st.temp_c[1] == 43 && st.temp_c[2] == 27 && st.temp_c[3] == 29);
    assert(st.battery_cycles == 42);
    assert(m.event_count == 1 && strcmp(m.events[0], "sd_copy_button") == 0);
    assert(!st.shutdown_requested);

    /* 4. Critical low battery discharging <= 5% triggers shutdown */
    const uint8_t lowbat[] = { 0xA0, 0x05, 4 };
    assert(korra_mcu_parse_rx(&st, &ops, lowbat, sizeof(lowbat)) == sizeof(lowbat));
    assert(st.charging == false && st.battery_percent == 4);
    assert(st.shutdown_requested == true);
    assert(strcmp(m.events[1], "battery_critical") == 0);

    /* 5. Partial packet fragmentation must wait without consuming */
    const uint8_t partial[] = { 0xA0, 0x0F, 35, 36 };
    assert(korra_mcu_parse_rx(&st, &ops, partial, sizeof(partial)) == 0);

    /* 6. Battery Protection RX 0x21 + TX 0x2E/0x2F */
    const uint8_t bp_pkt[] = { 0xA0, 0x21, 2, 1 };
    assert(korra_mcu_parse_rx(&st, &ops, bp_pkt, sizeof(bp_pkt)) == sizeof(bp_pkt));
    assert(st.bat_protect_supported == true && st.bat_protect_mode == 2 && st.bat_protect_paused == true);
    assert(korra_mcu_send_cmd(&ops, MCU_CMD_BAT_PROTECT_SET, 2) == 0);
    assert(korra_mcu_send_cmd(&ops, MCU_CMD_BAT_PROTECT_GET, 0) == 0);

    /* 7. JSON serialization sanity */
    char json[1024];
    int jn = korra_hw_state_to_json(&st, json, sizeof(json));
    assert(jn > 0 && strstr(json, "\"mcu_version\":\"5.19\"") != NULL);
    assert(strstr(json, "\"battery_mv\":4120") != NULL);
    assert(strstr(json, "\"bat_protect_supported\":true") != NULL);
    assert(strstr(json, "\"bat_protect_mode\":2") != NULL);
    assert(strstr(json, "\"bat_protect_paused\":true") != NULL);
    assert(strstr(json, "\"idle_poweroff_min\":0") != NULL);

    /* 8. Battery idle auto-poweroff state machine & USB/Battery-Protect guard */
    assert(idle_poweroff_valid(0) && idle_poweroff_valid(15) && idle_poweroff_valid(720));
    assert(!idle_poweroff_valid(-1) && !idle_poweroff_valid(4) && !idle_poweroff_valid(721));
    st.shutdown_requested = false;
    st.idle_poweroff_min = 15; /* 900s */
    st.battery_percent = 80;
    /* 8a. USB plugged (charging=true, even with bat_protect_paused=true) must NEVER count idle */
    st.charging = true; st.ac_present = false; st.bat_protect_paused = true;
    assert(!battery_profile(&st));
    assert(korra_idle_step(&st, &ops, 1200, "") == false);
    assert(st.idle_seconds == 0 && strcmp(st.idle_busy_reason, "usb_power") == 0);
    /* 8b. Unplugged on battery: bat_protect_paused stays true above threshold, MUST enter battery profile */
    st.charging = false; st.ac_present = false; st.bat_protect_paused = true;
    assert(battery_profile(&st));
    assert(korra_idle_step(&st, &ops, 600, "") == false);
    assert(st.idle_seconds == 600 && st.idle_busy_reason[0] == '\0');
    assert(korra_idle_step(&st, &ops, 30, "smb") == false);
    assert(st.idle_seconds == 0 && strcmp(st.idle_busy_reason, "smb") == 0);
    st.bat_protect_paused = false;
    assert(battery_profile(&st));
    st.ac_present = true;
    assert(!battery_profile(&st));
    st.ac_present = false;
    assert(korra_idle_step(&st, &ops, 60, "local_scan") == false && st.idle_seconds == 0);
    /* 8c. On battery, reaching threshold triggers idle_poweroff */
    int ev_before = m.event_count;
    assert(korra_idle_step(&st, &ops, 870, "") == false && st.idle_seconds == 870);
    assert(korra_idle_step(&st, &ops, 30, "") == true && st.shutdown_requested == true);
    assert(m.event_count == ev_before + 1 && strcmp(m.events[ev_before], "idle_poweroff") == 0);

    /* 9. On-device RAM battery history ring buffer */
    korra_bat_hist_t bh;
    memset(&bh, 0, sizeof(bh));
    bh.on_battery = -1;
    assert(korra_bat_hist_record(&bh, 100, 84, 3900, true) == true && bh.count == 1);
    assert(korra_bat_hist_record(&bh, 130, 84, 3895, true) == false && bh.count == 1); /* <60s & same % */
    assert(korra_bat_hist_record(&bh, 135, 83, 3890, true) == true && bh.count == 2);  /* % changed after >=10s */
    assert(korra_bat_hist_record(&bh, 200, 83, 3885, true) == true && bh.count == 3);  /* >=60s elapsed */
    assert(korra_bat_hist_record(&bh, 210, 83, 3950, false) == true && bh.count == 1 && bh.on_battery == 0); /* power switch resets */
    for (int k = 1; k <= KORRA_BAT_HIST_MAX + 5; k++) {
        assert(korra_bat_hist_record(&bh, 210 + k * 60, 83, 3950, false) == true);
    }
    assert(bh.count == KORRA_BAT_HIST_MAX);

    printf("test_korra_hwd: ALL 9 TEST GROUPS PASSED!\n");
    return 0;
}
