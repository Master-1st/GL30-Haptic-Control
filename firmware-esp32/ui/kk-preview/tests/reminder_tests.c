#include "gl30_demo.h"
#include "v6_protocol.h"

#include <stdio.h>
#include <stdlib.h>

static unsigned checks;
#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        fprintf(stderr, "reminders FAIL [%s] line %d: %s\n", __func__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

/* 2025-12-31 23:59:59 in UTC+8. */
static const uint64_t before_local_midnight_utc = 1767196799ULL;
enum { day_ms = 24 * 60 * 60 * 1000 };

static void test_alarm_preferences_records(void)
{
    /* A saved v1 record with an enabled alarm and no stored time. */
    static const uint8_t v1_record[] = {
        0x47, 0x4c, 0x33, 0x30, 0x01, 0x00, 0x1c, 0x00,
        0x2a, 0x03, 0x05, 0x40, 0x53, 0x01, 0x0a, 0x05,
        0x00, 0x01, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00,
        0x20, 0x44, 0xb3, 0xd0
    };
    gl30_preferences preferences;
    gl30_model model;
    gl30_model_init(&model, 0, 0);
    model.alarm_minute_offset = 1;
    CHECK(gl30_preferences_capture(&model, &preferences));
    CHECK(gl30_preferences_decode(v1_record, sizeof(v1_record), &preferences));
    CHECK(gl30_preferences_apply(&model, &preferences));
    CHECK(model.alarm_enabled && gl30_model_alarm_minute(&model) == 7 * 60);
    CHECK(model.timer_step_minutes == 10 && model.language == GL30_LANGUAGE_CHINESE);

    gl30_model_open(&model, GL30_ALARM);
    gl30_model_primary(&model);
    gl30_model_rotate(&model, -8); /* 07:00 -> 23:00 */
    gl30_model_primary(&model);
    gl30_model_rotate(&model, 1); /* Select minutes. */
    gl30_model_primary(&model);
    gl30_model_rotate(&model, -1); /* Wrap minutes within the selected hour. */
    gl30_model_primary(&model);
    CHECK(gl30_model_alarm_minute(&model) == 23 * 60 + 59);
    gl30_model_rotate(&model, 1); /* Select the enable switch. */
    gl30_model_primary(&model);
    CHECK(!model.alarm_enabled);
    gl30_model_primary(&model);
    CHECK(model.alarm_enabled);

    uint8_t record[GL30_PREFERENCES_RECORD_BYTES];
    gl30_preferences decoded = {0};
    CHECK(gl30_preferences_capture(&model, &preferences));
    CHECK(gl30_preferences_encode(&preferences, record));
    CHECK(record[4] == 2u && record[5] == 0u);
    CHECK(gl30_preferences_decode(record, sizeof(record), &decoded));
    CHECK(gl30_preferences_equal(&decoded, &preferences));
    gl30_model_init(&model, 0, 0);
    CHECK(gl30_preferences_apply(&model, &decoded));
    CHECK(model.alarm_enabled && gl30_model_alarm_minute(&model) == 23 * 60 + 59);

    record[8] ^= 1u; /* A different valid volume with the original checksum. */
    CHECK(!gl30_preferences_decode(record, sizeof(record), &decoded));
    CHECK(gl30_preferences_equal(&decoded, &preferences));
    record[8] ^= 1u;
    record[21] = 0xa1u;
    record[22] = 0x05u; /* Minute plus one is 1441, outside a local day. */
    uint32_t crc = 0;
    gl30_crc32c(record, 24u, &crc);
    for (unsigned i = 0; i < 4; ++i)
        record[24 + i] = (uint8_t)(crc >> (8u * i));
    CHECK(!gl30_preferences_decode(record, sizeof(record), &decoded));
    CHECK(gl30_preferences_equal(&decoded, &preferences));
}

static void enable_midnight_alarm(void)
{
    gl30_model model = *gl30_demo_state();
    model.alarm_enabled = true;
    model.alarm_minute_offset = -GL30_DEFAULT_ALARM_MINUTE;
    gl30_preferences preferences;
    CHECK(gl30_preferences_capture(&model, &preferences));
    CHECK(gl30_demo_apply_preferences(&preferences));
}

static void test_alarm_requires_clock_and_does_not_backfill(void)
{
    const uint32_t unsynced_midnight_ms = 16u * 60u * 60u * 1000u;
    const uint64_t local_midnight = before_local_midnight_utc + 1u + 8u * 3600u;
    CHECK(gl30_demo_init(0, 0));
    const gl30_model *model = gl30_demo_state();
    enable_midnight_alarm();
    gl30_demo_sample(unsynced_midnight_ms - 1u);
    gl30_demo_sample(unsynced_midnight_ms);
    CHECK(gl30_model_local_seconds(model) == 0 && !model->alarm_ringing);

    gl30_demo_set_clock(before_local_midnight_utc + 1u);
    gl30_demo_sample(unsynced_midnight_ms + 1000u);
    CHECK(gl30_model_local_seconds(model) == local_midnight + 1u);
    CHECK(!model->alarm_ringing);

    gl30_demo_set_clock(before_local_midnight_utc);
    gl30_demo_sample(unsynced_midnight_ms + 62000u);
    CHECK(gl30_model_local_seconds(model) == local_midnight + 60u);
    CHECK(!model->alarm_ringing);
}

