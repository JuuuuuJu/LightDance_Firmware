#include "http_handler.h"

#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_wifi.h"

#include "app.h"
#include "http_server.h"
#include "scheduler.h"

#include "cJSON.h"

static const char* TAG = "http_handler";

#define HTTP_501 "501 Not Implemented"
#define HTTP_503 "503 Service Unavailable"

// cJSON stores numbers as double, which is exact only up to 2^53.
#define MAX_EXACT_INTEGER 9007199254740992.0

static cJSON* recv_json(httpd_req_t* req) {
    char buf[256];
    size_t size = req->content_len;

    if (size == 0 || size >= sizeof(buf)) {
        return NULL;
    }

    size_t received = 0;
    while (received < size) {
        int ret = httpd_req_recv(req, buf + received, size - received);
        if (ret <= 0)
            return NULL;
        received += ret;
    }

    buf[received] = '\0';
    return cJSON_Parse(buf);
}

static esp_err_t send_ok(httpd_req_t* req) {
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

// error is for programs to compare, msg is for people to read. Neither is escaped.
static esp_err_t send_error(httpd_req_t* req, const char* status, const char* error,
                            const char* msg) {
    char response[160];
    snprintf(response, sizeof(response), "{\"ok\":false,\"error\":\"%s\",\"msg\":\"%s\"}", error,
             msg);

    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, response);
}

static esp_err_t send_bad_json(httpd_req_t* req) {
    return send_error(req, HTTPD_400, "BAD_JSON", "body is not valid JSON");
}

// For commands that other components do not support yet, so that callers do not take them as done.
static esp_err_t send_not_implemented(httpd_req_t* req) {
    return send_error(req, HTTP_501, "NOT_IMPLEMENTED", "not supported by this firmware yet");
}

// from_ms, the position in the pattern to start from, travels through the scheduler as user_ctx.
static void delayed_app_send_play(void* user_ctx) {
    uint32_t from_ms = (uint32_t)(uintptr_t)user_ctx;

    // TODO: app_send_play_from(from_ms) once the app can start in the middle of a pattern. Until
    // then post_api_play only schedules from_ms 0.
    (void)from_ms;
    app_send_play();
}

static esp_err_t post_api_play(httpd_req_t* req) {
    cJSON* json = recv_json(req);
    if (!json)
        return send_bad_json(req);

    const cJSON* play_at = cJSON_GetObjectItemCaseSensitive(json, "play_at");
    bool is_number = cJSON_IsNumber(play_at);
    double value = is_number ? play_at->valuedouble : 0;

    // Optional: where in the pattern to start, so a paused show can resume in sync.
    const cJSON* from = cJSON_GetObjectItemCaseSensitive(json, "from_ms");
    bool from_ok = from == NULL || cJSON_IsNumber(from);
    double from_value = cJSON_IsNumber(from) ? from->valuedouble : 0;
    cJSON_Delete(json);

    if (!is_number)
        return send_error(req, HTTPD_400, "MISSING_FIELD", "play_at must be a number");

    if (value < 0 || value > MAX_EXACT_INTEGER)
        return send_error(req, HTTPD_400, "BAD_VALUE", "play_at is out of range");

    if (!from_ok || from_value < 0 || from_value > UINT32_MAX)
        return send_error(req, HTTPD_400, "BAD_VALUE", "from_ms must be a number from 0 to 2^32-1");

    uint32_t from_ms = (uint32_t)from_value;
    if (from_ms != 0)
        return send_error(req, HTTP_501, "NOT_IMPLEMENTED", "the app cannot start mid-pattern yet");

    int64_t play_at_tsf = (int64_t)value;
    esp_err_t err =
        delayed_execute_at(delayed_app_send_play, (void*)(uintptr_t)from_ms, play_at_tsf);

    ESP_LOGI(TAG, "play at %" PRId64 " from %" PRIu32 " ms: %s", play_at_tsf, from_ms,
             esp_err_to_name(err));

    switch (err) {
        case ESP_OK:
            return send_ok(req);
        case ESP_ERR_INVALID_STATE:
            return send_error(req, HTTP_503, "TSF_NOT_READY", "no beacon received yet");
        case ESP_ERR_TIMEOUT:
            return send_error(req, HTTPD_400, "TSF_PAST", "play_at is past or within 20 ms");
        default:
            return send_error(req, HTTPD_500, "SCHEDULE_FAIL", esp_err_to_name(err));
    }
}

