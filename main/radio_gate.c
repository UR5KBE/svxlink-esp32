#include "radio_gate.h"

#define LOCAL_TAIL_MS 350
#define REMOTE_TAIL_MS 350

void radio_gate_local_input(radio_gate_t *gate, bool active, uint64_t now_ms)
{
    if (active) {
        gate->last_local_ms = now_ms;
        gate->local_seen = true;
    }
}

void radio_gate_remote_audio(radio_gate_t *gate, uint64_t now_ms)
{
    gate->last_remote_ms = now_ms;
    gate->remote_seen = true;
}

bool radio_gate_remote_active(const radio_gate_t *gate, uint64_t now_ms,
                              bool connected)
{
    return connected && gate->remote_seen && now_ms >= gate->last_remote_ms &&
           now_ms - gate->last_remote_ms < REMOTE_TAIL_MS;
}

bool radio_gate_local_active(const radio_gate_t *gate, uint64_t now_ms,
                             bool connected, bool remote_busy)
{
    return connected && !remote_busy && gate->local_seen &&
           now_ms >= gate->last_local_ms &&
           now_ms - gate->last_local_ms < LOCAL_TAIL_MS;
}

void radio_gate_reset_remote(radio_gate_t *gate)
{
    gate->remote_seen = false;
}
