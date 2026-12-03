#pragma once

#include <stdint.h>

// ============================================================
//  Wi-Fi / NTP
// ============================================================

#if defined(__has_include)
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#endif

#ifndef WIFI_SSID
#define WIFI_SSID       "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"
#endif

#define NTP_SERVER1     "ntp.aliyun.com"
#define NTP_SERVER2     "cn.pool.ntp.org"
#define NTP_RESYNC_MS   (6 * 60 * 60 * 1000)
#define WIFI_RETRY_MS   (60 * 1000)
#define TZ_STRING       "CST-8"

// mDNS 主机名：浏览器访问 http://pickup.local/
#define MDNS_HOSTNAME   "pickup"

// ============================================================
//  业务配置
// ============================================================

// 推送接口 token；网页手动录入不需要 token，但 /api/push 必须带这个值
#define PUSH_TOKEN      "pickup123"

#define MAX_CODES       16
// 屏幕一次显示 3 条：32px 取件码 + 16px 驿站/尾号，400x300 只能舒服放下 3 条
#define DISPLAY_CODES   3

#define CODE_MAX_LEN    23
#define STATION_MAX_LEN 47
#define PHONE_MAX_LEN   7

// 三色整屏 OTP 波形约 16.6s。
// BUSY 正常时会提前释放，这里只作为 BUSY 异常时的兜底。
#define EPD_FULL_REFRESH_MIN_MS    16500
#define EPD_PARTIAL_REFRESH_MIN_MS 800

// 当前这块三色 UC8176 不支持真正的窗口局刷。
// 关闭后所有变化都走三色整刷，保证红色和画面正确。
#define EPD_PARTIAL_WINDOW_ENABLE 0

// ============================================================
//  墨水屏引脚（ESP32-WROOM）
//  SCK=18  SDA/DIN=23  CS=5  DC=17  RST=16  BUSY=19  PWR=不接
// ============================================================

#define EPD_SCK_PIN       18
#define EPD_MOSI_PIN      23
#define EPD_CS_PIN        5
#define EPD_DC_PIN        17
#define EPD_RST_PIN       16
#define EPD_BUSY_PIN      19

#define EPD_WIDTH         400
#define EPD_HEIGHT        300
#define EPD_BUFFER_SIZE   ((EPD_WIDTH / 8) * EPD_HEIGHT)
