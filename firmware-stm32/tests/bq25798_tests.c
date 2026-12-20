#include "../drivers/bq25798.h"

#include <stdio.h>
#include <string.h>

enum {
  REG_SYSTEM_MIN = 0x00,
  REG_CHARGE_VOLTAGE = 0x01,
  REG_INPUT_LIMIT = 0x06,
  REG_CELL_COUNT = 0x0a,
  REG_CHARGE_CONTROL = 0x0f,
  REG_WATCHDOG = 0x10,
  REG_OTG_CONTROL = 0x12,
  REG_CURRENT_CONTROL = 0x14,
  REG_STATUS = 0x1b,
  REG_ADC_STATUS = 0x1e,
  REG_FAULT = 0x20,
  REG_ADC_CONTROL = 0x2e,
  REG_ADC_CHANNELS_0 = 0x2f,
  REG_ADC_CHANNELS_1 = 0x30,
  REG_VBUS = 0x35,
  REG_VSYS = 0x3d,
  REG_PART = 0x48,
  REG_COUNT = 0x49,
  ADC_ENABLE = 0x80,
  ADC_DONE = 0x20,
  LIMIT_500_MA = 50,
  LIMIT_1500_MA = 150,
};

typedef struct {
  uint8_t reg;
  uint16_t value;
  bool write;
} transfer_t;

static struct {
  uint8_t registers[REG_COUNT];
  transfer_t transfers[2048];
  size_t count;
  uint32_t now_us;
  uint32_t adc_due_us;
  bool online;
  bool ignore_input_limit_write;
  bool adc_stalled;
} bus;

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

static void set_word(uint8_t reg, uint16_t value) {
  bus.registers[reg] = (uint8_t)(value >> 8);
  bus.registers[reg + 1u] = (uint8_t)value;
}

static void record_transfer(bool write, uint8_t reg, const uint8_t *data,
                            uint8_t length) {
  const size_t index = bus.count++;
  if (index >= sizeof(bus.transfers) / sizeof(bus.transfers[0])) {
    CHECK(false, "the I2C trace fits in the fixture");
    return;
  }
  uint16_t value = 0u;
  if (data != NULL && length != 0u) {
    value = length == 2u ? (uint16_t)(((uint16_t)data[0] << 8) | data[1]) : data[0];
  }
  bus.transfers[index] = (transfer_t){.reg = reg, .value = value, .write = write};
}

bool gl30_bq_read(uint8_t reg, uint8_t *data, uint8_t length) {
  const bool valid = bus.online && length != 0u && (unsigned)reg + length <= REG_COUNT;
  if (valid) {
    if ((bus.registers[REG_ADC_CONTROL] & ADC_ENABLE) != 0u &&
        !bus.adc_stalled && bus.now_us >= bus.adc_due_us) {
      bus.registers[REG_ADC_CONTROL] &= (uint8_t)~ADC_ENABLE;
      bus.registers[REG_ADC_STATUS] |= ADC_DONE;
    }
    memcpy(data, &bus.registers[reg], length);
  }
  record_transfer(false, reg, valid ? data : NULL, length);
  return valid;
}

bool gl30_bq_write(uint8_t reg, const uint8_t *data, uint8_t length) {
  record_transfer(true, reg, data, length);
  if (!bus.online || length == 0u || (unsigned)reg + length > REG_COUNT) {
    return false;
  }
  if (reg == REG_INPUT_LIMIT && bus.ignore_input_limit_write) {
    return true;
  }
  if (reg == REG_CHARGE_CONTROL) {
    CHECK((data[0] & 0x20u) == 0u, "the driver never commands charging on");
  }
  if (reg == REG_OTG_CONTROL) {
    CHECK((data[0] & 0x40u) == 0u, "the driver never commands OTG on");
  }
  memcpy(&bus.registers[reg], data, length);
  if (reg == REG_WATCHDOG) {
    bus.registers[REG_WATCHDOG] &= (uint8_t)~0x08u; /* WD_RST is self-clearing. */
  }
  if (reg == REG_ADC_CONTROL && (data[0] & ADC_ENABLE) != 0u) {
    bus.registers[REG_ADC_STATUS] &= (uint8_t)~ADC_DONE;
    bus.adc_due_us = bus.now_us + 12000u;
  }
  return true;
}

