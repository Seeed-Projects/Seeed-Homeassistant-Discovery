#include "c5_ha_idf.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "mdns.h"
#include "nvs.h"
#include "nvs_flash.h"

#define TAG "c5_ha_idf"

#define C5_HTTP_PORT        80
#define C5_WS_PORT          81
#define C5_MAX_ENTITIES     64
#define C5_MAX_WS_CLIENTS   4
#define C5_WIFI_BIT_GOT_IP  BIT0
#define C5_WIFI_BIT_FAILED  BIT1

typedef enum {
    ENT_SENSOR_NUM = 0,
    ENT_SENSOR_TEXT = 1,
    ENT_SWITCH = 2,
} c5_ent_kind_t;

typedef struct {
    c5_ent_kind_t kind;
    char id[40];
    char name[48];
    char device_class[24];
    char unit[16];
    char icon[32];
    int precision;
    bool has_val;
    float num_val;
    char text_val[96];
    bool sw_val;
    char attrs_json[192];
    c5_ha_switch_cb_t sw_cb;
    void *sw_ctx;
} c5_entity_t;

static c5_ha_config_t s_cfg;
static char s_role_slug[32];
static char s_friendly_name[64];
static char s_model[32];
static char s_version[16];
static char s_device_id[16];
static char s_mac_str[18];
static char s_ip_str[16] = "0.0.0.0";
static char s_ap_ssid[32];

static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static EventGroupHandle_t s_wifi_ev = NULL;
static SemaphoreHandle_t s_mtx = NULL;
static httpd_handle_t s_http = NULL;
static httpd_handle_t s_ws = NULL;

static c5_entity_t s_entities[C5_MAX_ENTITIES];
static int s_entity_count = 0;
static int s_ws_fds[C5_MAX_WS_CLIENTS] = {-1, -1, -1, -1};
static uint32_t s_disconnects = 0;
static int s_req_seq = 1;
static volatile bool s_wifi_connected = false;
static volatile bool s_ap_active = false;
static volatile int s_led_override = -1;

static int s_idx_band = -1;
static int s_idx_chan = -1;
static int s_idx_rssi = -1;
static int s_idx_disc = -1;
static int s_idx_uptime = -1;

static void ws_track_fd(int fd)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < C5_MAX_WS_CLIENTS; ++i) {
        if (s_ws_fds[i] == fd) {
            xSemaphoreGive(s_mtx);
            return;
        }
    }
    for (int i = 0; i < C5_MAX_WS_CLIENTS; ++i) {
        if (s_ws_fds[i] < 0) {
            s_ws_fds[i] = fd;
            break;
        }
    }
    xSemaphoreGive(s_mtx);
}

bool c5_ha_is_ws_connected(void)
{
    if (!s_ws) {
        return false;
    }
    bool any = false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < C5_MAX_WS_CLIENTS; ++i) {
        if (s_ws_fds[i] >= 0) {
            if (httpd_ws_get_fd_info(s_ws, s_ws_fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
                any = true;
            } else {
                s_ws_fds[i] = -1;
            }
        }
    }
    xSemaphoreGive(s_mtx);
    return any;
}

static void ws_broadcast_text(const char *json_str)
{
    if (!s_ws || !json_str) {
        return;
    }
    int fds[C5_MAX_WS_CLIENTS];
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    memcpy(fds, s_ws_fds, sizeof(fds));
    xSemaphoreGive(s_mtx);

    httpd_ws_frame_t pkt = {
        .final = true,
        .fragmented = false,
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)json_str,
        .len = strlen(json_str),
    };
    for (int i = 0; i < C5_MAX_WS_CLIENTS; ++i) {
        if (fds[i] < 0) {
            continue;
        }
        if (httpd_ws_get_fd_info(s_ws, fds[i]) != HTTPD_WS_CLIENT_WEBSOCKET ||
            httpd_ws_send_data(s_ws, fds[i], &pkt) != ESP_OK) {
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            if (s_ws_fds[i] == fds[i]) {
                s_ws_fds[i] = -1;
            }
            xSemaphoreGive(s_mtx);
        }
    }
}

