#ifndef GL30_FOC_H_
#define GL30_FOC_H_

#include <stdbool.h>
#include <stdint.h>

#include "v6_protocol.h"

enum {
  GL30_HAPTIC_DETENT   = 1u << 0,
  GL30_HAPTIC_ENDSTOP  = 1u << 1,
  GL30_HAPTIC_POSITION = 1u << 2,
  GL30_HAPTIC_VELOCITY = 1u << 3,
  GL30_HAPTIC_FRICTION = 1u << 4,
  GL30_HAPTIC_INERTIA  = 1u << 5
};

typedef struct {
  float duty_a;
  float duty_b;
  float duty_c;
  float i_d_a;
  float i_q_a;
  float v_d_v;
  float v_q_v;
  bool valid;
  bool overcurrent;
} gl30_foc_output_t;

typedef struct {
  float theta_mech_rad;
  float theta_unwrapped_rad;
  float theta_elec_rad;
  float velocity_rad_s;
  float acceleration_rad_s2;
  float previous_angle_rad;
  bool observer_initialized;

  float i_alpha_a;
  float i_beta_a;
  float i_d_a;
  float i_q_a;
  float i_d_ref_a;
  float i_q_ref_a;
  float integrator_d_v;
  float integrator_q_v;
  float v_d_v;
  float v_q_v;
  float vbus_v;

  float torque_command_nm;
  float torque_estimate_nm;
  float haptic_torque_nm;
  float command_torque_limit_nm;

  /* 2 kHz haptic behaviour state; not part of the 72-byte wire command. */
  int32_t detent_position;
  float detent_center_rad;
  float detent_fraction; /* Captured with detent_position by the 2 kHz task. */
  bool detent_initialized;
  bool haptic_transition_pending;
  uint16_t haptic_transition_ticks;
  float haptic_transition_from_nm;
  uint16_t click_sequence, click_cooldown;
  uint8_t click_ticks;

  gl30_haptic_command_t active_command;
  uint32_t last_command_nonce;
  uint32_t rejected_commands;
  uint32_t current_ticks;
} gl30_foc_state_t;

#if defined(GL30_FOC_USE_CORDIC)
/* Platform port: finite canonical radians, ADC IRQ exclusive after startup.
 * Failure must return false; caller invalidates the PWM result (no fallback). */
bool gl30_foc_sincos(float angle, float *sine, float *cosine);
#endif

void gl30_foc_init(gl30_foc_state_t *state);
bool gl30_foc_apply_command(gl30_foc_state_t *state, const gl30_haptic_command_t *command);
void gl30_foc_observer_tick_4k(gl30_foc_state_t *state, float angle_rad, bool valid);
/* Caller supplies its measured schedule and a positive voltage-vector ceiling.
 * Invalid input returns neutral duties with valid=false; hardware must coast. */
gl30_foc_output_t gl30_foc_current_tick(
    gl30_foc_state_t *state, float ia_a, float ib_a, float ic_a, float vbus_v,
    float dt_s, float max_voltage_v);
/* Fixed voltage vector for sensor alignment. Current sensing, numeric checks,
 * vector/duty limits remain active; PI integrators are cleared, not regulated. */
gl30_foc_output_t gl30_foc_voltage_tick(
    gl30_foc_state_t *state, float ia_a, float ib_a, float ic_a, float vbus_v,
    float dt_s, float max_voltage_v, float v_d_v, float v_q_v);
void gl30_foc_force_zero(gl30_foc_state_t *state);
void gl30_foc_make_telemetry(
    const gl30_foc_state_t *state,
    uint32_t motor_state,
    uint32_t fault_bits,
    uint32_t warning_bits,
    uint16_t isr_cycles,
    uint16_t encoder_status,
    uint16_t dropped_commands,
    gl30_motor_state_fast_t *out);

#endif
