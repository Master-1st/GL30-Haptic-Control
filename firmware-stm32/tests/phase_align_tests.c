#include "../control/phase_align.h"

#include <math.h>
#include <stdio.h>

static const uint32_t start_us = 10000u;
static const uint32_t tick_us = 500u;
static const float initial_rad = 6.6331853f;
static const float two_pi = 6.2831853071795864769f;
static unsigned checks;
static unsigned failed;

#define CHECK(condition, message)                                      \
  do {                                                                  \
    ++checks;                                                           \
    if (!(condition)) {                                                 \
      ++failed;                                                         \
      fprintf(stderr, "[FAIL] %s\n", (message));                         \
    }                                                                   \
  } while (0)

static float follow_field(gl30_align_t *alignment, float mechanical_per_field,
                          float current_a) {
  float previous_field = alignment->field_rad;
  float mechanical_rad = initial_rad;
  float peak_drive_v = 0.0f;
  for (uint32_t elapsed = tick_us;
       elapsed <= 6100000u && alignment->stage == GL30_ALIGN_RUNNING;
       elapsed += tick_us) {
    const float field = alignment->field_rad;
    const float field_delta = remainderf(field - previous_field, two_pi);
    const float mechanical_delta = field_delta * mechanical_per_field;
    mechanical_rad += mechanical_delta;
    previous_field = field;
    gl30_align_step(alignment, start_us + elapsed, mechanical_rad,
                    mechanical_delta * 2000.0f, current_a, true);
    peak_drive_v = fmaxf(peak_drive_v, alignment->drive_v);
  }
  return peak_drive_v;
}

static void test_forward_and_reverse_calibration(void) {
  const float directions[] = {1.0f, -1.0f};
  for (unsigned i = 0u; i < sizeof(directions) / sizeof(directions[0]); ++i) {
    gl30_align_t alignment = {0};
    const float direction = directions[i];
    CHECK(gl30_align_start(&alignment, start_us, initial_rad),
          "a fresh session accepts an explicit alignment start");

    const float peak_drive_v = follow_field(&alignment, direction / 7.0f, 0.35f);

    CHECK(alignment.stage == GL30_ALIGN_DONE && alignment.drive_v == 0.0f,
          direction > 0.0f ? "forward rotor travel calibrates and releases drive"
                           : "reverse rotor travel calibrates and releases drive");
    CHECK(fabsf(peak_drive_v - 0.28f) < 0.0001f,
          "the alignment field reaches the 0.28 V hold voltage");
    CHECK(alignment.direction == direction &&
              fabsf(alignment.zero_rad - remainderf(initial_rad, two_pi)) < 0.005f,
          "calibration reports the measured direction and the stationary zero");
    CHECK(!gl30_align_start(&alignment, start_us + 6200000u, initial_rad) &&
              alignment.stage == GL30_ALIGN_DONE && alignment.drive_v == 0.0f,
          "a completed calibration cannot start a second session before reset");
  }
}

static void test_unqualified_motion_or_current_aborts(void) {
  const struct {
    float mechanical_per_field;
    float current_a;
    const char *message;
  } cases[] = {
      {0.0f, 0.35f, "a stationary rotor fails alignment"},
      {1.0f / 7.0f, 0.05f, "normal travel with insufficient current fails alignment"},
      {1.0f / 6.0f, 0.35f, "travel from the wrong pole pair count fails alignment"},
  };
  for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    gl30_align_t alignment = {0};
    CHECK(gl30_align_start(&alignment, start_us, initial_rad),
          "the motion rejection fixture starts alignment");
    (void)follow_field(&alignment, cases[i].mechanical_per_field, cases[i].current_a);
    CHECK(alignment.stage == GL30_ALIGN_ABORTED && alignment.drive_v == 0.0f,
          cases[i].message);
  }
}

static void test_unsafe_or_missing_sample_shuts_off_drive(void) {
  const struct {
    uint32_t gap_us;
    float speed_rad_s;
    float current_a;
    bool permitted;
    const char *message;
  } cases[] = {
      {500u, 6.1f, 0.35f, true, "speed above 6 rad/s aborts on the next sample"},
      {500u, 0.0f, 0.61f, true, "current above 0.60 A aborts on the next sample"},
      {2001u, 0.0f, 0.35f, true, "a sample gap over 2 ms aborts alignment"},
      {500u, 0.0f, 0.35f, false, "loss of permission immediately aborts alignment"},
  };
  for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    gl30_align_t alignment = {0};
    CHECK(gl30_align_start(&alignment, start_us, initial_rad),
          "the sample rejection fixture starts alignment");
    gl30_align_step(&alignment, start_us + 2000u, initial_rad, 0.0f, 0.35f, true);
    CHECK(alignment.stage == GL30_ALIGN_RUNNING && alignment.drive_v > 0.0f,
          "an exactly 2 ms sample gap still permits alignment");
    gl30_align_step(&alignment, start_us + 2000u + cases[i].gap_us, initial_rad,
                    cases[i].speed_rad_s, cases[i].current_a, cases[i].permitted);
    CHECK(alignment.stage == GL30_ALIGN_ABORTED && alignment.drive_v == 0.0f,
          cases[i].message);
  }
}

static void test_explicit_cancel_aborts(void) {
  gl30_align_t alignment = {0};
  CHECK(gl30_align_start(&alignment, start_us, initial_rad),
        "the cancel fixture starts alignment");
  gl30_align_step(&alignment, start_us + tick_us, initial_rad, 0.0f, 0.35f, true);
  gl30_align_abort(&alignment);
  CHECK(alignment.stage == GL30_ALIGN_ABORTED && alignment.drive_v == 0.0f,
        "an explicit cancel immediately releases alignment drive");
  CHECK(!gl30_align_start(&alignment, start_us + 2u * tick_us, initial_rad),
        "a cancelled session cannot start again before reset");
}

int main(void) {
  test_forward_and_reverse_calibration();
  test_unqualified_motion_or_current_aborts();
  test_unsafe_or_missing_sample_shuts_off_drive();
  test_explicit_cancel_aborts();
  printf("phase alignment: %u checks, %u failed\n", checks, failed);
  return failed == 0u ? 0 : 1;
}
