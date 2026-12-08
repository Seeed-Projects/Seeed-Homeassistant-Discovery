#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "device_profiles/device_profile.h"

static void test_on_off_buttons(void)
{
    const zigbee_device_profile_t *sonoff = zigbee_device_profile("SNZB-01P", "SONOFF");
    const zigbee_device_profile_t *seeed = zigbee_device_profile("IoT_Button_Actions", "Seeed Studio");
    const zigbee_device_profile_t *generic = zigbee_device_profile("unknown", "unknown");
    assert(sonoff == zigbee_device_profile("SNZB-01P", ""));
    assert(seeed == zigbee_device_profile("IoT_Button_Actions", ""));
    assert(generic == zigbee_device_profile("IoT_Button_Actions", "Other"));
    assert(sonoff->bind_action_on_battery_report);
    assert(seeed->long_press_on_release && seeed->deduplicate_actions);
    assert(seeed->action_binding_cluster == DEVICE_CLUSTER_ON_OFF);

    uint8_t frame[] = {0x11, 0x22, 0};
    zigbee_device_command_t command = {
        .endpoint = 10, .cluster = DEVICE_CLUSTER_ON_OFF, .data = frame, .size = sizeof(frame),
    };
    zigbee_device_command_result_t result;
    const button_action_t actions[] = {BUTTON_ACTION_LONG, BUTTON_ACTION_DOUBLE, BUTTON_ACTION_SINGLE};
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
        frame[2] = (uint8_t)i;
        assert(zigbee_device_decode_command(sonoff, &command, &result));
        assert(result.action == actions[i] && result.transaction == 0x22);
        assert(!result.consume && !result.reply_size);
        assert(zigbee_device_decode_command(seeed, &command, &result));
        assert(result.action == actions[i] && result.transaction == 0x22);
        assert(!zigbee_device_decode_command(generic, &command, &result));
    }

    frame[2] = 0x41;
    assert(!zigbee_device_decode_command(sonoff, &command, &result));
    assert(zigbee_device_decode_command(seeed, &command, &result));
    assert(result.action == BUTTON_ACTION_TRIPLE);
    command.endpoint = 1;
    assert(!zigbee_device_decode_command(seeed, &command, &result));
    frame[2] = 0x02;
    assert(zigbee_device_decode_command(sonoff, &command, &result));
    command.size--;
    assert(!zigbee_device_decode_command(sonoff, &command, &result));
    command.size = sizeof(frame);
    frame[0] = 0x19;
    assert(!zigbee_device_decode_command(sonoff, &command, &result));
    frame[0] = 0x11;
    command.cluster = DEVICE_CLUSTER_BASIC;
    assert(!zigbee_device_decode_command(sonoff, &command, &result));
}

static void test_legacy_seeed_button(void)
{
    const zigbee_device_profile_t *profile = zigbee_device_profile("IoT_Button", "Seeed Studio");
    assert(profile == zigbee_device_profile("IoT_Button", ""));
    assert(zigbee_device_capabilities(profile, 10, CAP_IAS) == (CAP_IAS | CAP_ACTION));
    assert(zigbee_device_capabilities(profile, 10, 0) == 0);
    assert(zigbee_device_capabilities(profile, 1, CAP_IAS) == CAP_IAS);
    assert(zigbee_device_decode_zone_status(profile, 10, 0) == BUTTON_ACTION_SINGLE);
    assert(zigbee_device_decode_zone_status(profile, 10, 3) == BUTTON_ACTION_DOUBLE);
    assert(zigbee_device_decode_zone_status(profile, 10, 1) == BUTTON_ACTION_NONE);
    assert(zigbee_device_decode_zone_status(profile, 10, 0x0013) == BUTTON_ACTION_NONE);
    assert(zigbee_device_decode_zone_status(profile, 1, 0) == BUTTON_ACTION_NONE);
    assert(zigbee_device_decode_zone_status(zigbee_device_profile("IoT_Button", "Other"), 10, 0) == BUTTON_ACTION_NONE);
}