static void reset_bus(void) {
  memset(&bus, 0, sizeof(bus));
  bus.online = true;
  bus.registers[REG_PART] = 0x19u;
  bus.registers[REG_CELL_COUNT] = 0x80u; /* PROG strap selects three cells. */
  bus.registers[REG_SYSTEM_MIN] = 26u; /* 9 V reset value for the 3S profile. */
  bus.registers[REG_STATUS] = 0x09u; /* PG_STAT and VBUS_PRESENT_STAT. */
  bus.registers[REG_CHARGE_CONTROL] = 0xa2u;
  bus.registers[REG_WATCHDOG] = 0x85u;
  bus.registers[REG_CURRENT_CONTROL] = 0x16u;
  set_word(REG_CHARGE_VOLTAGE, 1260u);
  set_word(REG_INPUT_LIMIT, 300u);
  set_word(REG_VBUS, 15000u);
  set_word(REG_VSYS, 10700u);
}

static gl30_bq_result_t step(gl30_bq_t *charger) {
  const size_t before = bus.count;
  bus.now_us += 1000u;
  const gl30_bq_result_t result = gl30_bq_step(charger, bus.now_us);
  CHECK(bus.count - before <= 1u, "each charger step performs at most one I2C transfer");
  return result;
}

static gl30_bq_result_t advance(gl30_bq_t *charger, bool stop_when_ready) {
  gl30_bq_result_t result = GL30_BQ_WAIT;
  for (unsigned i = 0u; i < 2000u; ++i) {
    result = step(charger);
    if ((result != GL30_BQ_WAIT && result != GL30_BQ_OK) ||
        (stop_when_ready && gl30_bq_ready(charger, bus.now_us))) {
      break;
    }
  }
  return result;
}

static size_t find_transfer(size_t first, bool write, uint8_t reg,
                            uint16_t mask, uint16_t value) {
  for (size_t i = first;
       i < bus.count && i < sizeof(bus.transfers) / sizeof(bus.transfers[0]); ++i) {
    const transfer_t *transfer = &bus.transfers[i];
    if (transfer->write == write && transfer->reg == reg &&
        (transfer->value & mask) == value) {
      return i;
    }
  }
  return bus.count;
}

static bool input_limit_was_raised(void) {
  for (size_t i = 0u;
       i < bus.count && i < sizeof(bus.transfers) / sizeof(bus.transfers[0]); ++i) {
    const transfer_t *transfer = &bus.transfers[i];
    if (transfer->write && transfer->reg == REG_INPUT_LIMIT &&
        transfer->value > LIMIT_500_MA) {
      return true;
    }
  }
  return false;
}

static void qualify(gl30_bq_t *charger) {
  CHECK(advance(charger, true) == GL30_BQ_OK && gl30_bq_ready(charger, bus.now_us),
        "the nominal input and system voltages qualify the charger");
}

