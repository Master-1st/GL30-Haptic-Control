#ifndef GL30_BQ25798_H_
#define GL30_BQ25798_H_

#include <stdbool.h>
#include <stdint.h>

/* GL30 B R2: CE strapped high. No battery support in this image.
 * Each service step performs at most one bounded I2C transaction. */
#define GL30_BQ_ADDRESS 0x6bu
#define GL30_BQ_MAX_AGE_US 120000u
typedef enum {
  GL30_BQ_WAIT = 0, GL30_BQ_OK, GL30_BQ_IO, GL30_BQ_ID,
  GL30_BQ_PROFILE, GL30_BQ_STATUS, GL30_BQ_VOLTAGE, GL30_BQ_TIMEOUT
} gl30_bq_result_t;
typedef struct {
  uint32_t started, due, sampled, conversion, fed;
  uint16_t input_mv, system_mv, limit_ma, fault;
  uint8_t part, phase, reg, status[3], good;
  bool started_once, ready, raised;
  gl30_bq_result_t result;
} gl30_bq_t;

/* Implemented by the board port. Data are transferred MSB first. */
bool gl30_bq_read(uint8_t reg, uint8_t *data, uint8_t length);
bool gl30_bq_write(uint8_t reg, const uint8_t *data, uint8_t length);
gl30_bq_result_t gl30_bq_step(gl30_bq_t *s, uint32_t now_us);
bool gl30_bq_ready(const gl30_bq_t *s, uint32_t now_us);
#endif
