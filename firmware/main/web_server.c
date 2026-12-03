#include "web_server.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "code_store.h"
#include "config.h"

static const char *TAG = "web";
static TaskHandle_t s_display_task;
static httpd_handle_t s_server;

static void notify_display(void) {
    if (s_display_task) xTaskNotifyGive(s_display_task);
}

static esp_err_t send_json(httpd_req_t *req, const char *json) {
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_error_json(httpd_req_t *req, const char *status, const char *message) {
    char buf[192];
    snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", message);
    httpd_resp_set_status(req, status);
    return send_json(req, buf);
}

static bool form_get(const char *body, const char *key, char *out, size_t out_len) {
    if (!body || !key || !out || out_len == 0) return false;

    const size_t key_len = strlen(key);
    const char *p = body;

    while (*p) {
        const char *end = strchr(p, '&');
        if (!end) end = p + strlen(p);

        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq && (size_t)(eq - p) == key_len && strncmp(p, key, key_len) == 0) {
            size_t value_len = (size_t)(end - eq - 1);
            if (value_len >= out_len) value_len = out_len - 1;
            memcpy(out, eq + 1, value_len);
            out[value_len] = '\0';

            // URL decode: + -> space, %XX -> byte
            char *w = out;
            for (char *r = out; *r; r++) {
                if (*r == '+') {
                    *w++ = ' ';
                } else if (*r == '%' && isxdigit((unsigned char)r[1]) &&
                           isxdigit((unsigned char)r[2])) {
                    char hex[3] = {r[1], r[2], '\0'};
                    *w++ = (char)strtol(hex, NULL, 16);
                    r += 2;
                } else {
                    *w++ = *r;
                }
            }
            *w = '\0';
            return true;
        }

        if (*end == '\0') break;
        p = end + 1;
    }
    return false;
}

static esp_err_t read_body(httpd_req_t *req, char *buf, size_t cap) {
    if (!buf || cap == 0) return ESP_ERR_INVALID_ARG;
    if (req->content_len >= cap) return ESP_ERR_INVALID_SIZE;

    size_t total = 0;
    while (total < req->content_len) {
        int r = httpd_req_recv(req, buf + total, req->content_len - total);
        if (r <= 0) return ESP_FAIL;
        total += (size_t)r;
    }
    buf[total] = '\0';
    return ESP_OK;
}

static esp_err_t root_handler(httpd_req_t *req) {
    FILE *f = fopen("/spiffs/index.html", "r");
    if (!f) {
        ESP_LOGE(TAG, "打不开 /spiffs/index.html");
        return send_error_json(req, "500 Internal Server Error", "index.html missing");
    }

    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return send_error_json(req, "500 Internal Server Error", "seek failed");
    }
    long len = ftell(f);
    rewind(f);
    if (len <= 0) {
        fclose(f);
        return send_error_json(req, "500 Internal Server Error", "empty index.html");
    }

    char *buf = malloc((size_t)len + 1);
    if (!buf) {
        fclose(f);
        return send_error_json(req, "500 Internal Server Error", "out of memory");
    }

    size_t n = fread(buf, 1, (size_t)len, f);
    fclose(f);
    buf[n] = '\0';

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, buf, (ssize_t)n);
    free(buf);
    return err;
}

static esp_err_t favicon_handler(httpd_req_t *req) {
    return httpd_resp_send(req, "", 0);
}

static esp_err_t codes_handler(httpd_req_t *req) {
    pickup_snapshot_t snap;
    pickup_store_snapshot(&snap);

    int pending = 0;
    for (int i = 0; i < snap.count; i++) {
        if (snap.items[i].status == PICKUP_STATUS_PENDING) pending++;
    }

    const size_t cap = 8192;
    char *buf = malloc(cap);
    if (!buf) return send_error_json(req, "500 Internal Server Error", "out of memory");

    int off = snprintf(buf, cap,
                       "{\"ok\":true,\"pending\":%d,\"total\":%d,\"codes\":[",
                       pending, snap.count);
    for (int i = 0; i < snap.count && off < (int)cap; i++) {
        const pickup_code_t *it = &snap.items[i];
        off += snprintf(buf + off, cap - (size_t)off,
                        "%s{\"id\":%u,\"code\":\"%s\",\"station\":\"%s\","
                        "\"phone\":\"%s\",\"created\":%u,\"status\":%u,\"source\":%u}",
                        i ? "," : "", (unsigned)it->id, it->code, it->station,
                        it->phone, (unsigned)it->created,
                        (unsigned)it->status, (unsigned)it->source);
    }
    if (off < (int)cap) {
        snprintf(buf + off, cap - (size_t)off, "]}");
    } else {
        buf[cap - 1] = '\0';
    }

    esp_err_t err = send_json(req, buf);
    free(buf);
    return err;
}