static void test_qualification_programs_and_verifies_in_safe_order(void) {
  reset_bus();
  gl30_bq_t charger = {0};
  CHECK(!gl30_bq_ready(&charger, bus.now_us), "an unserviced charger is unqualified");
  qualify(&charger);

  const size_t low = find_transfer(0u, true, REG_INPUT_LIMIT, 0xffffu, LIMIT_500_MA);
  const size_t high = find_transfer(0u, true, REG_INPUT_LIMIT, 0xffffu, LIMIT_1500_MA);
  CHECK(find_transfer(0u, false, REG_PART, 0xffu, 0x19u) == 0u &&
            low < high && high < bus.count &&
            find_transfer(low + 1u, false, REG_INPUT_LIMIT, 0xffffu, LIMIT_500_MA) < high,
        "the charger identifies the IC and verifies 500 mA before requesting 1500 mA");
  CHECK(find_transfer(0u, false, REG_CELL_COUNT, 0xc0u, 0x80u) < high &&
            find_transfer(0u, false, REG_CHARGE_VOLTAGE, 0xffffu, 1260u) < high &&
            find_transfer(0u, false, REG_CHARGE_CONTROL, 0x20u, 0u) < high &&
            find_transfer(0u, false, REG_OTG_CONTROL, 0x40u, 0u) < high,
        "the 3S profile and disabled charge and OTG precede the higher input limit");
  const size_t conversion = find_transfer(0u, true, REG_ADC_CONTROL, 0xffu, 0xe0u);
  CHECK(find_transfer(0u, true, REG_ADC_CHANNELS_0, 0xffu, 0xd6u) < conversion &&
            find_transfer(0u, true, REG_ADC_CHANNELS_1, 0xffu, 0xf0u) < conversion &&
            low < conversion,
        "the 500 mA profile selects only the input and system voltage channels");
  const size_t done = find_transfer(conversion + 1u, false, REG_ADC_STATUS, ADC_DONE, ADC_DONE);
  CHECK(find_transfer(conversion + 1u, false, REG_ADC_CONTROL, ADC_ENABLE, 0u) < done &&
            find_transfer(done + 1u, false, REG_VBUS, 0xffffu, 15000u) < high &&
            find_transfer(done + 1u, false, REG_VSYS, 0xffffu, 10700u) < high,
        "completed single-shot voltage measurements precede the higher input limit");
  CHECK(bus.registers[REG_SYSTEM_MIN] == 0x20u &&
            (bus.registers[REG_CURRENT_CONTROL] & 0x06u) == 0x06u &&
            (bus.registers[REG_CHARGE_CONTROL] & 0x20u) == 0u &&
            (bus.registers[REG_OTG_CONTROL] & 0x40u) == 0u &&
            find_transfer(high + 1u, false, REG_INPUT_LIMIT, 0xffffu, LIMIT_1500_MA) < bus.count,
        "readiness includes the final verified limit and safe 10.5 V system configuration");
  CHECK(!gl30_bq_ready(&charger, bus.now_us + GL30_BQ_MAX_AGE_US + 1u),
        "an old power sample cannot authorize the bridge");
}

static void test_pd_negotiation_retries_at_low_limit(void) {
  const struct {
    uint16_t input_mv;
    uint8_t status;
    uint8_t retry_register;
    const char *message;
  } cases[] = {
      {5000u, 0x09u, REG_VBUS, "a 5 V source waits for the PD contract at 500 mA"},
      {15000u, 0x01u, REG_STATUS, "15 V without power good waits at 500 mA"},
  };
  for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    reset_bus();
    gl30_bq_t charger = {0};
    set_word(REG_VBUS, cases[i].input_mv);
    bus.registers[REG_STATUS] = cases[i].status;
    const gl30_bq_result_t waiting = advance(&charger, true);
    const size_t low = find_transfer(0u, true, REG_INPUT_LIMIT, 0xffffu, LIMIT_500_MA);
    CHECK(waiting == GL30_BQ_WAIT && !gl30_bq_ready(&charger, bus.now_us) &&
              find_transfer(low + 1u, false, REG_INPUT_LIMIT, 0xffffu, LIMIT_500_MA) < bus.count &&
              !input_limit_was_raised(),
          cases[i].message);
    if (waiting != GL30_BQ_WAIT) {
      continue;
    }
    const size_t first_try = find_transfer(0u, false, cases[i].retry_register, 0u, 0u);
    CHECK(find_transfer(first_try + 1u, false, cases[i].retry_register, 0u, 0u) < bus.count,
          "the charger repeats the pending qualification check");

    const size_t contract_established = bus.count;
    set_word(REG_VBUS, 15000u);
    bus.registers[REG_STATUS] = 0x09u;
    qualify(&charger);
    const size_t high = find_transfer(contract_established, true, REG_INPUT_LIMIT,
                                      0xffffu, LIMIT_1500_MA);
    const size_t first_run_adc = find_transfer(high + 1u, true, REG_ADC_CONTROL, 0xffu, 0xe0u);
    const size_t first_run_check = find_transfer(first_run_adc + 1u, false, REG_FAULT, 0xffffu, 0u);
    const size_t second_run_adc = find_transfer(first_run_check + 1u, true, REG_ADC_CONTROL, 0xffu, 0xe0u);
    CHECK(find_transfer(second_run_adc + 1u, false, REG_FAULT, 0xffffu, 0u) < bus.count,
          "a settled 15 V source becomes ready after two qualified running samples");
  }
}