static char *build_discovery_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "discovery");
    cJSON *arr = cJSON_AddArrayToObject(root, "entities");

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_entity_count; ++i) {
        const c5_entity_t *e = &s_entities[i];
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "id", e->id);
        cJSON_AddStringToObject(obj, "name", e->name);
        if (e->kind == ENT_SWITCH) {
            cJSON_AddStringToObject(obj, "type", "switch");
            cJSON_AddBoolToObject(obj, "state", e->sw_val);
        } else {
            cJSON_AddStringToObject(obj, "type", "sensor");
            if (e->device_class[0]) {
                cJSON_AddStringToObject(obj, "device_class", e->device_class);
            }
            if (e->unit[0]) {
                cJSON_AddStringToObject(obj, "unit_of_measurement", e->unit);
            }
            if (e->kind == ENT_SENSOR_TEXT) {
                cJSON_AddStringToObject(obj, "state_class", "");
                if (e->has_val) {
                    cJSON_AddStringToObject(obj, "state", e->text_val);
                }
            } else {
                cJSON_AddStringToObject(obj, "state_class", "measurement");
                cJSON_AddNumberToObject(obj, "precision", e->precision);
                if (e->has_val) {
                    double scale = pow(10.0, e->precision);
                    cJSON_AddNumberToObject(obj, "state", round((double)e->num_val * scale) / scale);
                }
            }
            if (e->attrs_json[0]) {
                cJSON *attrs = cJSON_Parse(e->attrs_json);
                if (attrs) {
                    cJSON_AddItemToObject(obj, "attributes", attrs);
                }
            }
        }
        if (e->icon[0]) {
            cJSON_AddStringToObject(obj, "icon", e->icon);
        }
        cJSON_AddItemToArray(arr, obj);
    }
    xSemaphoreGive(s_mtx);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static void broadcast_entity_state(int idx)
{
    if (!s_ws || idx < 0) {
        return;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "state");

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (idx >= s_entity_count) {
        xSemaphoreGive(s_mtx);
        cJSON_Delete(root);
        return;
    }
    const c5_entity_t *e = &s_entities[idx];
    cJSON_AddStringToObject(root, "entity_id", e->id);
    if (e->kind == ENT_SWITCH) {
        cJSON_AddBoolToObject(root, "state", e->sw_val);
    } else if (e->kind == ENT_SENSOR_TEXT) {
        cJSON_AddStringToObject(root, "state", e->text_val);
    } else {
        double scale = pow(10.0, e->precision);
        cJSON_AddNumberToObject(root, "state", round((double)e->num_val * scale) / scale);
    }
    cJSON *attrs = e->attrs_json[0] ? cJSON_Parse(e->attrs_json) : NULL;
    if (!attrs) {
        attrs = cJSON_CreateObject();
    }
    if (e->unit[0] && !cJSON_GetObjectItem(attrs, "unit_of_measurement")) {
        cJSON_AddStringToObject(attrs, "unit_of_measurement", e->unit);
    }
    if (e->device_class[0] && !cJSON_GetObjectItem(attrs, "device_class")) {
        cJSON_AddStringToObject(attrs, "device_class", e->device_class);
    }
    cJSON_AddItemToObject(root, "attributes", attrs);
    xSemaphoreGive(s_mtx);

    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (txt) {
        ws_broadcast_text(txt);
        free(txt);
    }
}

void c5_ha_broadcast_discovery(void)
{
    if (!c5_ha_is_ws_connected()) {
        return;
    }
    char *disc = build_discovery_json();
    if (disc) {
        ws_broadcast_text(disc);
        free(disc);
    }
}

int c5_ha_add_sensor(const char *id, const char *name, const char *device_class,
                     const char *unit, int precision, const char *icon)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_entity_count >= C5_MAX_ENTITIES) {
        xSemaphoreGive(s_mtx);
        return -1;
    }
    int idx = s_entity_count++;
    c5_entity_t *e = &s_entities[idx];
    memset(e, 0, sizeof(*e));
    e->kind = ENT_SENSOR_NUM;
    snprintf(e->id, sizeof(e->id), "%s", id);
    snprintf(e->name, sizeof(e->name), "%s", name);
    if (device_class) snprintf(e->device_class, sizeof(e->device_class), "%s", device_class);
    if (unit) snprintf(e->unit, sizeof(e->unit), "%s", unit);
    if (icon) snprintf(e->icon, sizeof(e->icon), "%s", icon);
    e->precision = precision;
    xSemaphoreGive(s_mtx);
    c5_ha_broadcast_discovery();
    return idx;
}

int c5_ha_add_text_sensor(const char *id, const char *name, const char *icon)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_entity_count >= C5_MAX_ENTITIES) {
        xSemaphoreGive(s_mtx);
        return -1;
    }
    int idx = s_entity_count++;
    c5_entity_t *e = &s_entities[idx];
    memset(e, 0, sizeof(*e));
    e->kind = ENT_SENSOR_TEXT;
    snprintf(e->id, sizeof(e->id), "%s", id);
    snprintf(e->name, sizeof(e->name), "%s", name);
    if (icon) snprintf(e->icon, sizeof(e->icon), "%s", icon);
    xSemaphoreGive(s_mtx);
    c5_ha_broadcast_discovery();
    return idx;
}

int c5_ha_add_switch(const char *id, const char *name, const char *icon,
                     bool initial_state, c5_ha_switch_cb_t cb, void *ctx)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_entity_count >= C5_MAX_ENTITIES) {
        xSemaphoreGive(s_mtx);
        return -1;
    }
    int idx = s_entity_count++;
    c5_entity_t *e = &s_entities[idx];
    memset(e, 0, sizeof(*e));
    e->kind = ENT_SWITCH;
    snprintf(e->id, sizeof(e->id), "%s", id);
    snprintf(e->name, sizeof(e->name), "%s", name);
    if (icon) snprintf(e->icon, sizeof(e->icon), "%s", icon);
    e->sw_val = initial_state;
    e->has_val = true;
    e->sw_cb = cb;
    e->sw_ctx = ctx;
    xSemaphoreGive(s_mtx);
    c5_ha_broadcast_discovery();
    return idx;
}

