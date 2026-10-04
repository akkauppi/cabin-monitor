#pragma once
#include "FreeRTOS.h"
#include <stddef.h>
typedef void *QueueHandle_t;
QueueHandle_t xQueueCreate(unsigned, size_t);
int xQueueReceive(QueueHandle_t, void *, TickType_t);
int xQueueSend(QueueHandle_t, const void *, TickType_t);
int xQueuePeek(QueueHandle_t, void *, TickType_t);
unsigned uxQueueMessagesWaiting(QueueHandle_t);
void xQueueReset(QueueHandle_t);
void vQueueDelete(QueueHandle_t);
