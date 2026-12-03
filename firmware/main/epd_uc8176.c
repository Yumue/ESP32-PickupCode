#include "epd_uc8176.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "config.h"

static const char *TAG = "epd";

#define EPD_SPI_HOST       SPI2_HOST
#define EPD_SPI_FREQ_HZ    (10 * 1000 * 1000)
#define EPD_CHUNK_BYTES    2048
#define EPD_PLL_100        0x3A
#define EPD_PLL_50         0x3C

static spi_device_handle_t s_spi;
static bool s_power_on;
static uint8_t s_shadow[EPD_BUFFER_SIZE];

// 局部刷新只用于顶部无红色区域；使用 UC8176 黑白 partial LUT。
// LUT 数值来自 kanhuiji100/esp32-epaper42-pda（MIT）与 GxEPD2_420（MIT）。
static const uint8_t PART_V[]  = { 0x00,25,1,4,25,1, 0x00,1,0,0,0,1 };
static const uint8_t PART_WW[] = { 0x18,25,1,4,25,1, 0x00,1,0,0,0,1 };
static const uint8_t PART_BW[] = { 0x5A,25,1,4,25,1, 0x00,1,0,0,0,1 };
static const uint8_t PART_WB[] = { 0xA5,25,1,4,25,1, 0x00,1,0,0,0,1 };
static const uint8_t PART_BB[] = { 0x24,25,1,4,25,1, 0x00,1,0,0,0,1 };

// ---------- 底层 SPI ----------
static void epd_cmd(uint8_t cmd) {
    gpio_set_level(EPD_DC_PIN, 0);
    spi_transaction_t t = {
        .length = 8,
        .tx_buffer = &cmd,
    };
    ESP_ERROR_CHECK(spi_device_polling_transmit(s_spi, &t));
}

static void epd_data(const uint8_t *data, size_t len) {
    gpio_set_level(EPD_DC_PIN, 1);
    while (len > 0) {
        size_t chunk = len > EPD_CHUNK_BYTES ? EPD_CHUNK_BYTES : len;
        spi_transaction_t t = {
            .length = chunk * 8,
            .tx_buffer = data,
        };
        ESP_ERROR_CHECK(spi_device_polling_transmit(s_spi, &t));
        data += chunk;
        len -= chunk;
    }
}

static void epd_data1(uint8_t d) {
    epd_data(&d, 1);
}

