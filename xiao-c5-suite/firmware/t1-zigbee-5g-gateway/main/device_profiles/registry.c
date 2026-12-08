#include <string.h>
#include "decoders.h"

// Tuya scene buttons expect this Basic attribute read during commissioning.
static uint16_t tuya_button_basic_attributes[] = {0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE};

static const zigbee_device_profile_t profiles[] = {
    {
        .model = "SNZB-01P",
        .display_manufacturer = "SONOFF",
        .action_label = "SNZB-01P",
        .added_capabilities = CAP_ACTION,
        .action_binding_cluster = DEVICE_CLUSTER_ON_OFF,
        .bind_action_on_battery_report = true,
        .decode_command = zigbee_decode_sonoff_button,
    },
    {
        .model = "IoT_Button",
        .manufacturer = "Seeed Studio",
        .allow_unknown_manufacturer = true,
        .display_name = "Seeed Studio IoT Button",
        .display_manufacturer = "Seeed Studio",
        .action_label = "IoT Button",
        .action_source_capability = CAP_IAS,
        .action_endpoint = 10,
        .deduplicate_actions = true,
        .decode_zone_status = zigbee_decode_seeed_legacy_zone_status,
    },
    {
        .model = "IoT_Button_Actions",
        .manufacturer = "Seeed Studio",
        .allow_unknown_manufacturer = true,
        .display_name = "Seeed Studio IoT Button",
        .display_manufacturer = "Seeed Studio",
        .action_label = "IoT Button",
        .added_capabilities = CAP_ACTION,
        .action_endpoint = 10,
        .action_binding_cluster = DEVICE_CLUSTER_ON_OFF,
        .deduplicate_actions = true,
        .long_press_on_release = true,
        .decode_command = zigbee_decode_seeed_button,
    },
    {
        .model = "TS0041",
        .manufacturer = "_TZ3000_fa9mlvja",
        .action_label = "TS0041",
        .added_capabilities = CAP_ACTION | CAP_BATT,
        .suppressed_capabilities = CAP_ONOFF,
        .action_endpoint = 1,
        .battery_endpoint = 1,
        .deduplicate_actions = true,
        .commissioning_read = {
            .endpoint = 1,
            .cluster = DEVICE_CLUSTER_BASIC,
            .attributes = tuya_button_basic_attributes,
            .count = sizeof(tuya_button_basic_attributes) / sizeof(tuya_button_basic_attributes[0]),
        },
        .decode_command = zigbee_decode_tuya_button,
    },
};

static const zigbee_device_profile_t generic_profile;

const zigbee_device_profile_t *zigbee_device_profile(const char *model, const char *manufacturer)
{
    const zigbee_device_profile_t *model_only = &generic_profile;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); ++i) {
        const zigbee_device_profile_t *profile = &profiles[i];
        if (strcmp(profile->model, model) != 0) continue;
        if (profile->manufacturer) {
            if (strcmp(profile->manufacturer, manufacturer) == 0 ||
                (!manufacturer[0] && profile->allow_unknown_manufacturer)) return profile;
        } else {
            model_only = profile;
        }
    }
    return model_only;
}

bool zigbee_device_identity_pending(const char *model, const char *manufacturer)
{
    if (!model[0]) return true;
    if (manufacturer[0]) return false;
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); ++i) {
        const zigbee_device_profile_t *profile = &profiles[i];
        if (profile->manufacturer && !profile->allow_unknown_manufacturer &&
            strcmp(profile->model, model) == 0) return true;
    }
    return false;
}

uint16_t zigbee_device_capabilities(const zigbee_device_profile_t *profile, uint8_t endpoint, uint16_t observed)
{
    uint16_t capabilities = (observed | profile->added_capabilities) & ~profile->suppressed_capabilities;
    if ((capabilities & profile->action_source_capability) &&
        (!profile->action_endpoint || profile->action_endpoint == endpoint)) capabilities |= CAP_ACTION;
    return capabilities;
}

bool zigbee_device_decode_command(const zigbee_device_profile_t *profile, const zigbee_device_command_t *command,
                                  zigbee_device_command_result_t *result)
{
    *result = (zigbee_device_command_result_t){0};
    return profile->decode_command &&
           (!profile->action_endpoint || profile->action_endpoint == command->endpoint) &&
           profile->decode_command(command, result);
}

bool zigbee_device_decode_attribute(const zigbee_device_profile_t *profile, const zigbee_device_attribute_t *attribute,
                                    zigbee_device_values_t *values)
{
    *values = (zigbee_device_values_t){0};
    if (profile->decode_attribute) {
        if (profile->decode_attribute(attribute, values)) return true;
        *values = (zigbee_device_values_t){0};
    }

    // Older LUMI devices can report this Basic attribute before sending their identity.
    return zigbee_decode_lumi_attribute(attribute, values);
}

button_action_t zigbee_device_decode_zone_status(const zigbee_device_profile_t *profile, uint8_t endpoint, uint16_t status)
{
    if (!profile->decode_zone_status || (profile->action_endpoint && endpoint != profile->action_endpoint)) {
        return BUTTON_ACTION_NONE;
    }
    return profile->decode_zone_status(status);
}