void c5_ha_set_sensor_float_attrs(int idx, float value, const char *attrs_json_obj)
{
    if (idx < 0 || isnan(value)) {
        return;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (idx < s_entity_count) {
        s_entities[idx].num_val = value;
        s_entities[idx].has_val = true;
        if (attrs_json_obj) {
            snprintf(s_entities[idx].attrs_json, sizeof(s_entities[idx].attrs_json), "%s", attrs_json_obj);
        }
    }
    xSemaphoreGive(s_mtx);
    broadcast_entity_state(idx);
}

void c5_ha_set_sensor_float(int idx, float value)
{
    c5_ha_set_sensor_float_attrs(idx, value, NULL);
}

void c5_ha_set_sensor_text(int idx, const char *text, const char *attrs_json_obj)
{
    if (idx < 0 || !text) {
        return;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (idx < s_entity_count) {
        snprintf(s_entities[idx].text_val, sizeof(s_entities[idx].text_val), "%s", text);
        s_entities[idx].has_val = true;
        if (attrs_json_obj) {
            snprintf(s_entities[idx].attrs_json, sizeof(s_entities[idx].attrs_json), "%s", attrs_json_obj);
        }
    }
    xSemaphoreGive(s_mtx);
    broadcast_entity_state(idx);
}

void c5_ha_set_switch_state(int idx, bool state)
{
    if (idx < 0) {
        return;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (idx < s_entity_count) {
        s_entities[idx].sw_val = state;
        s_entities[idx].has_val = true;
    }
    xSemaphoreGive(s_mtx);
    broadcast_entity_state(idx);
}

esp_err_t c5_ha_send_entity_action(const char *action, const char *ha_entity_id)
{
    if (!action || !ha_entity_id || !s_ws) {
        return ESP_ERR_INVALID_STATE;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "ha_entity_command");
    cJSON_AddNumberToObject(root, "request_id", s_req_seq++);
    cJSON_AddStringToObject(root, "action", action);
    cJSON *arr = cJSON_AddArrayToObject(root, "entity_ids");
    cJSON_AddItemToArray(arr, cJSON_CreateString(ha_entity_id));
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!txt) {
        return ESP_ERR_NO_MEM;
    }
    ws_broadcast_text(txt);
    free(txt);
    return ESP_OK;
}

static esp_err_t ws_handler(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);
    if (req->method == HTTP_GET) {
        ws_track_fd(fd);
        char *disc = build_discovery_json();
        if (disc) {
            httpd_ws_frame_t pkt = {
                .final = true,
                .type = HTTPD_WS_TYPE_TEXT,
                .payload = (uint8_t *)disc,
                .len = strlen(disc),
            };
            httpd_ws_send_frame(req, &pkt);
            free(disc);
        }
        return ESP_OK;
    }

    httpd_ws_frame_t frame = {0};
    frame.type = HTTPD_WS_TYPE_TEXT;
    esp_err_t ret = httpd_ws_recv_frame(req, &frame, 0);
    if (ret != ESP_OK || frame.len == 0 || frame.len > 4096) {
        return ret;
    }
    uint8_t *buf = calloc(1, frame.len + 1);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    frame.payload = buf;
    ret = httpd_ws_recv_frame(req, &frame, frame.len);
    if (ret != ESP_OK || frame.type != HTTPD_WS_TYPE_TEXT) {
        free(buf);
        return ret;
    }
    ws_track_fd(fd);

    cJSON *doc = cJSON_Parse((const char *)buf);
    free(buf);
    if (!doc) {
        return ESP_OK;
    }

    const cJSON *jtype = cJSON_GetObjectItem(doc, "type");
    const char *mtype = cJSON_IsString(jtype) ? jtype->valuestring : "";

    if (strcmp(mtype, "ping") == 0) {
        cJSON *pong = cJSON_CreateObject();
        cJSON_AddStringToObject(pong, "type", "pong");
        const cJSON *ts = cJSON_GetObjectItem(doc, "timestamp");
        if (ts) {
            cJSON_AddItemReferenceToObject(pong, "timestamp", (cJSON *)ts);
        }
        char *s = cJSON_PrintUnformatted(pong);
        cJSON_Delete(pong);
        if (s) {
            httpd_ws_frame_t out = {.final = true, .type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)s, .len = strlen(s)};
            httpd_ws_send_frame(req, &out);
            free(s);
        }
    } else if (strcmp(mtype, "discovery") == 0) {
        char *disc = build_discovery_json();
        if (disc) {
            httpd_ws_frame_t out = {.final = true, .type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)disc, .len = strlen(disc)};
            httpd_ws_send_frame(req, &out);
            free(disc);
        }
    } else if (strcmp(mtype, "command") == 0) {
        const cJSON *jeid = cJSON_GetObjectItem(doc, "entity_id");
        const cJSON *jcmd = cJSON_GetObjectItem(doc, "command");
        const cJSON *jst = cJSON_GetObjectItem(doc, "state");
        if (cJSON_IsString(jeid)) {
            int found = -1;
            bool next_state = false;
            c5_ha_switch_cb_t cb = NULL;
            void *cb_ctx = NULL;
            char id_copy[40] = {0};

            xSemaphoreTake(s_mtx, portMAX_DELAY);
            for (int i = 0; i < s_entity_count; ++i) {
                if (s_entities[i].kind == ENT_SWITCH && strcmp(s_entities[i].id, jeid->valuestring) == 0) {
                    found = i;
                    if (cJSON_IsString(jcmd)) {
                        if (strcmp(jcmd->valuestring, "turn_on") == 0) next_state = true;
                        else if (strcmp(jcmd->valuestring, "turn_off") == 0) next_state = false;
                        else if (strcmp(jcmd->valuestring, "toggle") == 0) next_state = !s_entities[i].sw_val;
                    } else if (cJSON_IsBool(jst)) {
                        next_state = cJSON_IsTrue(jst);
                    }
                    s_entities[i].sw_val = next_state;
                    cb = s_entities[i].sw_cb;
                    cb_ctx = s_entities[i].sw_ctx;
                    snprintf(id_copy, sizeof(id_copy), "%s", s_entities[i].id);
                    break;
                }
            }
            xSemaphoreGive(s_mtx);

            if (found >= 0) {
                if (cb) {
                    cb(id_copy, next_state, cb_ctx);
                }
                broadcast_entity_state(found);
            }
        }
    } else if (strcmp(mtype, "ha_state") == 0 && s_cfg.on_ha_state) {
        const cJSON *jeid = cJSON_GetObjectItem(doc, "entity_id");
        const cJSON *jst = cJSON_GetObjectItem(doc, "state");
        if (cJSON_IsString(jeid) && cJSON_IsString(jst)) {
            s_cfg.on_ha_state(jeid->valuestring, jst->valuestring, s_cfg.user_ctx);
        }
    }

    cJSON_Delete(doc);
    return ESP_OK;
}