// BUSY 低电平表示忙；超时返回 false
static bool epd_wait_busy(uint32_t timeout_ms) {
    TickType_t start = xTaskGetTickCount();
    while (gpio_get_level(EPD_BUSY_PIN) == 0) {
        if ((xTaskGetTickCount() - start) > pdMS_TO_TICKS(timeout_ms)) {
            ESP_LOGE(TAG, "BUSY 超时 (%lu ms)", (unsigned long)timeout_ms);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

static void epd_reset(void) {
    gpio_set_level(EPD_RST_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(EPD_RST_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(EPD_RST_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void epd_send_lut(uint8_t cmd, const uint8_t *lut,
                         size_t used, size_t total) {
    epd_cmd(cmd);
    epd_data(lut, used);
    for (size_t i = used; i < total; i++) {
        epd_data1(0x00);
    }
}

static void epd_load_part_lut(void) {
    epd_send_lut(0x20, PART_V,  sizeof(PART_V),  44);
    epd_send_lut(0x21, PART_WW, sizeof(PART_WW), 42);
    epd_send_lut(0x22, PART_BW, sizeof(PART_BW), 42);
    epd_send_lut(0x23, PART_WB, sizeof(PART_WB), 42);
    epd_send_lut(0x24, PART_BB, sizeof(PART_BB), 42);
}

static void epd_power_on(void) {
    if (s_power_on) return;
    epd_cmd(0x04);
    vTaskDelay(pdMS_TO_TICKS(100));
    epd_wait_busy(1000);
    s_power_on = true;
}

static void epd_power_off(void) {
    if (!s_power_on) return;
    epd_cmd(0x02);
    epd_wait_busy(1000);
    s_power_on = false;
}

// 三色 OTP 基础参数；每次整屏刷新前都复位后重新加载。
static void epd_panel_base_3c(void) {
    epd_cmd(0x06);          // boost
    epd_data1(0x17);
    epd_data1(0x17);
    epd_data1(0x17);

    epd_cmd(0x00);          // panel setting
    epd_data1(0x0F);        // LUT from OTP, B/W/R

    epd_cmd(0x61);          // resolution 400x300
    epd_data1(EPD_WIDTH / 256);
    epd_data1(EPD_WIDTH % 256);
    epd_data1(EPD_HEIGHT / 256);
    epd_data1(EPD_HEIGHT % 256);

    epd_cmd(0x50);          // VCOM / data interval
    epd_data1(0xF7);        // 三色
}

// 黑白基础电源参数；不设置 0x00，等上电后再切 partial 模式。
static void epd_panel_base_bw(void) {
    epd_cmd(0x01);
    epd_data1(0x03);
    epd_data1(0x00);
    epd_data1(0x2F);
    epd_data1(0x2F);
    epd_data1(0xFF);

    epd_cmd(0x06);
    epd_data1(0x17);
    epd_data1(0x17);
    epd_data1(0x17);
}

// 上电后切黑白 partial 模式，加载局部 LUT。
static void epd_enter_bw_partial(void) {
    epd_cmd(0x00);
    epd_data1(0xBF);
    epd_data1(0x0B);
    epd_cmd(0x30);
    epd_data1(EPD_PLL_100);
    epd_cmd(0x61);
    epd_data1(EPD_WIDTH / 256);
    epd_data1(EPD_WIDTH % 256);
    epd_data1(EPD_HEIGHT / 256);
    epd_data1(EPD_HEIGHT % 256);
    epd_cmd(0x82);
    epd_data1(0x12);
    epd_cmd(0x50);
    epd_data1(0x07);
    epd_load_part_lut();
}

// 设置 partial window；x 必须是 8 的倍数。
static void epd_set_window(int x, int y, int w, int h) {
    int x0 = x;
    int x1 = x + w - 1;
    int y0 = y;
    int y1 = y + h - 1;

    epd_cmd(0x91);          // partial in
    epd_cmd(0x90);
    epd_data1((uint8_t)(x0 >> 8));
    epd_data1((uint8_t)(x0 & 0xFF));
    epd_data1((uint8_t)(x1 >> 8));
    epd_data1((uint8_t)(x1 & 0xFF));
    epd_data1((uint8_t)(y0 >> 8));
    epd_data1((uint8_t)(y0 & 0xFF));
    epd_data1((uint8_t)(y1 >> 8));
    epd_data1((uint8_t)(y1 & 0xFF));
    epd_data1(0x28);
}

// 局刷要求把旧/新图像反相后写入 0x10 / 0x13。
static void epd_send_rows_inv(uint8_t cmd, const uint8_t *src,
                              int x, int y, int wb, int h) {
    uint8_t row[EPD_WIDTH / 8];
    int stride = EPD_WIDTH / 8;

    epd_cmd(cmd);
    for (int r = 0; r < h; r++) {
        const uint8_t *p = src + (y + r) * stride + x / 8;
        for (int i = 0; i < wb; i++) {
            row[i] = (uint8_t)~p[i];
        }
        epd_data(row, wb);
    }
}

// ---------- 对外接口 ----------
esp_err_t epd_init(void) {
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << EPD_DC_PIN) | (1ULL << EPD_RST_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));

    gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << EPD_BUSY_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&in_cfg));

    gpio_set_level(EPD_DC_PIN, 1);
    gpio_set_level(EPD_RST_PIN, 1);
    memset(s_shadow, 0xFF, sizeof(s_shadow));

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = EPD_MOSI_PIN,
        .miso_io_num = -1,
        .sclk_io_num = EPD_SCK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = EPD_CHUNK_BYTES,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(EPD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = EPD_SPI_FREQ_HZ,
        .mode = 0,
        .spics_io_num = EPD_CS_PIN,
        .queue_size = 1,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(EPD_SPI_HOST, &dev_cfg, &s_spi));

    ESP_LOGI(TAG, "UC8176 三色整刷 + 顶部黑白局刷初始化完成，%dx%d",
             EPD_WIDTH, EPD_HEIGHT);
    return ESP_OK;
}

static esp_err_t epd_refresh_region(int x, int y, int w, int h,
                                    const uint8_t *black, const uint8_t *red,
                                    bool partial_window) {
    if (!black || !red) return ESP_ERR_INVALID_ARG;
    if (x < 0 || y < 0 || w <= 0 || h <= 0) return ESP_ERR_INVALID_ARG;
    if ((x & 7) || (w & 7)) return ESP_ERR_INVALID_ARG;
    if (x + w > EPD_WIDTH || y + h > EPD_HEIGHT) return ESP_ERR_INVALID_ARG;

    ESP_LOGI(TAG, "开始%s刷新 (%d,%d %dx%d)",
             partial_window ? "局部" : "全屏", x, y, w, h);

    if (s_power_on) epd_power_off();
    epd_reset();

    int stride = EPD_WIDTH / 8;
    int wb = w / 8;
    TickType_t refresh_start = xTaskGetTickCount();

    if (!partial_window) {
        epd_panel_base_3c();
        epd_power_on();
        // 三色整屏：0x10 黑色平面，0x13 红色平面。
        epd_cmd(0x10);
        epd_data(black, EPD_BUFFER_SIZE);
        epd_cmd(0x13);
        epd_data(red, EPD_BUFFER_SIZE);
        epd_cmd(0x12);
    } else {
        epd_panel_base_bw();
        epd_power_on();
        epd_enter_bw_partial();
        epd_set_window(x, y, w, h);
        epd_send_rows_inv(0x10, s_shadow, x, y, wb, h);
        epd_send_rows_inv(0x13, black, x, y, wb, h);
        epd_cmd(0x12);
    }

    bool ok = epd_wait_busy(30000);
    uint32_t min_ms = partial_window ? EPD_PARTIAL_REFRESH_MIN_MS
                                     : EPD_FULL_REFRESH_MIN_MS;
    while ((xTaskGetTickCount() - refresh_start) < pdMS_TO_TICKS(min_ms)) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    if (partial_window) {
        epd_cmd(0x92);      // partial out
        for (int r = 0; r < h; r++) {
            memcpy(s_shadow + (y + r) * stride + x / 8,
                   black + (y + r) * stride + x / 8, wb);
        }
    } else {
        memcpy(s_shadow, black, EPD_BUFFER_SIZE);
    }

    epd_power_off();

    ESP_LOGI(TAG, "%s刷新完成%s (%d,%d %dx%d)，%lu ms",
             partial_window ? "局部" : "全屏",
             ok ? "" : "（BUSY 超时）", x, y, w, h,
             (unsigned long)((xTaskGetTickCount() - refresh_start) * portTICK_PERIOD_MS));
    return ok ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t epd_display_region(int x, int y, int w, int h,
                             const uint8_t *black, const uint8_t *red) {
    // 只允许顶部无红区域走黑白局刷；red 参数不参与。
    (void)red;
    if (y >= 64 || y + h > 72) return ESP_ERR_INVALID_ARG;
    return epd_refresh_region(x, y, w, h, black, red, true);
}

esp_err_t epd_display(const uint8_t *black, const uint8_t *red) {
    return epd_refresh_region(0, 0, EPD_WIDTH, EPD_HEIGHT, black, red, false);
}

void epd_sleep(void) {
    epd_power_off();
    epd_cmd(0x07);
    epd_data1(0xA5);
    ESP_LOGI(TAG, "墨水屏进入深睡眠");
}
