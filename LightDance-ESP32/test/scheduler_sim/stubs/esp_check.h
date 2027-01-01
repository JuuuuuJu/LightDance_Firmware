#pragma once
#include "esp_err.h"
#define ESP_RETURN_ON_FALSE(c, e, t, ...)                                                          \
    do {                                                                                           \
        if (!(c))                                                                                  \
            return e;                                                                              \
    } while (0)
#define ESP_RETURN_ON_ERROR(x, t, ...)                                                             \
    do {                                                                                           \
        esp_err_t r_ = (x);                                                                        \
        if (r_)                                                                                    \
            return r_;                                                                             \
    } while (0)
