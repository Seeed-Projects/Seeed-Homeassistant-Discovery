#include <math.h>
#include <stdio.h>
#include <string.h>
#include "c5_ha_idf.h"
#include "device_profiles/device_profile.h"
#include "esp_coexist.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_zigbee_core.h"
#include "aps/esp_zigbee_aps.h"
#include "zcl/esp_zigbee_zcl_power_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#define TAG "t1_zb_5g_gw"
#define GW_ENDPOINT        1
#define ZB_CHANNEL_MASK    (1UL << 20)
#define MAX_ZB_DEVICES     12
#define PERMIT_JOIN_SEC    600
#define PERMIT_LEASE_SEC   254
#define PERMIT_RENEW_SEC   240
#define DISCOVERY_ATTEMPTS 3
#define DISCOVERY_RETRY_MS 5000
#define BATTERY_RETRY_US   (30000000LL)
#define BATTERY_REFRESH_US (3600000000LL)
#define NVS_NS             "zb_gw"

typedef struct {
    bool used;
    uint16_t short_addr;
    uint16_t entity_tag;
    uint8_t endpoint;
    esp_zb_ieee_addr_t ieee;
    uint16_t caps;
    char model[24];
    char manufacturer[24];
    const zigbee_device_profile_t *profile;
    uint8_t battery_endpoint;
    uint8_t pending_switch_endpoint;
    int64_t last_battery_read_us;
    int64_t last_profile_read_us;
    bool battery_received;
    int64_t last_join_us;
    uint8_t discovery_attempts;
    bool discovery_complete;
    uint8_t action_endpoint;
    bool action_binding;
    bool action_bound;
    bool action_received;
    unsigned action_sequence;
    unsigned single_count;
    unsigned double_count;
    unsigned triple_count;
    unsigned long_count;
    button_frame_cache_t button_frames;
    int idx_sw;
    int idx_temp;
    int idx_hum;
    int idx_press;
    int idx_illum;
    int idx_occ;
    int idx_ias;
    int idx_batt;
    int idx_batt_voltage;
    int idx_act;
} zb_dev_t;

typedef struct {
    uint16_t short_addr;
    uint8_t endpoint;
    uint8_t reserved;
    uint16_t caps;
    esp_zb_ieee_addr_t ieee;
    char model[24];
} zb_dev_store_t;

typedef struct {
    zb_dev_store_t device;
    uint16_t entity_tag;
    uint8_t battery_endpoint;
    char manufacturer[24];
} zb_dev_store_v2_t;

static zb_dev_t s_devs[MAX_ZB_DEVICES];
static int s_sw_permit = -1;
static int s_idx_ch = -1;
static int s_idx_cnt = -1;
static int s_idx_last = -1;
static volatile bool s_zb_ready = false;
static int64_t s_permit_until_us;
static int64_t s_permit_refresh_us;

static void save_devices_nvs(void)
{
    zb_dev_store_v2_t blob[MAX_ZB_DEVICES];
    memset(blob, 0, sizeof(blob));
    int count = 0;
    for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
        if (!s_devs[i].used) continue;
        const zb_dev_t *d = &s_devs[i];
        zb_dev_store_v2_t *stored = &blob[count];
        stored->device.short_addr = d->short_addr;
        stored->device.endpoint = d->endpoint;
        stored->device.caps = d->caps;
        memcpy(stored->device.ieee, d->ieee, sizeof(esp_zb_ieee_addr_t));
        snprintf(stored->device.model, sizeof(stored->device.model), "%s", d->model);
        stored->entity_tag = d->entity_tag;
        stored->battery_endpoint = d->battery_endpoint;
        snprintf(stored->manufacturer, sizeof(stored->manufacturer), "%s", d->manufacturer);
        count++;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (count > 0) {
            nvs_set_blob(h, "devs_v2", blob, sizeof(blob[0]) * count);
        }
        nvs_commit(h);
        nvs_close(h);
    }
}

static void on_zb_switch_cmd(const char *id, bool state, void *ctx)
{
    (void)id;
    int slot = (int)(intptr_t)ctx;
    if (!s_zb_ready || slot < 0 || slot >= MAX_ZB_DEVICES || !s_devs[slot].used ||
        !(s_devs[slot].caps & CAP_ONOFF) || s_devs[slot].short_addr >= 0xFFF8) {
        if (slot >= 0 && slot < MAX_ZB_DEVICES && s_devs[slot].idx_sw >= 0) {
            c5_ha_set_switch_state(s_devs[slot].idx_sw, false);
        }
        return;
    }
    zb_dev_t *d = &s_devs[slot];
    esp_zb_zcl_on_off_cmd_t cmd = {0};
    cmd.zcl_basic_cmd.dst_addr_u.addr_short = d->short_addr;
    cmd.zcl_basic_cmd.dst_endpoint = d->endpoint ? d->endpoint : 1;
    cmd.zcl_basic_cmd.src_endpoint = GW_ENDPOINT;
    cmd.address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
    cmd.on_off_cmd_id = state ? ESP_ZB_ZCL_CMD_ON_OFF_ON_ID : ESP_ZB_ZCL_CMD_ON_OFF_OFF_ID;

    esp_zb_lock_acquire(portMAX_DELAY);
    esp_zb_zcl_on_off_cmd_req(&cmd);
    esp_zb_lock_release();
    c5_ha_set_switch_state(d->idx_sw, state);
}

static bool has_ieee_address(const uint8_t *ieee)
{
    static const esp_zb_ieee_addr_t empty = {0};
    return ieee && memcmp(ieee, empty, sizeof(empty)) != 0;
}

static void publish_subdevice(const zb_dev_t *d)
{
    if (!has_ieee_address(d->ieee)) return;

    char id[17], prefix[9], name[64];
    for (size_t i = 0; i < sizeof(d->ieee); ++i) {
        snprintf(id + 2 * i, 3, "%02X", d->ieee[sizeof(d->ieee) - 1 - i]);
    }
    snprintf(prefix, sizeof(prefix), "zb_%04X_", d->entity_tag);
    const char *manufacturer = d->profile->display_manufacturer ? d->profile->display_manufacturer : d->manufacturer;
    if (d->profile->display_name) {
        snprintf(name, sizeof(name), "%s", d->profile->display_name);
    } else if (d->model[0] && manufacturer[0]) {
        snprintf(name, sizeof(name), "%s %s", manufacturer, d->model);
    } else if (d->model[0]) {
        snprintf(name, sizeof(name), "%s", d->model);
    } else {
        snprintf(name, sizeof(name), "Zigbee Device %04X", d->entity_tag);
    }
    c5_ha_register_subdevice(id, prefix, name, d->model, manufacturer);
}