static void start_two_minute_timer(void)
{
    gl30_demo_shortcut(0);
    gl30_demo_rotate(2);
    gl30_demo_sample(0);
    gl30_demo_button(true, 10);
    gl30_demo_sample(30);
    gl30_demo_button(false, 60);
    gl30_demo_sample(80);
    gl30_demo_sample(360);
    const gl30_model *model = gl30_demo_state();
    CHECK(model->phase == GL30_RUNNING && model->remaining_ms == 120000u);
}

static void test_daily_alarm_is_dismissed_on_press(void)
{
    CHECK(gl30_demo_init(0, before_local_midnight_utc - 1u));
    const gl30_model *model = gl30_demo_state();
    enable_midnight_alarm();
    start_two_minute_timer();
    gl30_demo_shortcut(3);
    gl30_demo_sample(1999);
    CHECK(model->off && !model->alarm_ringing);
    gl30_demo_sample(2000);
    CHECK(!model->off && model->alarm_ringing);

    gl30_demo_button(true, 2010);
    CHECK(!model->alarm_ringing);
    gl30_demo_sample(2035);
    gl30_demo_button(false, 2060);
    gl30_demo_sample(2085);
    gl30_demo_sample(2360);
    CHECK(model->alarm_enabled && !model->alarm_ringing);
    CHECK(model->page == GL30_APP && model->app == GL30_TIMER);
    CHECK(model->phase == GL30_RUNNING && model->remaining_ms == 118000u);

    gl30_demo_set_clock(before_local_midnight_utc);
    gl30_demo_sample(3360);
    CHECK(!model->alarm_ringing); /* The same local midnight after a correction. */
    const uint32_t next_midnight = 3360u + day_ms;
    gl30_demo_sample(next_midnight - 1u);
    CHECK(!model->alarm_ringing);
    gl30_demo_sample(next_midnight);
    CHECK(model->alarm_ringing);
    gl30_demo_touch(233, 233, true, next_midnight + 10u);
    CHECK(!model->alarm_ringing);
    gl30_demo_touch(293, 233, true, next_midnight + 40u);
    gl30_demo_touch(293, 233, false, next_midnight + 70u);
    gl30_demo_sample(next_midnight + 380u);
    CHECK(model->phase == GL30_DONE && model->remaining_ms == 0u);
}

static void test_weather_expires_on_monotonic_time(void)
{
    const uint32_t received_ms = UINT32_MAX - 10u;
    const uint32_t expires_ms = received_ms + 30u * 60u * 1000u;
    CHECK(gl30_demo_init(received_ms, 0));
    const gl30_model *model = gl30_demo_state();
    CHECK(!model->weather_valid);
    gl30_demo_host_weather(-37, 73, received_ms);
    CHECK(model->weather_valid && model->weather_temp_tenths_c == -37 &&
          model->weather_humidity == 73);

    gl30_demo_set_clock(before_local_midnight_utc);
    gl30_demo_sample(expires_ms - 1u);
    CHECK(model->weather_valid);
    gl30_demo_sample(expires_ms);
    CHECK(!model->weather_valid);
    gl30_demo_host_weather(-37, 73, received_ms);
    CHECK(!model->weather_valid);
    gl30_demo_host_weather(18, 62, expires_ms);
    CHECK(model->weather_valid && model->weather_temp_tenths_c == 18 &&
          model->weather_humidity == 62);
}

static void test_host_volume_preserves_timer(void)
{
    CHECK(gl30_demo_init(0, 0));
    const gl30_model *model = gl30_demo_state();
    start_two_minute_timer();
    gl30_demo_sample(1360);
    const gl30_dial_request before = gl30_model_dial_request(model);

    gl30_demo_host_volume(73, true);
    CHECK(model->volume == 73 && model->muted);
    const gl30_dial_request after = gl30_model_dial_request(model);
    CHECK(after.mode == GL30_DIAL_TIMER_FOLLOW && after.epoch == before.epoch);
    CHECK(after.value == before.value && model->remaining_ms == 119000u);
    CHECK(model->page == GL30_APP && model->app == GL30_TIMER && model->phase == GL30_RUNNING);

    gl30_demo_sample(2360);
    CHECK(model->remaining_ms == 118000u && model->duration_ms == 120000u);
}

int main(void)
{
    test_alarm_preferences_records();
    test_alarm_requires_clock_and_does_not_backfill();
    test_daily_alarm_is_dismissed_on_press();
    test_weather_expires_on_monotonic_time();
    test_host_volume_preserves_timer();
    printf("reminders: %u checks passed\n", checks);
    return 0;
}
