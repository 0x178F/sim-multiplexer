#pragma once
/* FreeRTOS, cooperatively.
 *
 * One thread runs everything: the command worker is entered from
 * xSemaphoreTake(done, portMAX_DELAY) and left again through xQueueReceive when
 * the queue runs dry. The worker is an endless loop by design, so a cooperative
 * shim needs a way out of it -- that is what the longjmp is for, and it happens
 * at the top of the loop where nothing is half-built.
 *
 * What this still exercises: the pool, its exhaustion and the Busy path, the
 * queue, and every command the worker dispatches. What it does not: two things
 * happening at once.
 */
#include <stdint.h>
#include <stddef.h>

typedef int          BaseType_t;
typedef unsigned int TickType_t;
typedef void*        SemaphoreHandle_t;
typedef void*        QueueHandle_t;
typedef void*        TaskHandle_t;

#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);

QueueHandle_t xQueueCreate(size_t len, size_t itemSize);
BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void* out, TickType_t wait);

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void*), const char* name,
                                   uint32_t stack, void* arg,
                                   unsigned prio, TaskHandle_t* handle, int core);
void vTaskDelay(TickType_t ticks);
