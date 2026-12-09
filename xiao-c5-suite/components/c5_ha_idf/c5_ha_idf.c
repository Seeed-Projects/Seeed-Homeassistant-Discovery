#include "c5_ha_idf.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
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
#include "sdkconfig.h"

#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE && (CONFIG_IEEE802154_ENABLED || CONFIG_OPENTHREAD_ENABLED)
#include "esp_coexist.h"
#endif

#define TAG "c5_ha_idf"

#define C5_HTTP_PORT        80
#define C5_WS_PORT          81
#define C5_MAX_ENTITIES     64
#define C5_MAX_SUBDEVICES   12
#define C5_MAX_WS_CLIENTS   4
#define C5_WIFI_BIT_GOT_IP       BIT0
#define C5_WIFI_BIT_FAILED       BIT1
#define C5_WIFI_BIT_SCAN_DONE    BIT2
#define C5_WIFI_BIT_READY        BIT3
#define C5_WIFI_BIT_DISCONNECTED BIT4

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
    uint32_t state_seq;
    char attrs_json[192];
    c5_ha_switch_cb_t sw_cb;
    void *sw_ctx;
} c5_entity_t;

typedef struct {
    char id[17];
    char entity_prefix[12];
    char name[64];
    char model[24];
    char manufacturer[24];
} c5_subdevice_t;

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
static c5_subdevice_t s_subdevices[C5_MAX_SUBDEVICES];
static int s_subdevice_count;
static int s_ws_fds[C5_MAX_WS_CLIENTS] = {-1, -1, -1, -1};
static uint32_t s_disconnects = 0;
static int s_req_seq = 1;
static volatile bool s_wifi_connected = false;
static volatile bool s_app_wifi_ready = false;
static volatile bool s_has_saved_wifi = false;
static volatile bool s_got_ip_pending = false;
static volatile bool s_softap_pending = false;
static volatile bool s_improv_active = false;
static volatile bool s_ap_active = false;
static volatile bool s_connecting = false;
static volatile bool s_suppress_auto_reconnect = false;
static volatile int s_connect_retries = 0;
static volatile int s_max_connect_retries = 1;
static volatile uint8_t s_last_disc_reason = 0;
static volatile int s_led_override = -1;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secured;
    uint8_t ch_5g;
    int8_t rssi_5g;
    uint8_t ch_2g;
    int8_t rssi_2g;
} cached_ap_t;

#define C5_MAX_SCAN_CACHE 64
static cached_ap_t s_scan_cache[C5_MAX_SCAN_CACHE];
static int s_scan_count = 0;
static int64_t s_scan_ts_us = 0;

static void start_softap_portal(void);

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

static void ws_async_broadcast_cb(void *arg)
{
    char *json_str = (char *)arg;
    if (!json_str) {
        return;
    }
    if (s_ws) {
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
                httpd_ws_send_frame_async(s_ws, fds[i], &pkt) != ESP_OK) {
                xSemaphoreTake(s_mtx, portMAX_DELAY);
                if (s_ws_fds[i] == fds[i]) {
                    s_ws_fds[i] = -1;
                }
                xSemaphoreGive(s_mtx);
            }
        }
    }
    free(json_str);
}

static bool has_any_ws_fd_slot(void)
{
    bool any = false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < C5_MAX_WS_CLIENTS; ++i) {
        if (s_ws_fds[i] >= 0) {
            any = true;
            break;
        }
    }
    xSemaphoreGive(s_mtx);
    return any;
}

static void ws_broadcast_text(const char *json_str)
{
    if (!s_ws || !json_str || !has_any_ws_fd_slot()) {
        return;
    }
    char *copy = strdup(json_str);
    if (!copy) {
        return;
    }
    if (httpd_queue_work(s_ws, ws_async_broadcast_cb, copy) != ESP_OK) {
        free(copy);
    }
}

static int s_ws_raw_inflight = 0;

static void ws_async_raw_broadcast_cb(void *arg)
{
    ws_async_broadcast_cb(arg);
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_ws_raw_inflight > 0) {
        s_ws_raw_inflight--;
    }
    xSemaphoreGive(s_mtx);
}

bool c5_ha_send_raw_json(const char *json_str)
{
    if (!s_ws || !json_str || !has_any_ws_fd_slot()) {
        return false;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_ws_raw_inflight >= 4) {
        xSemaphoreGive(s_mtx);
        return false;
    }
    s_ws_raw_inflight++;
    xSemaphoreGive(s_mtx);

    char *copy = strdup(json_str);
    if (!copy) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        if (s_ws_raw_inflight > 0) s_ws_raw_inflight--;
        xSemaphoreGive(s_mtx);
        return false;
    }
    if (httpd_queue_work(s_ws, ws_async_raw_broadcast_cb, copy) != ESP_OK) {
        free(copy);
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        if (s_ws_raw_inflight > 0) s_ws_raw_inflight--;
        xSemaphoreGive(s_mtx);
        return false;
    }
    return true;
}