static esp_err_t nvs_save_wifi(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("c5_wifi", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_str(h, "ssid", ssid);
    nvs_set_str(h, "pass", pass ? pass : "");
    nvs_commit(h);
    nvs_close(h);
    return ESP_OK;
}

static bool nvs_load_wifi(char *ssid, size_t ssid_cap, char *pass, size_t pass_cap)
{
    nvs_handle_t h;
    if (nvs_open("c5_wifi", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_get_str(h, "ssid", ssid, &ssid_cap);
    if (err == ESP_OK && ssid[0] != '\0') {
        if (nvs_get_str(h, "pass", pass, &pass_cap) != ESP_OK) {
            pass[0] = '\0';
        }
        nvs_close(h);
        return true;
    }
    nvs_close(h);
    return false;
}

static void url_decode(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (size_t i = 0; src[i] && o + 1 < cap; ++i) {
        if (src[i] == '+') {
            dst[o++] = ' ';
        } else if (src[i] == '%' && isxdigit((unsigned char)src[i + 1]) && isxdigit((unsigned char)src[i + 2])) {
            char hex[3] = {src[i + 1], src[i + 2], 0};
            dst[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            dst[o++] = src[i];
        }
    }
    dst[o] = '\0';
}

static void form_get_field(const char *body, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            const char *amp = strchr(val, '&');
            size_t vlen = amp ? (size_t)(amp - val) : strlen(val);
            char raw[192] = {0};
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, val, vlen);
            url_decode(out, cap, raw);
            return;
        }
        const char *amp = strchr(p, '&');
        p = amp ? amp + 1 : NULL;
    }
}

static esp_err_t connect_wifi_credentials(const char *ssid, const char *pass, uint32_t timeout_ms)
{
    wifi_config_t sta_cfg = {0};
    snprintf((char *)sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), "%s", ssid);
    snprintf((char *)sta_cfg.sta.password, sizeof(sta_cfg.sta.password), "%s", pass ? pass : "");
    sta_cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta_cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

    xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_GOT_IP | C5_WIFI_BIT_FAILED);
    esp_wifi_disconnect();
    ESP_ERROR_CHECK(esp_wifi_set_mode(s_ap_active ? WIFI_MODE_APSTA : WIFI_MODE_STA));
    if (s_cfg.sta_5g_only && !s_ap_active) {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY);
    } else {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    }
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_connect();

    EventBits_t bits = xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_GOT_IP, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    if ((bits & C5_WIFI_BIT_GOT_IP) != 0) {
        if (s_ap_active) {
            s_ap_active = false;
            esp_wifi_set_mode(WIFI_MODE_STA);
            if (s_cfg.sta_5g_only) {
                esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY);
            }
        }
        return ESP_OK;
    }
    return ESP_FAIL;
}

static esp_err_t http_info_handler(httpd_req_t *req)
{
    cJSON *doc = cJSON_CreateObject();
    cJSON_AddStringToObject(doc, "device_id", s_device_id);
    cJSON_AddStringToObject(doc, "name", s_friendly_name);
    cJSON_AddStringToObject(doc, "model", s_model);
    cJSON_AddStringToObject(doc, "version", s_version);
    cJSON_AddStringToObject(doc, "ip", s_ip_str);
    cJSON_AddStringToObject(doc, "mac", s_mac_str);
    cJSON_AddNumberToObject(doc, "rssi", c5_ha_get_wifi_rssi());
    cJSON_AddBoolToObject(doc, "connected", c5_ha_is_ws_connected());

    char *out = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    if (!out) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, out);
    free(out);
    return ESP_OK;
}

