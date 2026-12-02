/* SPDX-License-Identifier: Apache-2.0
 * SD 探测主机测试信号量接口。/ Host SD-probe semaphore stub.
 */
#pragma once

#include "freertos/FreeRTOS.h"

typedef void *SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
static inline SemaphoreHandle_t xSemaphoreCreateBinary(void) { static int s; return (SemaphoreHandle_t)&s; }
static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t s, int ticks) { (void)s; (void)ticks; return pdTRUE; }
static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { (void)s; return pdTRUE; }
