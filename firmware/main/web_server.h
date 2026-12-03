#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// display_task 收到通知后会重绘墨水屏
esp_err_t web_server_start(TaskHandle_t display_task);