static void ensure_cap_entity(int slot, uint16_t cap)
{
    zb_dev_t *d = &s_devs[slot];
    cap = zigbee_device_capabilities(d->profile, d->endpoint, d->caps | cap);
    publish_subdevice(d);
    char tag[8], id[36], nm[44];
    snprintf(tag, sizeof(tag), "%04X", d->entity_tag);

    if ((cap & CAP_ONOFF) && d->idx_sw < 0) {
        snprintf(id, sizeof(id), "zb_%s_sw", tag);
        snprintf(nm, sizeof(nm), "ZB %s Switch", tag);
        d->idx_sw = c5_ha_add_switch(id, nm, "mdi:power-socket-eu", false, on_zb_switch_cmd, (void *)(intptr_t)slot);
    }
    if ((cap & CAP_TEMP) && d->idx_temp < 0) {
        snprintf(id, sizeof(id), "zb_%s_temp", tag);
        snprintf(nm, sizeof(nm), "ZB %s Temperature", tag);
        d->idx_temp = c5_ha_add_sensor(id, nm, "temperature", "°C", 1, "mdi:thermometer");
    }
    if ((cap & CAP_HUM) && d->idx_hum < 0) {
        snprintf(id, sizeof(id), "zb_%s_hum", tag);
        snprintf(nm, sizeof(nm), "ZB %s Humidity", tag);
        d->idx_hum = c5_ha_add_sensor(id, nm, "humidity", "%", 1, "mdi:water-percent");
    }
    if ((cap & CAP_PRESS) && d->idx_press < 0) {
        snprintf(id, sizeof(id), "zb_%s_press", tag);
        snprintf(nm, sizeof(nm), "ZB %s Pressure", tag);
        d->idx_press = c5_ha_add_sensor(id, nm, "atmospheric_pressure", "hPa", 1, "mdi:gauge");
    }
    if ((cap & CAP_ILLUM) && d->idx_illum < 0) {
        snprintf(id, sizeof(id), "zb_%s_lux", tag);
        snprintf(nm, sizeof(nm), "ZB %s Illuminance", tag);
        d->idx_illum = c5_ha_add_sensor(id, nm, "illuminance", "lx", 0, "mdi:brightness-6");
    }
    if ((cap & CAP_OCC) && d->idx_occ < 0) {
        snprintf(id, sizeof(id), "zb_%s_motion", tag);
        snprintf(nm, sizeof(nm), "ZB %s Motion", tag);
        d->idx_occ = c5_ha_add_sensor(id, nm, NULL, "", 0, "mdi:motion-sensor");
    }
    if ((cap & CAP_IAS) && d->idx_ias < 0) {
        snprintf(id, sizeof(id), "zb_%s_contact", tag);
        snprintf(nm, sizeof(nm), "ZB %s Contact", tag);
        d->idx_ias = c5_ha_add_sensor(id, nm, NULL, "", 0, "mdi:door-open");
    }
    if ((cap & CAP_BATT) && d->idx_batt < 0) {
        snprintf(id, sizeof(id), "zb_%s_batt", tag);
        snprintf(nm, sizeof(nm), "ZB %s Battery", tag);
        d->idx_batt = c5_ha_add_sensor(id, nm, "battery", "%", 0, "mdi:battery");
    }
    if ((cap & CAP_BATT_VOLTAGE) && d->idx_batt_voltage < 0) {
        snprintf(id, sizeof(id), "zb_%s_batt_v", tag);
        snprintf(nm, sizeof(nm), "ZB %s Battery Voltage", tag);
        d->idx_batt_voltage = c5_ha_add_sensor(id, nm, "voltage", "V", 1, "mdi:battery");
    }
    if ((cap & CAP_ACTION) && d->idx_act < 0) {
        snprintf(id, sizeof(id), "zb_%s_action", tag);
        const char *label = d->profile->action_label ? d->profile->action_label : "ZB";
        snprintf(nm, sizeof(nm), "%s %s Action", label, tag);
        d->idx_act = c5_ha_add_text_sensor(id, nm, "mdi:gesture-tap-button");
    }
    if (d->caps != cap) {
        d->caps = cap;
        save_devices_nvs();
    }
}

static uint16_t available_entity_tag(uint16_t preferred)
{
    uint16_t tag = (preferred > 0 && preferred < 0xFFF8) ? preferred : 1;
    for (;;) {
        bool used = false;
        for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
            if (s_devs[i].used && s_devs[i].entity_tag == tag) {
                used = true;
                break;
            }
        }
        if (!used) return tag;
        if (++tag >= 0xFFF8) tag = 1;
    }
}

static int find_or_alloc_dev(uint16_t short_addr, const esp_zb_ieee_addr_t ieee)
{
    if (!ieee && (short_addr == 0 || short_addr >= 0xFFF8)) return -1;
    esp_zb_ieee_addr_t resolved = {0};
    if (!ieee && short_addr < 0xFFF8 && esp_zb_ieee_address_by_short(short_addr, resolved) == ESP_OK) {
        ieee = resolved;
    }
    bool ieee_known = has_ieee_address(ieee);
    int match = -1;
    if (ieee_known) {
        for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
            if (s_devs[i].used && memcmp(s_devs[i].ieee, ieee, sizeof(resolved)) == 0) {
                match = i;
                break;
            }
        }
    }
    for (int i = 0; i < MAX_ZB_DEVICES && short_addr < 0xFFF8; ++i) {
        if (i == match || !s_devs[i].used || s_devs[i].short_addr != short_addr) continue;
        if (match < 0 && (!ieee_known || !has_ieee_address(s_devs[i].ieee))) {
            match = i;
        } else if (ieee_known) {
            s_devs[i].short_addr = 0xFFFF;
        }
    }
    if (match >= 0) {
        zb_dev_t *d = &s_devs[match];
        d->short_addr = short_addr;
        if (ieee_known && !has_ieee_address(d->ieee)) {
            memcpy(d->ieee, ieee, sizeof(resolved));
            publish_subdevice(d);
            save_devices_nvs();
        }
        return match;
    }
    for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
        if (!s_devs[i].used) {
            uint16_t tag = available_entity_tag(short_addr);
            memset(&s_devs[i], 0, sizeof(s_devs[i]));
            s_devs[i].used = true;
            s_devs[i].short_addr = short_addr;
            s_devs[i].entity_tag = tag;
            s_devs[i].endpoint = 1;
            s_devs[i].profile = zigbee_device_profile("", "");
            if (ieee) memcpy(s_devs[i].ieee, ieee, sizeof(esp_zb_ieee_addr_t));
            s_devs[i].idx_sw = s_devs[i].idx_temp = s_devs[i].idx_hum = -1;
            s_devs[i].idx_press = s_devs[i].idx_illum = s_devs[i].idx_occ = -1;
            s_devs[i].idx_ias = s_devs[i].idx_batt = s_devs[i].idx_act = -1;
            s_devs[i].idx_batt_voltage = -1;
            return i;
        }
    }
    return -1;
}

static int count_paired_devs(void)
{
    int n = 0;
    for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
        if (s_devs[i].used) n++;
    }
    return n;
}

