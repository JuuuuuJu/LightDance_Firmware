#include "esp_timer.h"
#include "esp_wifi.h"
#include "scheduler.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
static double now = 1e6, ppm = 0, tsf_off = 5e7;
static int ready = 1, armed, locked, fires, bad;
static int64_t due;
static double fired;
static void (*cb)(void*);
void lock(void) {
    if (locked)
        abort();
    locked = 1;
}
void unlock(void) {
    locked = 0;
}
int64_t esp_timer_get_time(void) {
    return (int64_t)floor(now * (1 + ppm * 1e-6));
}
int64_t esp_wifi_get_tsf_time(int i) {
    (void)i;
    return ready ? (int64_t)floor(now + tsf_off) : 0;
}
esp_err_t esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* h) {
    cb = a->callback;
    *h = (void*)1;
    return 0;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t h, uint64_t d) {
    (void)h;
    if (armed)
        return ESP_ERR_INVALID_STATE;
    armed = 1;
    due = esp_timer_get_time() + (int64_t)d;
    return 0;
}
esp_err_t esp_timer_stop(esp_timer_handle_t h) {
    (void)h;
    if (!armed)
        return ESP_ERR_INVALID_STATE;
    armed = 0;
    return 0;
}
static void run(double us) {
    double end = now + us;
    while (armed) {
        double t = (due + 1) / (1 + ppm * 1e-6);
        if (t > end)
            break;
        if (t > now)
            now = t;
        armed = 0;
        cb(0);
    }
    now = end;
}
static void* fired_ctx;
static void task(void* c) {
    fired_ctx = c;
    fires++;
    fired = now + tsf_off;
}
static void ok(const char* n, int c) {
    printf("%s %s\n", c ? "PASS" : "FAIL", n);
    if (!c)
        bad++;
}
static int64_t T(void) {
    return esp_wifi_get_tsf_time(0);
}
int main(void) {
    ok("before init is an error", delayed_execute_at(task, 0, T() + 1e6) == ESP_FAIL);
    ok("init", scheduler_init() == 0);
    ok("cancel with nothing pending", delayed_execute_cancel() == 0);
    double p[] = {-40, 0, 40}, d[] = {20100, 499000, 500000, 500001, 2e6, 10e6, 59.9e6, 61e6, 300e6, 899e6};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 10; j++) {
            ppm = p[i];
            fires = 0;
            int64_t t = T() + (int64_t)d[j];
            int e = delayed_execute_at(task, 0, t);
            run(910e6);
            char n[80];
            snprintf(n, 80, "ppm %+.0f delay %.1f ms: err %d, off by %.1f us", p[i], d[j] / 1e3, e,
                     fired - t);
            ok(n, !e && fires == 1 && fabs(fired - t) < 30);
        }
    ppm = 40;
    fires = 0;
    ok("not ready", (ready = 0, delayed_execute_at(task, 0, 60000000) == ESP_ERR_INVALID_STATE));
    ready = 1;
    ok("past", delayed_execute_at(task, 0, T() - 1) == ESP_ERR_TIMEOUT);
    ok("19 ms", delayed_execute_at(task, 0, T() + 19000) == ESP_ERR_TIMEOUT);
    ok("901 s", delayed_execute_at(task, 0, T() + 901000000) == ESP_ERR_INVALID_ARG);
    ok("huge", delayed_execute_at(task, 0, 9007199254740992) == ESP_ERR_INVALID_ARG);
    run(70e6);
    ok("rejected ones never fire", fires == 0);
    int64_t a = T() + 5000000, b = T() + 3000000;
    delayed_execute_at(task, 0, a);
    run(1e6);
    ok("same target again", delayed_execute_at(task, 0, a) == 0);
    ok("replace", delayed_execute_at(task, 0, b) == 0);
    run(10e6);
    ok("only the replacement fires, on time", fires == 1 && fabs(fired - b) < 30);
    fires = 0;
    a = T() + 2000000;
    delayed_execute_at(task, 0, a);
    ok("rejected request keeps the old one",
       delayed_execute_at(task, 0, T() - 5) == ESP_ERR_TIMEOUT);
    run(5e6);
    ok("old one still fires", fires == 1 && fabs(fired - a) < 30);
    fires = 0;
    delayed_execute_at(task, 0, T() + 2000000);
    run(1.7e6);
    delayed_execute_cancel();
    run(5e6);
    ok("cancel in the last 500 ms", fires == 0);
    a = T() + 2000000;
    delayed_execute_at(task, 0, a);
    run(1e6);
    cb(0);
    cb(0);
    run(5e6);
    ok("stale callback does not fire early or twice", fires == 1 && fabs(fired - a) < 30);
    fires = 0;
    double r = now + 3e6;
    delayed_execute_at(task, 0, T() + 3000000);
    run(1e6);
    double o = tsf_off;
    tsf_off = -now;
    run(5e6);
    // The router is assumed never to restart; if it did, the play would follow the new TSF.
    ok("large TSF jump is applied, so the play moves away (router assumed never to restart)", fires == 0);
    delayed_execute_cancel();
    tsf_off = o;
    fires = 0;
    a = T() + 3000000;
    delayed_execute_at(task, 0, a);
    run(1e6);
    ready = 0;
    run(5e6);
    ok("wifi lost after scheduling still fires", fires == 1 && fabs(fired - a) < 150);
    // seek: from_ms travels as user_ctx
    ready = 1;
    fires = 0;
    a = T() + 2000000;
    delayed_execute_at(task, (void*)1000, a);
    int64_t pt, rem;
    void* pc = 0;
    ok("pending reports ctx and remaining",
       delayed_execute_get_pending(&pt, &rem, &pc) && pt == a && pc == (void*)1000 && rem > 1.9e6 && rem <= 2e6);
    ok("same target, other ctx replaces", delayed_execute_at(task, (void*)5000, a) == 0);
    delayed_execute_get_pending(&pt, &rem, &pc);
    ok("pending now has the new ctx", pc == (void*)5000);
    run(5e6);
    int64_t lt, lf;
    void* lc = 0;
    ok("fires once with the new ctx", fires == 1 && fired_ctx == (void*)5000);
    ok("last_fire has target and ctx",
       delayed_execute_get_last_fire(&lt, &lf, &lc) && lt == a && lc == (void*)5000 && llabs(lf - a) < 30);
    ok("nothing pending after firing", !delayed_execute_get_pending(&pt, &rem, &pc));
    printf("%d failed\n", bad);
    return bad;
}