static void test_pd_negotiation_times_out_at_three_seconds(void) {
  reset_bus();
  gl30_bq_t charger = {0};
  set_word(REG_VBUS, 5000u);
  gl30_bq_result_t result = step(&charger);
  const uint32_t deadline = bus.now_us + 3000000u;
  while (bus.now_us + 1000u < deadline && result == GL30_BQ_WAIT) {
    result = step(&charger);
  }

  CHECK(result == GL30_BQ_WAIT && bus.now_us == deadline - 1000u &&
            !gl30_bq_ready(&charger, bus.now_us) && !input_limit_was_raised(),
        "a persistent 5 V source is still waiting at the last tick before three seconds");
  CHECK(step(&charger) == GL30_BQ_TIMEOUT && !gl30_bq_ready(&charger, bus.now_us) &&
            !input_limit_was_raised(),
        "a persistent 5 V source times out at three seconds without raising the limit");
  set_word(REG_VBUS, 15000u);
  CHECK(step(&charger) == GL30_BQ_TIMEOUT && !gl30_bq_ready(&charger, bus.now_us),
        "a late 15 V contract cannot clear the startup timeout");
}

static void test_startup_overvoltage_and_chip_faults_do_not_wait(void) {
  const struct {
    uint16_t input_mv;
    uint8_t status;
    uint8_t fault;
    gl30_bq_result_t result;
    const char *message;
  } cases[] = {
      {16001u, 0x09u, 0u, GL30_BQ_VOLTAGE, "an overvoltage fails on the first startup sample"},
      {5000u, 0x01u, 0x10u, GL30_BQ_STATUS, "input overcurrent fails during PD negotiation"},
  };
  for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    reset_bus();
    gl30_bq_t charger = {0};
    set_word(REG_VBUS, cases[i].input_mv);
    bus.registers[REG_STATUS] = cases[i].status;
    bus.registers[REG_FAULT] = cases[i].fault;
    const gl30_bq_result_t result = advance(&charger, true);
    const size_t first_adc = find_transfer(0u, true, REG_ADC_CONTROL, ADC_ENABLE, ADC_ENABLE);
    CHECK(result == cases[i].result && !gl30_bq_ready(&charger, bus.now_us) &&
              !input_limit_was_raised() &&
              find_transfer(first_adc + 1u, true, REG_ADC_CONTROL, ADC_ENABLE, ADC_ENABLE) == bus.count,
          cases[i].message);
  }
}

static void test_i2c_disconnect_latches(void) {
  reset_bus();
  gl30_bq_t charger = {0};
  qualify(&charger);
  bus.online = false;
  CHECK(advance(&charger, false) == GL30_BQ_IO && !gl30_bq_ready(&charger, bus.now_us),
        "losing I2C communication revokes charger readiness");
  bus.online = true;
  CHECK(step(&charger) == GL30_BQ_IO && !gl30_bq_ready(&charger, bus.now_us),
        "a restored I2C connection leaves the fault latched");
}

