#include <assert.h>
#include <stdio.h>

#include "radio_gate.h"

int main(void)
{
    radio_gate_t gate = {0};
    assert(!radio_gate_local_active(&gate, 0, true, false));
    assert(!radio_gate_remote_active(&gate, 0, true));

    radio_gate_local_input(&gate, true, 1000);
    assert(radio_gate_local_active(&gate, 1000, true, false));
    assert(!radio_gate_remote_active(&gate, 1000, true));
    assert(radio_gate_local_active(&gate, 1349, true, false));
    assert(!radio_gate_local_active(&gate, 1350, true, false));
    assert(!radio_gate_local_active(&gate, 1001, false, false));
    assert(!radio_gate_local_active(&gate, 1001, true, true));

    radio_gate_remote_audio(&gate, 2000);
    assert(radio_gate_remote_active(&gate, 2000, true));
    assert(radio_gate_remote_active(&gate, 2349, true));
    assert(!radio_gate_remote_active(&gate, 2350, true));
    assert(!radio_gate_remote_active(&gate, 2001, false));
    radio_gate_remote_audio(&gate, 2400);
    radio_gate_reset_remote(&gate);
    assert(!radio_gate_remote_active(&gate, 2401, true));

    puts("radio gate tests passed");
    return 0;
}