static void restore_device(const zb_dev_store_t *stored, uint16_t tag,
                           uint8_t battery_endpoint, const char *manufacturer)
{
    int slot = find_or_alloc_dev(stored->short_addr, stored->ieee);
    if (slot < 0) return;

    zb_dev_t *d = &s_devs[slot];
    if (tag) d->entity_tag = tag;
    d->endpoint = stored->endpoint ? stored->endpoint : 1;
    d->battery_endpoint = battery_endpoint;
    snprintf(d->model, sizeof(d->model), "%.*s", (int)sizeof(stored->model) - 1, stored->model);
    snprintf(d->manufacturer, sizeof(d->manufacturer), "%.*s", (int)sizeof(d->manufacturer) - 1, manufacturer);
    d->profile = zigbee_device_profile(d->model, d->manufacturer);
    d->caps = zigbee_device_capabilities(d->profile, d->endpoint, stored->caps);
    if (d->profile->battery_endpoint) d->battery_endpoint = d->profile->battery_endpoint;
    publish_subdevice(d);
    if (d->caps) ensure_cap_entity(slot, d->caps);
}

static void load_devices_nvs(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    union {
        zb_dev_store_t legacy[MAX_ZB_DEVICES];
        zb_dev_store_v2_t current[MAX_ZB_DEVICES];
    } blob;
    size_t size = sizeof(blob.current);
    if (nvs_get_blob(h, "devs_v2", blob.current, &size) == ESP_OK && size % sizeof(blob.current[0]) == 0) {
        for (size_t i = 0; i < size / sizeof(blob.current[0]); ++i) {
            const zb_dev_store_v2_t *stored = &blob.current[i];
            restore_device(&stored->device, stored->entity_tag, stored->battery_endpoint, stored->manufacturer);
        }
    } else {
        size = sizeof(blob.legacy);
        if (nvs_get_blob(h, "devs", blob.legacy, &size) == ESP_OK && size % sizeof(blob.legacy[0]) == 0) {
            for (size_t i = 0; i < size / sizeof(blob.legacy[0]); ++i) {
                restore_device(&blob.legacy[i], 0, 0, "");
            }
        }
    }
    nvs_close(h);
}

static void request_cluster_binding(const zb_dev_t *d, uint8_t endpoint, uint16_t cluster_id,
                                    esp_zb_zdo_bind_callback_t callback, void *ctx)
{
    esp_zb_zdo_bind_req_param_t bind = {0};
    memcpy(bind.src_address, d->ieee, sizeof(esp_zb_ieee_addr_t));
    bind.src_endp = endpoint;
    bind.cluster_id = cluster_id;
    bind.dst_addr_mode = ESP_ZB_ZDO_BIND_DST_ADDR_MODE_64_BIT_EXTENDED;
    esp_zb_get_long_address(bind.dst_address_u.addr_long);
    bind.dst_endp = GW_ENDPOINT;
    bind.req_dst_addr = d->short_addr;
    esp_zb_zdo_device_bind_req(&bind, callback, ctx);
}

static void bind_cluster_to_gw(const zb_dev_t *d, uint16_t cluster_id)
{
    request_cluster_binding(d, d->endpoint, cluster_id, NULL, NULL);
}

static void update_button_ready(int slot)
{
    zb_dev_t *d = &s_devs[slot];
    const zigbee_device_profile_t *profile = d->profile;
    if (!(d->caps & CAP_ACTION) || !profile->decode_command) return;
    if (!d->action_received && (!profile->action_binding_cluster || !d->action_bound)) return;
    d->discovery_complete = true;
    char ev[64];
    snprintf(ev, sizeof(ev), "0x%04X: %.23s actions ready", d->short_addr, d->model);
    c5_ha_set_sensor_text(s_idx_last, ev, NULL);
}

static void on_button_bound(esp_zb_zdp_status_t status, void *ctx)
{
    int slot = (int)(intptr_t)ctx;
    zb_dev_t *d = &s_devs[slot];
    d->action_binding = false;
    if (status == ESP_ZB_ZDP_STATUS_SUCCESS) {
        if (d->profile->action_endpoint && d->action_endpoint != d->profile->action_endpoint) return;
        d->action_bound = true;
        ESP_LOGI(TAG, "Button 0x%04X bound", d->short_addr);
        update_button_ready(slot);
    } else {
        ESP_LOGW(TAG, "Button 0x%04X bind failed: 0x%02X", d->short_addr, status);
    }
}

static void bind_button_actions(int slot, uint8_t endpoint, uint16_t cluster)
{
    zb_dev_t *d = &s_devs[slot];
    if (d->action_binding || d->action_bound || d->action_received || d->short_addr >= 0xFFF8 ||
        !has_ieee_address(d->ieee)) return;
    if (d->profile->action_endpoint) endpoint = d->profile->action_endpoint;
    d->action_endpoint = endpoint;
    d->action_binding = true;
    request_cluster_binding(d, endpoint, cluster, on_button_bound, (void *)(intptr_t)slot);
}

static void write_ias_cie_address(const zb_dev_t *d)
{
    static esp_zb_ieee_addr_t gw_ieee;
    esp_zb_get_long_address(gw_ieee);
    esp_zb_zcl_attribute_t attr = {
        .id = ESP_ZB_ZCL_ATTR_IAS_ZONE_IAS_CIE_ADDRESS_ID,
        .data = {
            .type = ESP_ZB_ZCL_ATTR_TYPE_IEEE_ADDR,
            .size = sizeof(esp_zb_ieee_addr_t),
            .value = gw_ieee,
        },
    };
    esp_zb_zcl_write_attr_cmd_t req = {0};
    req.zcl_basic_cmd.dst_addr_u.addr_short = d->short_addr;
    req.zcl_basic_cmd.dst_endpoint = d->endpoint;
    req.zcl_basic_cmd.src_endpoint = GW_ENDPOINT;
    req.address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
    req.clusterID = ESP_ZB_ZCL_CLUSTER_ID_IAS_ZONE;
    req.attr_number = 1;
    req.attr_field = &attr;
    esp_zb_zcl_write_attr_cmd_req(&req);
}

static void read_attributes(const zb_dev_t *d, uint8_t endpoint, uint16_t cluster,
                            uint16_t *attrs, uint8_t count)
{
    esp_zb_zcl_read_attr_cmd_t req = {0};
    req.zcl_basic_cmd.dst_addr_u.addr_short = d->short_addr;
    req.zcl_basic_cmd.dst_endpoint = endpoint;
    req.zcl_basic_cmd.src_endpoint = GW_ENDPOINT;
    req.address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
    req.clusterID = cluster;
    req.attr_number = count;
    req.attr_field = attrs;
    esp_zb_zcl_read_attr_cmd_req(&req);
}

static void read_basic_model(const zb_dev_t *d)
{
    static uint16_t attrs[] = {
        ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID,
        ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID,
    };
    read_attributes(d, d->endpoint, ESP_ZB_ZCL_CLUSTER_ID_BASIC, attrs, 2);
}

