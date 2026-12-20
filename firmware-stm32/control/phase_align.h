#ifndef GL30_PHASE_ALIGN_H_
#define GL30_PHASE_ALIGN_H_
#include <stdint.h>
#include <stdbool.h>

typedef enum {
  GL30_ALIGN_IDLE, GL30_ALIGN_RUNNING, GL30_ALIGN_DONE, GL30_ALIGN_ABORTED
} gl30_align_stage_t;

typedef struct {
  gl30_align_stage_t stage;
  uint32_t start_us, last_us;
  float start_rad, origin_rad, forward_rad, zero_rad, direction;
  float field_rad, drive_v, sum_rad, min_rad, max_rad, sum_id;
  uint16_t samples;
  uint8_t window;
} gl30_align_t;

/* One explicit session per reset. Mechanical radians are unwrapped.
 * Call from a 2 kHz task, with fresh encoder and ADC data. */
bool gl30_align_start(gl30_align_t *a, uint32_t now_us, float mechanical_rad);
void gl30_align_step(gl30_align_t *a, uint32_t now_us, float mechanical_rad,
                     float speed_rad_s, float measured_id_a, bool permitted);
void gl30_align_abort(gl30_align_t *a);
#endif
