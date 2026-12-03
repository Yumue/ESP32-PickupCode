#include "code_store.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "store";

#define STORE_MAGIC   0x50434F44u   // "PCOD"
#define STORE_VERSION 1

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    uint32_t next_id;
    pickup_code_t items[MAX_CODES];
} store_blob_t;

static store_blob_t s_db;
static nvs_handle_t s_nvs;
static SemaphoreHandle_t s_mutex;

static size_t utf8_char_len(const unsigned char *p) {
    if ((*p & 0x80) == 0) return 1;
    if ((*p & 0xE0) == 0xC0) return 2;
    if ((*p & 0xF0) == 0xE0) return 3;
    if ((*p & 0xF8) == 0xF0) return 4;
    return 1;
}

static void trim_spaces(char *s) {
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);

    size_t n = strlen(s);
    while (n > 0) {
        char c = s[n - 1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        s[--n] = '\0';
    }
}

static bool normalize_code(const char *src, char *dst, size_t cap) {
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') continue;
        if (!(isalnum(*p) || *p == '-' || *p == '_' || *p == '/' || *p == '.')) {
            return false;
        }
        if (o + 1 >= cap) return false;
        dst[o++] = (char)*p;
    }
    dst[o] = '\0';
    return o > 0;
}

static void normalize_text(const char *src, char *dst, size_t cap) {
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p && o + 1 < cap) {
        if (*p < 0x20 || *p == '"' || *p == '\\') {
            p++;
            continue;
        }
        size_t n = utf8_char_len(p);
        if (o + n >= cap) break;
        memcpy(dst + o, p, n);
        p += n;
        o += n;
    }
    dst[o] = '\0';
    trim_spaces(dst);
}

static void normalize_phone(const char *src, char *dst, size_t cap) {
    char digits[32];
    size_t n = 0;
    for (const char *p = src; *p && n + 1 < sizeof(digits); p++) {
        if (isdigit((unsigned char)*p)) digits[n++] = *p;
    }
    digits[n] = '\0';

    if (n > 4) {
        memmove(digits, digits + n - 4, 4);
        digits[4] = '\0';
    }

    size_t copy_len = strlen(digits);
    if (copy_len >= cap) copy_len = cap - 1;
    memcpy(dst, digits, copy_len);
    dst[copy_len] = '\0';
}

static uint32_t now_epoch(void) {
    time_t now = time(NULL);
    return (now > 1700000000) ? (uint32_t)now : 0;
}

static esp_err_t save_locked(void) {
    s_db.magic = STORE_MAGIC;
    s_db.version = STORE_VERSION;
    s_db.count = (uint16_t)(s_db.count > MAX_CODES ? MAX_CODES : s_db.count);

    esp_err_t err = nvs_set_blob(s_nvs, "db", &s_db, sizeof(s_db));
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "保存失败: %s", esp_err_to_name(err));
    }
    return err;
}

static void remove_at_locked(int index) {
    if (index < 0 || index >= s_db.count) return;
    for (int i = index; i + 1 < s_db.count; i++) {
        s_db.items[i] = s_db.items[i + 1];
    }
    if (s_db.count > 0) s_db.count--;
}

esp_err_t pickup_store_init(void) {
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) return ESP_ERR_NO_MEM;

    esp_err_t err = nvs_open("pickup", NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "打开 NVS 失败: %s", esp_err_to_name(err));
        return err;
    }

    memset(&s_db, 0, sizeof(s_db));
    size_t len = sizeof(s_db);
    err = nvs_get_blob(s_nvs, "db", &s_db, &len);

    bool ok = (err == ESP_OK && len == sizeof(s_db) &&
               s_db.magic == STORE_MAGIC && s_db.version == STORE_VERSION &&
               s_db.count <= MAX_CODES);
    if (!ok) {
        memset(&s_db, 0, sizeof(s_db));
        s_db.magic = STORE_MAGIC;
        s_db.version = STORE_VERSION;
        s_db.next_id = 1;
        ESP_LOGI(TAG, "初始化空取件码库");
    } else if (s_db.next_id == 0) {
        s_db.next_id = 1;
    }

    ESP_LOGI(TAG, "取件码库就绪，共 %u 条", (unsigned)s_db.count);
    return ESP_OK;
}

