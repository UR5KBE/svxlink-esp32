#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#define TALK_GROUP_IDLE_MS 60000

typedef struct {
    atomic_uint selected;
    atomic_uint last_activity_ms;
} talkgroup_t;

typedef int (*talkgroup_send_t)(uint32_t tg, void *arg);

void talkgroup_activity(talkgroup_t *state, uint32_t now_ms);
int talkgroup_select(talkgroup_t *state, uint32_t tg, uint32_t now_ms,
                     talkgroup_send_t send, void *arg);
int talkgroup_local_start(talkgroup_t *state, uint32_t default_tg,
                          uint32_t now_ms, talkgroup_send_t send, void *arg);
int talkgroup_remote_start(talkgroup_t *state, uint32_t tg, uint32_t now_ms,
                           talkgroup_send_t send, void *arg);
int talkgroup_timeout(talkgroup_t *state, uint32_t now_ms,
                      talkgroup_send_t send, void *arg);
