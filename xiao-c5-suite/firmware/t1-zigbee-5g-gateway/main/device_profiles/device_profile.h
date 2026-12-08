#pragma once

#include "button_frames.h"

// Capability bits are stored in the paired-device records.
enum {
    CAP_ONOFF = 1U << 0,
    CAP_TEMP = 1U << 1,
    CAP_HUM = 1U << 2,
    CAP_PRESS = 1U << 3,
    CAP_ILLUM = 1U << 4,
    CAP_OCC = 1U << 5,
    CAP_IAS = 1U << 6,
    CAP_BATT = 1U << 7,
    CAP_ACTION = 1U << 8,
    CAP_BATT_VOLTAGE = 1U << 9,
};

enum {
    DEVICE_CLUSTER_BASIC = 0x0000,
    DEVICE_CLUSTER_ON_OFF = 0x0006,
};

typedef struct {
    uint8_t endpoint;
    uint16_t cluster;
    const uint8_t *data;
    size_t size;
} zigbee_device_command_t;

typedef struct {
    uint8_t endpoint;
    uint16_t cluster;
    uint16_t id;
    uint8_t type;
    const uint8_t *data;
    size_t size;
} zigbee_device_attribute_t;

typedef struct {
    uint16_t capabilities;
    bool on;
    float temperature;
    float humidity;
    float pressure;
    float illuminance;
    float occupancy;
    float contact;
    float battery;
    float battery_voltage;
} zigbee_device_values_t;

typedef struct {
    zigbee_device_values_t values;
    button_action_t action;
    uint8_t transaction;
    bool consume;
    uint8_t reply[16];
    size_t reply_size;
} zigbee_device_command_result_t;

typedef struct {
    uint8_t endpoint;
    uint16_t cluster;
    uint16_t *attributes;
    uint8_t count;
} zigbee_device_read_t;

typedef bool (*zigbee_command_decoder_t)(const zigbee_device_command_t *, zigbee_device_command_result_t *);
typedef bool (*zigbee_attribute_decoder_t)(const zigbee_device_attribute_t *, zigbee_device_values_t *);

typedef struct {
    const char *model;
    const char *manufacturer;
    bool allow_unknown_manufacturer;
    const char *display_name;
    const char *display_manufacturer;
    const char *action_label;
    uint16_t added_capabilities;
    uint16_t suppressed_capabilities;
    uint16_t action_source_capability;
    uint8_t action_endpoint;
    uint8_t battery_endpoint;
    uint16_t action_binding_cluster;
    bool bind_action_on_battery_report;
    bool deduplicate_actions;
    bool long_press_on_release;
    zigbee_device_read_t commissioning_read;
    zigbee_command_decoder_t decode_command;
    zigbee_attribute_decoder_t decode_attribute;
    button_action_t (*decode_zone_status)(uint16_t);
} zigbee_device_profile_t;

const zigbee_device_profile_t *zigbee_device_profile(const char *model, const char *manufacturer);
bool zigbee_device_identity_pending(const char *model, const char *manufacturer);
uint16_t zigbee_device_capabilities(const zigbee_device_profile_t *profile, uint8_t endpoint, uint16_t observed);
bool zigbee_device_decode_command(const zigbee_device_profile_t *profile, const zigbee_device_command_t *command,
                                  zigbee_device_command_result_t *result);
bool zigbee_device_decode_attribute(const zigbee_device_profile_t *profile, const zigbee_device_attribute_t *attribute,
                                    zigbee_device_values_t *values);
button_action_t zigbee_device_decode_zone_status(const zigbee_device_profile_t *profile, uint8_t endpoint, uint16_t status);