static esp_err_t http_root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    char *chunk = calloc(1, 2048);
    if (!chunk) {
        httpd_resp_send_500(req);
        return ESP_ERR_NO_MEM;
    }
    snprintf(chunk, 2048,
             "<!DOCTYPE html><html><head><meta charset='UTF-8'>"
             "<meta name='viewport' content='width=device-width,initial-scale=1'>"
             "<title>%s</title>"
             "<style>body{font-family:-apple-system,sans-serif;background:#0b1220;color:#f1f5f9;padding:20px;max-width:680px;margin:auto}"
             ".card{background:#111c33;border:1px solid #1e2f52;border-radius:12px;padding:16px;margin-bottom:16px}"
             "h1{font-size:1.35rem;color:#3dd68c;margin:0 0 12px}h2{font-size:1rem;color:#38bdf8;margin:0 0 10px}"
             ".row{display:flex;justify-content:space-between;padding:7px 0;border-bottom:1px solid #1e293b;font-size:.9rem}"
             "input,button{width:100%%;padding:10px;border-radius:8px;border:1px solid #334155;background:#0f172a;color:#fff;margin-top:8px;box-sizing:border-box}"
             "button{background:#10b981;color:#06281e;font-weight:700;border:none;cursor:pointer}</style></head><body>"
             "<h1>%s</h1><div class='card'><h2>5 GHz &amp; Seeed HA Discovery Status</h2>"
             "<div class='row'><span>Device ID</span><span>%s (%s)</span></div>"
             "<div class='row'><span>IP / Channel / RSSI</span><span>%s · CH%u · %d dBm</span></div>"
             "<div class='row'><span>HA WebSocket (:81/ws)</span><span>%s</span></div></div>",
             s_friendly_name, s_friendly_name, s_device_id, s_mac_str,
             s_ip_str, c5_ha_get_wifi_channel(), (int)c5_ha_get_wifi_rssi(),
             c5_ha_is_ws_connected() ? "Connected" : "Waiting for Seeed HA Discovery");
    httpd_resp_sendstr_chunk(req, chunk);

    httpd_resp_sendstr_chunk(req, "<div class='card'><h2>Live Entities</h2>");
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_entity_count; ++i) {
        const c5_entity_t *e = &s_entities[i];
        if (e->kind == ENT_SWITCH) {
            snprintf(chunk, 2048, "<div class='row'><span>%s</span><span>%s</span></div>",
                     e->name, e->sw_val ? "ON" : "OFF");
        } else if (e->kind == ENT_SENSOR_TEXT) {
            snprintf(chunk, 2048, "<div class='row'><span>%s</span><span>%s</span></div>",
                     e->name, e->has_val ? e->text_val : "--");
        } else {
            snprintf(chunk, 2048, "<div class='row'><span>%s</span><span>%.*f %s</span></div>",
                     e->name, e->precision, e->has_val ? e->num_val : 0.0f, e->unit);
        }
        httpd_resp_sendstr_chunk(req, chunk);
    }
    xSemaphoreGive(s_mtx);
    free(chunk);
    httpd_resp_sendstr_chunk(req, "</div>");

    if (s_cfg.extra_html_panel) {
        httpd_resp_sendstr_chunk(req, s_cfg.extra_html_panel);
    }

    httpd_resp_sendstr_chunk(req,
        "<div class='card'><h2>5 GHz Wi-Fi Provisioning</h2>"
        "<form method='POST' action='/wifi'>"
        "<input name='ssid' placeholder='5 GHz Wi-Fi SSID' required>"
        "<input name='pass' type='password' placeholder='Wi-Fi Password'>"
        "<button type='submit'>Save &amp; Connect 5 GHz Wi-Fi</button></form></div>"
        "</body></html>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t http_wifi_post_handler(httpd_req_t *req)
{
    char body[384] = {0};
    int r = httpd_req_recv(req, body, sizeof(body) - 1);
    if (r <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty form");
        return ESP_FAIL;
    }
    char ssid[64] = {0};
    char pass[96] = {0};
    form_get_field(body, "ssid", ssid, sizeof(ssid));
    form_get_field(body, "pass", pass, sizeof(pass));
    if (!ssid[0]) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing SSID");
        return ESP_FAIL;
    }
    nvs_save_wifi(ssid, pass);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req, "<html><body style='background:#0b1220;color:#3dd68c;font-family:sans-serif;padding:30px'>"
                            "<h2>Saved! Connecting to 5 GHz Wi-Fi...</h2><p><a href='/' style='color:#38bdf8'>Back</a></p></body></html>");
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return ESP_OK;
}

static esp_err_t http_action_post_handler(httpd_req_t *req)
{
    if (!s_cfg.on_http_post) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }
    char body[512] = {0};
    int r = httpd_req_recv(req, body, sizeof(body) - 1);
    if (r < 0) {
        r = 0;
    }
    body[r] = '\0';
    char resp[256] = "OK";
    esp_err_t err = s_cfg.on_http_post(req->uri, body, resp, sizeof(resp), s_cfg.user_ctx);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "400 Bad Request");
    }
    httpd_resp_sendstr(req, resp);
    return ESP_OK;
}

