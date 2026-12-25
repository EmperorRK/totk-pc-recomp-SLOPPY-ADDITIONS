// The Dream Home shop's room limit in its event flow (house_flow.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

// Raises the room limit in the event flow file p[0..n) (BFEVFL) in place. The number of checks changed: 0 when none has
// the game's limit, -1 with nothing changed when p is not an event flow the port can read.
int house_flow_patch(uint8_t *p, size_t n);