static char *build_discovery_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "discovery");
    cJSON *arr = cJSON_AddArrayToObject(root, "entities");

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_subdevice_count > 0) {
        cJSON *children = cJSON_AddArrayToObject(root, "subdevices");
        for (int i = 0; i < s_subdevice_count; ++i) {
            const c5_subdevice_t *child = &s_subdevices[i];
            cJSON *obj = cJSON_CreateObject();
            cJSON_AddStringToObject(obj, "id", child->id);
            cJSON_AddStringToObject(obj, "name", child->name);
            if (child->model[0]) cJSON_AddStringToObject(obj, "model", child->model);
            if (child->manufacturer[0]) cJSON_AddStringToObject(obj, "manufacturer", child->manufacturer);
            cJSON_AddItemToArray(children, obj);
        }
    }
    for (int i = 0; i < s_entity_count; ++i) {
        const c5_entity_t *e = &s_entities[i];
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "id", e->id);
        cJSON_AddStringToObject(obj, "name", e->name);
        for (int j = 0; j < s_subdevice_count; ++j) {
            const c5_subdevice_t *child = &s_subdevices[j];
            if (strncmp(e->id, child->entity_prefix, strlen(child->entity_prefix)) == 0) {
                cJSON_AddStringToObject(obj, "subdevice_id", child->id);
                break;
            }
        }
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
    if (!s_ws || idx < 0 || !has_any_ws_fd_slot()) {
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

void c5_ha_register_subdevice(const char *id, const char *entity_prefix,
                              const char *name, const char *model, const char *manufacturer)
{
    c5_subdevice_t child = {0};
    snprintf(child.id, sizeof(child.id), "%s", id);
    snprintf(child.entity_prefix, sizeof(child.entity_prefix), "%s", entity_prefix);
    snprintf(child.name, sizeof(child.name), "%s", name);
    snprintf(child.model, sizeof(child.model), "%s", model);
    snprintf(child.manufacturer, sizeof(child.manufacturer), "%s", manufacturer);

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    int index;
    for (index = 0; index < s_subdevice_count; ++index) {
        if (strcmp(s_subdevices[index].id, id) == 0) break;
    }
    bool changed = index < C5_MAX_SUBDEVICES &&
                   memcmp(&s_subdevices[index], &child, sizeof(child)) != 0;
    if (changed) {
        s_subdevices[index] = child;
        if (index == s_subdevice_count) s_subdevice_count++;
    }
    xSemaphoreGive(s_mtx);
    if (changed) c5_ha_broadcast_discovery();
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
        s_entities[idx].state_seq++;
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

static bool dispatch_switch_command(const char *entity_id, const char *cmd_str, const bool *explicit_state)
{
    if (!entity_id || !entity_id[0]) {
        return false;
    }
    int found = -1;
    bool next_state = false;
    uint32_t seq_before = 0;
    c5_ha_switch_cb_t cb = NULL;
    void *cb_ctx = NULL;
    char id_copy[40] = {0};

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_entity_count; ++i) {
        if (s_entities[i].kind == ENT_SWITCH && strcmp(s_entities[i].id, entity_id) == 0) {
            found = i;
            next_state = s_entities[i].sw_val;
            if (cmd_str && cmd_str[0]) {
                if (strcmp(cmd_str, "turn_on") == 0) next_state = true;
                else if (strcmp(cmd_str, "turn_off") == 0) next_state = false;
                else if (strcmp(cmd_str, "toggle") == 0) next_state = !s_entities[i].sw_val;
            } else if (explicit_state) {
                next_state = *explicit_state;
            }
            s_entities[i].sw_val = next_state;
            seq_before = s_entities[i].state_seq;
            cb = s_entities[i].sw_cb;
            cb_ctx = s_entities[i].sw_ctx;
            snprintf(id_copy, sizeof(id_copy), "%s", s_entities[i].id);
            break;
        }
    }
    xSemaphoreGive(s_mtx);

    if (found < 0) {
        return false;
    }
    if (cb) {
        cb(id_copy, next_state, cb_ctx);
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool already_bcast = (s_entities[found].state_seq != seq_before);
    xSemaphoreGive(s_mtx);
    if (!already_bcast) {
        broadcast_entity_state(found);
    }
    return true;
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
            bool st_val = cJSON_IsTrue(jst);
            dispatch_switch_command(jeid->valuestring,
                                    cJSON_IsString(jcmd) ? jcmd->valuestring : NULL,
                                    cJSON_IsBool(jst) ? &st_val : NULL);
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

static void nvs_save_wifi_channel(uint8_t ch)
{
    if (ch == 0) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open("c5_wifi", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "chan", ch);
        nvs_commit(h);
        nvs_close(h);
    }
}

static uint8_t nvs_load_wifi_channel(void)
{
    uint8_t ch = 0;
    nvs_handle_t h;
    if (nvs_open("c5_wifi", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "chan", &ch);
        nvs_close(h);
    }
    return ch;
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

static volatile bool s_scanning = false;
static volatile int s_scan_stage = 0; // 0=idle, 1=2.4G pass, 2=5G pass
static cached_ap_t s_scan_staging[C5_MAX_SCAN_CACHE];
static int s_scan_staging_count = 0;

static int cmp_cached_ap_rssi_desc(const void *a, const void *b)
{
    const cached_ap_t *pa = (const cached_ap_t *)a;
    const cached_ap_t *pb = (const cached_ap_t *)b;
    return (int)pb->rssi - (int)pa->rssi;
}

static void merge_band_scan_records(bool reset_staging, const char *band_label)
{
    if (reset_staging) {
        s_scan_staging_count = 0;
    }
    uint16_t raw_num = 0;
    if (esp_wifi_scan_get_ap_num(&raw_num) != ESP_OK || raw_num == 0) {
        ESP_LOGI(TAG, "Scan pass [%s]: 0 raw BSSIDs", band_label);
        esp_wifi_clear_ap_list();
        return;
    }
    uint16_t fetch_num = raw_num > 256 ? 256 : raw_num;
    wifi_ap_record_t *raw = calloc(fetch_num, sizeof(wifi_ap_record_t));
    if (raw && esp_wifi_scan_get_ap_records(&fetch_num, raw) == ESP_OK) {
        int out = s_scan_staging_count;
        for (uint16_t i = 0; i < fetch_num; ++i) {
            if (!raw[i].ssid[0]) continue;
            int dup = -1;
            for (int j = 0; j < out; ++j) {
                if (strcmp(s_scan_staging[j].ssid, (const char *)raw[i].ssid) == 0) {
                    dup = j;
                    break;
                }
            }
            if (dup >= 0) {
                if (raw[i].rssi > s_scan_staging[dup].rssi) {
                    s_scan_staging[dup].rssi = raw[i].rssi;
                }
                if (raw[i].authmode != WIFI_AUTH_OPEN) {
                    s_scan_staging[dup].secured = true;
                }
                if (raw[i].primary >= 36) {
                    if (s_scan_staging[dup].ch_5g == 0 || raw[i].rssi > s_scan_staging[dup].rssi_5g) {
                        s_scan_staging[dup].ch_5g = raw[i].primary;
                        s_scan_staging[dup].rssi_5g = raw[i].rssi;
                    }
                } else if (raw[i].primary >= 1) {
                    if (s_scan_staging[dup].ch_2g == 0 || raw[i].rssi > s_scan_staging[dup].rssi_2g) {
                        s_scan_staging[dup].ch_2g = raw[i].primary;
                        s_scan_staging[dup].rssi_2g = raw[i].rssi;
                    }
                }
                continue;
            }
            if (out < C5_MAX_SCAN_CACHE) {
                memset(&s_scan_staging[out], 0, sizeof(cached_ap_t));
                snprintf(s_scan_staging[out].ssid, sizeof(s_scan_staging[out].ssid), "%s", (const char *)raw[i].ssid);
                s_scan_staging[out].rssi = raw[i].rssi;
                s_scan_staging[out].secured = (raw[i].authmode != WIFI_AUTH_OPEN);
                s_scan_staging[out].rssi_5g = -127;
                s_scan_staging[out].rssi_2g = -127;
                if (raw[i].primary >= 36) {
                    s_scan_staging[out].ch_5g = raw[i].primary;
                    s_scan_staging[out].rssi_5g = raw[i].rssi;
                } else if (raw[i].primary >= 1) {
                    s_scan_staging[out].ch_2g = raw[i].primary;
                    s_scan_staging[out].rssi_2g = raw[i].rssi;
                }
                out++;
            }
        }
        s_scan_staging_count = out;
        ESP_LOGI(TAG, "Scan pass [%s]: %u raw BSSIDs -> %d cumulative unique SSIDs",
                 band_label, (unsigned)fetch_num, out);
    }
    free(raw);
}

static esp_err_t launch_band_scan_pass(int stage)
{
    esp_wifi_set_band_mode(stage == 1 ? WIFI_BAND_MODE_2G_ONLY : WIFI_BAND_MODE_5G_ONLY);
    wifi_scan_config_t sc = {
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time = {
            .active = {.min = 0, .max = 65},
            .passive = 105,
        },
        .home_chan_dwell_time = 1,
        .max_scan_ap_num = 0,
    };
    if (stage == 2) {
        sc.channel_bitmap.ghz_5_channels =
            WIFI_CHANNEL_36 | WIFI_CHANNEL_40 | WIFI_CHANNEL_44 | WIFI_CHANNEL_48 |
            WIFI_CHANNEL_52 | WIFI_CHANNEL_56 | WIFI_CHANNEL_60 | WIFI_CHANNEL_64 |
            WIFI_CHANNEL_100 | WIFI_CHANNEL_104 | WIFI_CHANNEL_116 | WIFI_CHANNEL_132 | WIFI_CHANNEL_140 |
            WIFI_CHANNEL_149 | WIFI_CHANNEL_153 | WIFI_CHANNEL_157 | WIFI_CHANNEL_161 | WIFI_CHANNEL_165;
    }
    s_scan_stage = stage;
    return esp_wifi_scan_start(&sc, false);
}

static void finish_two_pass_scan(void)
{
    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    if (s_scan_staging_count > 1) {
        qsort(s_scan_staging, s_scan_staging_count, sizeof(cached_ap_t), cmp_cached_ap_rssi_desc);
    }
    if (s_scan_staging_count > 0) {
        memcpy(s_scan_cache, s_scan_staging, (size_t)s_scan_staging_count * sizeof(cached_ap_t));
    }
    s_scan_count = s_scan_staging_count;
    s_scan_ts_us = esp_timer_get_time();
    s_scan_stage = 0;
    s_scanning = false;
    ESP_LOGI(TAG, "Dual-band Wi-Fi scan finished: %d unique SSIDs ready", s_scan_count);
    xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_SCAN_DONE);
}

// Two-pass sequential 2.4 GHz + 5 GHz scan so ESP32-C5 preserves full AP lists from both bands.
static void start_fast_scan_async(bool full_fallback)
{
    (void)full_fallback;
    if (s_scanning) {
        return;
    }
    if (s_ap_active) {
        s_ap_active = false;
        esp_wifi_set_mode(WIFI_MODE_STA);
    }
    xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_SCAN_DONE);
    s_scanning = true;
    if (launch_band_scan_pass(1) != ESP_OK) {
        if (launch_band_scan_pass(2) != ESP_OK) {
            s_scan_staging_count = 0;
            finish_two_pass_scan();
        }
    }
}

static void fast_scan_aps(void)
{
    start_fast_scan_async(false);
    xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_SCAN_DONE, pdFALSE, pdFALSE, pdMS_TO_TICKS(10000));
}