static void start_servers_and_mdns(void)
{
    if (!s_http) {
        httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
        hc.server_port = C5_HTTP_PORT;
        hc.ctrl_port = 32768;
        hc.max_uri_handlers = 8;
        hc.lru_purge_enable = true;
        if (httpd_start(&s_http, &hc) == ESP_OK) {
            const httpd_uri_t u_root = {.uri = "/", .method = HTTP_GET, .handler = http_root_handler};
            const httpd_uri_t u_info = {.uri = "/info", .method = HTTP_GET, .handler = http_info_handler};
            const httpd_uri_t u_wifi = {.uri = "/wifi", .method = HTTP_POST, .handler = http_wifi_post_handler};
            const httpd_uri_t u_act  = {.uri = "/action", .method = HTTP_POST, .handler = http_action_post_handler};
            httpd_register_uri_handler(s_http, &u_root);
            httpd_register_uri_handler(s_http, &u_info);
            httpd_register_uri_handler(s_http, &u_wifi);
            httpd_register_uri_handler(s_http, &u_act);
        }
    }

    if (!s_ws) {
        httpd_config_t wc = HTTPD_DEFAULT_CONFIG();
        wc.server_port = C5_WS_PORT;
        wc.ctrl_port = 32769;
        wc.max_open_sockets = C5_MAX_WS_CLIENTS + 2;
        wc.lru_purge_enable = true;
        if (httpd_start(&s_ws, &wc) == ESP_OK) {
            const httpd_uri_t u_ws = {
                .uri = "/ws",
                .method = HTTP_GET,
                .handler = ws_handler,
                .is_websocket = true,
                .handle_ws_control_frames = false,
            };
            httpd_register_uri_handler(s_ws, &u_ws);
        }
    }

    static bool s_mdns_started = false;
    if (!s_mdns_started && s_wifi_connected) {
        if (mdns_init() == ESP_OK) {
            char host[48];
            snprintf(host, sizeof(host), "xiao-c5-%.20s-%.6s", s_role_slug, s_device_id + 6);
            for (char *p = host; *p; ++p) *p = (char)tolower((unsigned char)*p);
            mdns_hostname_set(host);
            mdns_instance_name_set(s_friendly_name);
            mdns_txt_item_t txt[5] = {
                {"id", s_device_id},
                {"name", s_friendly_name},
                {"model", s_model},
                {"version", s_version},
                {"mac", s_mac_str},
            };
            mdns_service_add(NULL, "_seeed_ha", "_tcp", C5_WS_PORT, txt, 5);
            s_mdns_started = true;
            ESP_LOGI(TAG, "Registered _seeed_ha._tcp on %s.local (%s)", host, s_ip_str);
        }
    }
}

static void start_softap_portal(void)
{
    if (s_ap_active) {
        return;
    }
    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }
    wifi_config_t ap_cfg = {0};
    snprintf((char *)ap_cfg.ap.ssid, sizeof(ap_cfg.ap.ssid), "%s", s_ap_ssid);
    ap_cfg.ap.ssid_len = strlen(s_ap_ssid);
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    s_ap_active = true;
    start_servers_and_mdns();
    ESP_LOGI(TAG, "SoftAP provisioning portal active: SSID=%s http://192.168.4.1", s_ap_ssid);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_wifi_connected) {
            s_disconnects++;
        }
        s_wifi_connected = false;
        xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_FAILED);
        if (!s_ap_active) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        if (s_cfg.enable_ipv6 && s_sta_netif) {
            esp_netif_create_ip6_linklocal(s_sta_netif);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        s_wifi_connected = true;
        xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_GOT_IP);
        start_servers_and_mdns();
        ESP_LOGI(TAG, "5 GHz STA online: IP=%s CH=%u RSSI=%d dBm",
                 s_ip_str, c5_ha_get_wifi_channel(), (int)c5_ha_get_wifi_rssi());
    }
}

static void improv_send_packet(uint8_t type, const uint8_t *data, uint8_t len)
{
    uint8_t pkt[270];
    pkt[0] = 'I'; pkt[1] = 'M'; pkt[2] = 'P'; pkt[3] = 'R'; pkt[4] = 'O'; pkt[5] = 'V';
    pkt[6] = 0x01;
    pkt[7] = type;
    pkt[8] = len;
    if (len > 0 && data) {
        memcpy(&pkt[9], data, len);
    }
    uint32_t sum = 0;
    for (size_t i = 0; i < 9U + len; ++i) {
        sum += pkt[i];
    }
    pkt[9 + len] = (uint8_t)(sum & 0xFFU);
    pkt[10 + len] = '\n';
    usb_serial_jtag_write_bytes(pkt, 11 + len, pdMS_TO_TICKS(50));
}

static void improv_send_rpc_strings(uint8_t cmd, const char **strs, int count)
{
    uint8_t buf[248];
    buf[0] = cmd;
    size_t pos = 2;
    for (int i = 0; i < count; ++i) {
        size_t slen = strlen(strs[i]);
        if (pos + 1 + slen > sizeof(buf)) {
            break;
        }
        buf[pos++] = (uint8_t)slen;
        memcpy(&buf[pos], strs[i], slen);
        pos += slen;
    }
    buf[1] = (uint8_t)(pos - 2);
    improv_send_packet(0x04, buf, (uint8_t)pos);
}

