#include "talkgroup.h"

void talkgroup_activity(talkgroup_t *state, uint32_t now_ms)
{
    atomic_store(&state->last_activity_ms, now_ms);
}

int talkgroup_select(talkgroup_t *state, uint32_t tg, uint32_t now_ms,
                     talkgroup_send_t send, void *arg)
{
    int rc = send(tg, arg);
    if (rc < 0) {
        return rc;
    }
    atomic_store(&state->selected, tg);
    talkgroup_activity(state, now_ms);
    return 0;
}

int talkgroup_local_start(talkgroup_t *state, uint32_t default_tg,
                          uint32_t now_ms, talkgroup_send_t send, void *arg)
{
    if (atomic_load(&state->selected) == 0) {
        if (default_tg == 0) {
            return -1;
        }
        return talkgroup_select(state, default_tg, now_ms, send, arg);
    }
    return 0;
}

int talkgroup_remote_start(talkgroup_t *state, uint32_t tg, uint32_t now_ms,
                           talkgroup_send_t send, void *arg)
{
    uint32_t selected = atomic_load(&state->selected);
    if (tg == 0 || (selected != 0 && selected != tg)) {
        return 0;
    }
    if (selected == 0 && talkgroup_select(state, tg, now_ms, send, arg) < 0) {
        return -1;
    }
    talkgroup_activity(state, now_ms);
    return 1;
}

int talkgroup_timeout(talkgroup_t *state, uint32_t now_ms,
                      talkgroup_send_t send, void *arg)
{
    uint32_t last = atomic_load(&state->last_activity_ms);
    if (atomic_load(&state->selected) == 0 ||
        (int32_t)(now_ms - last) < TALK_GROUP_IDLE_MS) {
        return 0;
    }
    return talkgroup_select(state, 0, now_ms, send, arg) < 0 ? -1 : 1;
}
