#pragma once
// Log boundary for host builds of main/tuner_audio.c: demo_test_stubs.h maps
// ESP_LOGE/W/I to the silent test_log(), but tuner_audio.c also uses
// ESP_LOG_LEVEL with the level chosen at runtime.
#include "demo_test_stubs.h"

#define ESP_LOG_ERROR 1
#define ESP_LOG_WARN 2
#define ESP_LOG_INFO 3
#define ESP_LOG_LEVEL(level, tag, format, ...) test_log((tag), (format), ##__VA_ARGS__)
