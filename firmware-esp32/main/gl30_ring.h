#pragma once
#include "gl30_model.h"

/* Optional GP2 wiring. No pin configuration until the operator opts in. */
bool gl30_ring_enable(bool enabled);
bool gl30_ring_enabled(void);
void gl30_ring_service(const gl30_model *model, uint64_t now_us, bool display_ok);