static esp_err_t try_sta_connect_attempt(const char *ssid, const char *pass,
                                         wifi_band_mode_t band_mode, uint8_t ch_hint,
                                         bool wpa2_compat_fallback, int max_retries,
                                         uint32_t wait_ms)
{
    wifi_config_t sta_cfg = {0};
    snprintf((char *)sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), "%s", ssid);
    snprintf((char *)sta_cfg.sta.password, sizeof(sta_cfg.sta.password), "%s", pass ? pass : "");
    sta_cfg.sta.channel = ch_hint;
    sta_cfg.sta.scan_method = (ch_hint != 0) ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN;
    sta_cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    sta_cfg.sta.threshold.authmode = (pass && pass[0]) ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;

    if (wpa2_compat_fallback) {
        sta_cfg.sta.pmf_cfg.capable = false;
        sta_cfg.sta.pmf_cfg.required = false;
        sta_cfg.sta.disable_wpa3_compatible_mode = 1;
        sta_cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_UNSPECIFIED;
    } else {
        sta_cfg.sta.pmf_cfg.capable = true;
        sta_cfg.sta.pmf_cfg.required = false;
        sta_cfg.sta.disable_wpa3_compatible_mode = 0;
        sta_cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    }

    xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED);
    esp_wifi_disconnect();
    xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(300));
    esp_wifi_set_band_mode(band_mode);

    esp_err_t cfg_err = ESP_ERR_WIFI_STATE;
    for (int i = 0; i < 4; ++i) {
        cfg_err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        if (cfg_err != ESP_ERR_WIFI_STATE) {
            break;
        }
        xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED);
        esp_wifi_disconnect();
        xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(150));
    }
    if (cfg_err == ESP_ERR_WIFI_STATE) {
        esp_wifi_stop();
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_wifi_start();
        esp_wifi_set_band_mode(band_mode);
        cfg_err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
    }
    if (cfg_err != ESP_OK) {
        ESP_LOGW(TAG, "STA config skipped (%s)", esp_err_to_name(cfg_err));
        return ESP_FAIL;
    }
    esp_wifi_set_ps(WIFI_PS_NONE);

    s_connect_retries = 0;
    s_max_connect_retries = max_retries;
    s_last_disc_reason = 0;
    xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_GOT_IP | C5_WIFI_BIT_FAILED | C5_WIFI_BIT_DISCONNECTED);
    s_connecting = true;

    ESP_LOGI(TAG, "STA connect attempt: ssid='%s' band=%s ch=%u mode=%s",
             ssid,
             band_mode == WIFI_BAND_MODE_5G_ONLY ? "5G" : "2.4G",
             (unsigned)ch_hint,
             wpa2_compat_fallback ? "WPA2-fallback" : "WPA2/WPA3-H2E");
    esp_wifi_connect();

    EventBits_t bits = xEventGroupWaitBits(s_wifi_ev,
                                           C5_WIFI_BIT_GOT_IP | C5_WIFI_BIT_FAILED,
                                           pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(wait_ms));
    s_connecting = false;
    if ((bits & C5_WIFI_BIT_GOT_IP) != 0) {
        return ESP_OK;
    }
    xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED);
    esp_wifi_disconnect();
    xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(400));
    return ESP_FAIL;
}

