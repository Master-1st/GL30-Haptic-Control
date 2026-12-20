#ifndef GL30_MODEL_H
#define GL30_MODEL_H
#include <stdbool.h>
#include <stdint.h>
#include "gl30_motor_feedback.h"
#define GL30_APP_COUNT 9
#define GL30_MENU_APP_COUNT 8
typedef enum { GL30_HOME, GL30_MENU, GL30_APP } gl30_page;
typedef enum { GL30_TIMER, GL30_VOLUME, GL30_STOPWATCH, GL30_ALARM,
    GL30_WEATHER, GL30_FEEL, GL30_SETTINGS, GL30_CALENDAR, GL30_LIGHTING } gl30_app;
typedef enum { GL30_SETTING, GL30_RUNNING, GL30_PAUSED, GL30_DONE } gl30_phase;
typedef enum { GL30_LANGUAGE_ENGLISH=0, GL30_LANGUAGE_CHINESE=1 } gl30_language;
typedef enum { GL30_SETTINGS_ROOT, GL30_SETTINGS_DISPLAY, GL30_SETTINGS_LIGHT,
    GL30_SETTINGS_LANGUAGE, GL30_SETTINGS_HELP, GL30_SETTINGS_FUNCTION } gl30_settings_page;
typedef enum { GL30_ALARM_HOUR, GL30_ALARM_MINUTE, GL30_ALARM_SWITCH } gl30_alarm_field;
enum {
    GL30_DAY_MINUTES=24*60, GL30_DEFAULT_ALARM_HOUR=7,
    GL30_DEFAULT_ALARM_MINUTE=GL30_DEFAULT_ALARM_HOUR*60,
    GL30_WEATHER_MAX_AGE_MS=30*60*1000, GL30_TOUCH_FEEDBACK_MS=100
};
typedef struct {
    gl30_page page;
    gl30_app app;
    gl30_phase phase;
    int menu_index;
    int32_t menu_position;
    float menu_visual;
    int32_t menu_anim_from_q8, menu_anim_to_q8;
    uint32_t menu_anim_started, menu_epoch, motor_menu_session;
    bool menu_animating, motor_menu_valid;
    int motor_menu_origin;
    uint32_t dial_epoch, motor_dial_session;
    uint64_t motor_adjust_received_us;
    int32_t motor_dial_position;
    int8_t motor_dial_endstop;
    bool motor_dial_valid;
    uint32_t remaining_ms, duration_ms, now_ms, endstop_until;
    uint64_t elapsed_ms, epoch_seconds, stopwatch_ms;
    bool stopwatch_running, muted, off, fault;
    /* Display-only FAST status, independent of the UI's local fault policy. */
    gl30_motor_feedback_state motor_state;
    uint32_t motor_fault_bits;
    int volume, endstop;
    int light_effect, light_color, light_brightness, light_field;
    bool light_editing;
    int screen_brightness;
    gl30_language language;
    gl30_settings_page settings_page;
    int settings_item;
    /* Q8 positions relative to the selected row. Zero is fully seated. */
    int16_t settings_slide_q8, settings_from_q8;
    uint32_t settings_started;
    gl30_app settings_function;
    gl30_app settings_return_app;
    bool settings_from_app;
    bool settings_editing;
    int timer_step_minutes;
    int volume_step_percent;
    bool stopwatch_show_centis;
    bool alarm_enabled, alarm_editing, alarm_ringing;
    gl30_alarm_field alarm_field;
    int16_t alarm_minute_offset; /* Relative to 07:00 local time. */
    uint32_t alarm_last_day; /* Local Unix day plus one, or zero before the first alert. */
    bool weather_fahrenheit, weather_valid;
    int weather_temp_tenths_c, weather_humidity;
    uint32_t weather_received_ms;
    bool touch_feedback;
    int16_t touch_feedback_x, touch_feedback_y;
    uint32_t touch_feedback_started;
    int feel_profile;
    bool calendar_monday_first;
} gl30_model;
void gl30_model_init(gl30_model *s,uint32_t now_ms,uint64_t epoch_seconds);
void gl30_model_tick(gl30_model *s,uint32_t now_ms);
/* Local UTC+8 seconds, or zero until the clock has been set. */
uint64_t gl30_model_local_seconds(const gl30_model *s);
int gl30_model_alarm_minute(const gl30_model *s);
bool gl30_model_host_volume(gl30_model *s,int value,bool muted);
/* Pure display projection: never confirms input, changes pages, or emits DONE. */
void gl30_model_view(const gl30_model *s,uint32_t display_ms,gl30_model *view);
void gl30_model_rotate(gl30_model *s,int steps);
/* One coherent, confirmed detent sample; q retains STM32's hysteresis.
 * Epoch rejects samples captured before this menu entry. */
bool gl30_model_motor_menu(gl30_model *s,uint32_t epoch,uint32_t session,int32_t q,float fraction,bool valid);
gl30_dial_request gl30_model_dial_request(const gl30_model *s);
bool gl30_model_motor_dial(gl30_model *s,const gl30_dial_sample *sample);
enum { GL30_SETTINGS_COUNT=5, GL30_FUNCTION_COUNT=7 };
gl30_app gl30_setting_app_at(int index);
int gl30_setting_app_index(gl30_app app);
void gl30_model_primary(gl30_model *s);
void gl30_model_back(gl30_model *s);
void gl30_model_open(gl30_model *s,gl30_app app);
void gl30_model_quick_settings(gl30_model *s);
void gl30_model_power(gl30_model *s);
void gl30_model_fault(gl30_model *s,bool fault);
void gl30_model_reset(gl30_model *s);
float gl30_model_angle(const gl30_model *s);
void gl30_format_time(uint64_t ms,bool ceil_seconds,char *out,unsigned capacity);
void gl30_model_leds(const gl30_model *s,uint8_t rgb[24][3]);
#endif
