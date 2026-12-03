#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "config.h"

typedef enum {
    PICKUP_STATUS_PENDING = 0,
    PICKUP_STATUS_PICKED  = 1,
} pickup_status_t;

typedef enum {
    PICKUP_SOURCE_MANUAL = 0,
    PICKUP_SOURCE_PUSH   = 1,
} pickup_source_t;

typedef struct {
    uint32_t id;
    char code[CODE_MAX_LEN + 1];
    char station[STATION_MAX_LEN + 1];
    char phone[PHONE_MAX_LEN + 1];   // 只存后四位
    uint32_t created;                // Unix 时间；0=时间未同步
    uint8_t status;                  // pickup_status_t
    uint8_t source;                  // pickup_source_t
} pickup_code_t;

typedef struct {
    pickup_code_t items[MAX_CODES];
    int count;          // 含已取
    uint32_t next_id;
} pickup_snapshot_t;

esp_err_t pickup_store_init(void);

// 添加一条；code 必填，station/phone 可空。返回新 id。
esp_err_t pickup_store_add(const char *code, const char *station, const char *phone,
                           pickup_source_t source, uint32_t *out_id);

esp_err_t pickup_store_mark(uint32_t id, bool picked);
esp_err_t pickup_store_delete(uint32_t id);
esp_err_t pickup_store_clear_picked(void);

int pickup_store_pending_count(void);
void pickup_store_snapshot(pickup_snapshot_t *out);