static uint32_t remaining_budget_ms(int64_t deadline_us, uint32_t cap_ms)
{
    if (deadline_us <= 0) {
        return cap_ms;
    }
    int64_t rem_ms = (deadline_us - esp_timer_get_time()) / 1000LL;
    if (rem_ms < 1500) {
        return 0;
    }
    return (rem_ms < (int64_t)cap_ms) ? (uint32_t)rem_ms : cap_ms;
}

static esp_err_t connect_wifi_credentials(const char *ssid, const char *pass, uint32_t timeout_ms)
{
    int64_t deadline_us = (timeout_ms > 0) ? (esp_timer_get_time() + (int64_t)timeout_ms * 1000LL) : 0;
    s_suppress_auto_reconnect = true;
    esp_err_t res = ESP_FAIL;

    // Stop any in-flight scan and disable SoftAP so STA has exclusive 2.4/5 GHz channel agility.
    if (s_scanning) {
        s_scan_stage = 0;
        s_scanning = false;
        esp_wifi_scan_stop();
    }
    xEventGroupClearBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED);
    esp_wifi_disconnect();
    xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(250));
    if (s_ap_active) {
        s_ap_active = false;
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        vTaskDelay(pdMS_TO_TICKS(60));
    }

    uint8_t ch_5g = 0;
    uint8_t ch_2g = 0;
    for (int i = 0; i < s_scan_count; ++i) {
        if (strcmp(s_scan_cache[i].ssid, ssid) == 0) {
            ch_5g = s_scan_cache[i].ch_5g;
            ch_2g = s_scan_cache[i].ch_2g;
            break;
        }
    }
    if (ch_5g == 0 && ch_2g == 0) {
        uint8_t saved_ch = nvs_load_wifi_channel();
        if (saved_ch >= 36) {
            ch_5g = saved_ch;
        } else if (saved_ch >= 1) {
            ch_2g = saved_ch;
        }
    }

    bool has_pass = (pass && pass[0] != '\0');
    uint32_t budget = 0;

    if (ch_5g != 0) {
        budget = remaining_budget_ms(deadline_us, 10000);
        if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_5G_ONLY, ch_5g, false, 2, budget) == ESP_OK) {
            nvs_save_wifi_channel(c5_ha_get_wifi_channel());
            res = ESP_OK;
            goto done;
        }
        if (has_pass && s_last_disc_reason != WIFI_REASON_NO_AP_FOUND) {
            budget = remaining_budget_ms(deadline_us, 8000);
            if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_5G_ONLY, ch_5g, true, 1, budget) == ESP_OK) {
                nvs_save_wifi_channel(c5_ha_get_wifi_channel());
                res = ESP_OK;
                goto done;
            }
        } else if (s_last_disc_reason == WIFI_REASON_NO_AP_FOUND) {
            budget = remaining_budget_ms(deadline_us, 9000);
            if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_5G_ONLY, 0, false, 1, budget) == ESP_OK) {
                nvs_save_wifi_channel(c5_ha_get_wifi_channel());
                res = ESP_OK;
                goto done;
            }
        }
    }

    if (ch_2g != 0) {
        budget = remaining_budget_ms(deadline_us, 8500);
        if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_2G_ONLY, ch_2g, false, 2, budget) == ESP_OK) {
            nvs_save_wifi_channel(c5_ha_get_wifi_channel());
            res = ESP_OK;
            goto done;
        }
        if (has_pass && s_last_disc_reason != WIFI_REASON_NO_AP_FOUND) {
            budget = remaining_budget_ms(deadline_us, 6500);
            if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_2G_ONLY, ch_2g, true, 1, budget) == ESP_OK) {
                nvs_save_wifi_channel(c5_ha_get_wifi_channel());
                res = ESP_OK;
                goto done;
            }
        } else if (s_last_disc_reason == WIFI_REASON_NO_AP_FOUND) {
            budget = remaining_budget_ms(deadline_us, 7000);
            if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_2G_ONLY, 0, false, 1, budget) == ESP_OK) {
                nvs_save_wifi_channel(c5_ha_get_wifi_channel());
                res = ESP_OK;
                goto done;
            }
        }
    }

    if (ch_5g == 0 && ch_2g == 0) {
        budget = remaining_budget_ms(deadline_us, 8500);
        if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_5G_ONLY, 0, false, 1, budget) == ESP_OK) {
            nvs_save_wifi_channel(c5_ha_get_wifi_channel());
            res = ESP_OK;
            goto done;
        }
        budget = remaining_budget_ms(deadline_us, 7000);
        if (budget > 0 && try_sta_connect_attempt(ssid, pass, WIFI_BAND_MODE_2G_ONLY, 0, false, 1, budget) == ESP_OK) {
            nvs_save_wifi_channel(c5_ha_get_wifi_channel());
            res = ESP_OK;
            goto done;
        }
    }

    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