static esp_err_t add_handler_common(httpd_req_t *req, pickup_source_t source, bool require_token) {
    char body[1024];
    esp_err_t err = read_body(req, body, sizeof(body));
    if (err != ESP_OK) {
        return send_error_json(req, "400 Bad Request", "body too large");
    }

    char token[64] = "";
    if (require_token) {
        if (!form_get(body, "token", token, sizeof(token)) || strcmp(token, PUSH_TOKEN) != 0) {
            return send_error_json(req, "401 Unauthorized", "bad token");
        }
    }

    char code[64] = "";
    char station[160] = "";
    char phone[32] = "";
    if (!form_get(body, "code", code, sizeof(code)) || code[0] == '\0') {
        return send_error_json(req, "400 Bad Request", "code required");
    }
    form_get(body, "station", station, sizeof(station));
    form_get(body, "phone", phone, sizeof(phone));

    uint32_t id = 0;
    err = pickup_store_add(code, station, phone, source, &id);
    if (err == ESP_ERR_INVALID_ARG) {
        return send_error_json(req, "400 Bad Request", "invalid code");
    }
    if (err == ESP_ERR_NO_MEM) {
        return send_error_json(req, "507 Insufficient Storage", "list full");
    }
    if (err != ESP_OK) {
        return send_error_json(req, "500 Internal Server Error", "save failed");
    }

    notify_display();

    char out[96];
    snprintf(out, sizeof(out), "{\"ok\":true,\"id\":%u}", (unsigned)id);
    return send_json(req, out);
}

static esp_err_t add_handler(httpd_req_t *req) {
    return add_handler_common(req, PICKUP_SOURCE_MANUAL, false);
}

static esp_err_t push_handler(httpd_req_t *req) {
    return add_handler_common(req, PICKUP_SOURCE_PUSH, true);
}

static esp_err_t pick_handler(httpd_req_t *req) {
    char body[256];
    if (read_body(req, body, sizeof(body)) != ESP_OK) {
        return send_error_json(req, "400 Bad Request", "bad body");
    }

    char id_text[24] = "";
    if (!form_get(body, "id", id_text, sizeof(id_text))) {
        return send_error_json(req, "400 Bad Request", "id required");
    }

    char picked_text[8] = "1";
    form_get(body, "picked", picked_text, sizeof(picked_text));
    bool picked = (picked_text[0] != '0');

    uint32_t id = (uint32_t)strtoul(id_text, NULL, 10);
    esp_err_t err = pickup_store_mark(id, picked);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_error_json(req, "404 Not Found", "id not found");
    }
    if (err != ESP_OK) {
        return send_error_json(req, "500 Internal Server Error", "save failed");
    }

    notify_display();
    return send_json(req, "{\"ok\":true}");
}

static esp_err_t delete_handler(httpd_req_t *req) {
    char body[256];
    if (read_body(req, body, sizeof(body)) != ESP_OK) {
        return send_error_json(req, "400 Bad Request", "bad body");
    }

    char id_text[24] = "";
    if (!form_get(body, "id", id_text, sizeof(id_text))) {
        return send_error_json(req, "400 Bad Request", "id required");
    }

    uint32_t id = (uint32_t)strtoul(id_text, NULL, 10);
    esp_err_t err = pickup_store_delete(id);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_error_json(req, "404 Not Found", "id not found");
    }
    if (err != ESP_OK) {
        return send_error_json(req, "500 Internal Server Error", "save failed");
    }

    notify_display();
    return send_json(req, "{\"ok\":true}");
}

static esp_err_t clear_picked_handler(httpd_req_t *req) {
    esp_err_t err = pickup_store_clear_picked();
    if (err != ESP_OK) {
        return send_error_json(req, "500 Internal Server Error", "save failed");
    }
    notify_display();
    return send_json(req, "{\"ok\":true}");
}

esp_err_t web_server_start(TaskHandle_t display_task) {
    s_display_task = display_task;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 10;
    config.stack_size = 8192;
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP 服务启动失败: %s", esp_err_to_name(err));
        return err;
    }

    httpd_uri_t uris[] = {
        {.uri = "/",              .method = HTTP_GET,  .handler = root_handler},
        {.uri = "/favicon.ico",   .method = HTTP_GET,  .handler = favicon_handler},
        {.uri = "/api/codes",     .method = HTTP_GET,  .handler = codes_handler},
        {.uri = "/api/add",       .method = HTTP_POST, .handler = add_handler},
        {.uri = "/api/push",      .method = HTTP_POST, .handler = push_handler},
        {.uri = "/api/pick",      .method = HTTP_POST, .handler = pick_handler},
        {.uri = "/api/delete",    .method = HTTP_POST, .handler = delete_handler},
        {.uri = "/api/clear_picked", .method = HTTP_POST, .handler = clear_picked_handler},
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        err = httpd_register_uri_handler(s_server, &uris[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "注册 URI 失败: %s", uris[i].uri);
            httpd_stop(s_server);
            s_server = NULL;
            return err;
        }
    }

    ESP_LOGI(TAG, "网页已启动: http://<ESP32-IP>/");
    return ESP_OK;
}
