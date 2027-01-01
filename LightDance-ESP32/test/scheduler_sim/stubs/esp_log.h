#pragma once
#include <stdio.h>
#define ESP_LOGW(t, f, ...) printf("   log: " f "\n", ##__VA_ARGS__)
