#include "phase_align.h"
#include "../config/board_config.h"
#include <math.h>
#include <stddef.h>

#define TURN_RAD 6.283185307179586f
#define PITCH_RAD (TURN_RAD / (float)GL30_MOTOR_POLE_PAIRS)
#define HOLD_VOLTS 0.28f

bool gl30_align_start(gl30_align_t *a, uint32_t now_us, float mechanical_rad) {
  if (a == NULL || a->stage != GL30_ALIGN_IDLE || !isfinite(mechanical_rad))
    return false;
  *a = (gl30_align_t){.stage = GL30_ALIGN_RUNNING,
                     .start_us = now_us, .last_us = now_us, .start_rad = mechanical_rad};
  return true;
}

void gl30_align_abort(gl30_align_t *a) {
  if (a == NULL || a->stage != GL30_ALIGN_RUNNING) return;
  a->drive_v = a->direction = a->zero_rad = 0.0f;
  a->stage = GL30_ALIGN_ABORTED;
}

static float smooth(float x) { return x * x * (3.0f - 2.0f * x); }

/* Hold at both ends of the sweep. A stalled shaft, an incorrect pole count,
 * belts pulling back and non-repeatable cogging must not give a valid zero. */
static bool finish_hold(gl30_align_t *a) {
  if (a->samples < 100u || a->max_rad - a->min_rad > 0.016f) return false;
  const float mean = a->sum_rad / (float)a->samples;
  const float current = a->sum_id / (float)a->samples;
  if (current < 0.15f || current > 0.55f) return false;
  if (a->window == 0u) {
    a->origin_rad = mean;
  } else if (a->window == 1u) {
    if (fabsf(fabsf(mean - a->origin_rad) - PITCH_RAD) > 0.05f * PITCH_RAD)
      return false;
    a->forward_rad = mean;
  } else {
    const float sign = a->forward_rad > a->origin_rad ? 1.0f : -1.0f;
    const float corrected = a->forward_rad - sign * PITCH_RAD;
    if (fabsf(mean - a->origin_rad) > 0.020f ||
        fabsf(mean - corrected) > 0.05f * PITCH_RAD) return false;
    a->zero_rad = remainderf((mean + a->origin_rad + corrected) / 3.0f, TURN_RAD);
    a->direction = sign;
    a->drive_v = 0.0f;
    a->stage = GL30_ALIGN_DONE;
  }
  ++a->window;
  a->samples = 0u;
  a->sum_rad = a->sum_id = 0.0f;
  return true;
}

void gl30_align_step(gl30_align_t *a, uint32_t now, float angle, float speed,
                     float id, bool permitted) {
  if (a == NULL || a->stage != GL30_ALIGN_RUNNING) return;
  const uint32_t t = now - a->start_us;
  if (!permitted || now - a->last_us > 2000u || !isfinite(angle) ||
      !isfinite(speed) || !isfinite(id) || fabsf(speed) > 6.0f ||
      fabsf(id) > 0.60f || fabsf(angle - a->start_rad) > 1.65f * PITCH_RAD ||
      t > 6002000u || a->window >= 3u) {
    gl30_align_abort(a);
    return;
  }
  if (now == a->last_us) return;
  a->last_us = now;
  a->drive_v = t < 800000u ? HOLD_VOLTS * smooth((float)t / 800000.0f) : HOLD_VOLTS;
  if (t < 1000000u) a->field_rad = 0.0f;
  else if (t < 3000000u) a->field_rad = TURN_RAD * smooth((float)(t - 1000000u) / 2000000.0f);
  else if (t < 3500000u) a->field_rad = TURN_RAD;
  else if (t < 5500000u) a->field_rad = TURN_RAD * smooth((float)(5500000u - t) / 2000000.0f);
  else a->field_rad = 0.0f;

  static const uint32_t end_us[] = {1000000u, 3500000u, 6000000u};
  const uint32_t end = end_us[a->window];
  if (t >= end - 100000u) {
    if (a->samples == 0u || angle < a->min_rad) a->min_rad = angle;
    if (a->samples == 0u || angle > a->max_rad) a->max_rad = angle;
    ++a->samples;
    a->sum_rad += angle;
    a->sum_id += id;
    if (t >= end && !finish_hold(a)) gl30_align_abort(a);
  }
}
