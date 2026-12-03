#include "ui.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "epd_uc8176.h"
#include "fonts.h"
#include "gfx.h"
#include "esp_log.h"

static const char *UI_TAG = "ui";

// 400x300 版面：12px 外边距、细线分隔、三张大卡片
static const int LEFT = 12;
static const int RIGHT = 388;
static const int HEADER_BOTTOM = 36;
static const int SUBHEADER_BOTTOM = 64;
static const int CARD_TOP = 72;
static const int CARD_H = 68;
static const int CARD_GAP = 8;
static const int CARD_X = 12;
static const int CARD_W = 376;

// 上一次已经推到屏幕上的两个平面，用来找“真正变化”的最小矩形
static uint8_t s_prev_black[EPD_BUFFER_SIZE];
static uint8_t s_prev_red[EPD_BUFFER_SIZE];
static bool s_have_prev;
static int s_partial_count;

// 16x16 猫爪印；比大猫脸更克制，也不容易糊成一团
static const char *const PAW_16[] = {
    "................",
    "....##....##....",
    "....##....##....",
    "....##....##....",
    "................",
    "...##......##...",
    "..####....####..",
    "...##......##...",
    "................",
    "....########....",
    "...##########...",
    "...##########...",
    "....########....",
    "......####......",
    "................",
    "................",
};

static void draw_art(int x, int y, int scale, const char *const *art,
                     size_t rows, gfx_color_t color) {
    for (size_t r = 0; r < rows; r++) {
        const char *line = art[r];
        for (int c = 0; line[c]; c++) {
            if (line[c] == '#') {
                gfx_fill_rect(x + c * scale, y + (int)r * scale,
                              scale, scale, color);
            }
        }
    }
}

static void draw_paw(int x, int y, int scale, gfx_color_t color) {
    draw_art(x, y, scale, PAW_16, sizeof(PAW_16) / sizeof(PAW_16[0]), color);
}

static void draw_right(int right, int y, const char *text, const gfx_font_t *font,
                       gfx_color_t color) {
    int w = gfx_text_width(text, font);
    int x = right - w;
    if (x < LEFT) x = LEFT;
    gfx_text(x, y, text, font, color);
}

static void copy_fit(char *dst, size_t cap, const char *src,
                     const gfx_font_t *font, int max_width) {
    snprintf(dst, cap, "%s", src ? src : "");
    while (dst[0] && gfx_text_width(dst, font) > max_width) {
        size_t n = strlen(dst);
        while (n > 1 && ((unsigned char)dst[n - 1] & 0xC0) == 0x80) n--;
        if (n > 0) dst[n - 1] = '\0';
    }
}

static void format_created(uint32_t created, char *buf, size_t cap) {
    if (created < 1700000000) {
        snprintf(buf, cap, "刚刚");
        return;
    }

    time_t t = (time_t)created;
    struct tm tm_value;
    localtime_r(&t, &tm_value);
    strftime(buf, cap, "%m-%d %H:%M", &tm_value);
}

static void draw_header(const ui_state_t *st) {
    draw_paw(12, 10, 1, GFX_BLACK);
    gfx_text(36, 8, "取件码", &gfx_font16, GFX_BLACK);
    // 顶部状态只用黑色：Wi-Fi/NTP 更新时不触碰红色平面，才能走局部刷新
    draw_right(RIGHT, 8, st->date_text, &gfx_font16, GFX_BLACK);
    gfx_hline(LEFT, HEADER_BOTTOM, RIGHT - LEFT + 1, GFX_BLACK);
}

static void draw_subheader(const ui_state_t *st) {
    char left[32];
    snprintf(left, sizeof(left), "%d 件待取", st->pending_total);
    gfx_text(LEFT, 42, left, &gfx_font16, GFX_BLACK);

    if (st->wifi_connected) {
        const char *addr = (st->mdns_ready && st->host[0]) ? st->host : st->ip;
        draw_right(RIGHT, 42, addr, &gfx_font16, GFX_BLACK);
    } else {
        draw_right(RIGHT, 42, "Wi-Fi 未连接", &gfx_font16, GFX_BLACK);
    }

    gfx_hline(LEFT, SUBHEADER_BOTTOM, RIGHT - LEFT + 1, GFX_BLACK);
}

static void draw_empty(const ui_state_t *st) {
    // 空状态只留一个放大的猫爪和两句操作提示，避免大块黑形
    draw_paw(184, 82, 2, GFX_BLACK);
    gfx_text_centered(LEFT, RIGHT, 130, "喵 暂无取件码", &gfx_font16, GFX_BLACK);

    if (st->wifi_connected) {
        const char *addr = (st->mdns_ready && st->host[0]) ? st->host : st->ip;
        char line[64];
        snprintf(line, sizeof(line), "打开 http://%s/ 添加", addr);
        gfx_text_centered(LEFT, RIGHT, 162, line, &gfx_font16, GFX_BLACK);
    } else {
        gfx_text_centered(LEFT, RIGHT, 162, "请先连接 Wi-Fi", &gfx_font16, GFX_BLACK);
    }

    gfx_text_centered(LEFT, RIGHT, 194, "等待推送", &gfx_font16, GFX_BLACK);
}

static void draw_latest_badge(int y) {
    // 红底白字，比单独一行红字更像一个明确的“最新”标记
    const int bx = 344;
    const int bw = 44;
    const int bh = 24;
    gfx_fill_rect(bx, y, bw, bh, GFX_RED);
    int tw = gfx_text_width("最新", &gfx_font16);
    gfx_text(bx + (bw - tw) / 2, y, "最新", &gfx_font16, GFX_WHITE);
}

