#include "bq25798.h"
#include <stddef.h>

/* B R2, external PD controller, CE held high by hardware. Never request
 * charging, battery backup, OTG, a register reset or a new PD contract. */
enum {
  IDENTIFY, CHECK_HIZ, DISABLE_CHARGE, STOP_WD_CHG, SET_WATCHDOG, NO_DPDM,
  SET_LOW_LIMIT, ADC_MASK0, ADC_MASK1, CHECK_CELL, CHECK_VREG, CHECK_LIMITS,
  CHECK_OTG, CHECK_CHARGE, CHECK_STOP, CHECK_WD, CHECK_DPDM, CHECK_LIMIT,
  CHECK_SYS, CHECK_MASK0, CHECK_MASK1, START_ADC, WAIT_ADC, DONE_ADC,
  READ_INPUT, READ_SYSTEM, READ_STATUS, READ_FAULT, SET_RUN_LIMIT,
  SET_MINIMUM, FEED_WATCHDOG
};

static gl30_bq_result_t fail(gl30_bq_t *s, gl30_bq_result_t reason) {
  s->ready = false;
  s->result = reason;
  return reason;
}

bool gl30_bq_ready(const gl30_bq_t *s, uint32_t now_us) {
  return s != NULL && s->ready && s->result == GL30_BQ_OK &&
         now_us - s->sampled < GL30_BQ_MAX_AGE_US;
}

static bool put(gl30_bq_t *s, uint8_t reg, uint16_t value, uint8_t n) {
  const uint8_t bytes[] = {(uint8_t)(value >> 8), (uint8_t)value};
  s->reg = reg;
  return gl30_bq_write(reg, &bytes[2u - n], n);
}

static bool get(gl30_bq_t *s, uint8_t reg, uint16_t *value, uint8_t n) {
  uint8_t bytes[2] = {0};
  s->reg = reg;
  if (!gl30_bq_read(reg, &bytes[2u - n], n)) return false;
  *value = (uint16_t)((uint16_t)bytes[0] << 8) | bytes[1];
  return true;
}

