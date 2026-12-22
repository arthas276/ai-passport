#pragma once
// Queue boundary for host builds of main/tuner_audio.c: demo_test_stubs.h
// covers tasks and semaphores but has no queue types (the demo workers are
// notification-driven, the tuner worker polls a job queue). Implementations
// live in tests/test_tuner_audio.c.
#include "demo_test_stubs.h"

typedef struct test_queue *QueueHandle_t;

QueueHandle_t xQueueCreate(unsigned length, unsigned item_size);
BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t ticks);
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t ticks);
void vQueueDelete(QueueHandle_t queue);