static void configure_device_profile(zb_dev_t *d)
{
    const zigbee_device_read_t *read = &d->profile->commissioning_read;
    if (!read->count || d->action_received || d->short_addr >= 0xFFF8) return;
    const int64_t now = esp_timer_get_time();
    if (d->last_profile_read_us && now - d->last_profile_read_us < DISCOVERY_RETRY_MS * 1000LL) return;

    d->last_profile_read_us = now;
    read_attributes(d, read->endpoint ? read->endpoint : d->endpoint, read->cluster, read->attributes, read->count);
}

static void finish_pending_switch(int slot)
{
    zb_dev_t *d = &s_devs[slot];
    const uint8_t endpoint = d->pending_switch_endpoint;
    d->pending_switch_endpoint = 0;
    if (endpoint && !(d->profile->suppressed_capabilities & CAP_ONOFF)) {
        request_cluster_binding(d, endpoint, ESP_ZB_ZCL_CLUSTER_ID_ON_OFF, NULL, NULL);
        ensure_cap_entity(slot, CAP_ONOFF);
    }
}

static void request_battery_read(zb_dev_t *d)
{
    if (!(d->caps & CAP_BATT) || d->short_addr >= 0xFFF8) return;
    int64_t now = esp_timer_get_time();
    int64_t interval = d->battery_received ? BATTERY_REFRESH_US : BATTERY_RETRY_US;
    if (d->last_battery_read_us && now - d->last_battery_read_us < interval) return;

    static uint16_t attrs[] = {
        ESP_ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID,
        ESP_ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID,
    };
    uint8_t endpoint = d->battery_endpoint ? d->battery_endpoint : d->endpoint;
    read_attributes(d, endpoint, ESP_ZB_ZCL_CLUSTER_ID_POWER_CONFIG, attrs, 2);
    d->last_battery_read_us = now;
}

static void simple_desc_cb(esp_zb_zdp_status_t status, esp_zb_af_simple_desc_1_1_t *desc, void *user_ctx)
{
    int slot = (int)(intptr_t)user_ctx;
    if (status != ESP_ZB_ZDP_STATUS_SUCCESS || !desc || slot < 0 || slot >= MAX_ZB_DEVICES || !s_devs[slot].used) {
        return;
    }
    zb_dev_t *d = &s_devs[slot];
    d->endpoint = desc->endpoint;
    uint16_t caps = 0;

    int out_end = desc->app_input_cluster_count + desc->app_output_cluster_count;
    for (int i = desc->app_input_cluster_count; i < out_end; ++i) {
        if (desc->app_cluster_list[i] == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF) {
            if (!(d->profile->suppressed_capabilities & CAP_ONOFF) || d->profile->action_binding_cluster) {
                bind_button_actions(slot, desc->endpoint, ESP_ZB_ZCL_CLUSTER_ID_ON_OFF);
            }
            break;
        }
    }

    for (int i = 0; i < desc->app_input_cluster_count; ++i) {
        uint16_t cid = desc->app_cluster_list[i];
        switch (cid) {
            case ESP_ZB_ZCL_CLUSTER_ID_ON_OFF:
                if (d->profile->suppressed_capabilities & CAP_ONOFF) break;
                if (desc->app_device_id == ESP_ZB_HA_ON_OFF_SWITCH_DEVICE_ID &&
                    zigbee_device_identity_pending(d->model, d->manufacturer)) {
                    // Scene remotes can advertise On/Off input endpoints during discovery.
                    d->pending_switch_endpoint = desc->endpoint;
                } else {
                    caps |= CAP_ONOFF;
                    bind_cluster_to_gw(d, cid);
                }
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT:
                caps |= CAP_TEMP;
                bind_cluster_to_gw(d, cid);
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT:
                caps |= CAP_HUM;
                bind_cluster_to_gw(d, cid);
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT:
                caps |= CAP_PRESS;
                bind_cluster_to_gw(d, cid);
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_ILLUMINANCE_MEASUREMENT:
                caps |= CAP_ILLUM;
                bind_cluster_to_gw(d, cid);
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING:
                caps |= CAP_OCC;
                bind_cluster_to_gw(d, cid);
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_IAS_ZONE:
                caps |= CAP_IAS;
                write_ias_cie_address(d);
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_POWER_CONFIG:
                caps |= CAP_BATT;
                if (d->profile->battery_endpoint) {
                    d->battery_endpoint = d->profile->battery_endpoint;
                } else {
                    d->battery_endpoint = desc->endpoint;
                    bind_cluster_to_gw(d, cid);
                }
                break;
            case ESP_ZB_ZCL_CLUSTER_ID_MULTI_VALUE:
                caps |= CAP_ACTION;
                bind_cluster_to_gw(d, cid);
                break;
            default:
                break;
        }
    }
    if (caps) {
        ensure_cap_entity(slot, caps);
    }
    read_basic_model(d);
    if (caps & CAP_BATT) request_battery_read(d);
}

static void active_ep_cb(esp_zb_zdp_status_t status, uint8_t ep_count, uint8_t *ep_list, void *user_ctx)
{
    int slot = (int)(intptr_t)user_ctx;
    if (status != ESP_ZB_ZDP_STATUS_SUCCESS || ep_count == 0 || !ep_list || slot < 0 || slot >= MAX_ZB_DEVICES) {
        return;
    }
    for (uint8_t i = 0; i < ep_count && i < 3; ++i) {
        if (ep_list[i] == 242) continue; // Skip Green Power endpoint
        esp_zb_zdo_simple_desc_req_param_t req = {
            .addr_of_interest = s_devs[slot].short_addr,
            .endpoint = ep_list[i],
        };
        esp_zb_zdo_simple_desc_req(&req, simple_desc_cb, user_ctx);
    }
}

static void discover_device(uint8_t slot)
{
    zb_dev_t *d = &s_devs[slot];
    if (d->discovery_complete) return;
    if (d->discovery_attempts >= DISCOVERY_ATTEMPTS) {
        finish_pending_switch(slot);
        ESP_LOGW(TAG, "Device 0x%04X joined; discovery incomplete", d->short_addr);
        if (d->profile->action_binding_cluster && !d->action_bound) {
            char ev[72];
            snprintf(ev, sizeof(ev), "0x%04X: %.23s joined; action binding unconfirmed", d->short_addr, d->model);
            c5_ha_set_sensor_text(s_idx_last, ev, NULL);
        }
        return;
    }
    d->discovery_attempts++;
    d->action_binding = false;
    if (d->profile->commissioning_read.count) {
        configure_device_profile(d);
        request_battery_read(d);
    }
    if (d->profile->action_binding_cluster) {
        // A returning battery button can sleep before it replies to another model read.
        bind_button_actions(slot, d->action_endpoint ? d->action_endpoint : d->endpoint,
                            d->profile->action_binding_cluster);
    }
    esp_zb_zdo_active_ep_req_param_t req = {.addr_of_interest = d->short_addr};
    esp_zb_zdo_active_ep_req(&req, active_ep_cb, (void *)(intptr_t)slot);
    esp_zb_scheduler_alarm(discover_device, slot, DISCOVERY_RETRY_MS);
}

