#ifndef TEST_TASK_H
#define TEST_TASK_H
#include "FreeRTOS.h"
typedef void (*TaskFunction_t)(void *);
#define tskIDLE_PRIORITY 0U
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t ticks);
BaseType_t xTaskCreate(TaskFunction_t task, const char *name, uint32_t stack_depth,
                       void *argument, unsigned priority, TaskHandle_t *created);
#endif
