#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include "talkgroup.h"

typedef struct {
    uint32_t last_tg;
    unsigned calls;
    bool fail;
} sender_t;

static int send_tg(uint32_t tg, void *arg)
{
    sender_t *sender = arg;
    sender->last_tg = tg;
    sender->calls++;
    return sender->fail ? -1 : 0;
}

int main(void)
{
    talkgroup_t state = {0};
    sender_t sender = {0};

    assert(talkgroup_select(&state, 25518, 1000, send_tg, &sender) == 0);
    assert(sender.last_tg == 25518);
    assert(talkgroup_remote_start(&state, 25507, 40000, send_tg, &sender) == 0);
    assert(sender.calls == 1);
    assert(talkgroup_timeout(&state, 60999, send_tg, &sender) == 0);
    assert(talkgroup_timeout(&state, 61000, send_tg, &sender) == 1);
    assert(sender.last_tg == 0 && atomic_load(&state.selected) == 0);

    assert(talkgroup_remote_start(&state, 25507, 62000, send_tg, &sender) == 1);
    assert(sender.last_tg == 25507 && atomic_load(&state.selected) == 25507);
    unsigned calls = sender.calls;
    assert(talkgroup_local_start(&state, 25518, 62001, send_tg, &sender) == 0);
    assert(sender.calls == calls && atomic_load(&state.selected) == 25507);
    assert(talkgroup_remote_start(&state, 25507, 70000, send_tg, &sender) == 1);
    assert(sender.calls == calls);
    talkgroup_activity(&state, 100000);
    assert(talkgroup_timeout(&state, 159999, send_tg, &sender) == 0);
    sender.fail = true;
    assert(talkgroup_timeout(&state, 160000, send_tg, &sender) == -1);
    assert(atomic_load(&state.selected) == 25507);
    sender.fail = false;
    assert(talkgroup_timeout(&state, 160001, send_tg, &sender) == 1);
    assert(talkgroup_local_start(&state, 25518, 160002, send_tg, &sender) == 0);
    assert(sender.last_tg == 25518 && atomic_load(&state.selected) == 25518);

    assert(talkgroup_timeout(&state, 160001, send_tg, &sender) == 0);
    assert(talkgroup_select(&state, 1, UINT32_MAX - 100, send_tg, &sender) == 0);
    assert(talkgroup_timeout(&state, 59898, send_tg, &sender) == 0);
    assert(talkgroup_timeout(&state, 59899, send_tg, &sender) == 1);
    assert(talkgroup_local_start(&state, 0, 60000, send_tg, &sender) < 0);
    sender.fail = true;
    assert(talkgroup_remote_start(&state, 25507, 60001, send_tg, &sender) < 0);
    assert(atomic_load(&state.selected) == 0);

    puts("talkgroup selection and timeout tests passed");
    return 0;
}
