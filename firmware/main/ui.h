#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "code_store.h"

typedef struct {
    char code[CODE_MAX_LEN + 1];
    char station[STATION_MAX_LEN + 1];
    char phone[PHONE_MAX_LEN + 1];
    uint32_t created;
    uint8_t source;
} ui_code_t;

typedef struct {
    ui_code_t codes[DISPLAY_CODES];
    int count;
    int pending_total;
    bool wifi_connected;
    bool time_valid;
    bool mdns_ready;
    char ip[16];
    char host[32];
    char date_text[20];
} ui_state_t;

void ui_init(void);
void ui_render(const ui_state_t *st);
