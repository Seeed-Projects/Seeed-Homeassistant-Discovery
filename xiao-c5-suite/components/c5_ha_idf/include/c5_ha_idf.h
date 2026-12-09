#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

#define C5_LED_GPIO   27
#define C5_BOOT_GPIO  28

typedef void (*c5_ha_switch_cb_t)(const char *id, bool state, void *ctx);
typedef void (*c5_ha_state_cb_t)(const char *entity_id, const char *state, void *ctx);
typedef void (*c5_ha_usb_line_cb_t)(const char *line, void *ctx);
typedef esp_err_t (*c5_ha_http_post_cb_t)(const char *uri, const char *body, char *resp_buf, size_t resp_cap, void *ctx);

typedef struct {
    const char *role_slug;
    const char *friendly_name;
    const char *model;
    const char *version;
    bool sta_5g_only;
    bool sta_modem_sleep;
    bool enable_ipv6;
    bool skip_wifi;
    bool ble_proxy;
    c5_ha_state_cb_t on_ha_state;
    c5_ha_usb_line_cb_t on_usb_line;
    c5_ha_http_post_cb_t on_http_post;
    const char *extra_html_panel;
    void *user_ctx;
} c5_ha_config_t;

esp_err_t c5_ha_init(const c5_ha_config_t *cfg);
esp_netif_t *c5_ha_get_sta_netif(void);
bool c5_ha_is_wifi_connected(void);
bool c5_ha_is_ws_connected(void);
uint8_t c5_ha_get_wifi_channel(void);
int8_t c5_ha_get_wifi_rssi(void);
const char *c5_ha_get_ip_str(void);
const char *c5_ha_get_mac_str(void);
void c5_ha_set_led_override(int mode); // -1: auto, 0: off, 1: solid on, 2: blink

int c5_ha_add_sensor(const char *id, const char *name, const char *device_class,
                     const char *unit, int precision, const char *icon);
int c5_ha_add_text_sensor(const char *id, const char *name, const char *icon);
int c5_ha_add_switch(const char *id, const char *name, const char *icon,
                     bool initial_state, c5_ha_switch_cb_t cb, void *ctx);

void c5_ha_set_sensor_float(int idx, float value);
void c5_ha_set_sensor_float_attrs(int idx, float value, const char *attrs_json_obj);
void c5_ha_set_sensor_text(int idx, const char *text, const char *attrs_json_obj);
void c5_ha_set_switch_state(int idx, bool state);
void c5_ha_broadcast_discovery(void);
void c5_ha_register_subdevice(const char *id, const char *entity_prefix,
                              const char *name, const char *model, const char *manufacturer);

esp_err_t c5_ha_send_entity_action(const char *action, const char *ha_entity_id);
bool c5_ha_send_raw_json(const char *json_str);

#ifdef __cplusplus
}
#endif
