#pragma once

#include "device_profile.h"

bool zigbee_decode_sonoff_button(const zigbee_device_command_t *command, zigbee_device_command_result_t *result);
bool zigbee_decode_seeed_button(const zigbee_device_command_t *command, zigbee_device_command_result_t *result);
button_action_t zigbee_decode_seeed_legacy_zone_status(uint16_t status);
bool zigbee_decode_tuya_button(const zigbee_device_command_t *command, zigbee_device_command_result_t *result);
bool zigbee_decode_lumi_attribute(const zigbee_device_attribute_t *attribute, zigbee_device_values_t *values);
