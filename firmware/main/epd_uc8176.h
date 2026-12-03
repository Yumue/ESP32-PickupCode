#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// 初始化 SPI、GPIO 和 UC8176
esp_err_t epd_init(void);

// 整屏刷新：black/red 为 400x300 单色平面，1=白，0=黑/红
esp_err_t epd_display(const uint8_t *black, const uint8_t *red);

// 局部窗口刷新：x/w 必须是 8 的倍数；y/h 可以是任意值。
// 三色 UC8176 的 partial window 在部分批次上会花屏/残影，调用方需自行兜底。
esp_err_t epd_display_region(int x, int y, int w, int h,
                             const uint8_t *black, const uint8_t *red);

// 关电并让控制器进入深睡眠
void epd_sleep(void);
