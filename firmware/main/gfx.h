#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"

typedef enum {
    GFX_WHITE = 0,
    GFX_BLACK = 1,
    GFX_RED   = 2,
} gfx_color_t;

// 一个字形的 1bpp 点阵；bit=1 表示要画墨
typedef struct {
    const char *utf8;       // UTF-8 编码，1-4 字节
    uint8_t width;          // 点阵宽
    uint8_t height;         // 点阵高
    int8_t x_offset;        // 相对笔位置的左偏移
    int8_t y_offset;        // 相对行顶部的上偏移
    uint8_t advance;        // 画完后笔前进的像素
    const uint8_t *bitmap;  // 行优先，MSB 在前；空格为 NULL
} gfx_glyph_t;

typedef struct {
    uint8_t line_height;        // 行高
    const gfx_glyph_t *glyphs;
    size_t glyph_count;
} gfx_font_t;

// 400x300 单色平面，1=白，0=黑/红（与 UC8176 原生格式一致）
extern uint8_t g_black[EPD_BUFFER_SIZE];
extern uint8_t g_red[EPD_BUFFER_SIZE];

void gfx_clear(void);
void gfx_pixel(int x, int y, gfx_color_t color);
void gfx_fill_rect(int x, int y, int w, int h, gfx_color_t color);
void gfx_draw_rect(int x, int y, int w, int h, gfx_color_t color);
void gfx_hline(int x, int y, int w, gfx_color_t color);
void gfx_vline(int x, int y, int h, gfx_color_t color);

int gfx_text_width(const char *text, const gfx_font_t *font);
void gfx_text(int x, int y_top, const char *text, const gfx_font_t *font, gfx_color_t color);
void gfx_text_centered(int x1, int x2, int y_top, const char *text,
                       const gfx_font_t *font, gfx_color_t color);
