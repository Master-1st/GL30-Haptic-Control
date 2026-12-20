#ifndef GL30_APP_H_
#define GL30_APP_H_

#include <stdint.h>

/* SWD watch: read only a stable, even seq. No ABI change on the ESP link. */
typedef struct {
  uint32_t seq;
  uint32_t revision, logic_only, electrical_zero_valid;
  uint64_t time_us;
  uint16_t adc_raw[5]; /* SOA, SOB, SOC, VBUS, NTC */
  uint16_t encoder_angle_raw, encoder_diag_raw, isr_cycles;
  uint32_t encoder_samples, encoder_faults;
  uint32_t faults, warnings, power_stage, startup, zero_samples, missed_updates;
  float vbus_v, motor_c, offsets[3];
  uint32_t pwm_moe, bkin_high, vm_request, nsleep, drvoff;
  uint32_t bq_result, bq_register, bq_fault, bq_status, bq_sample_age_us;
  uint16_t pd_input_mv, sys_mv, input_limit_ma, encoder_error_raw;
  uint32_t encoder_clears, encoder_recoveries, encoder_clear_faults;
  uint8_t encoder_error_valid, encoder_error;
} gl30_r10_diagnostics_t;

extern volatile gl30_r10_diagnostics_t g_gl30_r10;
void gl30_app_init(void);
void gl30_app_run_once(void);
void gl30_app_emergency_off(void);

void gl30_app_dma1_channel1_irq(void);
void gl30_app_dma1_channel2_irq(void);
void gl30_app_adc1_2_irq(void);
void gl30_app_tim1_break_irq(void);
void gl30_app_tim2_irq(void);
void gl30_app_usart3_irq(void);
void gl30_app_tim6_irq(void);
void gl30_app_tim7_irq(void);

#endif