static void test_tuya_button(void)
{
    const zigbee_device_profile_t *profile = zigbee_device_profile("TS0041", "_TZ3000_fa9mlvja");
    const zigbee_device_profile_t *other = zigbee_device_profile("TS0041", "_TZ3000_other");
    const zigbee_device_profile_t *incomplete = zigbee_device_profile("TS0041", "");
    assert(profile != other && other == incomplete);
    assert(zigbee_device_identity_pending("", "_TZ3000_fa9mlvja"));
    assert(zigbee_device_identity_pending("TS0041", ""));
    assert(!zigbee_device_identity_pending("TS0041", "_TZ3000_other"));
    assert(!zigbee_device_identity_pending("TS0041", "_TZ3000_fa9mlvja"));
    assert(!zigbee_device_identity_pending("SNZB-01P", ""));
    assert(zigbee_device_capabilities(profile, 1, CAP_ONOFF | CAP_TEMP) == (CAP_ACTION | CAP_BATT | CAP_TEMP));
    assert(zigbee_device_capabilities(other, 1, CAP_ONOFF) == CAP_ONOFF);
    assert(profile->battery_endpoint == 1 && profile->deduplicate_actions);
    const uint16_t basic_attributes[] = {0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE};
    assert(profile->commissioning_read.endpoint == 1 && profile->commissioning_read.cluster == DEVICE_CLUSTER_BASIC);
    assert(profile->commissioning_read.count == sizeof(basic_attributes) / sizeof(basic_attributes[0]));
    assert(memcmp(profile->commissioning_read.attributes, basic_attributes, sizeof(basic_attributes)) == 0);

    uint8_t frame[] = {0x01, 0x2A, 0xFD, 0x00};
    zigbee_device_command_t command = {
        .endpoint = 1, .cluster = DEVICE_CLUSTER_ON_OFF, .data = frame, .size = sizeof(frame),
    };
    zigbee_device_command_result_t result;
    assert(!zigbee_device_decode_command(other, &command, &result));
    assert(!zigbee_device_decode_command(incomplete, &command, &result));
    assert(zigbee_device_decode_command(profile, &command, &result));
    assert(result.action == BUTTON_ACTION_SINGLE && result.transaction == 0x2A && result.consume);
    const uint8_t response[] = {0x18, 0x2A, 0x0B, 0xFD, 0x00};
    assert(result.reply_size == sizeof(response));
    assert(memcmp(result.reply, response, sizeof(response)) == 0);
    frame[0] = 0x11;
    frame[3] = 1;
    assert(zigbee_device_decode_command(profile, &command, &result));
    assert(result.action == BUTTON_ACTION_DOUBLE && !result.reply_size);
    frame[3] = 2;
    assert(zigbee_device_decode_command(profile, &command, &result));
    assert(result.action == BUTTON_ACTION_LONG);
    frame[3] = 3;
    assert(!zigbee_device_decode_command(profile, &command, &result));
    frame[3] = 0;
    command.size--;
    assert(!zigbee_device_decode_command(profile, &command, &result));
    command.size = sizeof(frame);
    command.endpoint = 2;
    assert(!zigbee_device_decode_command(profile, &command, &result));
    command.endpoint = 1;
    command.cluster = DEVICE_CLUSTER_BASIC;
    assert(!zigbee_device_decode_command(profile, &command, &result));
    command.cluster = DEVICE_CLUSTER_ON_OFF;
    frame[0] = 0x00;
    assert(!zigbee_device_decode_command(profile, &command, &result));
    frame[0] = 0x01;
    frame[2] = 0x02;
    assert(!zigbee_device_decode_command(profile, &command, &result));

    const uint8_t manufacturer_frame[] = {0x0D, 0x34, 0x12, 0x2B, 0xFD, 0x01};
    const uint8_t manufacturer_response[] = {0x14, 0x34, 0x12, 0x2B, 0x0B, 0xFD, 0x00};
    command.data = manufacturer_frame;
    command.size = sizeof(manufacturer_frame);
    assert(zigbee_device_decode_command(profile, &command, &result));
    assert(result.action == BUTTON_ACTION_DOUBLE && result.transaction == 0x2B);
    assert(result.reply_size == sizeof(manufacturer_response));
    assert(memcmp(result.reply, manufacturer_response, sizeof(manufacturer_response)) == 0);
    command.size--;
    assert(!zigbee_device_decode_command(profile, &command, &result));
}

