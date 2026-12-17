#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t last_local_ms;
    uint64_t last_remote_ms;
    bool local_seen;
    bool remote_seen;
} radio_gate_t;

void radio_gate_local_input(radio_gate_t *gate, bool active, uint64_t now_ms);
void radio_gate_remote_audio(radio_gate_t *gate, uint64_t now_ms);
bool radio_gate_local_active(const radio_gate_t *gate, uint64_t now_ms,
                             bool connected, bool remote_busy);
bool radio_gate_remote_active(const radio_gate_t *gate, uint64_t now_ms,
                              bool connected);
void radio_gate_reset_remote(radio_gate_t *gate);
