#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_spiffs.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs_flash.h"

#include "code_store.h"
#include "config.h"
#include "epd_uc8176.h"
#include "ui.h"
#include "web_server.h"

static const char *TAG = "pickup";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static EventGroupHandle_t s_wifi_events;
static int s_retry_num;
static bool s_wifi_enabled;
static volatile bool s_wifi_connected;
static volatile bool s_time_valid;
static volatile bool s_mdns_ready;
static char s_ip[16] = "0.0.0.0";
static TaskHandle_t s_display_task;

static void notify_display(void) {
    if (s_display_task) xTaskNotifyGive(s_display_task);
}

// ---------- Wi-Fi ----------
static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_wifi_connected = false;
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);
        notify_display();

        if (s_retry_num < 10) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "Wi-Fi 断开，第 %d 次重试", s_retry_num);
        } else {
            xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
            ESP_LOGW(TAG, "Wi-Fi 连接失败，等待后台重试");
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        s_wifi_connected = true;
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "Wi-Fi OK，IP: %s", s_ip);
        notify_display();
    }
}

static bool wifi_init_sta(void) {
    if (strlen(WIFI_SSID) == 0 || strcmp(WIFI_SSID, "YOUR_WIFI_SSID") == 0) {
        ESP_LOGW(TAG, "未配置 Wi-Fi，只显示离线界面");
        return false;
    }

    s_wifi_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               &wifi_event_handler, NULL));

    wifi_config_t wifi_config = {0};
    snprintf((char *)wifi_config.sta.ssid, sizeof(wifi_config.sta.ssid), "%s", WIFI_SSID);
    snprintf((char *)wifi_config.sta.password, sizeof(wifi_config.sta.password), "%s", WIFI_PASSWORD);
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);

    EventBits_t bits = xEventGroupWaitBits(s_wifi_events,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, pdMS_TO_TICKS(20000));
    if (bits & WIFI_CONNECTED_BIT) return true;

    ESP_LOGW(TAG, "Wi-Fi 暂未连上，稍后自动重试");
    return true;
}

// ---------- SNTP ----------
static void sntp_start(void) {
    if (!s_wifi_connected) return;

    static bool sntp_inited;
    if (!sntp_inited) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
            2, ESP_SNTP_SERVER_LIST(NTP_SERVER1, NTP_SERVER2));
        esp_err_t err = esp_netif_sntp_init(&config);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "SNTP 初始化失败: %s", esp_err_to_name(err));
            return;
        }
        sntp_inited = true;
    } else {
        esp_netif_sntp_start();
    }

    esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000));
    if (err == ESP_OK) {
        time_t now = time(NULL);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        s_time_valid = true;
        ESP_LOGI(TAG, "NTP OK: %04d-%02d-%02d %02d:%02d:%02d",
                 tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
        notify_display();
    } else {
        ESP_LOGW(TAG, "NTP 同步失败: %s", esp_err_to_name(err));
    }
}

// ---------- mDNS ----------
static void mdns_start(void) {
    if (!s_wifi_enabled) return;

    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mDNS 初始化失败: %s", esp_err_to_name(err));
        return;
    }

    err = mdns_hostname_set(MDNS_HOSTNAME);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mDNS 主机名设置失败: %s", esp_err_to_name(err));
        return;
    }
    mdns_instance_name_set("ESP32 取件码屏");
    s_mdns_ready = true;

    mdns_txt_item_t txt[] = {
        {"board", "esp32"},
        {"app", "pickup-code"},
    };
    err = mdns_service_add("ESP32 Pickup", "_http", "_tcp", 80, txt, 2);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mDNS HTTP 服务注册失败: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "mDNS OK: http://%s.local/", MDNS_HOSTNAME);
}