done:
    s_suppress_auto_reconnect = false;
    return res;
}

static bool is_builtin_wifi_diag_idx(int idx)
{
    return (idx == s_idx_band || idx == s_idx_chan || idx == s_idx_rssi ||
            idx == s_idx_disc || idx == s_idx_uptime);
}

static void publish_wifi_telemetry(void)
{
    if (s_cfg.skip_wifi || !s_wifi_connected) {
        return;
    }
    uint8_t ch_num = c5_ha_get_wifi_channel();
    c5_ha_set_sensor_text(s_idx_band, ch_num >= 36 ? "5 GHz" : (ch_num > 0 ? "2.4 GHz" : "unknown"), NULL);
    c5_ha_set_sensor_float(s_idx_chan, (float)ch_num);
    c5_ha_set_sensor_float(s_idx_rssi, (float)c5_ha_get_wifi_rssi());
    c5_ha_set_sensor_float(s_idx_disc, (float)s_disconnects);
    c5_ha_set_sensor_float(s_idx_uptime, (float)(esp_timer_get_time() / 1000000ULL));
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
    if (s_cfg.ble_proxy) {
        cJSON_AddBoolToObject(doc, "ble_proxy", true);
    }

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

static esp_err_t http_state_handler(httpd_req_t *req)
{
    uint8_t ch_num = c5_ha_get_wifi_channel();
    cJSON *doc = cJSON_CreateObject();
    cJSON_AddStringToObject(doc, "ip", s_ip_str);
    cJSON_AddNumberToObject(doc, "channel", ch_num);
    cJSON_AddStringToObject(doc, "band", ch_num >= 36 ? "5 GHz" : (ch_num > 0 ? "2.4 GHz" : "SoftAP"));
    cJSON_AddNumberToObject(doc, "rssi", c5_ha_get_wifi_rssi());
    cJSON_AddBoolToObject(doc, "ws", c5_ha_is_ws_connected());
    cJSON_AddNumberToObject(doc, "uptime", (double)(esp_timer_get_time() / 1000000ULL));
    cJSON_AddNumberToObject(doc, "disconnects", s_disconnects);

    cJSON *arr = cJSON_AddArrayToObject(doc, "entities");
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_entity_count; ++i) {
        if (is_builtin_wifi_diag_idx(i)) {
            continue;
        }
        const c5_entity_t *e = &s_entities[i];
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "id", e->id);
        cJSON_AddStringToObject(it, "name", e->name);
        if (e->kind == ENT_SWITCH) {
            cJSON_AddStringToObject(it, "kind", "switch");
            cJSON_AddBoolToObject(it, "on", e->sw_val);
        } else {
            cJSON_AddStringToObject(it, "kind", "sensor");
            char vbuf[112];
            if (e->kind == ENT_SENSOR_TEXT) {
                snprintf(vbuf, sizeof(vbuf), "%s", e->has_val ? e->text_val : "--");
            } else if (!e->has_val) {
                snprintf(vbuf, sizeof(vbuf), "--");
            } else if (e->unit[0]) {
                snprintf(vbuf, sizeof(vbuf), "%.*f %s", e->precision, e->num_val, e->unit);
            } else {
                snprintf(vbuf, sizeof(vbuf), "%.*f", e->precision, e->num_val);
            }
            cJSON_AddStringToObject(it, "val", vbuf);
        }
        cJSON_AddItemToArray(arr, it);
    }
    xSemaphoreGive(s_mtx);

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

static esp_err_t http_switch_post_handler(httpd_req_t *req)
{
    char body[192] = {0};
    int r = httpd_req_recv(req, body, sizeof(body) - 1);
    if (r <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty body");
        return ESP_FAIL;
    }
    char id[48] = {0};
    char cmd[24] = {0};
    form_get_field(body, "id", id, sizeof(id));
    form_get_field(body, "cmd", cmd, sizeof(cmd));
    if (!dispatch_switch_command(id, cmd[0] ? cmd : "toggle", NULL)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown switch");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"ok\":true}");
    return ESP_OK;
}

