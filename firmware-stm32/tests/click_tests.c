#include <math.h>
#include <stdio.h>

#include "control/foc.h"
#include "haptics/haptics.h"

#define CLICK_TAG UINT32_C(0x474C0000)
#define CLICK_PEAK_NM 0.006f

/* The test clock advances one half millisecond per haptic tick. */
enum {
  PROFILE_SETTLE_TICKS = 41,
  CLICK_HALF_TICKS = 8,
  CLICK_DURATION_TICKS = 2 * CLICK_HALF_TICKS,
  CLICK_DEAD_TIME_TICKS = 300
};

static unsigned checks;
static unsigned failures;

#define CHECK(condition, message) \
  do { \
    ++checks; \
    if (!(condition)) { \
      ++failures; \
      fprintf(stderr, "[FAIL] %s\n", (message)); \
    } \
  } while (0)

static void expect_torque_ticks(gl30_foc_state_t *state, unsigned ticks,
                               float torque_nm, const char *message) {
  bool matches = true;
  for (unsigned i = 0u; i < ticks; ++i) {
    gl30_haptic_tick_2k(state, true);
    matches = fabsf(state->torque_command_nm - torque_nm) <= 1.0e-6f && matches;
  }
  CHECK(matches, message);
}

static void apply_texture(gl30_foc_state_t *state, gl30_haptic_command_t *command,
                          uint32_t texture_id) {
  ++command->commandNonce;
  command->textureId = texture_id;
  CHECK(gl30_foc_apply_command(state, command), "haptic command is accepted");
}

static gl30_haptic_command_t settle_profile(gl30_foc_state_t *state, uint32_t mode_flags,
                                           float torque_limit_nm) {
  gl30_haptic_command_t command = {
      .detentWidthRad = 0.25f,
      .detentStrengthNm = 0.020f,
      .userTorqueLimitNm = torque_limit_nm,
      .modeFlags = mode_flags,
      .leaseGeneration = 1u,
  };
  gl30_foc_init(state);
  gl30_foc_observer_tick_4k(state, 0.0f, true);
  apply_texture(state, &command, 0u);
  expect_torque_ticks(state, PROFILE_SETTLE_TICKS, 0.0f, "profile settles at its center");
  return command;
}

static void test_click_preserves_running_detent(void) {
  gl30_foc_state_t state;
  gl30_haptic_command_t command = settle_profile(&state, GL30_HAPTIC_DETENT, 0.050f);
  const float detent_nm = -command.detentStrengthNm;

  /* In the detent's hysteresis band, reinitialization would change the torque sign. */
  state.theta_unwrapped_rad = 0.53f * command.detentWidthRad;
  state.velocity_rad_s = 0.99f;
  expect_torque_ticks(&state, 1u, detent_nm, "the current detent holds in its hysteresis band");

  apply_texture(&state, &command, CLICK_TAG | 1u);
  expect_torque_ticks(&state, 4u, detent_nm + CLICK_PEAK_NM, "the positive phase starts immediately");
  apply_texture(&state, &command, 0u);
  expect_torque_ticks(&state, CLICK_HALF_TICKS - 4u, detent_nm + CLICK_PEAK_NM,
                      "clearing the field leaves the rest of the 4 ms positive phase");
  expect_torque_ticks(&state, CLICK_HALF_TICKS, detent_nm - CLICK_PEAK_NM,
                      "the negative phase lasts 4 ms at the opposite amplitude");
  expect_torque_ticks(&state, 1u, detent_nm, "ordinary detent torque returns at 8 ms");

  state.theta_unwrapped_rad = 0.0f;
  expect_torque_ticks(&state, 1u, 0.0f, "the detent still responds without a profile transition");
}

static void test_event_order_and_dead_time(void) {
  gl30_foc_state_t state;
  gl30_haptic_command_t command = settle_profile(&state, GL30_HAPTIC_DETENT, 0.050f);

  apply_texture(&state, &command, CLICK_TAG | 0xFFFDu);
  expect_torque_ticks(&state, 1u, CLICK_PEAK_NM, "the first observed event starts a click");
  apply_texture(&state, &command, CLICK_TAG | 0xFFFDu);
  expect_torque_ticks(&state, CLICK_HALF_TICKS - 1u, CLICK_PEAK_NM,
                      "another command nonce does not restart the same event");
  expect_torque_ticks(&state, CLICK_HALF_TICKS, -CLICK_PEAK_NM, "the duplicate leaves the phase timing intact");
  expect_torque_ticks(&state, CLICK_DEAD_TIME_TICKS - CLICK_DURATION_TICKS - 1u, 0.0f,
                      "the first event is a one-shot");

  apply_texture(&state, &command, CLICK_TAG | 0xFFFEu);
  expect_torque_ticks(&state, 1u, 0.0f, "a new event is suppressed one tick before 150 ms");
  apply_texture(&state, &command, CLICK_TAG | 0xFFFEu);
  expect_torque_ticks(&state, 1u, 0.0f, "a suppressed event cannot play when the dead time expires");

  apply_texture(&state, &command, CLICK_TAG | 0xFFFFu);
  expect_torque_ticks(&state, CLICK_HALF_TICKS, CLICK_PEAK_NM, "a later fresh event starts a click");
  expect_torque_ticks(&state, CLICK_HALF_TICKS, -CLICK_PEAK_NM, "the later click finishes its negative phase");
  expect_torque_ticks(&state, CLICK_DEAD_TIME_TICKS - CLICK_DURATION_TICKS, 0.0f,
                      "the later event is a one-shot");

  apply_texture(&state, &command, CLICK_TAG | 1u);
  expect_torque_ticks(&state, CLICK_HALF_TICKS, CLICK_PEAK_NM, "the sequence wraps at exactly 150 ms");
  expect_torque_ticks(&state, CLICK_HALF_TICKS, -CLICK_PEAK_NM, "the wrapped event completes its click");
  expect_torque_ticks(&state, CLICK_DEAD_TIME_TICKS - CLICK_DURATION_TICKS, 0.0f,
                      "the wrapped event is a one-shot");

  apply_texture(&state, &command, CLICK_TAG | 0xFFFFu);
  expect_torque_ticks(&state, 1u, 0.0f, "an out-of-order event across wrap is silent after dead time");
  apply_texture(&state, &command, CLICK_TAG | 1u);
  expect_torque_ticks(&state, 1u, 0.0f, "the latest event also stays deduplicated after dead time");
  apply_texture(&state, &command, CLICK_TAG | 2u);
  expect_torque_ticks(&state, 1u, CLICK_PEAK_NM, "old frames do not block the next fresh event");
}