static esp_err_t post_api_pause(httpd_req_t* req) {
    ESP_LOGI(TAG, "pause");

    // TODO: app_pause()

    return send_not_implemented(req);
}

static esp_err_t post_api_stop(httpd_req_t* req) {
    ESP_LOGI(TAG, "stop");

    // Cancel first, otherwise a scheduled play could start after this stop.
    delayed_execute_cancel();
    app_send_stop();

    return send_ok(req);
}

static bool is_color_value(const cJSON* item) {
    return cJSON_IsNumber(item) && item->valuedouble >= 0 && item->valuedouble <= 255;
}

static esp_err_t post_api_test(httpd_req_t* req) {
    cJSON* json = recv_json(req);
    if (!json)
        return send_bad_json(req);

    const cJSON* mode = cJSON_GetObjectItemCaseSensitive(json, "mode");
    esp_err_t ret;

    if (!cJSON_IsString(mode)) {
        ret = send_error(req, HTTPD_400, "MISSING_FIELD", "mode must be a string");
    } else if (strcmp(mode->valuestring, "solid") == 0) {
        const cJSON* color = cJSON_GetObjectItemCaseSensitive(json, "color");
        const cJSON* r = cJSON_GetObjectItemCaseSensitive(color, "r");
        const cJSON* g = cJSON_GetObjectItemCaseSensitive(color, "g");
        const cJSON* b = cJSON_GetObjectItemCaseSensitive(color, "b");

        if (is_color_value(r) && is_color_value(g) && is_color_value(b)) {
            ESP_LOGI(TAG, "test solid: %d %d %d", r->valueint, g->valueint, b->valueint);
            app_send_test_solid(r->valueint, g->valueint, b->valueint);
            ret = send_ok(req);
        } else {
            ret = send_error(req, HTTPD_400, "BAD_VALUE", "color needs r, g and b from 0 to 255");
        }
    } else if (strcmp(mode->valuestring, "rainbow") == 0) {
        ESP_LOGI(TAG, "test rainbow");
        // TODO: app_send_test_rainbow() once the app has it.
        ret = send_not_implemented(req);
    } else {
        ret = send_error(req, HTTPD_400, "BAD_VALUE", "mode must be solid or rainbow");
    }

    cJSON_Delete(json);
    return ret;
}

static esp_err_t post_api_reset(httpd_req_t* req) {
    ESP_LOGI(TAG, "reset");

    // TODO: app_reset()

    return send_not_implemented(req);
}

static esp_err_t get_api_time(httpd_req_t* req) {
    int64_t tsf = esp_wifi_get_tsf_time(WIFI_IF_STA);

    if (tsf == 0) {
        return send_error(req, HTTP_503, "TSF_NOT_READY", "no beacon received yet");
    }

    char response[32];
    snprintf(response, sizeof(response), "{\"tsf_us\":%" PRId64 "}", tsf);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, response);
}

esp_err_t http_register_api() {
    ESP_RETURN_ON_ERROR(scheduler_init(), TAG, "Failed to initialize scheduler");

    http_server_register_post("/api/play", post_api_play, NULL);
    http_server_register_post("/api/pause", post_api_pause, NULL);
    http_server_register_post("/api/stop", post_api_stop, NULL);
    http_server_register_post("/api/test", post_api_test, NULL);
    http_server_register_post("/api/reset", post_api_reset, NULL);

    http_server_register_get("/api/time", get_api_time, NULL);

    return ESP_OK;
}