static void draw_card(int index, const ui_code_t *it) {
    int y = CARD_TOP + index * (CARD_H + CARD_GAP);
    bool latest = (index == 0);

    // 左侧只留一根细标：最新一条用红色粗标，其余用 1px 黑线
    if (latest) {
        gfx_fill_rect(CARD_X, y + 8, 4, 52, GFX_RED);
    } else {
        gfx_vline(CARD_X, y + 8, 52, GFX_BLACK);
    }

    const gfx_font_t *code_font = &gfx_font32;
    if (gfx_text_width(it->code, code_font) > 250) {
        code_font = &gfx_font16;
    }

    char code[CODE_MAX_LEN + 1];
    copy_fit(code, sizeof(code), it->code, code_font, 250);
    gfx_text(24, y + 2, code, code_font, GFX_BLACK);

    char station[STATION_MAX_LEN + 1];
    copy_fit(station, sizeof(station), it->station[0] ? it->station : "未填写驿站",
             &gfx_font16, 225);
    gfx_text(24, y + 45, station, &gfx_font16, GFX_BLACK);

    if (latest) {
        draw_latest_badge(y + 6);
    } else {
        const char *source = (it->source == PICKUP_SOURCE_PUSH) ? "推送" : "手动";
        draw_right(RIGHT, y + 4, source, &gfx_font16, GFX_BLACK);
    }

    char tail[32];
    if (it->phone[0]) {
        snprintf(tail, sizeof(tail), "尾号%s", it->phone);
    } else {
        format_created(it->created, tail, sizeof(tail));
    }
    draw_right(RIGHT, y + 45, tail, &gfx_font16, GFX_BLACK);

    gfx_hline(CARD_X, y + CARD_H - 1, CARD_W, GFX_BLACK);
}

static void refresh_display(void) {
    int x0 = EPD_WIDTH;
    int y0 = EPD_HEIGHT;
    int x1 = -1;
    int y1 = -1;
    bool black_changed = false;
    bool red_changed = false;
    int stride = EPD_WIDTH / 8;

    if (s_have_prev) {
        for (int y = 0; y < EPD_HEIGHT; y++) {
            for (int bx = 0; bx < stride; bx++) {
                int off = y * stride + bx;
                if (g_black[off] != s_prev_black[off]) {
                    black_changed = true;
                    if (bx * 8 < x0) x0 = bx * 8;
                    if (bx * 8 + 7 > x1) x1 = bx * 8 + 7;
                    if (y < y0) y0 = y;
                    if (y > y1) y1 = y;
                }
                if (g_red[off] != s_prev_red[off]) {
                    red_changed = true;
                }
            }
        }
    }

    if (!s_have_prev || (!black_changed && !red_changed)) {
        if (!s_have_prev) {
            epd_display(g_black, g_red);
            s_partial_count = 0;
        }
    } else if (red_changed || !EPD_PARTIAL_WINDOW_ENABLE ||
               s_partial_count >= 2 || !black_changed ||
               y1 >= SUBHEADER_BOTTOM) {
        // 只有顶部状态区允许黑白局刷；卡片区和红色变化都走三色整屏
        epd_display(g_black, g_red);
        s_partial_count = 0;
    } else {
        int rx = x0 & ~7;
        int ry = y0 & ~7;
        int rx2 = ((x1 + 1 + 7) / 8) * 8;
        int ry2 = ((y1 + 1 + 7) / 8) * 8;
        if (rx2 > EPD_WIDTH) rx2 = EPD_WIDTH;
        if (ry2 > EPD_HEIGHT) ry2 = EPD_HEIGHT;

        int rw = rx2 - rx;
        int rh = ry2 - ry;
        // 改动面积太大时，局刷并不划算，直接整屏
        if (rw > 0 && rh > 0 &&
            rw * rh <= EPD_WIDTH * EPD_HEIGHT * 3 / 4) {
            esp_err_t err = epd_display_region(rx, ry, rw, rh, g_black, g_red);
            if (err == ESP_OK) {
                s_partial_count++;
            } else {
                epd_display(g_black, g_red);
                s_partial_count = 0;
            }
        } else {
            epd_display(g_black, g_red);
            s_partial_count = 0;
        }
    }

    memcpy(s_prev_black, g_black, EPD_BUFFER_SIZE);
    memcpy(s_prev_red, g_red, EPD_BUFFER_SIZE);
    s_have_prev = true;
}

void ui_init(void) {
    gfx_clear();
    memset(s_prev_black, 0xFF, sizeof(s_prev_black));
    memset(s_prev_red, 0xFF, sizeof(s_prev_red));
    s_have_prev = false;
    s_partial_count = 0;
}

void ui_render(const ui_state_t *st) {
    if (!st) return;

    ESP_LOGI(UI_TAG, "开始绘制");
    gfx_clear();
    draw_header(st);
    draw_subheader(st);

    if (st->count <= 0) {
        draw_empty(st);
    } else {
        int n = st->count > DISPLAY_CODES ? DISPLAY_CODES : st->count;
        for (int i = 0; i < n; i++) {
            draw_card(i, &st->codes[i]);
        }
    }

    ESP_LOGI(UI_TAG, "绘制完成，准备刷新");
    refresh_display();
    ESP_LOGI(UI_TAG, "刷新返回");
}