gl30_bq_result_t gl30_bq_step(gl30_bq_t *s, uint32_t now) {
  uint16_t v = 0u;
  if (s == NULL) return GL30_BQ_IO;
  if (s->result > GL30_BQ_OK) return s->result;
  if (!s->started_once) {
    s->started_once = true;
    s->started = s->due = now;
  }
  if ((s->ready && !gl30_bq_ready(s, now)) ||
      (!s->ready && now - s->started >= 3000000u))
    return fail(s, GL30_BQ_TIMEOUT);
  if ((int32_t)(now - s->due) < 0) return s->result;
  s->due = now + 500u;
  uint8_t next = (uint8_t)(s->phase + 1u);
  bool ok = true;
  switch (s->phase) {
    case IDENTIFY:
      ok = get(s, 0x48, &v, 1);
      s->part = (uint8_t)v;
      if (ok && (v & 0x38u) != 0x18u) return fail(s, GL30_BQ_ID);
      break;
    case CHECK_HIZ:
      ok = get(s, 0x0f, &v, 1);
      if (ok && (v & 0x45u)) return fail(s, GL30_BQ_PROFILE);
      break;
    case DISABLE_CHARGE: ok = put(s, 0x0f, 0x82, 1); break;
    case STOP_WD_CHG: ok = put(s, 0x09, 0x25, 1); break;
    case SET_WATCHDOG:
    case FEED_WATCHDOG:
      ok = put(s, 0x10, 0x9d, 1); /* 18 V OVP, 40 s WD, W1 pulse */
      s->fed = now;
      next = s->phase == SET_WATCHDOG ? NO_DPDM : CHECK_CELL;
      break;
    case NO_DPDM: ok = put(s, 0x11, 0, 1); break;
    case SET_LOW_LIMIT: ok = put(s, 0x06, 50, 2); break;
    case ADC_MASK0: ok = put(s, 0x2f, 0xd6, 1); break;
    case ADC_MASK1: ok = put(s, 0x30, 0xf0, 1); break;
    case CHECK_CELL:
      ok = get(s, 0x0a, &v, 1);
      if (ok && (v & 0xc0u) != 0x80u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_VREG:
      ok = get(s, 0x01, &v, 2);
      if (ok && v != 1260u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_LIMITS:
      ok = get(s, 0x14, &v, 1);
      if (ok && (v & 6u) != 6u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_OTG:
      ok = get(s, 0x12, &v, 1);
      if (ok && (v & 0x40u)) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_CHARGE:
      ok = get(s, 0x0f, &v, 1);
      if (ok && v != 0x82u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_STOP:
      ok = get(s, 0x09, &v, 1);
      if (ok && (v & 0x60u) != 0x20u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_WD:
      ok = get(s, 0x10, &v, 1);
      if (ok && (v & 0xf7u) != 0x95u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_DPDM:
      ok = get(s, 0x11, &v, 1);
      if (ok && v != 0u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_LIMIT:
      ok = get(s, 0x06, &v, 2);
      if (ok && v != (s->raised ? 150u : 50u)) return fail(s, GL30_BQ_PROFILE);
      s->limit_ma = (uint16_t)(10u * v);
      break;
    case CHECK_SYS:
      if (s->raised) {
        ok = get(s, 0x00, &v, 1);
        if (ok && v != 32u) return fail(s, GL30_BQ_PROFILE);
      }
      break;
    case CHECK_MASK0:
      ok = get(s, 0x2f, &v, 1);
      if (ok && v != 0xd6u) return fail(s, GL30_BQ_PROFILE);
      break;
    case CHECK_MASK1:
      ok = get(s, 0x30, &v, 1);
      if (ok && v != 0xf0u) return fail(s, GL30_BQ_PROFILE);
      break;
    case START_ADC:
      ok = put(s, 0x2e, 0xe0, 1); /* one-shot, 13 bits, VBUS + VSYS */
      s->conversion = now;
      s->due = now + 15000u;
      break;
    case WAIT_ADC:
      ok = get(s, 0x2e, &v, 1);
      if (ok && (v & 0x7cu) != 0x60u) return fail(s, GL30_BQ_PROFILE);
      if (v & 0x80u) {
        if (now - s->conversion > 50000u) return fail(s, GL30_BQ_TIMEOUT);
        next = WAIT_ADC;
      }
      break;
    case DONE_ADC:
      ok = get(s, 0x1e, &v, 1);
      if (ok && !(v & 0x20u)) return fail(s, GL30_BQ_STATUS);
      break;
    case READ_INPUT: ok = get(s, 0x35, &s->input_mv, 2); break;
    case READ_SYSTEM: ok = get(s, 0x3d, &s->system_mv, 2); break;
    case READ_STATUS:
      s->reg = 0x1b;
      ok = gl30_bq_read(s->reg, s->status, 3);
      if (ok && ((s->status[0] & 0x20u) ||
                 (s->status[1] & 0xe0u) || (s->status[2] & 0x06u)))
        return fail(s, GL30_BQ_STATUS);
      break;
    case READ_FAULT:
      ok = get(s, 0x20, &s->fault, 2);
      if (!ok) break;
      if (s->fault != 0u) return fail(s, GL30_BQ_STATUS);
      if (s->input_mv > 16000u || s->system_mv > 12500u)
        return fail(s, GL30_BQ_VOLTAGE);
      /* HUSB238 can still be negotiating from 5 V when the MCU boots.
       * Stay at 500 mA, with VM off, within the original startup deadline.
       * A fault or overvoltage above never gets this grace period. */
      if (!s->raised && (s->input_mv < 14000u || (s->status[0] & 0x09u) != 0x09u)) {
        s->due = now + 25000u;
        next = CHECK_CELL;
        break;
      }
      if ((s->status[0] & 0xe9u) != 0x09u) return fail(s, GL30_BQ_STATUS);
      if (s->input_mv < 14000u || s->system_mv < (s->raised ? 10000u : 8500u))
        return fail(s, GL30_BQ_VOLTAGE);
      if (!s->raised) break;
      if (now - s->conversion >= GL30_BQ_MAX_AGE_US) return fail(s, GL30_BQ_TIMEOUT);
      s->sampled = s->conversion;
      if (s->good < 2u) ++s->good;
      if (s->good >= 2u) {
        s->ready = true;
        s->result = GL30_BQ_OK;
      }
      next = now - s->fed >= 5000000u ? FEED_WATCHDOG : CHECK_CELL;
      break;
    case SET_RUN_LIMIT: ok = put(s, 0x06, 150, 2); break;
    case SET_MINIMUM:
      ok = put(s, 0x00, 32, 1); /* VSYSMIN = 2.5 + 32 * 0.25 V */
      s->raised = ok;
      s->due = now + 20000u;
      next = CHECK_CELL;
      break;
    default: return fail(s, GL30_BQ_PROFILE);
  }
  if (!ok) return fail(s, GL30_BQ_IO);
  s->phase = next;
  return s->result;
}
