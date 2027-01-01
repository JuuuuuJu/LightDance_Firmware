// Test firmware for sync and interference measurements. Runs the normal toy boot plus:
//   GET /at?<tsf>  schedule a test task at that TSF through the real scheduler
// and prints lines on the serial port for the PC scripts to parse:
//   @F <target_tsf> <local_us> <tsf_us>    the test task fired
//   @B <beacon_tsf> <local_us> 0           a beacon from our router was received
//   @T <local_before> <tsf> <local_after>  a TSF read, to measure how long it takes
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "app.h"
#include "http_handler.h"
#include "http_server.h"
#include "scheduler.h"
#include "wifi.h"

#define SSID "lightdance"
#define PWD "ntueelightdance"

typedef struct {
    char kind; // 'F', 'B' or 'T'
    int64_t a, b, c;
} event_t;

// Callbacks only queue events; printing happens in print_task so they stay fast.
static QueueHandle_t s_events;
static uint8_t s_bssid[6];
static int64_t s_target;

static void on_packet(void* buf, wifi_promiscuous_pkt_type_t type) {
    int64_t now = esp_timer_get_time();
    const uint8_t* frame = ((wifi_promiscuous_pkt_t*)buf)->payload;

    // Beacon (frame control 0x80) whose BSSID is our router.
    if (frame[0] != 0x80 || memcmp(frame + 16, s_bssid, 6) != 0)
        return;

    event_t e = {.kind = 'B', .b = now};
    memcpy(&e.a, frame + 24, 8); // timestamp field = the router's TSF
    xQueueSend(s_events, &e, 0);
}

static void on_fire(void* arg) {
    event_t e = {.kind = 'F', .a = s_target, .b = esp_timer_get_time()};
    e.c = esp_wifi_get_tsf_time(WIFI_IF_STA);
    xQueueSend(s_events, &e, 0);
}

static esp_err_t get_at(httpd_req_t* req) {
    char query[40] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    s_target = atoll(query);

    esp_err_t err = delayed_execute_at(on_fire, NULL, s_target);
    return httpd_resp_sendstr(req, esp_err_to_name(err));
}

static void print_task(void* arg) {
    event_t e;
    while (xQueueReceive(s_events, &e, portMAX_DELAY)) {
        printf("@%c %lld %lld %lld\n", e.kind, e.a, e.b, e.c);
    }
}

void app_main(void) {
    s_events = xQueueCreate(64, sizeof(event_t));
    xTaskCreate(print_task, "print", 4096, NULL, 2, NULL);

    nvs_flash_init();
    wifi_connect(SSID, PWD);
    app_init();
    http_server_run();
    http_register_api();
    http_server_register_get("/at", get_at, NULL);

    // Listen to management frames to timestamp our router's beacons.
    wifi_ap_record_t ap;
    esp_wifi_sta_get_ap_info(&ap);
    memcpy(s_bssid, ap.bssid, 6);

    wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
    esp_wifi_set_promiscuous_filter(&filter);
    esp_wifi_set_promiscuous_rx_cb(on_packet);
    esp_wifi_set_promiscuous(true);

    while (1) {
        event_t e = {.kind = 'T'};
        e.a = esp_timer_get_time();
        e.b = esp_wifi_get_tsf_time(WIFI_IF_STA);
        e.c = esp_timer_get_time();
        xQueueSend(s_events, &e, 0);
        vTaskDelay(pdMS_TO_TICKS(330));
    }
}