static void test_voltage_and_status_faults_latch(void) {
  const struct {
    uint8_t reg;
    uint16_t value;
    bool word;
    gl30_bq_result_t result;
    const char *message;
  } cases[] = {
      {REG_VBUS, 13999u, true, GL30_BQ_VOLTAGE, "input voltage below 14 V revokes readiness"},
      {REG_VSYS, 9999u, true, GL30_BQ_VOLTAGE, "system voltage below 10 V revokes readiness"},
      {REG_STATUS, 0x29u, false, GL30_BQ_STATUS, "watchdog reset status revokes readiness"},
      {REG_CHARGE_CONTROL, 0xa2u, false, GL30_BQ_PROFILE, "charger reset settings revoke readiness"},
      {REG_FAULT, 0x10u, false, GL30_BQ_STATUS, "input overcurrent revokes readiness"},
  };
  for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    reset_bus();
    gl30_bq_t charger = {0};
    qualify(&charger);
    const uint8_t reg = cases[i].reg;
    const uint8_t original_high = bus.registers[reg];
    const uint8_t original_low = bus.registers[reg + 1u];
    if (cases[i].word) {
      set_word(reg, cases[i].value);
    } else {
      bus.registers[reg] = (uint8_t)cases[i].value;
    }
    CHECK(advance(&charger, false) == cases[i].result && !gl30_bq_ready(&charger, bus.now_us),
          cases[i].message);
    bus.registers[reg] = original_high;
    bus.registers[reg + 1u] = original_low;
    CHECK(step(&charger) == cases[i].result && !gl30_bq_ready(&charger, bus.now_us),
          "normal register values leave the fault latched");
  }
}

static void test_invalid_profile_or_readback_stays_unqualified(void) {
  reset_bus();
  gl30_bq_t wrong_cell_count = {0};
  bus.registers[REG_CELL_COUNT] = 0x40u;
  CHECK(advance(&wrong_cell_count, true) == GL30_BQ_PROFILE &&
            !gl30_bq_ready(&wrong_cell_count, bus.now_us) && !input_limit_was_raised(),
        "a 2S strap prevents qualification and the 1500 mA request");

  reset_bus();
  gl30_bq_t wrong_readback = {0};
  bus.ignore_input_limit_write = true;
  CHECK(advance(&wrong_readback, true) == GL30_BQ_PROFILE &&
            !gl30_bq_ready(&wrong_readback, bus.now_us) && !input_limit_was_raised(),
        "an acknowledged write with an unchanged input limit fails qualification");
  const size_t write = find_transfer(0u, true, REG_INPUT_LIMIT, 0xffffu, LIMIT_500_MA);
  CHECK(find_transfer(write + 1u, false, REG_INPUT_LIMIT, 0xffffu, 300u) < bus.count,
        "the driver reads the stale limit after the acknowledged write");
}

static void test_adc_conversion_timeout_stays_unqualified(void) {
  reset_bus();
  gl30_bq_t charger = {0};
  bus.adc_stalled = true;
  CHECK(advance(&charger, true) == GL30_BQ_TIMEOUT &&
            !gl30_bq_ready(&charger, bus.now_us) && !input_limit_was_raised(),
        "a stuck one-shot conversion times out with the charger unqualified");
}

int main(void) {
  test_qualification_programs_and_verifies_in_safe_order();
  test_pd_negotiation_retries_at_low_limit();
  test_pd_negotiation_times_out_at_three_seconds();
  test_startup_overvoltage_and_chip_faults_do_not_wait();
  test_i2c_disconnect_latches();
  test_voltage_and_status_faults_latch();
  test_invalid_profile_or_readback_stays_unqualified();
  test_adc_conversion_timeout_stays_unqualified();
  printf("BQ25798: %u checks, %u failed\n", checks, failed);
  return failed == 0u ? 0 : 1;
}
