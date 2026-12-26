// Host-test control for the wall clock stub (defined in tests/stubs/stubs.c).
#pragma once

#include <stdint.h>

// Set the epoch returned by cyd_clock_epoch(); 0 means "not synced yet".
void stub_set_epoch(uint32_t epoch);
uint32_t stub_get_epoch(void);