// ---------- 屏幕状态 ----------
static void build_ui_state(ui_state_t *st) {
    memset(st, 0, sizeof(*st));
    st->wifi_connected = s_wifi_connected;
    st->time_valid = s_time_valid;
    st->mdns_ready = s_mdns_ready;
    snprintf(st->ip, sizeof(st->ip), "%s", s_ip);
    snprintf(st->host, sizeof(st->host), "%s.local", MDNS_HOSTNAME);

    if (s_time_valid) {
        static const char *const WEEKDAY_CN[] = {"日", "一", "二", "三", "四", "五", "六"};
        time_t now = time(NULL);
        struct tm tm_now;
        localtime_r(&now, &tm_now);

        char month_day[8];
        strftime(month_day, sizeof(month_day), "%m-%d", &tm_now);
        snprintf(st->date_text, sizeof(st->date_text), "%s 周%s",
                 month_day, WEEKDAY_CN[tm_now.tm_wday]);
    } else {
        snprintf(st->date_text, sizeof(st->date_text), "日期未同步");
    }

    pickup_snapshot_t snap;
    pickup_store_snapshot(&snap);

    int pending = 0;
    for (int i = 0; i < snap.count; i++) {
        if (snap.items[i].status == PICKUP_STATUS_PENDING) pending++;
    }
    st->pending_total = pending;

    bool used[MAX_CODES] = {0};
    for (int k = 0; k < DISPLAY_CODES; k++) {
        int best = -1;
        uint32_t best_created = 0;
        uint32_t best_id = 0;

        for (int i = 0; i < snap.count; i++) {
            if (used[i] || snap.items[i].status != PICKUP_STATUS_PENDING) continue;
            const pickup_code_t *it = &snap.items[i];
            if (best < 0 || it->created > best_created ||
                (it->created == best_created && it->id > best_id)) {
                best = i;
                best_created = it->created;
                best_id = it->id;
            }
        }
        if (best < 0) break;

        used[best] = true;
        const pickup_code_t *it = &snap.items[best];
        ui_code_t *out = &st->codes[st->count++];
        snprintf(out->code, sizeof(out->code), "%s", it->code);
        snprintf(out->station, sizeof(out->station), "%s", it->station);
        snprintf(out->phone, sizeof(out->phone), "%s", it->phone);
        out->created = it->created;
        out->source = it->source;
    }
}

static void display_task(void *arg) {
    (void)arg;

    ESP_LOGI(TAG, "显示任务启动");
    static ui_state_t st;
    build_ui_state(&st);
    // 整刷方案下先等 Wi-Fi/NTP，最多 8 秒，避免开机先刷“未连接”再刷一次。
    for (int i = 0; i < 80; i++) {
        if (st.wifi_connected && st.time_valid) break;
        vTaskDelay(pdMS_TO_TICKS(100));
        build_ui_state(&st);
    }
    ESP_LOGI(TAG, "UI 状态: count=%d pending=%d wifi=%d time=%d",
             st.count, st.pending_total, st.wifi_connected, st.time_valid);
    ui_render(&st);
    ESP_LOGI(TAG, "首次 UI 渲染返回");

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(800));
        while (ulTaskNotifyTake(pdTRUE, 0) > 0) {
            // 合并短时间内的多次修改，只刷一次屏
        }
        build_ui_state(&st);
        ESP_LOGI(TAG, "刷新 UI: count=%d pending=%d wifi=%d time=%d ip=%s",
                 st.count, st.pending_total, st.wifi_connected, st.time_valid, st.ip);
        ui_render(&st);
    }
}

// ---------- 入口 ----------
void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(pickup_store_init());

    setenv("TZ", TZ_STRING, 1);
    tzset();

    ESP_LOGI(TAG, "ESP32 取件码屏启动（ESP-IDF）");
    ESP_LOGI(TAG, "芯片: %s, 屏幕: UC8176 %dx%d", CONFIG_IDF_TARGET,
             EPD_WIDTH, EPD_HEIGHT);

    ESP_ERROR_CHECK(epd_init());
    ui_init();
    BaseType_t task_ok = xTaskCreate(display_task, "display", 12288, NULL, 5, &s_display_task);
    if (task_ok != pdPASS) {
        ESP_LOGE(TAG, "显示任务创建失败");
    } else {
        ESP_LOGI(TAG, "显示任务已创建");
    }

    esp_vfs_spiffs_conf_t spiffs_conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 5,
        .format_if_mount_failed = true,
    };
    esp_err_t spiffs_err = esp_vfs_spiffs_register(&spiffs_conf);
    if (spiffs_err != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS 挂载失败: %s", esp_err_to_name(spiffs_err));
    }

    s_wifi_enabled = wifi_init_sta();
    web_server_start(s_display_task);
    mdns_start();

    if (s_wifi_enabled) {
        sntp_start();
    }

    TickType_t last_retry = xTaskGetTickCount();
    TickType_t last_ntp = last_retry;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        TickType_t now = xTaskGetTickCount();

        if (s_wifi_enabled && !s_wifi_connected &&
            (now - last_retry) >= pdMS_TO_TICKS(WIFI_RETRY_MS)) {
            last_retry = now;
            s_retry_num = 0;
            esp_wifi_connect();
        }

        if (s_wifi_enabled && s_wifi_connected &&
            (now - last_ntp) >= pdMS_TO_TICKS(NTP_RESYNC_MS)) {
            last_ntp = xTaskGetTickCount();
            sntp_start();
        }
    }
}
