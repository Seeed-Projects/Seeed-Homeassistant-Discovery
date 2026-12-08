#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BUTTON_RECENT_FRAMES 8
#define BUTTON_RETRANSMIT_US 2000000LL

typedef enum {
    BUTTON_ACTION_NONE,
    BUTTON_ACTION_SINGLE,
    BUTTON_ACTION_DOUBLE,
    BUTTON_ACTION_LONG,
    BUTTON_ACTION_TRIPLE,
} button_action_t;

typedef struct {
    uint16_t key;
    int64_t expires_us;
} button_frame_t;

typedef struct {
    button_frame_t frames[BUTTON_RECENT_FRAMES];
    uint8_t next;
} button_frame_cache_t;

static inline bool accept_button_frame(button_frame_cache_t *cache, uint8_t transaction,
                                       button_action_t action, int64_t now_us)
{
    const uint16_t key = ((uint16_t)transaction << 8) | (uint8_t)action;
    for (int i = 0; i < BUTTON_RECENT_FRAMES; ++i) {
        if (cache->frames[i].expires_us > now_us && cache->frames[i].key == key) return false;
    }
    cache->frames[cache->next] = (button_frame_t){key, now_us + BUTTON_RETRANSMIT_US};
    cache->next = (cache->next + 1) % BUTTON_RECENT_FRAMES;
    return true;
}