static void on_device_joined(uint16_t short_addr, const esp_zb_ieee_addr_t ieee)
{
    if (short_addr == 0 || short_addr >= 0xFFF8) return;
    int slot = find_or_alloc_dev(short_addr, ieee);
    if (slot < 0) {
        c5_ha_set_sensor_text(s_idx_last, "Device joined; gateway device list is full", NULL);
        return;
    }

    zb_dev_t *d = &s_devs[slot];
    int64_t now = esp_timer_get_time();
    // Authorization and announcement can both arrive for the same join.
    if (d->last_join_us && now - d->last_join_us < 2000000LL) return;
    d->last_join_us = now;
    d->last_battery_read_us = 0;
    d->last_profile_read_us = 0;
    d->pending_switch_endpoint = 0;
    memset(&d->button_frames, 0, sizeof(d->button_frames));
    publish_subdevice(d);
    c5_ha_set_sensor_float(s_idx_cnt, (float)count_paired_devs());
    char ev[64];
    snprintf(ev, sizeof(ev), "Joined 0x%04X", short_addr);
    c5_ha_set_sensor_text(s_idx_last, ev, NULL);
    ESP_LOGI(TAG, "%s", ev);
    save_devices_nvs();

    esp_zb_scheduler_alarm_cancel(discover_device, (uint8_t)slot);
    d->discovery_attempts = 0;
    d->discovery_complete = false;
    d->action_bound = false;
    d->action_received = false;
    discover_device((uint8_t)slot);
    request_battery_read(d);
}

static void recover_restored_device_profiles(void)
{
    for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
        zb_dev_t *d = &s_devs[i];
        if (!d->used || d->short_addr >= 0xFFF8 ||
            (!d->profile->action_binding_cluster && !d->profile->commissioning_read.count &&
             !(d->model[0] && zigbee_device_identity_pending(d->model, d->manufacturer)))) continue;
        discover_device((uint8_t)i);
        request_battery_read(d);
    }
}

static void refresh_device_profile(int slot)
{
    zb_dev_t *d = &s_devs[slot];
    const zigbee_device_profile_t *profile = zigbee_device_profile(d->model, d->manufacturer);
    if (d->profile != profile) {
        d->profile = profile;
        d->last_profile_read_us = 0;
        d->discovery_complete = false;
        d->action_received = false;
        if (profile->action_endpoint && d->action_endpoint != profile->action_endpoint) d->action_bound = false;
    }
    if (profile->battery_endpoint) d->battery_endpoint = profile->battery_endpoint;
    ensure_cap_entity(slot, 0);
    if (zigbee_device_identity_pending(d->model, d->manufacturer)) return;

    finish_pending_switch(slot);
    if (profile->action_binding_cluster) {
        bind_button_actions(slot, d->action_endpoint ? d->action_endpoint : d->endpoint,
                            profile->action_binding_cluster);
    }
    if (profile->commissioning_read.count) {
        configure_device_profile(d);
        request_battery_read(d);
    }
    if ((d->caps & CAP_ACTION) && profile->decode_command) {
        update_button_ready(slot);
    } else if (d->model[0]) {
        d->discovery_complete = true;
    }
}

static void publish_device_values(int slot, const zigbee_device_values_t *values)
{
    zb_dev_t *d = &s_devs[slot];
    if (!values->capabilities) return;
    ensure_cap_entity(slot, values->capabilities);
    if ((values->capabilities & CAP_ONOFF) && (d->caps & CAP_ONOFF)) {
        c5_ha_set_switch_state(d->idx_sw, values->on);
    }
    const struct {
        uint16_t capability;
        int index;
        float value;
    } sensors[] = {
        {CAP_TEMP, d->idx_temp, values->temperature},
        {CAP_HUM, d->idx_hum, values->humidity},
        {CAP_PRESS, d->idx_press, values->pressure},
        {CAP_ILLUM, d->idx_illum, values->illuminance},
        {CAP_OCC, d->idx_occ, values->occupancy},
        {CAP_IAS, d->idx_ias, values->contact},
        {CAP_BATT, d->idx_batt, values->battery},
        {CAP_BATT_VOLTAGE, d->idx_batt_voltage, values->battery_voltage},
    };
    for (size_t i = 0; i < sizeof(sensors) / sizeof(sensors[0]); ++i) {
        if ((values->capabilities & d->caps) & sensors[i].capability) {
            c5_ha_set_sensor_float(sensors[i].index, sensors[i].value);
        }
    }
}