static esp_err_t http_root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    char *chunk = calloc(1, 2560);
    if (!chunk) {
        httpd_resp_send_500(req);
        return ESP_ERR_NO_MEM;
    }
    uint8_t ch_num = c5_ha_get_wifi_channel();
    const char *band_s = ch_num >= 36 ? "5 GHz" : (ch_num > 0 ? "2.4 GHz" : "SoftAP");
    bool ws_ok = c5_ha_is_ws_connected();
    uint32_t up_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);

    snprintf(chunk, 2560,
             "<!DOCTYPE html><html><head><meta charset='UTF-8'>"
             "<meta name='viewport' content='width=device-width,initial-scale=1'>"
             "<title>%s</title>"
             "<style>body{font-family:-apple-system,BlinkMacSystemFont,sans-serif;background:#0b1220;color:#f1f5f9;padding:20px;max-width:680px;margin:auto}"
             ".card{background:#111c33;border:1px solid #1e2f52;border-radius:12px;padding:16px;margin-bottom:16px}"
             "h1{font-size:1.35rem;color:#3dd68c;margin:0 0 12px}h2{font-size:.98rem;color:#38bdf8;margin:0 0 10px}"
             ".row{display:flex;justify-content:space-between;align-items:center;padding:8px 0;border-bottom:1px solid #1e293b;font-size:.9rem;gap:12px}"
             ".row:last-child{border-bottom:none}"
             ".badge{padding:3px 9px;border-radius:999px;font-size:.78rem;font-weight:600}"
             ".ok{background:rgba(16,185,129,.18);color:#34d399}.wait{background:rgba(245,158,11,.16);color:#fbbf24}"
             "input,button{width:100%%;padding:10px;border-radius:8px;border:1px solid #334155;background:#0f172a;color:#fff;margin-top:8px;box-sizing:border-box}"
             "button{background:#10b981;color:#06281e;font-weight:700;border:none;cursor:pointer}"
             "button.tgl{width:auto;margin:0;padding:5px 16px;border-radius:999px;font-size:.82rem;font-weight:700;border:1px solid #334155;transition:.15s}"
             "button.tgl.on{background:#10b981;color:#052e16;border-color:#10b981}button.tgl.off{background:#1e293b;color:#cbd5e1}</style></head><body>"
             "<h1>%s</h1><div class='card'><h2>Network &amp; Home Assistant Status</h2>"
             "<div class='row'><span>Device ID</span><span>%s (%s)</span></div>"
             "<div class='row'><span>Wi-Fi Link</span><span id='st-link'>%s · %s · CH%u · %d dBm</span></div>"
             "<div class='row'><span>Home Assistant (:81/ws)</span><span id='st-ws' class='badge %s'>%s</span></div>"
             "<div class='row'><span>Uptime / Disconnects</span><span id='st-up'>%us · %u</span></div></div>",
             s_friendly_name, s_friendly_name, s_device_id, s_mac_str,
             s_ip_str, band_s, (unsigned)ch_num, (int)c5_ha_get_wifi_rssi(),
             ws_ok ? "ok" : "wait", ws_ok ? "Connected" : "Waiting for Seeed HA Discovery",
             (unsigned)up_s, (unsigned)s_disconnects);
    httpd_resp_sendstr_chunk(req, chunk);

    httpd_resp_sendstr_chunk(req, "<div class='card'><h2>Controls &amp; Role Entities</h2><div id='ent-list'>");
    int shown = 0;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_entity_count; ++i) {
        if (is_builtin_wifi_diag_idx(i)) {
            continue;
        }
        const c5_entity_t *e = &s_entities[i];
        shown++;
        if (e->kind == ENT_SWITCH) {
            snprintf(chunk, 2560,
                     "<div class='row'><span>%s</span>"
                     "<button type='button' class='tgl %s' onclick=\"toggleSw('%s',this)\">%s</button></div>",
                     e->name, e->sw_val ? "on" : "off", e->id, e->sw_val ? "ON" : "OFF");
        } else if (e->kind == ENT_SENSOR_TEXT) {
            snprintf(chunk, 2560, "<div class='row'><span>%s</span><span>%s</span></div>",
                     e->name, e->has_val ? e->text_val : "--");
        } else if (!e->has_val) {
            snprintf(chunk, 2560, "<div class='row'><span>%s</span><span>--</span></div>", e->name);
        } else {
            snprintf(chunk, 2560, "<div class='row'><span>%s</span><span>%.*f%s%s</span></div>",
                     e->name, e->precision, e->num_val, e->unit[0] ? " " : "", e->unit);
        }
        httpd_resp_sendstr_chunk(req, chunk);
    }
    xSemaphoreGive(s_mtx);
    if (shown == 0) {
        httpd_resp_sendstr_chunk(req, "<div class='row'><span>Status</span><span>Ready</span></div>");
    }
    free(chunk);
    httpd_resp_sendstr_chunk(req, "</div></div>");

    if (s_cfg.extra_html_panel) {
        httpd_resp_sendstr_chunk(req, s_cfg.extra_html_panel);
    }

    httpd_resp_sendstr_chunk(req,
        "<div class='card'><h2>2.4G / 5G Wi-Fi Setup</h2>"
        "<form method='POST' action='/wifi'>"
        "<input name='ssid' placeholder='2.4G / 5G Wi-Fi SSID' required>"
        "<input name='pass' type='password' placeholder='Wi-Fi Password'>"
        "<button type='submit'>Save &amp; Connect Wi-Fi</button></form></div>"
        "<script>"
        "function esc(s){return String(s).replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
        "async function toggleSw(id,btn){btn.disabled=true;try{await fetch('/switch',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'id='+encodeURIComponent(id)+'&cmd=toggle'});await poll();}finally{btn.disabled=false;}}"
        "async function poll(){try{const r=await fetch('/state',{cache:'no-store'});if(!r.ok)return;const d=await r.json();"
        "document.getElementById('st-link').textContent=d.ip+' · '+d.band+' · CH'+d.channel+' · '+d.rssi+' dBm';"
        "const w=document.getElementById('st-ws');w.className='badge '+(d.ws?'ok':'wait');w.textContent=d.ws?'Connected':'Waiting for Seeed HA Discovery';"
        "document.getElementById('st-up').textContent=Math.floor(d.uptime)+'s · '+d.disconnects;"
        "if(Array.isArray(d.entities)&&d.entities.length){document.getElementById('ent-list').innerHTML=d.entities.map(e=>e.kind==='switch'"
        "?'<div class=\"row\"><span>'+esc(e.name)+'</span><button type=\"button\" class=\"tgl '+(e.on?'on':'off')+'\" onclick=\"toggleSw(\\''+esc(e.id)+'\\',this)\">'+(e.on?'ON':'OFF')+'</button></div>'"
        ":'<div class=\"row\"><span>'+esc(e.name)+'</span><span>'+esc(e.val)+'</span></div>').join('');}}catch(_){}}"
        "setInterval(poll,2000);"
        "</script></body></html>");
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
                            "<h2>Saved! Connecting to Wi-Fi...</h2><p><a href='/' style='color:#38bdf8'>Back</a></p></body></html>");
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
    char *resp = calloc(1, 2048);
    if (!resp) {
        httpd_resp_send_500(req);
        return ESP_ERR_NO_MEM;
    }
    strcpy(resp, "OK");
    esp_err_t err = s_cfg.on_http_post(req->uri, body, resp, 2048, s_cfg.user_ctx);
    if (resp[0] == '{' || resp[0] == '[') {
        httpd_resp_set_type(req, "application/json");
    } else if (resp[0] == '<') {
        httpd_resp_set_type(req, "text/html; charset=utf-8");
    } else {
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
    }
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "400 Bad Request");
    }
    httpd_resp_sendstr(req, resp);
    free(resp);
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
            const httpd_uri_t u_root  = {.uri = "/", .method = HTTP_GET, .handler = http_root_handler};
            const httpd_uri_t u_info  = {.uri = "/info", .method = HTTP_GET, .handler = http_info_handler};
            const httpd_uri_t u_state = {.uri = "/state", .method = HTTP_GET, .handler = http_state_handler};
            const httpd_uri_t u_sw    = {.uri = "/switch", .method = HTTP_POST, .handler = http_switch_post_handler};
            const httpd_uri_t u_wifi  = {.uri = "/wifi", .method = HTTP_POST, .handler = http_wifi_post_handler};
            const httpd_uri_t u_act   = {.uri = "/action", .method = HTTP_POST, .handler = http_action_post_handler};
            httpd_register_uri_handler(s_http, &u_root);
            httpd_register_uri_handler(s_http, &u_info);
            httpd_register_uri_handler(s_http, &u_state);
            httpd_register_uri_handler(s_http, &u_sw);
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
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        if (s_scan_stage == 1) {
            merge_band_scan_records(true, "2.4G");
            if (launch_band_scan_pass(2) == ESP_OK) {
                return;
            }
            finish_two_pass_scan();
        } else if (s_scan_stage == 2) {
            merge_band_scan_records(false, "5G");
            finish_two_pass_scan();
        } else {
            return;
        }
        if (!s_wifi_connected && !s_connecting && !s_improv_active) {
            s_softap_pending = true;
        }
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *disc = (const wifi_event_sta_disconnected_t *)data;
        uint8_t reason = disc ? disc->reason : 0;
        s_last_disc_reason = reason;
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason=%u)", (unsigned)reason);
        if (s_wifi_connected) {
            s_disconnects++;
        }
        s_wifi_connected = false;
        s_app_wifi_ready = false;
        s_got_ip_pending = false;
        xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_DISCONNECTED);
        if (s_cfg.sta_modem_sleep) {
            esp_wifi_set_ps(WIFI_PS_NONE);
        }
        if (s_connecting) {
            if (++s_connect_retries <= s_max_connect_retries) {
                esp_wifi_connect();
            } else {
                xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_FAILED);
            }
        } else if (!s_ap_active && s_has_saved_wifi && !s_suppress_auto_reconnect) {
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
        s_has_saved_wifi = true;
        s_got_ip_pending = true;
        xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_GOT_IP);
    }
}

