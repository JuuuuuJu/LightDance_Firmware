// Channel-load generator for robustness testing of our own light-show boards on our own
// test Wi-Fi. Sits on the router's channel (no connection) and transmits management frames
// to occupy airtime, so we can measure how the receiver's HTTP link and TSF playback hold up.
// Runs timed phases (off / low / med / high) and prints a marker at each change. Send o / l / m / h
// on the serial port to stay in one phase (for long tests such as 1000 requests under load),
// c to go back to cycling.
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <stdio.h>
#include <string.h>

#define TARGET_SSID "lightdance"
#define FRAME_LEN 1200
// Used when the router is not found, so two boards can test without one. sniffer uses the same.
#define FALLBACK_CHANNEL 6

static const char* TAG = "gen";
static volatile int s_gap_us = -1; // -1 = off; otherwise delay between frames
static volatile uint32_t s_sent = 0, s_nomem = 0, s_err = 0;
static uint8_t s_frame[FRAME_LEN];
static uint8_t s_channel = 0;
static volatile char s_hold = 0; // 0 = cycle through the phases; otherwise the key of one phase

// Gaps are whole 10 ms ticks and longer than one frame (~9.8 ms of air).
static const struct {
    char key;
    const char* name;
    int gap_us;
} PHASES[] = {
    {'o', "off", -1},
    {'l', "low", 100000}, // ~9 frames/s, ~9% airtime
    {'m', "med", 30000},  // ~25 frames/s, ~25% airtime
    {'h', "high", 0},     // back to back, ~70% airtime
};
#define PHASE_COUNT (sizeof(PHASES) / sizeof(PHASES[0]))

// One cycle: index into PHASES and seconds.
static const struct {
    int phase;
    int secs;
} CYCLE[] = {{0, 6}, {1, 15}, {0, 6}, {2, 15}, {0, 6}, {3, 15}, {0, 6}};

static void build_frame(void) {
    memset(s_frame, 0, sizeof(s_frame));
    s_frame[0] = 0x40;            // probe request, to broadcast
    memset(s_frame + 4, 0xff, 6); // DA = broadcast
    s_frame[10] = 0x02;           // SA = locally administered
    s_frame[11] = 0x00;
    s_frame[12] = 0x00;
    s_frame[13] = 0x4c;
    s_frame[14] = 0x6f;
    s_frame[15] = 0x58;
    memset(s_frame + 16, 0xff, 6); // BSSID = broadcast
    s_frame[24] = 0x00;            // SSID element (length 0); rest is zero padding
    s_frame[25] = 0x00;
}

static void flood_task(void* arg) {
    uint32_t sent = 0;
    while (1) {
        int gap = s_gap_us;
        if (gap < 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        s_frame[11] = sent; // vary source so it is not deduped
        esp_err_t e = esp_wifi_80211_tx(WIFI_IF_STA, s_frame, FRAME_LEN, true);
        if (e == ESP_ERR_NO_MEM) {
            s_nomem++;
            vTaskDelay(1);
            continue;
        }
        if (e != ESP_OK) {
            s_err++;
            vTaskDelay(1);
            continue;
        }
        sent++;
        s_sent++;
        if (gap >= 1000)
            vTaskDelay(pdMS_TO_TICKS(gap / 1000));
        else
            for (volatile int i = 0; i < gap * 20; i++) {
            } // sub-ms busy gap
    }
}

// Find the router's current channel; a phone hotspot can move between restarts.
static uint8_t find_channel(void) {
    s_gap_us = -1;
    wifi_scan_config_t sc = {.ssid = (uint8_t*)TARGET_SSID, .show_hidden = false};
    if (esp_wifi_scan_start(&sc, true) != ESP_OK)
        return 0;
    uint16_t n = 1;
    wifi_ap_record_t ap;
    uint8_t ch = 0;
    if (esp_wifi_scan_get_ap_records(&n, &ap) == ESP_OK && n > 0)
        ch = ap.primary;
    esp_wifi_clear_ap_list();
    return ch;
}

static int find_phase(char key) {
    for (int i = 0; i < PHASE_COUNT; i++) {
        if (PHASES[i].key == key)
            return i;
    }
    return -1;
}

static void cmd_task(void* arg) {
    while (1) {
        int c = getchar();
        if (c == EOF) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (c == 'c') {
            s_hold = 0;
            printf("@HOLD cycle\n");
        } else if (find_phase(c) >= 0) {
            s_hold = c;
            printf("@HOLD %s\n", PHASES[find_phase(c)].name);
        }
    }
}

// Runs one phase for secs, or until a serial command changes what to hold.
static void phase(int i, int secs) {
    char hold = s_hold;
    uint32_t s0 = s_sent, n0 = s_nomem, e0 = s_err;
    s_gap_us = PHASES[i].gap_us;
    printf("@PHASE %s\n", PHASES[i].name);
    int t = 0;
    while (t < secs * 10 && s_hold == hold) {
        vTaskDelay(pdMS_TO_TICKS(100));
        t++;
    }
    printf("@STAT %s sent %lu nomem %lu err %lu in %ds\n", PHASES[i].name,
           (unsigned long)(s_sent - s0), (unsigned long)(s_nomem - n0), (unsigned long)(s_err - e0),
           t / 10);
}

void app_main(void) {
    nvs_flash_init();
    esp_netif_init();
    esp_event_loop_create_default();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_start();
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_config_80211_tx_rate(WIFI_IF_STA, WIFI_PHY_RATE_1M_L); // low rate = more airtime
    build_frame();
    xTaskCreatePinnedToCore(flood_task, "flood", 4096, NULL, 10, NULL, 1);
    xTaskCreate(cmd_task, "cmd", 3072, NULL, 5, NULL);
    for (int cycle = 0;; cycle++) {
        uint8_t ch = find_channel();
        if (ch == 0) {
            printf("@NOAP using channel %d\n", FALLBACK_CHANNEL);
            ch = FALLBACK_CHANNEL;
        }
        s_channel = ch;
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        printf("@CYCLE %d channel %d\n", cycle, ch);
        // Held: one phase, with a @STAT line every 10 s, until c is sent.
        while (s_hold) {
            phase(find_phase(s_hold), 10);
        }
        for (int i = 0; i < sizeof(CYCLE) / sizeof(CYCLE[0]) && !s_hold; i++) {
            phase(CYCLE[i].phase, CYCLE[i].secs);
        }
    }
}
