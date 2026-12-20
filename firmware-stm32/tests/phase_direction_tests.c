#include "../config/board_config.h"
#include "../control/foc.h"
#include "../haptics/haptics.h"

#include <math.h>
#include <stdio.h>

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

static void test_reverse_electrical_angle(void) {
  gl30_foc_state_t state;
  gl30_foc_init(&state);
  gl30_foc_observer_tick_4k(&state, 0.45f, true);
  CHECK(state.observer_initialized && fabsf(state.theta_unwrapped_rad - 0.45f) < 0.0001f &&
            fabsf(state.theta_elec_rad + 0.70f) < 0.0001f,
        "the reverse profile changes the electrical sign and preserves encoder coordinates");
}

static void test_reverse_command_current_sign(void) {
  gl30_foc_state_t state = {
      .observer_initialized = true,
      .theta_unwrapped_rad = 0.15f,
      .command_torque_limit_nm = 0.06f,
      .active_command = {
          .modeFlags = GL30_HAPTIC_POSITION,
          .targetPositionRad = 0.25f,
          .endstopStrengthNm = 0.20f,
      },
  };
  gl30_haptic_tick_2k(&state, true);
  CHECK(fabsf(state.torque_command_nm - 0.020f) < 0.0001f &&
            fabsf(state.i_q_ref_a + 0.020f / GL30_MOTOR_KT_NM_PER_A) < 0.0001f,
        "positive mechanical torque requests negative q-axis current");
}

static void test_reverse_measured_torque_sign(void) {
  gl30_foc_state_t state;
  gl30_foc_init(&state);
  gl30_foc_observer_tick_4k(&state, 0.35f, true);
  /* At electrical zero the balanced phase currents give about -0.5 A after CSA correction. */
  const gl30_foc_output_t output = gl30_foc_voltage_tick(
      &state, 0.0f, -0.4330127f, 0.4330127f, 13.0f,
      1.0f / (float)GL30_PWM_HZ, 1.0f, 0.0f, 0.0f);
  CHECK(output.valid && fabsf(output.i_q_a + 0.50f) < 0.01f &&
            state.torque_estimate_nm > 0.0f &&
            fabsf(state.torque_estimate_nm + output.i_q_a * GL30_MOTOR_KT_NM_PER_A) < 0.000001f,
        "measured negative q-axis current estimates positive mechanical torque");
}

int main(void) {
  test_reverse_electrical_angle();
  test_reverse_command_current_sign();
  test_reverse_measured_torque_sign();
  printf("phase direction: %u checks, %u failed\n", checks, failed);
  return failed == 0u ? 0 : 1;
}