static void process_pending_got_ip(void)
{
    if (!s_got_ip_pending || !s_wifi_connected) {
        return;
    }
    s_got_ip_pending = false;
    if (s_cfg.sta_modem_sleep) {
        esp_err_t err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not enable Wi-Fi modem sleep: %s", esp_err_to_name(err));
        }
    }
    start_servers_and_mdns();
    publish_wifi_telemetry();
    s_app_wifi_ready = true;
    ESP_LOGI(TAG, "STA online: IP=%s CH=%u RSSI=%d dBm",
             s_ip_str, c5_ha_get_wifi_channel(), (int)c5_ha_get_wifi_rssi());
}

static void improv_send_packet(uint8_t type, const uint8_t *data, uint8_t len)
{
    uint8_t pkt[272];
    pkt[0] = '\n';
    pkt[1] = 'I'; pkt[2] = 'M'; pkt[3] = 'P'; pkt[4] = 'R'; pkt[5] = 'O'; pkt[6] = 'V';
    pkt[7] = 0x01;
    pkt[8] = type;
    pkt[9] = len;
    if (len > 0 && data) {
        memcpy(&pkt[10], data, len);
    }
    uint32_t sum = 0;
    for (size_t i = 1; i < 10U + len; ++i) {
        sum += pkt[i];
    }
    pkt[10 + len] = (uint8_t)(sum & 0xFFU);
    pkt[11 + len] = '\n';
    usb_serial_jtag_write_bytes(pkt, 12 + len, pdMS_TO_TICKS(100));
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
    s_improv_active = true;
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
        xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_READY, pdFALSE, pdFALSE, pdMS_TO_TICKS(5000));
        if (s_scanning) {
            xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_SCAN_DONE, pdFALSE, pdFALSE, pdMS_TO_TICKS(7000));
        }
        if (s_scan_count == 0) {
            start_fast_scan_async(false);
            xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_SCAN_DONE, pdFALSE, pdFALSE, pdMS_TO_TICKS(6500));
        } else if ((esp_timer_get_time() - s_scan_ts_us) > 45000000LL) {
            start_fast_scan_async(false);
            xEventGroupWaitBits(s_wifi_ev, C5_WIFI_BIT_SCAN_DONE, pdFALSE, pdFALSE, pdMS_TO_TICKS(6500));
        }
        for (int i = 0; i < s_scan_count; ++i) {
            char rssi_s[12];
            snprintf(rssi_s, sizeof(rssi_s), "%d", s_scan_cache[i].rssi);
            const char *auth = s_scan_cache[i].secured ? "YES" : "NO";
            const char *row[3] = {s_scan_cache[i].ssid, rssi_s, auth};
            improv_send_rpc_strings(0x04, row, 3);
            if ((i & 3) == 3) {
                vTaskDelay(pdMS_TO_TICKS(4));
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

        if (connect_wifi_credentials(ssid, pass, 22000) == ESP_OK) {
            nvs_save_wifi(ssid, pass);
            s_got_ip_pending = false;

            st = 0x04;
            improv_send_packet(0x01, &st, 1);
            char url[32];
            snprintf(url, sizeof(url), "http://%s", s_ip_str);
            const char *urls[1] = {url};
            improv_send_rpc_strings(0x01, urls, 1);
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(150));

            if (s_cfg.sta_modem_sleep) {
                esp_err_t err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "Could not enable Wi-Fi modem sleep: %s", esp_err_to_name(err));
                }
            }
            start_servers_and_mdns();
            publish_wifi_telemetry();
            s_app_wifi_ready = true;
            ESP_LOGI(TAG, "STA online via Improv: %s (CH%u, %d dBm)",
                     url, c5_ha_get_wifi_channel(), (int)c5_ha_get_wifi_rssi());
        } else {
            uint8_t err = 0x03;
            improv_send_packet(0x02, &err, 1);
            st = 0x02;
            improv_send_packet(0x01, &st, 1);
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
        }
    }
}

