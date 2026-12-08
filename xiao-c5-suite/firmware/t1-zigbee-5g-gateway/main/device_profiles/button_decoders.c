#include "decoders.h"

button_action_t zigbee_decode_seeed_legacy_zone_status(uint16_t zone_status)
{
    switch (zone_status) {
        case 0x0000: return BUTTON_ACTION_SINGLE;
        case 0x0003: return BUTTON_ACTION_DOUBLE;
        default: return BUTTON_ACTION_NONE;
    }
}

static button_action_t on_off_button_action(uint8_t command, bool seeed)
{
    switch (command) {
        case 0x00: return BUTTON_ACTION_LONG;    // Off
        case 0x01: return BUTTON_ACTION_DOUBLE;  // On
        case 0x02: return BUTTON_ACTION_SINGLE;  // Toggle
        case 0x41: return seeed ? BUTTON_ACTION_TRIPLE : BUTTON_ACTION_NONE;  // On with recall global scene
        default: return BUTTON_ACTION_NONE;
    }
}

// Scene remotes encode the gesture in the payload of On/Off command 0xFD.
static button_action_t tuya_button_action(const uint8_t *frame, size_t len, uint8_t *transaction)
{
    if (!frame || len < 4 || (frame[0] & 0x03) != 0x01) return BUTTON_ACTION_NONE;
    const size_t offset = (frame[0] & 0x04) ? 3 : 1;
    if (len != offset + 3 || frame[offset + 1] != 0xFD) return BUTTON_ACTION_NONE;

    *transaction = frame[offset];
    switch (frame[offset + 2]) {
        case 0: return BUTTON_ACTION_SINGLE;
        case 1: return BUTTON_ACTION_DOUBLE;
        case 2: return BUTTON_ACTION_LONG;
        default: return BUTTON_ACTION_NONE;
    }
}

static size_t tuya_button_default_response(const uint8_t *frame, uint8_t transaction, uint8_t reply[7])
{
    if (frame[0] & 0x10) return 0;
    const bool manufacturer_specific = (frame[0] & 0x04) != 0;
    reply[0] = 0x10 | ((frame[0] ^ 0x08) & 0x08) | (frame[0] & 0x04);
    size_t offset = 1;
    if (manufacturer_specific) {
        reply[offset++] = frame[1];
        reply[offset++] = frame[2];
    }
    reply[offset++] = transaction;
    reply[offset++] = 0x0B; // Default Response
    reply[offset++] = 0xFD;
    reply[offset++] = 0; // Success
    return offset;
}

static bool decode_on_off_button(const zigbee_device_command_t *command, bool seeed,
                                 zigbee_device_command_result_t *result)
{
    if (command->cluster != DEVICE_CLUSTER_ON_OFF || !command->data ||
        command->size != 3 || (command->data[0] & 0x0F) != 0x01) return false;

    result->action = on_off_button_action(command->data[2], seeed);
    result->transaction = command->data[1];
    return result->action != BUTTON_ACTION_NONE;
}

bool zigbee_decode_sonoff_button(const zigbee_device_command_t *command, zigbee_device_command_result_t *result)
{
    return decode_on_off_button(command, false, result);
}

bool zigbee_decode_seeed_button(const zigbee_device_command_t *command, zigbee_device_command_result_t *result)
{
    return decode_on_off_button(command, true, result);
}

bool zigbee_decode_tuya_button(const zigbee_device_command_t *command, zigbee_device_command_result_t *result)
{
    if (command->cluster != DEVICE_CLUSTER_ON_OFF) return false;
    result->action = tuya_button_action(command->data, command->size, &result->transaction);
    if (result->action == BUTTON_ACTION_NONE) return false;

    result->consume = true;
    result->reply_size = tuya_button_default_response(command->data, result->transaction, result->reply);
    return true;
}