static void handle_attr_value(int slot, uint8_t endpoint, uint16_t cluster, uint16_t attr_id, uint8_t type,
                              const void *val, uint16_t sz)
{
    if (!val || slot < 0 || slot >= MAX_ZB_DEVICES) return;
    zb_dev_t *d = &s_devs[slot];

    if (cluster == ESP_ZB_ZCL_CLUSTER_ID_BASIC && attr_id == ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID && sz > 1) {
        const uint8_t *p = (const uint8_t *)val;
        uint8_t slen = p[0];
        if (slen == 0 || slen > sz - 1) return;
        if (slen >= sizeof(d->model)) slen = sizeof(d->model) - 1;
        memcpy(d->model, p + 1, slen);
        d->model[slen] = '\0';
        char ev[64];
        snprintf(ev, sizeof(ev), "0x%04X: %.22s", d->short_addr, d->model);
        c5_ha_set_sensor_text(s_idx_last, ev, NULL);
        refresh_device_profile(slot);
        save_devices_nvs();
        return;
    }
    if (cluster == ESP_ZB_ZCL_CLUSTER_ID_BASIC && attr_id == ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID && sz > 1) {
        const uint8_t *p = (const uint8_t *)val;
        if (!p[0] || p[0] > sz - 1) return;
        int len = p[0] < sizeof(d->manufacturer) ? p[0] : sizeof(d->manufacturer) - 1;
        if (strlen(d->manufacturer) != (size_t)len || memcmp(d->manufacturer, p + 1, len) != 0) {
            memcpy(d->manufacturer, p + 1, len);
            d->manufacturer[len] = '\0';
            refresh_device_profile(slot);
            save_devices_nvs();
        }
        return;
    }

    const zigbee_device_attribute_t attribute = {
        .endpoint = endpoint,
        .cluster = cluster,
        .id = attr_id,
        .type = type,
        .data = val,
        .size = sz,
    };
    zigbee_device_values_t values;
    if (zigbee_device_decode_attribute(d->profile, &attribute, &values)) {
        publish_device_values(slot, &values);
        return;
    }

    if (cluster == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF && attr_id == ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID) {
        if ((d->profile->suppressed_capabilities & CAP_ONOFF) ||
            (d->pending_switch_endpoint && zigbee_device_identity_pending(d->model, d->manufacturer))) return;
        bool on = (*(const uint8_t *)val) != 0;
        ensure_cap_entity(slot, CAP_ONOFF);
        c5_ha_set_switch_state(d->idx_sw, on);
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT && attr_id == ESP_ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID) {
        int16_t raw = *(const int16_t *)val;
        if (raw != (int16_t)0x8000) {
            ensure_cap_entity(slot, CAP_TEMP);
            c5_ha_set_sensor_float(d->idx_temp, (float)raw * 0.01f);
        }
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT && attr_id == ESP_ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID) {
        uint16_t raw = *(const uint16_t *)val;
        if (raw != 0xFFFF) {
            ensure_cap_entity(slot, CAP_HUM);
            c5_ha_set_sensor_float(d->idx_hum, (float)raw * 0.01f);
        }
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT && attr_id == ESP_ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID) {
        int16_t raw = *(const int16_t *)val;
        ensure_cap_entity(slot, CAP_PRESS);
        c5_ha_set_sensor_float(d->idx_press, (float)raw);
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_ILLUMINANCE_MEASUREMENT && attr_id == ESP_ZB_ZCL_ATTR_ILLUMINANCE_MEASUREMENT_MEASURED_VALUE_ID) {
        uint16_t raw = *(const uint16_t *)val;
        if (raw > 0 && raw != 0xFFFF) {
            float lux = powf(10.0f, ((float)raw - 1.0f) / 10000.0f);
            ensure_cap_entity(slot, CAP_ILLUM);
            c5_ha_set_sensor_float(d->idx_illum, lux);
        }
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING && attr_id == ESP_ZB_ZCL_ATTR_OCCUPANCY_SENSING_OCCUPANCY_ID) {
        uint8_t occ = (*(const uint8_t *)val) & 0x01;
        ensure_cap_entity(slot, CAP_OCC);
        c5_ha_set_sensor_float(d->idx_occ, (float)occ);
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_IAS_ZONE && attr_id == ESP_ZB_ZCL_ATTR_IAS_ZONE_ZONESTATUS_ID) {
        uint16_t st = *(const uint16_t *)val;
        ensure_cap_entity(slot, CAP_IAS);
        c5_ha_set_sensor_float(d->idx_ias, (st & 0x03) ? 1.0f : 0.0f);
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_POWER_CONFIG && type == ESP_ZB_ZCL_ATTR_TYPE_U8 && sz >= 1) {
        uint8_t raw = *(const uint8_t *)val;
        if (attr_id == ESP_ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID && raw <= 200) {
            ensure_cap_entity(slot, CAP_BATT);
            c5_ha_set_sensor_float(d->idx_batt, (float)raw * 0.5f);
            d->battery_received = true;
        } else if (attr_id == ESP_ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID && raw != 0xFF) {
            ensure_cap_entity(slot, CAP_BATT_VOLTAGE);
            c5_ha_set_sensor_float(d->idx_batt_voltage, (float)raw * 0.1f);
        }
        if (d->profile->bind_action_on_battery_report) {
            bind_button_actions(slot, d->action_endpoint ? d->action_endpoint : d->endpoint,
                                d->profile->action_binding_cluster);
        }
    } else if (cluster == ESP_ZB_ZCL_CLUSTER_ID_MULTI_VALUE && attr_id == ESP_ZB_ZCL_ATTR_MULTI_VALUE_PRESENT_VALUE_ID) {
        uint16_t v = (type == ESP_ZB_ZCL_ATTR_TYPE_U16) ? *(const uint16_t *)val : (uint16_t)(*(const uint8_t *)val);
        const char *act = (v == 1) ? "single" : (v == 2) ? "double" : (v == 3) ? "triple" : (v == 0) ? "hold" : "press";
        ensure_cap_entity(slot, CAP_ACTION);
        c5_ha_set_sensor_text(d->idx_act, act, NULL);
    }
}

static void publish_button_action(int slot, button_action_t action, int link_quality)
{
    zb_dev_t *d = &s_devs[slot];
    const char *name;
    switch (action) {
        case BUTTON_ACTION_SINGLE:
            name = "single";
            d->single_count++;
            break;
        case BUTTON_ACTION_DOUBLE:
            name = "double";
            d->double_count++;
            break;
        case BUTTON_ACTION_TRIPLE:
            name = "triple";
            d->triple_count++;
            break;
        case BUTTON_ACTION_LONG:
            name = "long";
            d->long_count++;
            break;
        case BUTTON_ACTION_NONE:
        default:
            return;
    }
    if (d->idx_act < 0) ensure_cap_entity(slot, CAP_ACTION);
    char quality[24] = "";
    if (link_quality >= 0) snprintf(quality, sizeof(quality), ",\"lqi\":%d", link_quality);
    const char *phase = action == BUTTON_ACTION_LONG && d->profile->long_press_on_release
                        ? ",\"press_phase\":\"release\"" : "";
    char attributes[192];
    snprintf(attributes, sizeof(attributes),
             "{\"sequence\":%u,\"single_count\":%u,\"double_count\":%u,\"triple_count\":%u,\"long_count\":%u%s%s}",
             ++d->action_sequence, d->single_count, d->double_count, d->triple_count, d->long_count, quality, phase);
    c5_ha_set_sensor_text(d->idx_act, name, attributes);
    ESP_LOGI(TAG, "Button 0x%04X: %s sequence=%u", d->short_addr, name, d->action_sequence);
}