static void housekeep_and_usb_task(void *arg)
{
    (void)arg;
    usb_serial_jtag_driver_config_t ucfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ucfg.rx_buffer_size = 1024;
    ucfg.tx_buffer_size = 4096;
    usb_serial_jtag_driver_install(&ucfg);
    usb_serial_jtag_vfs_use_driver();

    uint8_t rx_ring[300];
    size_t rx_len = 0;
    static char line_buf[640];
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

        if (s_got_ip_pending) {
            process_pending_got_ip();
        } else if (s_softap_pending && !s_wifi_connected && !s_connecting && !s_scanning && !s_improv_active) {
            s_softap_pending = false;
            start_softap_portal();
        }

        ++tick;
        // Announce Improv Ready every 1s once Wi-Fi stack is ready so esp-web-tools auto-opens Wi-Fi setup.
        if (!s_cfg.skip_wifi && (xEventGroupGetBits(s_wifi_ev) & C5_WIFI_BIT_READY) != 0 &&
            !s_wifi_connected && !s_connecting && tick <= 400 && (tick % 20) == 1) {
            uint8_t st = 0x02;
            improv_send_packet(0x01, &st, 1);
        }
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

        if (!s_cfg.skip_wifi && s_wifi_connected && (tick % 100) == 0) { // every 5s
            publish_wifi_telemetry();
        }
    }
}

bool c5_ha_is_wifi_connected(void) { return s_wifi_connected && s_app_wifi_ready; }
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

    // Start USB Improv listener first so esp-web-tools auto-opens Wi-Fi setup right after flashing.
    xTaskCreate(housekeep_and_usb_task, "c5_ha_usb", 8192, NULL, 5, NULL);

    if (!s_cfg.skip_wifi) {
#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE && (CONFIG_IEEE802154_ENABLED || CONFIG_OPENTHREAD_ENABLED)
        esp_coex_wifi_i154_enable();
#endif
        s_idx_band   = c5_ha_add_text_sensor("wifi_band", "Wi-Fi Band", "mdi:access-point");
        s_idx_chan   = c5_ha_add_sensor("wifi_channel", "Wi-Fi Channel", NULL, "", 0, "mdi:wifi-cog");
        s_idx_rssi   = c5_ha_add_sensor("wifi_signal", "Wi-Fi Signal", "signal_strength", "dBm", 0, "mdi:wifi");
        s_idx_disc   = c5_ha_add_sensor("wifi_disconnects", "Wi-Fi Disconnects", NULL, "", 0, "mdi:wifi-alert");
        s_idx_uptime = c5_ha_add_sensor("uptime", "Uptime", NULL, "s", 0, "mdi:timer-outline");

        s_sta_netif = esp_netif_create_default_wifi_sta();
        wifi_init_config_t winit = WIFI_INIT_CONFIG_DEFAULT();
        winit.nvs_enable = 0;
        ESP_ERROR_CHECK(esp_wifi_init(&winit));
        ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
        ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_start());
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_set_country_code("SG", true);
        esp_wifi_set_max_tx_power(80);
        int8_t txp = 0;
        esp_wifi_get_max_tx_power(&txp);
        ESP_LOGI(TAG, "Wi-Fi radio ready: max_tx_power=%d (%.1f dBm)", (int)txp, txp * 0.25f);

        char ssid[64] = {0};
        char pass[96] = {0};
        if (nvs_load_wifi(ssid, sizeof(ssid), pass, sizeof(pass))) {
            s_has_saved_wifi = true;
            xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_READY);
            ESP_LOGI(TAG, "Connecting saved Wi-Fi SSID: %s", ssid);
            if (connect_wifi_credentials(ssid, pass, 20000) != ESP_OK) {
                ESP_LOGW(TAG, "Initial Wi-Fi connect timed out; starting fast scan + SoftAP");
                start_fast_scan_async(false);
            }
        } else {
            start_fast_scan_async(false);
            xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_READY);
        }
    } else {
        xEventGroupSetBits(s_wifi_ev, C5_WIFI_BIT_READY);
    }

    return ESP_OK;
}