static void test_ineligible_click_inputs(void) {
  static const struct {
    uint32_t mode_flags;
    uint32_t texture_id;
    float speed_rad_s;
    const char *message;
  } cases[] = {
      {0u, CLICK_TAG | 1u, 0.0f, "click requires DETENT"},
      {GL30_HAPTIC_DETENT | GL30_HAPTIC_POSITION, CLICK_TAG | 1u, 0.0f, "POSITION inhibits click"},
      {GL30_HAPTIC_DETENT | GL30_HAPTIC_VELOCITY, CLICK_TAG | 1u, 0.0f, "VELOCITY inhibits click"},
      {GL30_HAPTIC_DETENT, CLICK_TAG | 1u, 1.0f, "click is silent at +1 rad/s"},
      {GL30_HAPTIC_DETENT, CLICK_TAG | 1u, -1.0f, "click is silent at -1 rad/s"},
      {GL30_HAPTIC_DETENT, CLICK_TAG, 0.0f, "event sequence zero is reserved"},
      {GL30_HAPTIC_DETENT, UINT32_C(0x474D0001), 0.0f, "ordinary texture does not start a click"},
  };

  for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    gl30_foc_state_t state;
    gl30_haptic_command_t command = settle_profile(&state, cases[i].mode_flags, 0.050f);
    state.velocity_rad_s = cases[i].speed_rad_s;
    apply_texture(&state, &command, cases[i].texture_id);
    /* Slowing down before the torque tick cannot make a rejected event eligible. */
    state.velocity_rad_s = 0.0f;
    expect_torque_ticks(&state, CLICK_DURATION_TICKS, 0.0f, cases[i].message);
  }
}

static void test_click_limit_and_loss_of_authorization(void) {
  gl30_foc_state_t state;
  const float limit_nm = 0.003f;
  gl30_haptic_command_t command = settle_profile(&state, GL30_HAPTIC_DETENT, limit_nm);

  apply_texture(&state, &command, CLICK_TAG | 1u);
  expect_torque_ticks(&state, CLICK_HALF_TICKS, limit_nm, "the torque limit clips the positive phase");
  expect_torque_ticks(&state, CLICK_HALF_TICKS, -limit_nm, "the torque limit clips the negative phase");
  expect_torque_ticks(&state, CLICK_DEAD_TIME_TICKS - CLICK_DURATION_TICKS, 0.0f,
                      "the clipped click returns to zero");

  apply_texture(&state, &command, CLICK_TAG | 2u);
  expect_torque_ticks(&state, 1u, limit_nm, "a second click starts before authorization is lost");
  gl30_haptic_tick_2k(&state, false);
  CHECK(state.torque_command_nm == 0.0f && state.i_d_ref_a == 0.0f && state.i_q_ref_a == 0.0f,
        "loss of authorization immediately zeros torque and current references");
  expect_torque_ticks(&state, CLICK_DEAD_TIME_TICKS, 0.0f,
                      "restoring authorization does not resume the interrupted click");
  apply_texture(&state, &command, CLICK_TAG | 2u);
  expect_torque_ticks(&state, 1u, 0.0f, "retransmitting an interrupted click cannot replay it");

  gl30_haptic_tick_2k(&state, false);
  apply_texture(&state, &command, CLICK_TAG | 3u);
  expect_torque_ticks(&state, 1u, 0.0f, "a click sent without prior authorization is silent");
  apply_texture(&state, &command, 0u);
  apply_texture(&state, &command, CLICK_TAG | 4u);
  expect_torque_ticks(&state, PROFILE_SETTLE_TICKS, 0.0f, "an event during settling does not queue a click");
  apply_texture(&state, &command, CLICK_TAG | 4u);
  expect_torque_ticks(&state, 1u, 0.0f, "repeating the unsettled event after settling is silent");
  apply_texture(&state, &command, CLICK_TAG | 5u);
  expect_torque_ticks(&state, 1u, limit_nm, "a fresh click works once authorized and settled");
}

int main(void) {
  test_click_preserves_running_detent();
  test_event_order_and_dead_time();
  test_ineligible_click_inputs();
  test_click_limit_and_loss_of_authorization();

  if (failures != 0u) {
    fprintf(stderr, "click tests: %u checks, %u failures\n", checks, failures);
    return 1;
  }
  printf("click tests: %u checks passed\n", checks);
  return 0;
}