static esp_err_t zb_action_handler(esp_zb_core_action_callback_id_t cb_id, const void *message)
{
    if (cb_id == ESP_ZB_CORE_REPORT_ATTR_CB_ID && message) {
        const esp_zb_zcl_report_attr_message_t *m = (const esp_zb_zcl_report_attr_message_t *)message;
        int slot = find_or_alloc_dev(m->src_address.u.short_addr, NULL);
        if (slot >= 0) {
            s_devs[slot].endpoint = m->src_endpoint ? m->src_endpoint : 1;
            handle_attr_value(slot, m->src_endpoint, m->cluster, m->attribute.id, m->attribute.data.type,
                              m->attribute.data.value, m->attribute.data.size);
            if (m->cluster != ESP_ZB_ZCL_CLUSTER_ID_POWER_CONFIG) {
                request_battery_read(&s_devs[slot]);
            }
        }
    } else if (cb_id == ESP_ZB_CORE_CMD_READ_ATTR_RESP_CB_ID && message) {
        const esp_zb_zcl_cmd_read_attr_resp_message_t *m = (const esp_zb_zcl_cmd_read_attr_resp_message_t *)message;
        int slot = find_or_alloc_dev(m->info.src_address.u.short_addr, NULL);
        for (const esp_zb_zcl_read_attr_resp_variable_t *v = m->variables; v && slot >= 0; v = v->next) {
            if (v->status == ESP_ZB_ZCL_STATUS_SUCCESS) {
                handle_attr_value(slot, m->info.src_endpoint, m->info.cluster, v->attribute.id, v->attribute.data.type,
                                  v->attribute.data.value, v->attribute.data.size);
            }
        }
    } else if (cb_id == ESP_ZB_CORE_CMD_IAS_ZONE_ZONE_STATUS_CHANGE_NOT_ID && message) {
        const esp_zb_zcl_ias_zone_status_change_notification_message_t *m =
            (const esp_zb_zcl_ias_zone_status_change_notification_message_t *)message;
        int slot = find_or_alloc_dev(m->info.src_address.u.short_addr, NULL);
        if (slot >= 0) {
            zb_dev_t *d = &s_devs[slot];
            ensure_cap_entity(slot, CAP_IAS);
            c5_ha_set_sensor_float(d->idx_ias, (m->zone_status & 0x03) ? 1.0f : 0.0f);
            if (m->info.status == ESP_ZB_ZCL_STATUS_SUCCESS && m->info.dst_endpoint == GW_ENDPOINT) {
                button_action_t action = zigbee_device_decode_zone_status(d->profile, m->info.src_endpoint, m->zone_status);
                if (action != BUTTON_ACTION_NONE &&
                    (!d->profile->deduplicate_actions ||
                     accept_button_frame(&d->button_frames, m->info.header.tsn, action, esp_timer_get_time()))) {
                    publish_button_action(slot, action, -1);
                }
            }
            request_battery_read(d);
        }
    } else if (cb_id == ESP_ZB_CORE_CMD_IAS_ZONE_ZONE_ENROLL_REQUEST_ID && message) {
        const esp_zb_zcl_ias_zone_enroll_request_message_t *m =
            (const esp_zb_zcl_ias_zone_enroll_request_message_t *)message;
        esp_zb_zcl_ias_zone_enroll_response_cmd_t rsp = {0};
        rsp.zcl_basic_cmd.dst_addr_u.addr_short = m->info.src_address.u.short_addr;
        rsp.zcl_basic_cmd.dst_endpoint = m->info.src_endpoint;
        rsp.zcl_basic_cmd.src_endpoint = GW_ENDPOINT;
        rsp.address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
        rsp.enroll_rsp_code = ESP_ZB_ZCL_IAS_ZONE_ENROLL_RESPONSE_CODE_SUCCESS;
        rsp.zone_id = 1;
        esp_zb_zcl_ias_zone_enroll_cmd_resp(&rsp);
    }
    return ESP_OK;
}

static void send_device_reply(const esp_zb_apsde_data_ind_t *ind, zigbee_device_command_result_t *result)
{
    if (!result->reply_size || result->reply_size > sizeof(result->reply)) return;

    esp_zb_apsde_data_req_t response = {
        .dst_addr_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        .dst_addr.addr_short = ind->src_short_addr,
        .dst_endpoint = ind->src_endpoint,
        .profile_id = ind->profile_id,
        .cluster_id = ind->cluster_id,
        .src_endpoint = ind->dst_endpoint,
        .asdu = result->reply,
        .asdu_length = result->reply_size,
        .tx_options = ESP_ZB_APSDE_TX_OPT_ACK_TX,
    };
    esp_err_t err = esp_zb_aps_data_request(&response);
    if (err != ESP_OK) ESP_LOGD(TAG, "Button response failed: %s", esp_err_to_name(err));
}

static bool on_aps_data(esp_zb_apsde_data_ind_t ind)
{
    if (ind.status != 0 || ind.dst_endpoint != GW_ENDPOINT ||
        ind.profile_id != ESP_ZB_AF_HA_PROFILE_ID) {
        return false;
    }

    for (int i = 0; i < MAX_ZB_DEVICES; ++i) {
        zb_dev_t *d = &s_devs[i];
        if (!d->used || d->short_addr != ind.src_short_addr) continue;
        const zigbee_device_command_t command = {
            .endpoint = ind.src_endpoint,
            .cluster = ind.cluster_id,
            .data = ind.asdu,
            .size = ind.asdu_length,
        };
        zigbee_device_command_result_t result;
        if (!zigbee_device_decode_command(d->profile, &command, &result)) return false;
        send_device_reply(&ind, &result);
        publish_device_values(i, &result.values);
        if (result.action != BUTTON_ACTION_NONE &&
            (!d->profile->deduplicate_actions ||
             accept_button_frame(&d->button_frames, result.transaction, result.action, esp_timer_get_time()))) {
            publish_button_action(i, result.action, ind.lqi);
            if (!d->action_received) {
                d->action_received = true;
                update_button_ready(i);
            }
            request_battery_read(d);
        }
        return result.consume;
    }
    return false;
}

static esp_err_t set_permit_join(int64_t until, int64_t now)
{
    bool opening = until > now;
    int64_t remaining = opening ? (until - now + 999999LL) / 1000000LL : 0;
    uint8_t duration = remaining > PERMIT_LEASE_SEC ? PERMIT_LEASE_SEC : (uint8_t)remaining;
    esp_err_t err = opening ? esp_zb_bdb_open_network(duration) : esp_zb_bdb_close_network();
    if (err != ESP_OK) {
        char ev[80];
        snprintf(ev, sizeof(ev), "Permit join %s failed: %s", opening ? "open" : "close", esp_err_to_name(err));
        c5_ha_set_sensor_text(s_idx_last, ev, NULL);
        ESP_LOGW(TAG, "%s", ev);
        return err;
    }

    // Renew the bounded Zigbee permit before it expires, up to the shared deadline.
    s_permit_until_us = opening ? until : 0;
    s_permit_refresh_us = remaining > PERMIT_LEASE_SEC ? now + PERMIT_RENEW_SEC * 1000000LL : until;
    c5_ha_set_switch_state(s_sw_permit, opening);
    c5_ha_set_led_override(opening ? 2 : -1);
    return ESP_OK;
}

static void on_permit_join_switch(const char *id, bool state, void *ctx)
{
    (void)id;
    (void)ctx;
    if (!s_zb_ready) {
        c5_ha_set_sensor_text(s_idx_last, "Zigbee stack starting, retry in 2s", NULL);
        c5_ha_set_switch_state(s_sw_permit, false);
        return;
    }
    esp_zb_lock_acquire(portMAX_DELAY);
    int64_t now = esp_timer_get_time();
    int64_t until = state ? now + PERMIT_JOIN_SEC * 1000000LL : 0;
    if (set_permit_join(until, now) != ESP_OK) {
        c5_ha_set_switch_state(s_sw_permit, s_permit_until_us > now);
    } else if (state) {
        c5_ha_set_sensor_text(s_idx_last, "Permit join open (10 min)", NULL);
        ESP_LOGI(TAG, "Permit join open (10 min)");
    } else {
        ESP_LOGI(TAG, "Permit join closed");
    }
    esp_zb_lock_release();
}

