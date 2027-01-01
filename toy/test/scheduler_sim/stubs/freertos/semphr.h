#pragma once
typedef void* SemaphoreHandle_t;
void lock(void);
void unlock(void);
#define xSemaphoreCreateMutex() ((void*)1)
#define xSemaphoreTake(m, t) lock()
#define xSemaphoreGive(m) unlock()