static void test_lumi_attribute(void)
{
    const zigbee_device_profile_t *generic = zigbee_device_profile("", "");
    const uint8_t report[] = {
        18,
        0x01, 0x21, 0xB8, 0x0B,
        0x64, 0x29, 0xF3, 0xFD,
        0x65, 0x21, 0x2E, 0x17,
        0x66, 0x2B, 0xCD, 0x8B, 0x01, 0x00,
    };
    zigbee_device_attribute_t attribute = {
        .endpoint = 1, .cluster = DEVICE_CLUSTER_BASIC, .id = 0xFF01,
        .type = 0x42, .data = report, .size = sizeof(report),
    };
    zigbee_device_values_t values;
    assert(zigbee_device_decode_attribute(generic, &attribute, &values));
    assert(values.capabilities == (CAP_BATT | CAP_TEMP | CAP_HUM | CAP_PRESS));
    assert(fabsf(values.battery - 85.714f) < 0.01f);
    assert(fabsf(values.temperature - (-5.25f)) < 0.01f);
    assert(fabsf(values.humidity - 59.34f) < 0.01f);
    assert(fabsf(values.pressure - 1013.25f) < 0.01f);

    attribute.size--;
    assert(zigbee_device_decode_attribute(generic, &attribute, &values));
    assert(!values.capabilities);
    const uint8_t truncated_value[] = {3, 0x01, 0x21, 0xB8};
    attribute.data = truncated_value;
    attribute.size = sizeof(truncated_value);
    assert(zigbee_device_decode_attribute(generic, &attribute, &values));
    assert(!values.capabilities);
    attribute.cluster = DEVICE_CLUSTER_ON_OFF;
    assert(!zigbee_device_decode_attribute(generic, &attribute, &values));
    assert(!values.capabilities);
}

static void test_retransmissions(void)
{
    button_frame_cache_t first = {0};
    button_frame_cache_t second = {0};
    assert(accept_button_frame(&first, 254, BUTTON_ACTION_DOUBLE, 0));
    assert(accept_button_frame(&first, 255, BUTTON_ACTION_DOUBLE, 10000));
    assert(accept_button_frame(&first, 0, BUTTON_ACTION_DOUBLE, 20000));
    assert(!accept_button_frame(&first, 254, BUTTON_ACTION_DOUBLE, 30000));
    assert(!accept_button_frame(&first, 0, BUTTON_ACTION_DOUBLE, 40000));
    assert(accept_button_frame(&second, 0, BUTTON_ACTION_DOUBLE, 41000));
    assert(accept_button_frame(&first, 0, BUTTON_ACTION_SINGLE, 42000));
    assert(accept_button_frame(&first, 0, BUTTON_ACTION_TRIPLE, 43000));
    assert(!accept_button_frame(&first, 0, BUTTON_ACTION_TRIPLE, 44000));
    assert(accept_button_frame(&first, 254, BUTTON_ACTION_DOUBLE, BUTTON_RETRANSMIT_US));
}

int main(void)
{
    test_on_off_buttons();
    test_legacy_seeed_button();
    test_tuya_button();
    test_lumi_attribute();
    test_retransmissions();
    puts("Zigbee device profile checks passed");
}
