#include "gfx.h"

#include <string.h>

uint8_t g_black[EPD_BUFFER_SIZE];
uint8_t g_red[EPD_BUFFER_SIZE];

static inline int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

void gfx_clear(void) {
    memset(g_black, 0xFF, sizeof(g_black));
    memset(g_red, 0xFF, sizeof(g_red));
}

void gfx_pixel(int x, int y, gfx_color_t color) {
    if (x < 0 || x >= EPD_WIDTH || y < 0 || y >= EPD_HEIGHT) return;
    size_t i = (size_t)y * (EPD_WIDTH / 8) + (size_t)(x / 8);
    uint8_t mask = (uint8_t)(0x80 >> (x & 7));

    switch (color) {
    case GFX_WHITE:
        g_black[i] |= mask;
        g_red[i] |= mask;
        break;
    case GFX_BLACK:
        g_black[i] &= (uint8_t)~mask;
        g_red[i] |= mask;
        break;
    case GFX_RED:
        g_black[i] |= mask;
        g_red[i] &= (uint8_t)~mask;
        break;
    }
}

void gfx_fill_rect(int x, int y, int w, int h, gfx_color_t color) {
    int x0 = clampi(x, 0, EPD_WIDTH);
    int y0 = clampi(y, 0, EPD_HEIGHT);
    int x1 = clampi(x + w, 0, EPD_WIDTH);
    int y1 = clampi(y + h, 0, EPD_HEIGHT);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            gfx_pixel(xx, yy, color);
        }
    }
}

void gfx_hline(int x, int y, int w, gfx_color_t color) {
    for (int i = 0; i < w; i++) gfx_pixel(x + i, y, color);
}

void gfx_vline(int x, int y, int h, gfx_color_t color) {
    for (int i = 0; i < h; i++) gfx_pixel(x, y + i, color);
}

void gfx_draw_rect(int x, int y, int w, int h, gfx_color_t color) {
    if (w <= 0 || h <= 0) return;
    gfx_hline(x, y, w, color);
    gfx_hline(x, y + h - 1, w, color);
    gfx_vline(x, y, h, color);
    gfx_vline(x + w - 1, y, h, color);
}

static size_t utf8_len(uint8_t c) {
    if ((c & 0x80) == 0) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static const gfx_glyph_t *find_glyph(const char *text, const gfx_font_t *font) {
    for (size_t i = 0; i < font->glyph_count; i++) {
        const gfx_glyph_t *g = &font->glyphs[i];
        size_t n = strlen(g->utf8);
        if (n > 0 && strncmp(text, g->utf8, n) == 0) return g;
    }
    return NULL;
}

int gfx_text_width(const char *text, const gfx_font_t *font) {
    int w = 0;
    while (*text) {
        const gfx_glyph_t *g = find_glyph(text, font);
        if (g) {
            w += g->advance;
            text += strlen(g->utf8);
        } else {
            size_t n = utf8_len((uint8_t)*text);
            w += (n == 1) ? 6 : 12;
            text += n;
        }
    }
    return w;
}

void gfx_text(int x, int y_top, const char *text, const gfx_font_t *font, gfx_color_t color) {
    int pen = x;
    while (*text) {
        const gfx_glyph_t *g = find_glyph(text, font);
        if (!g) {
            size_t n = utf8_len((uint8_t)*text);
            pen += (n == 1) ? 6 : 12;
            text += n;
            continue;
        }

        if (g->bitmap) {
            int bpr = (g->width + 7) / 8;
            for (int row = 0; row < g->height; row++) {
                for (int col = 0; col < g->width; col++) {
                    uint8_t b = g->bitmap[row * bpr + col / 8];
                    if (b & (uint8_t)(0x80 >> (col & 7))) {
                        gfx_pixel(pen + g->x_offset + col,
                                  y_top + g->y_offset + row, color);
                    }
                }
            }
        }

        pen += g->advance;
        text += strlen(g->utf8);
    }
}

void gfx_text_centered(int x1, int x2, int y_top, const char *text,
                       const gfx_font_t *font, gfx_color_t color) {
    int w = gfx_text_width(text, font);
    int x = x1 + (x2 - x1 - w) / 2;
    if (x < x1) x = x1;
    gfx_text(x, y_top, text, font, color);
}