static void improv_handle_rpc(const uint8_t *data, uint8_t len)
{
    if (len < 2) {
        return;
    }
    const uint8_t cmd = data[0];
    if (cmd == 0x02) {
        uint8_t st = s_wifi_connected ? 0x04 : 0x02;
        improv_send_packet(0x01, &st, 1);
        if (s_wifi_connected) {
            char url[32];
            snprintf(url, sizeof(url), "http://%s", s_ip_str);
            const char *urls[1] = {url};
            improv_send_rpc_strings(0x02, urls, 1);
        }
    } else if (cmd == 0x03) {
        const char *info[4] = {"Seeed-HA-Discovery-IDF", s_version, "ESP32-C5", s_friendly_name};
        improv_send_rpc_strings(0x03, info, 4);
    } else if (cmd == 0x04 && !s_cfg.skip_wifi) {
        wifi_scan_config_t sc = {.show_hidden = false};
        if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
            uint16_t ap_num = 20;
            wifi_ap_record_t aps[20];
            if (esp_wifi_scan_get_ap_records(&ap_num, aps) == ESP_OK) {
                for (uint16_t i = 0; i < ap_num; ++i) {
                    if (!aps[i].ssid[0]) continue;
                    char rssi_s[12];
                    snprintf(rssi_s, sizeof(rssi_s), "%d", aps[i].rssi);
                    const char *auth = (aps[i].authmode == WIFI_AUTH_OPEN) ? "NO" : "YES";
                    const char *row[3] = {(const char *)aps[i].ssid, rssi_s, auth};
                    improv_send_rpc_strings(0x04, row, 3);
                }
            }
        }
        improv_send_rpc_strings(0x04, NULL, 0);
    } else if (cmd == 0x01 && !s_cfg.skip_wifi && len >= 4) {
        uint8_t slen = data[2];
        if (3U + slen >= len) {
            uint8_t err = 0x01;
            improv_send_packet(0x02, &err, 1);
            return;
        }
        uint8_t plen = data[3 + slen];
        if (4U + slen + plen > len) {
            uint8_t err = 0x01;
            improv_send_packet(0x02, &err, 1);
            return;
        }
        char ssid[64] = {0};
        char pass[96] = {0};
        memcpy(ssid, &data[3], slen < sizeof(ssid) - 1 ? slen : sizeof(ssid) - 1);
        memcpy(pass, &data[4 + slen], plen < sizeof(pass) - 1 ? plen : sizeof(pass) - 1);

        uint8_t st = 0x03;
        improv_send_packet(0x01, &st, 1);
        nvs_save_wifi(ssid, pass);

        if (connect_wifi_credentials(ssid, pass, 18000) == ESP_OK) {
            st = 0x04;
            improv_send_packet(0x01, &st, 1);
            char url[32];
            snprintf(url, sizeof(url), "http://%s", s_ip_str);
            const char *urls[1] = {url};
            improv_send_rpc_strings(0x01, urls, 1);
        } else {
            uint8_t err = 0x03;
            improv_send_packet(0x02, &err, 1);
            st = 0x02;
            improv_send_packet(0x01, &st, 1);
            start_softap_portal();
        }
    }
}

static void housekeep_and_usb_task(void *arg)
{
    (void)arg;
    usb_serial_jtag_driver_config_t ucfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ucfg.rx_buffer_size = 512;
    ucfg.tx_buffer_size = 512;
    usb_serial_jtag_driver_install(&ucfg);

    uint8_t rx_ring[300];
    size_t rx_len = 0;
    char line_buf[280];
    size_t line_len = 0;
    int boot_hold_ticks = 0;
    uint32_t tick = 0;

    for (;;) {
        uint8_t ch[64];
        int n = usb_serial_jtag_read_bytes(ch, sizeof(ch), pdMS_TO_TICKS(50));
        for (int i = 0; i < n; ++i) {
            uint8_t b = ch[i];
            if (rx_len < sizeof(rx_ring)) {
                rx_ring[rx_len++] = b;
            } else {
                memmove(rx_ring, rx_ring + 1, sizeof(rx_ring) - 1);
                rx_ring[sizeof(rx_ring) - 1] = b;
            }

            while (rx_len >= 10) {
                size_t start = 0;
                while (start + 6 <= rx_len && memcmp(&rx_ring[start], "IMPROV", 6) != 0) {
                    start++;
                }
                if (start > 0) {
                    memmove(rx_ring, rx_ring + start, rx_len - start);
                    rx_len -= start;
                }
                if (rx_len < 10 || memcmp(rx_ring, "IMPROV", 6) != 0) {
                    break;
                }
                uint8_t plen = rx_ring[8];
                if (rx_len < 10U + plen) {
                    break;
                }
                uint32_t sum = 0;
                for (size_t k = 0; k < 9U + plen; ++k) sum += rx_ring[k];
                if (rx_ring[6] == 0x01 && (uint8_t)(sum & 0xFFU) == rx_ring[9 + plen]) {
                    if (rx_ring[7] == 0x03) {
                        improv_handle_rpc(&rx_ring[9], plen);
                    }
                    memmove(rx_ring, rx_ring + 10 + plen, rx_len - (10 + plen));
                    rx_len -= (10 + plen);
                } else {
                    memmove(rx_ring, rx_ring + 1, rx_len - 1);
                    rx_len--;
                }
            }

            if (b == '\r' || b == '\n') {
                if (line_len > 0) {
                    line_buf[line_len] = '\0';
                    if (s_cfg.on_usb_line) {
                        s_cfg.on_usb_line(line_buf, s_cfg.user_ctx);
                    }
                    line_len = 0;
                }
            } else if (line_len + 1 < sizeof(line_buf) && isprint(b)) {
                line_buf[line_len++] = (char)b;
            }
        }

        if (gpio_get_level(C5_BOOT_GPIO) == 0) {
            if (++boot_hold_ticks >= 100) { // 5 seconds (100 * 50 ms)
                ESP_LOGW(TAG, "BOOT held 5s -> erasing NVS network settings and restarting");
                nvs_flash_erase();
                vTaskDelay(pdMS_TO_TICKS(200));
                esp_restart();
            }
        } else {
            boot_hold_ticks = 0;
        }

        ++tick;
        bool led_on = false;
        if (s_led_override == 0) {
            led_on = false;
        } else if (s_led_override == 1) {
            led_on = true;
        } else if (s_led_override == 2) {
            led_on = ((tick / 5) % 2) == 0;
        } else if (s_ap_active) {
            led_on = ((tick / 3) % 2) == 0;
        } else if (!s_wifi_connected) {
            led_on = ((tick / 10) % 2) == 0;
        } else {
            led_on = true;
        }
        gpio_set_level(C5_LED_GPIO, led_on ? 0 : 1);

        if (!s_cfg.skip_wifi && s_wifi_connected && (tick % 200) == 0) { // every 10s
            uint8_t ch_num = c5_ha_get_wifi_channel();
            c5_ha_set_sensor_text(s_idx_band, ch_num >= 36 ? "5 GHz" : (ch_num > 0 ? "2.4 GHz" : "unknown"), NULL);
            c5_ha_set_sensor_float(s_idx_chan, (float)ch_num);
            c5_ha_set_sensor_float(s_idx_rssi, (float)c5_ha_get_wifi_rssi());
            c5_ha_set_sensor_float(s_idx_disc, (float)s_disconnects);
            c5_ha_set_sensor_float(s_idx_uptime, (float)(esp_timer_get_time() / 1000000ULL));
        }
    }
}