esp_err_t pickup_store_add(const char *code, const char *station, const char *phone,
                           pickup_source_t source, uint32_t *out_id) {
    if (!code || !s_mutex) return ESP_ERR_INVALID_ARG;

    char ncode[CODE_MAX_LEN + 1];
    char nstation[STATION_MAX_LEN + 1];
    char nphone[PHONE_MAX_LEN + 1];

    if (!normalize_code(code, ncode, sizeof(ncode))) {
        return ESP_ERR_INVALID_ARG;
    }
    normalize_text(station ? station : "", nstation, sizeof(nstation));
    normalize_phone(phone ? phone : "", nphone, sizeof(nphone));

    xSemaphoreTake(s_mutex, portMAX_DELAY);

    // 同一条码 + 同一个驿站，未取时视为重复提交，只更新时间
    for (int i = 0; i < s_db.count; i++) {
        pickup_code_t *it = &s_db.items[i];
        if (it->status == PICKUP_STATUS_PENDING &&
            strcasecmp(it->code, ncode) == 0 &&
            strcmp(it->station, nstation) == 0) {
            it->created = now_epoch();
            if (nphone[0]) snprintf(it->phone, sizeof(it->phone), "%s", nphone);
            it->source = (uint8_t)source;
            esp_err_t err = save_locked();
            if (out_id) *out_id = it->id;
            xSemaphoreGive(s_mutex);
            return err;
        }
    }

    if (s_db.count >= MAX_CODES) {
        int oldest_picked = -1;
        uint32_t oldest_key = UINT32_MAX;
        for (int i = 0; i < s_db.count; i++) {
            if (s_db.items[i].status != PICKUP_STATUS_PICKED) continue;
            uint32_t key = s_db.items[i].created ? s_db.items[i].created : s_db.items[i].id;
            if (oldest_picked < 0 || key < oldest_key) {
                oldest_picked = i;
                oldest_key = key;
            }
        }
        if (oldest_picked < 0) {
            xSemaphoreGive(s_mutex);
            return ESP_ERR_NO_MEM;
        }
        remove_at_locked(oldest_picked);
    }

    pickup_code_t *it = &s_db.items[s_db.count];
    memset(it, 0, sizeof(*it));
    it->id = s_db.next_id++;
    if (s_db.next_id == 0) s_db.next_id = 1;
    snprintf(it->code, sizeof(it->code), "%s", ncode);
    snprintf(it->station, sizeof(it->station), "%s", nstation);
    snprintf(it->phone, sizeof(it->phone), "%s", nphone);
    it->created = now_epoch();
    it->status = PICKUP_STATUS_PENDING;
    it->source = (uint8_t)source;
    s_db.count++;

    esp_err_t err = save_locked();
    if (out_id) *out_id = it->id;
    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "新增取件码 id=%u code=%s station=%s",
             (unsigned)(out_id ? *out_id : 0), ncode, nstation);
    return err;
}

esp_err_t pickup_store_mark(uint32_t id, bool picked) {
    if (!s_mutex) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    for (int i = 0; i < s_db.count; i++) {
        if (s_db.items[i].id == id) {
            s_db.items[i].status = picked ? PICKUP_STATUS_PICKED : PICKUP_STATUS_PENDING;
            esp_err_t err = save_locked();
            xSemaphoreGive(s_mutex);
            return err;
        }
    }
    xSemaphoreGive(s_mutex);
    return ESP_ERR_NOT_FOUND;
}

esp_err_t pickup_store_delete(uint32_t id) {
    if (!s_mutex) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    for (int i = 0; i < s_db.count; i++) {
        if (s_db.items[i].id == id) {
            remove_at_locked(i);
            esp_err_t err = save_locked();
            xSemaphoreGive(s_mutex);
            return err;
        }
    }
    xSemaphoreGive(s_mutex);
    return ESP_ERR_NOT_FOUND;
}

esp_err_t pickup_store_clear_picked(void) {
    if (!s_mutex) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    int dst = 0;
    for (int i = 0; i < s_db.count; i++) {
        if (s_db.items[i].status != PICKUP_STATUS_PICKED) {
            if (dst != i) s_db.items[dst] = s_db.items[i];
            dst++;
        }
    }
    bool changed = (dst != s_db.count);
    s_db.count = (uint16_t)dst;
    esp_err_t err = changed ? save_locked() : ESP_OK;
    xSemaphoreGive(s_mutex);
    return err;
}

int pickup_store_pending_count(void) {
    if (!s_mutex) return 0;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < s_db.count; i++) {
        if (s_db.items[i].status == PICKUP_STATUS_PENDING) n++;
    }
    xSemaphoreGive(s_mutex);
    return n;
}

void pickup_store_snapshot(pickup_snapshot_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_mutex) return;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    out->count = s_db.count;
    out->next_id = s_db.next_id;
    if (out->count > MAX_CODES) out->count = MAX_CODES;
    memcpy(out->items, s_db.items, sizeof(pickup_code_t) * (size_t)out->count);
    xSemaphoreGive(s_mutex);
}
