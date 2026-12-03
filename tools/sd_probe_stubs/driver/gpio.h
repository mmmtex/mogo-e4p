/* SPDX-License-Identifier: Apache-2.0
 * SD 探测主机测试的引脚释放桩；不用于固件。/ Host SD-probe pin release stub; never used by firmware.
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef int gpio_num_t;
typedef enum { GPIO_MODE_DISABLE, GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_MODE_INPUT_OUTPUT } gpio_mode_t;

// 停卡只要求把引脚转为输出并拉低，桩不模拟电平。
// Parking only needs the pins switched to output and driven low; the stub models no levels.
static inline esp_err_t gpio_reset_pin(gpio_num_t pin) { (void)pin; return ESP_OK; }
static inline esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode) { (void)pin; (void)mode; return ESP_OK; }
static inline esp_err_t gpio_set_level(gpio_num_t pin, int level) { (void)pin; (void)level; return ESP_OK; }
