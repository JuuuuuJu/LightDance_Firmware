// Channel monitor for our own test Wi-Fi: listens in promiscuous mode and prints, once a second,
// how many frames it heard and how much airtime they took. Used next to load_gen to check how
// busy the channel really is, instead of estimating it from what load_gen sent.
#include "esp_event.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <stdio.h>
#include <string.h>

#define TARGET_SSID "lightdance"
// Same as load_gen, for testing without the router.
#define FALLBACK_CHANNEL 6

typedef struct {
    uint32_t pkts, bytes, air_us, mgmt, data, ctrl, gen;
    int32_t rssi_sum;
} counts_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static counts_t s_counts; // Guarded by s_lock.

// Airtime of one frame in us, from its PHY rate and length. Leaves out SIFS and ACK.
static uint32_t airtime_us(const wifi_pkt_rx_ctrl_t* rx) {
    uint32_t len = rx->sig_len;

    if (rx->sig_mode == 0) {
        // 802.11b: long or short preamble, then len bytes at the rate.
        switch (rx->rate) {
            case WIFI_PHY_RATE_1M_L:
                return 192 + len * 8;
            case WIFI_PHY_RATE_2M_L:
                return 192 + len * 4;
            case WIFI_PHY_RATE_5M_L:
                return 192 + len * 16 / 11;
            case WIFI_PHY_RATE_11M_L:
                return 192 + len * 8 / 11;
            case WIFI_PHY_RATE_2M_S:
                return 96 + len * 4;
            case WIFI_PHY_RATE_5M_S:
                return 96 + len * 16 / 11;
            case WIFI_PHY_RATE_11M_S:
                return 96 + len * 8 / 11;
            default:
                break;
        }
        // 802.11g OFDM: 20 us preamble, then 4 us symbols of rate * 4 data bits.
        uint32_t mbps;
        switch (rx->rate) {
            case WIFI_PHY_RATE_6M:
                mbps = 6;
                break;
            case WIFI_PHY_RATE_9M:
                mbps = 9;
                break;
            case WIFI_PHY_RATE_12M:
                mbps = 12;
                break;
            case WIFI_PHY_RATE_18M:
                mbps = 18;
                break;
            case WIFI_PHY_RATE_24M:
                mbps = 24;
                break;
            case WIFI_PHY_RATE_36M:
                mbps = 36;
                break;
            case WIFI_PHY_RATE_48M:
                mbps = 48;
                break;
            default:
                mbps = 54;
                break;
        }
        uint32_t bits_per_symbol = mbps * 4;
        return 20 + (16 + 8 * len + 6 + bits_per_symbol - 1) / bits_per_symbol * 4;
    }

    // 802.11n HT, MCS 0-7: 36 us preamble, then 4 us symbols (3.6 us with short GI).
    static const uint16_t bits_20mhz[8] = {26, 52, 78, 104, 156, 208, 234, 260};
    uint32_t bits_per_symbol = bits_20mhz[rx->mcs & 7];
    if (rx->cwb)
        bits_per_symbol = bits_per_symbol * 108 / 52;
    uint32_t symbols = (16 + 8 * len + 6 + bits_per_symbol - 1) / bits_per_symbol;
    return 36 + (rx->sgi ? symbols * 36 / 10 : symbols * 4);
}

// load_gen sends probe requests from 02:xx:00:4c:6f:58.
static bool is_load_gen(const uint8_t* frame, uint32_t len) {
    return len >= 16 && frame[0] == 0x40 && frame[10] == 0x02 && frame[12] == 0x00 &&
           frame[13] == 0x4c && frame[14] == 0x6f && frame[15] == 0x58;
}

static void on_packet(void* buf, wifi_promiscuous_pkt_type_t type) {
    const wifi_promiscuous_pkt_t* p = buf;
    uint32_t air = airtime_us(&p->rx_ctrl);
    bool gen = type == WIFI_PKT_MGMT && is_load_gen(p->payload, p->rx_ctrl.sig_len);

    taskENTER_CRITICAL(&s_lock);
    s_counts.pkts++;
    s_counts.bytes += p->rx_ctrl.sig_len;
    s_counts.air_us += air;
    s_counts.rssi_sum += p->rx_ctrl.rssi;
    if (type == WIFI_PKT_MGMT)
        s_counts.mgmt++;
    else if (type == WIFI_PKT_DATA)
        s_counts.data++;
    else if (type == WIFI_PKT_CTRL)
        s_counts.ctrl++;
    if (gen)
        s_counts.gen++;
    taskEXIT_CRITICAL(&s_lock);
}

static uint8_t find_channel(void) {
    wifi_scan_config_t sc = {.ssid = (uint8_t*)TARGET_SSID};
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

void app_main(void) {
    nvs_flash_init();
    esp_netif_init();
    esp_event_loop_create_default();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_start();

    uint8_t ch = find_channel();
    if (ch == 0) {
        printf("@NOAP using channel %d\n", FALLBACK_CHANNEL);
        ch = FALLBACK_CHANNEL;
    }

    wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_ALL};
    wifi_promiscuous_filter_t ctrl_filter = {.filter_mask = WIFI_PROMIS_CTRL_FILTER_MASK_ALL};
    esp_wifi_set_promiscuous_filter(&filter);
    esp_wifi_set_promiscuous_ctrl_filter(&ctrl_filter);
    esp_wifi_set_promiscuous_rx_cb(on_packet);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    printf("@SNIFF channel %d\n", ch);

    TickType_t wake = xTaskGetTickCount();
    for (uint32_t sec = 1;; sec++) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1000));

        taskENTER_CRITICAL(&s_lock);
        counts_t c = s_counts;
        memset(&s_counts, 0, sizeof(s_counts));
        taskEXIT_CRITICAL(&s_lock);

        // Occupancy in 0.1 % steps: airtime heard in this second / 1 s.
        uint32_t occ = c.air_us / 1000;
        printf("@S %lu pkts %lu bytes %lu air_us %lu occ %lu.%lu mgmt %lu data %lu ctrl %lu gen %lu "
               "rssi %ld\n",
               (unsigned long)sec, (unsigned long)c.pkts, (unsigned long)c.bytes,
               (unsigned long)c.air_us, (unsigned long)(occ / 10), (unsigned long)(occ % 10),
               (unsigned long)c.mgmt, (unsigned long)c.data, (unsigned long)c.ctrl,
               (unsigned long)c.gen, (long)(c.pkts ? c.rssi_sum / (int32_t)c.pkts : 0));
    }
}