bool c5_ha_is_wifi_connected(void) { return s_wifi_connected; }
esp_netif_t *c5_ha_get_sta_netif(void) { return s_sta_netif; }
const char *c5_ha_get_ip_str(void) { return s_ip_str; }
const char *c5_ha_get_mac_str(void) { return s_mac_str; }
void c5_ha_set_led_override(int mode) { s_led_override = mode; }

uint8_t c5_ha_get_wifi_channel(void)
{
    wifi_ap_record_t ap;
    if (s_wifi_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.primary;
    }
    return 0;
}

int8_t c5_ha_get_wifi_rssi(void)
{
    wifi_ap_record_t ap;
    if (s_wifi_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return -100;
}

esp_err_t c5_ha_init(const c5_ha_config_t *cfg)
{
    s_cfg = *cfg;
    snprintf(s_role_slug, sizeof(s_role_slug), "%s", cfg->role_slug ? cfg->role_slug : "c5");
    snprintf(s_friendly_name, sizeof(s_friendly_name), "%s", cfg->friendly_name ? cfg->friendly_name : "XIAO ESP32-C5");
    snprintf(s_model, sizeof(s_model), "%s", cfg->model ? cfg->model : "XIAO ESP32-C5");
    snprintf(s_version, sizeof(s_version), "%s", cfg->version ? cfg->version : "1.0.0");

    s_mtx = xSemaphoreCreateMutex();
    s_wifi_ev = xEventGroupCreate();

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    const gpio_config_t led_cfg = {
        .pin_bit_mask = 1ULL << C5_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&led_cfg);
    gpio_set_level(C5_LED_GPIO, 1);

    const gpio_config_t btn_cfg = {
        .pin_bit_mask = 1ULL << C5_BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_cfg);

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_device_id, sizeof(s_device_id), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_mac_str, sizeof(s_mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "Seeed-C5-%.16s-%02X%02X", s_role_slug, mac[4], mac[5]);

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t ev_err = esp_event_loop_create_default();
    if (ev_err != ESP_OK && ev_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(ev_err);
    }

    if (!s_cfg.skip_wifi) {
        s_idx_band   = c5_ha_add_text_sensor("wifi_band", "Wi-Fi Band", "mdi:access-point");
        s_idx_chan   = c5_ha_add_sensor("wifi_channel", "Wi-Fi Channel", NULL, "", 0, "mdi:wifi-cog");
        s_idx_rssi   = c5_ha_add_sensor("wifi_signal", "Wi-Fi Signal", "signal_strength", "dBm", 0, "mdi:wifi");
        s_idx_disc   = c5_ha_add_sensor("wifi_disconnects", "Wi-Fi Disconnects", NULL, "", 0, "mdi:wifi-Cancel");
        s_idx_uptime = c5_ha_add_sensor("uptime", "Uptime", "duration", "s", 0, "mdi:timer-outline");

        s_sta_netif = esp_netif_create_default_wifi_sta();
        wifi_init_config_t winit = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&winit));
        ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
        ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_start());

        char ssid[64] = {0};
        char pass[96] = {0};
        if (nvs_load_wifi(ssid, sizeof(ssid), pass, sizeof(pass))) {
            ESP_LOGI(TAG, "Connecting saved 5 GHz Wi-Fi SSID: %s", ssid);
            if (connect_wifi_credentials(ssid, pass, 15000) != ESP_OK) {
                ESP_LOGW(TAG, "Initial 5 GHz connect timed out; enabling SoftAP + background retry");
                start_softap_portal();
                esp_wifi_connect();
            }
        } else {
            start_softap_portal();
        }
    }

    xTaskCreate(housekeep_and_usb_task, "c5_ha_usb", 6144, NULL, 5, NULL);
    return ESP_OK;
}
