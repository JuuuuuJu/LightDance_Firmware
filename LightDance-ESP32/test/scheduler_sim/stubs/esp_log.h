#pragma once
#include <inttypes.h>
#include <stdio.h>
#define ESP_LOGW(t, f, ...) printf("   log: " f "\n", ##__VA_ARGS__)
#define ESP_LOGI(t, f, ...) printf("   log: " f "\n", ##__VA_ARGS__)