void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal_struct)
{
    uint32_t *p_sg_p = signal_struct->p_app_signal;
    esp_err_t err_status = signal_struct->esp_err_status;
    esp_zb_app_signal_type_t sig_type = (esp_zb_app_signal_type_t)(*p_sg_p);

    switch (sig_type) {
        case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
            esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION);
            break;
        case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
        case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
            if (err_status == ESP_OK) {
                if (esp_zb_bdb_is_factory_new()) {
                    esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_FORMATION);
                } else {
                    s_zb_ready = true;
                    c5_ha_set_sensor_float(s_idx_ch, (float)esp_zb_get_current_channel());
                    c5_ha_set_sensor_text(s_idx_last, "Zigbee 3.0 coordinator ready", NULL);
                    recover_restored_device_profiles();
                }
            }
            break;
        case ESP_ZB_BDB_SIGNAL_FORMATION:
            if (err_status == ESP_OK) {
                s_zb_ready = true;
                c5_ha_set_sensor_float(s_idx_ch, (float)esp_zb_get_current_channel());
                c5_ha_set_sensor_text(s_idx_last, "Formed new Zigbee 3.0 network", NULL);
            } else {
                esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_FORMATION);
            }
            break;
        case ESP_ZB_ZDO_SIGNAL_DEVICE_ANNCE: {
            const esp_zb_zdo_signal_device_annce_params_t *p =
                (const esp_zb_zdo_signal_device_annce_params_t *)esp_zb_app_signal_get_params(p_sg_p);
            if (err_status == ESP_OK && p) {
                on_device_joined(p->device_short_addr, p->ieee_addr);
            }
            break;
        }
        case ESP_ZB_ZDO_SIGNAL_DEVICE_AUTHORIZED: {
            const esp_zb_zdo_signal_device_authorized_params_t *p =
                (const esp_zb_zdo_signal_device_authorized_params_t *)esp_zb_app_signal_get_params(p_sg_p);
            if (err_status == ESP_OK && p && p->authorization_status == 0) {
                on_device_joined(p->short_addr, p->long_addr);
            }
            break;
        }
        case ESP_ZB_NWK_SIGNAL_PERMIT_JOIN_STATUS: {
            const uint8_t *duration = esp_zb_app_signal_get_params(p_sg_p);
            if (err_status == ESP_OK && duration) {
                ESP_LOGI(TAG, "Zigbee permit duration: %u s", (unsigned)*duration);
            }
            break;
        }
        default:
            break;
    }
}

static void zigbee_task(void *pv)
{
    (void)pv;
    esp_zb_cfg_t zb_nwk_cfg = {
        .esp_zb_role = ESP_ZB_DEVICE_TYPE_COORDINATOR,
        .install_code_policy = false,
        .nwk_cfg.zczr_cfg = {
            .max_children = 32,
        },
    };
    esp_zb_init(&zb_nwk_cfg);
    esp_zb_set_tx_power(20);

    esp_zb_cluster_list_t *cl = esp_zb_zcl_cluster_list_create();
    esp_zb_attribute_list_t *basic = esp_zb_basic_cluster_create(NULL);
    esp_zb_cluster_list_add_basic_cluster(cl, basic, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_cluster_list_add_identify_cluster(cl, esp_zb_identify_cluster_create(NULL), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_cluster_list_add_on_off_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_ON_OFF), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_on_off_cluster(cl, esp_zb_on_off_cluster_create(NULL), ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    esp_zb_cluster_list_add_temperature_meas_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_humidity_meas_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_pressure_meas_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_illuminance_meas_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_ILLUMINANCE_MEASUREMENT), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_occupancy_sensing_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_ias_zone_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_IAS_ZONE), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_power_config_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_POWER_CONFIG), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
    esp_zb_cluster_list_add_multistate_value_cluster(cl, esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_MULTI_VALUE), ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);

    esp_zb_ep_list_t *ep_list = esp_zb_ep_list_create();
    esp_zb_endpoint_config_t ep_cfg = {
        .endpoint = GW_ENDPOINT,
        .app_profile_id = ESP_ZB_AF_HA_PROFILE_ID,
        .app_device_id = ESP_ZB_HA_HOME_GATEWAY_DEVICE_ID,
        .app_device_version = 0,
    };
    esp_zb_ep_list_add_ep(ep_list, cl, ep_cfg);
    esp_zb_device_register(ep_list);
    esp_zb_core_action_handler_register(zb_action_handler);
    esp_zb_aps_data_indication_handler_register(on_aps_data);
    esp_zb_set_primary_network_channel_set(ZB_CHANNEL_MASK);

    ESP_ERROR_CHECK(esp_zb_start(false));
    esp_zb_stack_main_loop();
}

void app_main(void)
{
    esp_coex_wifi_i154_enable();
    const c5_ha_config_t cfg = {
        .role_slug = "zigbee",
        .friendly_name = "XIAO C5 5G Zigbee Gateway",
        .model = "XIAO ESP32-C5",
        .version = "1.0.10",
        .sta_5g_only = true,
        .sta_modem_sleep = true,
    };
    ESP_ERROR_CHECK(c5_ha_init(&cfg));

    s_sw_permit = c5_ha_add_switch("permit_join", "Permit Join (10 min)", "mdi:zigbee", false, on_permit_join_switch, NULL);
    s_idx_ch    = c5_ha_add_sensor("zigbee_channel", "Zigbee Channel", NULL, "", 0, "mdi:radio-tower");
    s_idx_cnt   = c5_ha_add_sensor("zigbee_devices", "Paired Zigbee Devices", NULL, "", 0, "mdi:devices");
    s_idx_last  = c5_ha_add_text_sensor("last_zigbee_event", "Last Zigbee Event", "mdi:bell-ring-outline");

    load_devices_nvs();
    c5_ha_set_sensor_float(s_idx_cnt, (float)count_paired_devs());
    c5_ha_set_sensor_text(s_idx_last, "Waiting for Wi-Fi connection...", NULL);

    // Start Zigbee after Wi-Fi associates so initial provisioning has exclusive radio access.
    bool zb_started = false;
    for (;;) {
        if (!zb_started && c5_ha_is_wifi_connected()) {
            esp_zb_platform_config_t plat = {
                .radio_config = {.radio_mode = ZB_RADIO_MODE_NATIVE},
                .host_config = {.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE},
            };
            ESP_ERROR_CHECK(esp_zb_platform_config(&plat));
            esp_coex_wifi_i154_enable();
            xTaskCreate(zigbee_task, "zb_gw", 8192, NULL, 5, NULL);
            zb_started = true;
            c5_ha_set_sensor_text(s_idx_last, "Starting Zigbee 3.0 stack...", NULL);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s_zb_ready) {
            esp_zb_lock_acquire(portMAX_DELAY);
            int64_t now = esp_timer_get_time();
            if (s_permit_until_us && now >= s_permit_refresh_us) {
                if (set_permit_join(s_permit_until_us, now) == ESP_OK && !s_permit_until_us) {
                    ESP_LOGI(TAG, "Permit join window closed");
                }
            }
            esp_zb_lock_release();
        }
    }
}
