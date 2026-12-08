#include <math.h>
#include "decoders.h"

static size_t lumi_value_size(uint8_t type)
{
    switch (type) {
        case 0x10:
        case 0x20:
        case 0x28: return 1;
        case 0x21:
        case 0x29: return 2;
        case 0x23:
        case 0x2B: return 4;
        default: return 0;
    }
}

bool zigbee_decode_lumi_attribute(const zigbee_device_attribute_t *attribute, zigbee_device_values_t *values)
{
    if (attribute->cluster != DEVICE_CLUSTER_BASIC || attribute->id != 0xFF01) return false;
    if (!attribute->data || !attribute->size) return true;

    const uint8_t *data = attribute->data;
    const size_t end = 1U + data[0];
    if (end > attribute->size) return true;

    for (size_t pos = 1; end - pos > 2;) {
        const uint8_t tag = data[pos++];
        const uint8_t type = data[pos++];
        const size_t width = lumi_value_size(type);
        if (!width || width > end - pos) break;

        const uint8_t *value = data + pos;
        pos += width;
        switch (type) {
            case 0x21: {
                const uint16_t raw = value[0] | ((uint16_t)value[1] << 8);
                if (tag == 0x01 && raw >= 2000 && raw <= 3400) {
                    values->capabilities |= CAP_BATT;
                    values->battery = fminf(100.0f, fmaxf(0.0f, ((float)raw - 2700.0f) / 3.5f));
                } else if (tag == 0x65) {
                    values->capabilities |= CAP_HUM;
                    values->humidity = (float)raw * 0.01f;
                }
                break;
            }
            case 0x29:
                if (tag == 0x64) {
                    const int16_t raw = (int16_t)(value[0] | ((uint16_t)value[1] << 8));
                    values->capabilities |= CAP_TEMP;
                    values->temperature = (float)raw * 0.01f;
                }
                break;
            case 0x2B:
                if (tag == 0x66) {
                    const int32_t raw = (int32_t)(value[0] | ((uint32_t)value[1] << 8) |
                                                  ((uint32_t)value[2] << 16) | ((uint32_t)value[3] << 24));
                    values->capabilities |= CAP_PRESS;
                    values->pressure = (float)raw / 100.0f;
                }
                break;
            default:
                break;
        }
    }
    return true;
}
