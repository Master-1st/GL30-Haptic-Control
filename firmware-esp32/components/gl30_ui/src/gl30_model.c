#include "gl30_model.h"
#include "kk_ui_draw.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int cycle(int value,int count) { int r=value%count; return r<0?r+count:r; }
static int clamp(int value,int lo,int hi) { return value<lo?lo:value>hi?hi:value; }
static void stop(gl30_model *s,int side) { s->endstop=side; s->endstop_until=s->now_ms+450U; }
static void change_dial_origin(gl30_model *s) {
    if(++s->dial_epoch==0) ++s->dial_epoch;
    s->motor_dial_valid=false;
    s->motor_dial_session=0;
    s->motor_adjust_received_us=0;
    s->motor_dial_endstop=0;
}
static const gl30_app setting_apps[]={GL30_TIMER,GL30_VOLUME,GL30_STOPWATCH,GL30_ALARM,GL30_WEATHER,GL30_FEEL,GL30_CALENDAR};
_Static_assert(sizeof(setting_apps)/sizeof(setting_apps[0])==GL30_FUNCTION_COUNT,"Function wheel order");
gl30_app gl30_setting_app_at(int index) { return setting_apps[cycle(index,GL30_FUNCTION_COUNT)]; }
int gl30_setting_app_index(gl30_app app) {
    for(int i=0;i<(int)(sizeof(setting_apps)/sizeof(setting_apps[0]));i++) if(setting_apps[i]==app) return i;
    return 0;
}
static gl30_app cycle_setting_app(gl30_app app,int steps) {
    return gl30_setting_app_at(gl30_setting_app_index(app)+steps);
}
/* Select synchronously. Interpolate the residual visual travel only, so a
 * press during a turn always acts on the latest physical detent. */
static void slide_settings(gl30_model *s,int steps,int count) {
    int travel=s->settings_slide_q8+256*(steps%count);
    /* Bound coalesced inputs to the visible wheel instead of replaying turns. */
    s->settings_from_q8=s->settings_slide_q8=(int16_t)(travel%(256*count));
    s->settings_started=s->now_ms;
}
static void animate_settings(gl30_model *s,uint32_t now_ms) {
    if(!s->settings_slide_q8) return;
    uint16_t progress=KK_UI_EaseQ12(now_ms-s->settings_started,170U);
    s->settings_slide_q8=(int16_t)KK_UI_LerpQ12(s->settings_from_q8,0,progress);
}
static int cycle_choice(int current,const int *values,int count,int steps) {
    int index=0;
    for(int i=0;i<count;i++) if(values[i]==current) { index=i; break; }
    return values[cycle(index+steps,count)];
}
static void menu_enter(gl30_model *s) {
    change_dial_origin(s);
    s->page=GL30_MENU; s->menu_index=s->app<GL30_MENU_APP_COUNT?s->app:GL30_SETTINGS;
    s->menu_position=s->menu_index; s->menu_visual=(float)s->menu_index;
    s->menu_animating=false; s->motor_menu_valid=false;
    if(++s->menu_epoch==0) ++s->menu_epoch;
}
static void done(gl30_model *s) {
    change_dial_origin(s);
    s->settings_slide_q8=0;
    s->remaining_ms=0; s->phase=GL30_DONE; s->page=GL30_APP;
    s->app=GL30_TIMER; s->menu_index=0; s->light_editing=false; stop(s,-1);
}
uint64_t gl30_model_local_seconds(const gl30_model *s) {
    return s->epoch_seconds?s->epoch_seconds+s->elapsed_ms/1000u+8u*3600u:0;
}
int gl30_model_alarm_minute(const gl30_model *s) {
    return GL30_DEFAULT_ALARM_MINUTE+s->alarm_minute_offset;
}
static void tick_alarm(gl30_model *s,uint64_t before) {
    if(!before) return;
    const uint32_t seconds_per_day=GL30_DAY_MINUTES*60u;
    uint64_t after=gl30_model_local_seconds(s);
    if(after==before) return;
    uint32_t day=(uint32_t)(after/seconds_per_day)+1u;
    /* A backwards clock adjustment must not replay an already observed day. */
    if(day<=s->alarm_last_day) return;
    uint32_t second=(uint32_t)(after%seconds_per_day);
    uint32_t due=(uint32_t)gl30_model_alarm_minute(s)*60u;
    /* Only normal elapsed time can enter the scheduled minute. Setting the
     * clock replaces both endpoints for the next tick and never backfills. */
    if(second<due || second>=due+60u || before>=after-second+due) return;
    s->alarm_last_day=day;
    s->alarm_ringing=true;
    s->off=false;
    s->touch_feedback=false;
    change_dial_origin(s);
    if(s->page==GL30_MENU) {
        s->motor_menu_valid=false;
        if(++s->menu_epoch==0) ++s->menu_epoch;
    }
}
static void expire_transients(gl30_model *s) {
    if(s->weather_valid) {
        uint32_t age=s->now_ms-s->weather_received_ms;
        if(age>=GL30_WEATHER_MAX_AGE_MS && age<=INT32_MAX) s->weather_valid=false;
    }
    if(s->touch_feedback && s->now_ms-s->touch_feedback_started>=GL30_TOUCH_FEEDBACK_MS)
        s->touch_feedback=false;
}
void gl30_model_init(gl30_model *s,uint32_t now_ms,uint64_t epoch_seconds) {
    memset(s,0,sizeof(*s)); s->now_ms=now_ms;
    s->dial_epoch=1;
    s->epoch_seconds=epoch_seconds<=4102444800ULL?epoch_seconds:0;
    s->volume=42; s->light_brightness=100; s->screen_brightness=75;
    s->language=GL30_LANGUAGE_ENGLISH;
    s->settings_function=GL30_TIMER; s->settings_return_app=GL30_TIMER;
    s->timer_step_minutes=1; s->volume_step_percent=1; s->stopwatch_show_centis=true;
}
static void animate_menu(gl30_model *s,uint32_t now_ms) {
    if(s->menu_animating) {
        uint32_t elapsed=now_ms-s->menu_anim_started;
        uint16_t progress=KK_UI_EaseQ12(elapsed,200);
        s->menu_visual=KK_UI_LerpQ12(s->menu_anim_from_q8,s->menu_anim_to_q8,progress)/256.0f;
        if(elapsed>=200) { s->menu_visual=(float)s->menu_position; s->menu_animating=false; }
    }
}
void gl30_model_tick(gl30_model *s,uint32_t now_ms) {
    uint32_t dt=now_ms-s->now_ms;
    if(dt>INT32_MAX) return; /* Reject backwards timestamps; allow uint32 wrap. */
    uint64_t before=s->alarm_enabled?gl30_model_local_seconds(s):0;
    s->now_ms=now_ms; s->elapsed_ms+=dt;
    if(s->stopwatch_running) s->stopwatch_ms+=dt;
    if(s->phase==GL30_RUNNING) {
        if(dt>=s->remaining_ms) done(s); else s->remaining_ms-=dt;
    }
    if(s->endstop && (int32_t)(now_ms-s->endstop_until)>=0) s->endstop=0;
    tick_alarm(s,before);
    expire_transients(s);
    animate_menu(s,now_ms);
    animate_settings(s,now_ms);
}
void gl30_model_view(const gl30_model *s,uint32_t display_ms,gl30_model *view) {
    uint32_t dt=display_ms-s->now_ms;
    *view=*s;
    if(dt>INT32_MAX) return;
    view->now_ms=display_ms; view->elapsed_ms+=dt;
    if(view->stopwatch_running) view->stopwatch_ms+=dt;
    if(view->phase==GL30_RUNNING)
        view->remaining_ms=dt>=view->remaining_ms?0:view->remaining_ms-dt;
    expire_transients(view);
    /* Only software easing advances. Motor q/f remains the captured sample. */
    animate_menu(view,display_ms);
    animate_settings(view,display_ms);
}
bool gl30_model_motor_menu(gl30_model *s,uint32_t epoch,uint32_t session,int32_t q,float fraction,bool valid) {
    if(s->page!=GL30_MENU || s->off || s->fault || s->alarm_ringing || epoch!=s->menu_epoch) return false;
    if(!valid) { s->motor_menu_valid=false; return false; }
    if(!isfinite(fraction) || fabsf(fraction)>0.56f) return false;
    if(!session) return false;
    if(s->motor_menu_session!=session) {
        s->motor_menu_origin=s->menu_index; s->motor_menu_session=session;
    }
    int index=cycle(s->motor_menu_origin+cycle(q,GL30_MENU_APP_COUNT),GL30_MENU_APP_COUNT);
    float visual=(float)index+fraction;
    bool changed=!s->motor_menu_valid || index!=s->menu_index || visual!=s->menu_visual;
    s->motor_menu_valid=true; s->menu_animating=false;
    s->menu_index=index; s->menu_position=index; s->menu_visual=visual;
    return changed;
}
static bool adjustment_app(gl30_app app) {
    return app==GL30_SETTINGS || app==GL30_ALARM || app==GL30_LIGHTING || app==GL30_FEEL;
}
gl30_dial_request gl30_model_dial_request(const gl30_model *s) {
    gl30_dial_request dial={.epoch=s->dial_epoch,.blocked=s->off || s->fault};
    if(dial.blocked || s->alarm_ringing) return dial;
    if(s->page==GL30_MENU) {
        dial.mode=GL30_DIAL_MENU; dial.epoch=s->menu_epoch;
    } else if(s->page==GL30_APP && s->app==GL30_VOLUME) {
        dial.mode=GL30_DIAL_VOLUME; dial.value=(uint32_t)s->volume; dial.step=(uint8_t)s->volume_step_percent;
    } else if(s->page==GL30_APP && s->app==GL30_TIMER) {
        dial.mode=s->phase==GL30_RUNNING?GL30_DIAL_TIMER_FOLLOW:GL30_DIAL_TIMER_EDIT;
        dial.value=s->remaining_ms; dial.step=(uint8_t)s->timer_step_minutes;
    } else if(s->page==GL30_APP && adjustment_app(s->app)) {
        dial.mode=GL30_DIAL_ADJUST;
    }
    return dial;
}
bool gl30_model_host_volume(gl30_model *s,int value,bool muted) {
    value=clamp(value,0,100);
    if(s->volume==value && s->muted==muted) return false;
    if(s->volume!=value && s->page==GL30_APP && s->app==GL30_VOLUME) {
        change_dial_origin(s);
        s->endstop=0;
    }
    s->volume=value;
    s->muted=muted;
    return true;
}
static uint32_t timer_clamp(int64_t requested) {
    return (uint32_t)(requested<0?0:requested>GL30_TIMER_MAX_MS?GL30_TIMER_MAX_MS:requested);
}
static void timer_set(gl30_model *s,uint32_t value) {
    if(s->phase==GL30_RUNNING || s->phase==GL30_PAUSED) {
        s->remaining_ms=value;
        if(value>s->duration_ms) s->duration_ms=value;
        if(value==0) done(s);
    } else if(value!=s->remaining_ms) {
        s->duration_ms=s->remaining_ms=value; s->phase=GL30_SETTING;
    }
}
static void apply_rotation(gl30_model *s,int steps);

static bool apply_adjustment_sample(gl30_model *s,const gl30_dial_sample *sample,uint32_t epoch) {
    if(!sample->valid) {
        s->motor_dial_valid=false;
        return false;
    }
    if(sample->mode!=GL30_DIAL_ADJUST || sample->epoch!=epoch || !sample->session ||
       !isfinite(sample->fraction) || fabsf(sample->fraction)>0.56f ||
       sample->received_us<=s->motor_adjust_received_us) return false;
    if(s->motor_dial_session && (uint32_t)(sample->session-s->motor_dial_session)>INT32_MAX)
        return false;

    uint32_t received_ms=(uint32_t)(sample->received_us/1000u);
    uint32_t age_ms=s->now_ms-received_ms;
    /* Input capture may start just before the UART sample is copied. Accept
     * that small skew and still reject old queued angles and future stamps. */
    uint32_t distance_ms=age_ms<=INT32_MAX?age_ms:received_ms-s->now_ms;
    if(distance_ms>=GL30_MOTOR_FAST_FRESH_US/1000u) {
        s->motor_dial_valid=false;
        return false;
    }
    bool first=!s->motor_dial_valid || s->motor_dial_session!=sample->session;
    int64_t steps=(int64_t)sample->position-s->motor_dial_position;
    s->motor_dial_valid=true;
    s->motor_dial_session=sample->session;
    s->motor_dial_position=sample->position;
    s->motor_adjust_received_us=sample->received_us;
    if(first || !steps) return false;
    apply_rotation(s,steps< -32768?-32768:steps>32767?32767:(int)steps);
    return true;
}
bool gl30_model_motor_dial(gl30_model *s,const gl30_dial_sample *sample) {
    gl30_dial_request dial=gl30_model_dial_request(s);
    if(dial.mode==GL30_DIAL_MENU) {
        s->motor_dial_valid=false;
        return gl30_model_motor_menu(s,dial.epoch,sample->session,sample->position,sample->fraction,
            sample->valid && sample->mode==dial.mode && sample->epoch==dial.epoch);
    }
    if(dial.mode==GL30_DIAL_ADJUST) return apply_adjustment_sample(s,sample,dial.epoch);
    if(!sample->valid || !sample->session || sample->mode!=dial.mode ||
       sample->epoch!=dial.epoch || dial.mode==GL30_DIAL_NONE) {
        s->motor_dial_valid=false;
        return false;
    }
    bool new_session=s->motor_dial_session!=sample->session;
    int32_t before_position=new_session?0:s->motor_dial_position;
    int8_t before_stop=new_session?0:s->motor_dial_endstop;
    int64_t requested=sample->position;
    if(dial.mode==GL30_DIAL_TIMER_FOLLOW) {
        /* Running samples are relative handover steps. The automatic shaft
         * return never appears here or subtracts time a second time. */
        int64_t steps=(int64_t)sample->position-before_position;
        requested=(int64_t)s->remaining_ms+steps*s->timer_step_minutes*60000;
        if(sample->endstop!=before_stop) {
            if(sample->endstop<0) requested=0;
            else if(sample->endstop>0) requested=GL30_TIMER_MAX_MS;
        }
    }
    s->motor_dial_valid=true; s->motor_dial_session=sample->session;
    s->motor_dial_position=sample->position; s->motor_dial_endstop=sample->endstop;
    uint32_t value=dial.mode==GL30_DIAL_VOLUME?(uint32_t)(requested<0?0:requested>100?100:requested):timer_clamp(requested);
    uint32_t max=dial.mode==GL30_DIAL_VOLUME?100u:GL30_TIMER_MAX_MS;
    bool changed=value!=dial.value;
    int side=sample->endstop;
    if(changed && value==0) side=-1;
    else if(changed && value==max) side=1;
    if(side && (changed || side!=before_stop)) stop(s,side);
    else if(changed || (!side && before_stop)) s->endstop=0;
    if(changed) {
        if(dial.mode==GL30_DIAL_VOLUME) { s->volume=(int)value; s->muted=false; }
        else timer_set(s,value);
    }
    return changed || side!=before_stop;
}
static void apply_rotation(gl30_model *s,int steps) {
    if(!steps || s->off || s->fault || s->alarm_ringing || s->page==GL30_HOME) return;
    steps=clamp(steps,-32768,32767);
    if(s->page==GL30_MENU) {
        if(s->motor_menu_valid) return;
        s->menu_index=cycle(s->menu_index+steps,GL30_MENU_APP_COUNT);
        s->menu_position+=steps;
        /* Rebase together before float loses fractional animation precision. */
        if(s->menu_position>9000 || s->menu_position< -9000) {
            int32_t shift=s->menu_position-cycle(s->menu_position,GL30_MENU_APP_COUNT);
            s->menu_position-=shift; s->menu_visual-=(float)shift;
        }
        /* Coalesced input may skip complete revolutions; never interpolate a
         * huge historical backlog or convert an unbounded angle to Q8. */
        float gap=(float)s->menu_position-s->menu_visual;
        if(fabsf(gap)>2*GL30_MENU_APP_COUNT) s->menu_visual+=GL30_MENU_APP_COUNT*truncf(gap/GL30_MENU_APP_COUNT);
        s->menu_anim_from_q8=(int32_t)lroundf(s->menu_visual*256);
        s->menu_anim_to_q8=s->menu_position*256;
        s->menu_anim_started=s->now_ms; s->menu_animating=true;
        return;
    }
    if(s->app==GL30_SETTINGS) {
        if(s->settings_page==GL30_SETTINGS_ROOT) {
            slide_settings(s,steps,GL30_SETTINGS_COUNT);
            s->settings_item=cycle(s->settings_item+steps,GL30_SETTINGS_COUNT); return;
        }
        if(s->settings_page==GL30_SETTINGS_DISPLAY) {
            s->screen_brightness=clamp(s->screen_brightness+steps*5,10,100); return;
        }
        if(s->settings_page==GL30_SETTINGS_LANGUAGE) {
            if(steps&1) s->language=s->language==GL30_LANGUAGE_ENGLISH?GL30_LANGUAGE_CHINESE:GL30_LANGUAGE_ENGLISH;
            return;
        }
        if(s->settings_page==GL30_SETTINGS_LIGHT) {
            if(!s->light_editing) s->light_field=cycle(s->light_field+steps,3);
            else if(s->light_field==0) s->light_effect=cycle(s->light_effect+steps,4);
            else if(s->light_field==1) s->light_color=cycle(s->light_color+steps,6);
            else s->light_brightness=clamp(s->light_brightness+steps*5,0,100);
            return;
        }
        if(s->settings_page==GL30_SETTINGS_HELP) {
            s->settings_item=cycle(s->settings_item+steps,4); return;
        }
        if(s->settings_page==GL30_SETTINGS_FUNCTION) {
            if(!s->settings_editing) {
                slide_settings(s,steps,GL30_FUNCTION_COUNT);
                s->settings_function=cycle_setting_app(s->settings_function,steps); return;
            }
            static const int steps3[]={1,5,10};
            switch(s->settings_function) {
            case GL30_TIMER: s->timer_step_minutes=cycle_choice(s->timer_step_minutes,steps3,3,steps); break;
            case GL30_VOLUME: s->volume_step_percent=cycle_choice(s->volume_step_percent,steps3,3,steps); break;
            case GL30_STOPWATCH: if(steps&1) s->stopwatch_show_centis=!s->stopwatch_show_centis; break;
            case GL30_ALARM: if(steps&1) s->alarm_enabled=!s->alarm_enabled; break;
            case GL30_WEATHER: if(steps&1) s->weather_fahrenheit=!s->weather_fahrenheit; break;
            case GL30_FEEL: s->feel_profile=cycle(s->feel_profile+steps,3); break;
            case GL30_CALENDAR: if(steps&1) s->calendar_monday_first=!s->calendar_monday_first; break;
            default: break;
            }
            return;
        }
    }
    if(s->app==GL30_LIGHTING) {
        if(!s->light_editing) s->light_field=cycle(s->light_field+steps,3);
        else if(s->light_field==0) s->light_effect=cycle(s->light_effect+steps,4);
        else if(s->light_field==1) s->light_color=cycle(s->light_color+steps,6);
        else s->light_brightness=clamp(s->light_brightness+steps*5,0,100);
        return;
    }
    if(s->app==GL30_ALARM) {
        if(!s->alarm_editing) {
            s->alarm_field=(gl30_alarm_field)cycle((int)s->alarm_field+steps,3);
        } else {
            int minute=gl30_model_alarm_minute(s);
            int hour=minute/60;
            minute%=60;
            if(s->alarm_field==GL30_ALARM_HOUR) hour=cycle(hour+steps,24);
            else minute=cycle(minute+steps,60);
            s->alarm_minute_offset=(int16_t)(hour*60+minute-GL30_DEFAULT_ALARM_MINUTE);
        }
        return;
    }
    if(s->app==GL30_FEEL) {
        s->feel_profile=cycle(s->feel_profile+steps,3);
        return;
    }
    if(s->app==GL30_VOLUME) {
        if(s->motor_dial_valid) return;
        int before=s->volume, wanted=before+steps*s->volume_step_percent;
        s->volume=clamp(wanted,0,100); s->muted=false;
        if(wanted<0 || (wanted==0 && before>0)) stop(s,-1);
        else if(wanted>100 || (wanted==100 && before<100)) stop(s,1);
        else s->endstop=0;
        if(s->volume!=before) change_dial_origin(s);
        return;
    }
    if(s->app!=GL30_TIMER || s->motor_dial_valid) return;
    int64_t requested=(int64_t)s->remaining_ms+(int64_t)steps*s->timer_step_minutes*60000;
    uint32_t value=timer_clamp(requested);
    if(requested<=0) stop(s,-1);
    else if(requested>=GL30_TIMER_MAX_MS) stop(s,1);
    else s->endstop=0;
    if(value!=s->remaining_ms) change_dial_origin(s);
    timer_set(s,value);
}
void gl30_model_rotate(gl30_model *s,int steps) {
    if(s->motor_dial_valid && s->page==GL30_APP && adjustment_app(s->app)) return;
    apply_rotation(s,steps);
}
void gl30_model_open(gl30_model *s,gl30_app app) {
    if(s->alarm_ringing) return;
    if(s->off) { gl30_model_power(s); return; }
    if((unsigned)app>=GL30_APP_COUNT) return;
    change_dial_origin(s);
    s->settings_slide_q8=0;
    s->app=app; s->page=GL30_APP; s->menu_index=app;
    s->motor_menu_valid=false; s->menu_animating=false;
    s->light_editing=false; s->settings_editing=false; s->endstop=0;
    s->alarm_field=GL30_ALARM_HOUR; s->alarm_editing=false;
    if(app==GL30_SETTINGS) {
        s->settings_page=GL30_SETTINGS_ROOT; s->settings_item=0; s->settings_from_app=false;
    }
}
void gl30_model_quick_settings(gl30_model *s) {
    if(s->off || s->fault || s->alarm_ringing) return;
    if(s->page!=GL30_APP) {
        gl30_model_open(s,GL30_SETTINGS); return;
    }
    if(s->app==GL30_SETTINGS) return;
    change_dial_origin(s);
    gl30_app target=s->app;
    if(target==GL30_LIGHTING) target=GL30_TIMER;
    s->settings_return_app=s->app;
    s->settings_function=cycle_setting_app(target,0);
    s->settings_page=GL30_SETTINGS_FUNCTION; s->settings_editing=false;
    s->settings_from_app=true; s->app=GL30_SETTINGS; s->page=GL30_APP;
    s->motor_menu_valid=false; s->menu_animating=false; s->endstop=0;
}
void gl30_model_primary(gl30_model *s) {
    if(s->alarm_ringing) { s->alarm_ringing=false; return; }
    if(s->off) { gl30_model_power(s); return; }
    if(s->page==GL30_HOME) {
        menu_enter(s); return;
    }
    if(s->page==GL30_MENU) { gl30_model_open(s,(gl30_app)s->menu_index); return; }
    if(s->app==GL30_TIMER) {
        if(s->phase==GL30_RUNNING) { s->phase=GL30_PAUSED; change_dial_origin(s); }
        else if(s->phase==GL30_DONE) gl30_model_reset(s);
        else if(!s->fault && s->remaining_ms) { s->phase=GL30_RUNNING; change_dial_origin(s); }
    } else if(s->app==GL30_STOPWATCH) {
        if(s->stopwatch_running) s->stopwatch_running=false;
        else if(!s->fault) s->stopwatch_running=true;
    } else if(s->app==GL30_ALARM && !s->fault) {
        if(s->alarm_field==GL30_ALARM_SWITCH) s->alarm_enabled=!s->alarm_enabled;
        else { s->alarm_editing=!s->alarm_editing; change_dial_origin(s); }
    } else if(s->app==GL30_VOLUME && !s->fault) s->muted=!s->muted;
    else if(s->app==GL30_LIGHTING && !s->fault) { s->light_editing=!s->light_editing; change_dial_origin(s); }
    else if(s->app==GL30_SETTINGS) {
        change_dial_origin(s);
        s->settings_slide_q8=0;
        if(s->settings_page==GL30_SETTINGS_ROOT) {
            static const gl30_settings_page pages[]={GL30_SETTINGS_DISPLAY,GL30_SETTINGS_LIGHT,GL30_SETTINGS_LANGUAGE,GL30_SETTINGS_HELP,GL30_SETTINGS_FUNCTION};
            s->settings_page=pages[s->settings_item];
            s->settings_editing=false; s->light_editing=false;
            if(s->settings_page==GL30_SETTINGS_HELP) s->settings_item=0;
            if(s->settings_page==GL30_SETTINGS_FUNCTION) s->settings_function=GL30_TIMER;
        } else if(s->settings_page==GL30_SETTINGS_LIGHT) s->light_editing=!s->light_editing;
        else if(s->settings_page==GL30_SETTINGS_FUNCTION) s->settings_editing=!s->settings_editing;
        else if(s->settings_page==GL30_SETTINGS_DISPLAY || s->settings_page==GL30_SETTINGS_LANGUAGE || s->settings_page==GL30_SETTINGS_HELP) {
            s->settings_page=GL30_SETTINGS_ROOT; s->settings_item=0;
        }
    }
}
void gl30_model_back(gl30_model *s) {
    if(s->alarm_ringing) return;
    if(s->off) { gl30_model_power(s); return; }
    if(s->page==GL30_APP && s->app==GL30_ALARM && s->alarm_editing) {
        s->alarm_editing=false; change_dial_origin(s); return;
    }
    if(s->page==GL30_APP && s->app==GL30_LIGHTING && s->light_editing) {
        s->light_editing=false; change_dial_origin(s); return;
    }
    if(s->page==GL30_APP && s->app==GL30_SETTINGS) {
        s->settings_slide_q8=0;
        if(s->settings_page!=GL30_SETTINGS_ROOT) change_dial_origin(s);
        if(s->settings_page==GL30_SETTINGS_LIGHT && s->light_editing) { s->light_editing=false; return; }
        if(s->settings_page==GL30_SETTINGS_FUNCTION && s->settings_editing) { s->settings_editing=false; return; }
        if(s->settings_page!=GL30_SETTINGS_ROOT) {
            if(s->settings_from_app && s->settings_page==GL30_SETTINGS_FUNCTION) {
                gl30_app back=s->settings_return_app; s->settings_from_app=false; gl30_model_open(s,back); return;
            }
            s->settings_page=GL30_SETTINGS_ROOT; s->settings_item=0; return;
        }
    }
    if(s->page==GL30_APP) {
        menu_enter(s);
    } else {
        change_dial_origin(s);
        s->page=GL30_HOME; s->motor_menu_valid=false; s->menu_animating=false;
    }
    s->endstop=0;
}
void gl30_model_power(gl30_model *s) {
    if(s->alarm_ringing) return;
    change_dial_origin(s);
    s->motor_menu_valid=false;
    s->touch_feedback=false;
    s->settings_slide_q8=0; s->off=!s->off; s->endstop=0;
}
void gl30_model_fault(gl30_model *s,bool fault) {
    if(s->fault!=fault) change_dial_origin(s);
    s->fault=fault; s->endstop=0;
    if(fault) { if(s->phase==GL30_RUNNING) s->phase=GL30_PAUSED; s->stopwatch_running=false; }
}
void gl30_model_reset(gl30_model *s) {
    if(s->alarm_ringing) return;
    if(s->app==GL30_STOPWATCH) { s->stopwatch_ms=0; s->stopwatch_running=false; }
    else if(s->app==GL30_TIMER) {
        change_dial_origin(s);
        s->phase=GL30_SETTING; s->remaining_ms=s->duration_ms=0; s->endstop=0;
    }
}
float gl30_model_angle(const gl30_model *s) {
    if(s->page==GL30_HOME) return 0;
    if(s->page==GL30_MENU) return s->menu_visual*45.0f;
    if(s->app==GL30_TIMER) return s->remaining_ms/10000.0f;
    if(s->app==GL30_VOLUME) return s->volume*3.6f;
    if(s->app==GL30_SETTINGS) {
        if(s->settings_page==GL30_SETTINGS_ROOT) return s->settings_item*72.0f;
        if(s->settings_page==GL30_SETTINGS_LANGUAGE) return s->language==GL30_LANGUAGE_ENGLISH?0.0f:180.0f;
        if(s->settings_page==GL30_SETTINGS_LIGHT) return s->light_editing?
            (s->light_field==0?s->light_effect*90.0f:s->light_field==1?s->light_color*60.0f:s->light_brightness*3.6f):s->light_field*120.0f;
        if(s->settings_page==GL30_SETTINGS_FUNCTION) return gl30_setting_app_index(s->settings_function)*51.4f;
    }
    if(s->app==GL30_LIGHTING) return s->light_editing?
        (s->light_field==0?s->light_effect*90.0f:s->light_field==1?s->light_color*60.0f:s->light_brightness*3.6f):s->light_field*120.0f;
    return s->app*40.0f;
}
void gl30_format_time(uint64_t ms,bool ceil_seconds,char *out,unsigned capacity) {
    uint64_t sec=ms/1000+(ceil_seconds && ms%1000!=0);
    snprintf(out,capacity,"%02llu:%02u:%02u",(unsigned long long)(sec/3600),(unsigned)(sec/60%60),(unsigned)(sec%60));
}
void gl30_model_leds(const gl30_model *s,uint8_t rgb[24][3]) {
    static const uint8_t colors[6][3]={{255,155,81},{255,209,102},{145,219,159},{194,155,255},{243,144,182},{229,233,154}};
    memset(rgb,0,24*3);
    if(s->off || s->fault || !s->light_brightness) return;
    float angle=gl30_model_angle(s), wrapped=fmodf(angle,360.0f);
    if(wrapped<0.0f) wrapped+=360.0f;
    unsigned head=(unsigned)lroundf(wrapped/15.0f)%24;
    float intensity=s->light_brightness/100.0f;
    bool adjustable=s->page==GL30_APP && (s->app==GL30_TIMER || s->app==GL30_VOLUME);
    if(s->page!=GL30_MENU && !adjustable && s->light_effect!=0) {
        if(s->light_effect==2) intensity*=0.25f+0.375f*(1-cosf((s->now_ms%4000)*6.2831853f/4000));
        unsigned flow=(s->now_ms/125)%24; head=flow;
        for(unsigned i=0;i<24;i++) if(s->light_effect!=3 || (flow+24-i)%24<6)
            for(unsigned c=0;c<3;c++) rgb[i][c]=(uint8_t)(colors[s->light_color][c]*intensity);
    } else if(adjustable) {
        float turns=angle/360.0f;
        int ring=clamp((int)ceilf(turns)-1,0,5);
        float fill=turns-ring;
        for(unsigned i=0;i<24;i++) if(i/24.0f<fill)
            for(unsigned c=0;c<3;c++) rgb[i][c]=(uint8_t)(colors[ring][c]*intensity);
    }
    /* Exactly one leading emitter; diffuser appearance is a separate optical issue. */
    rgb[head][0]=(uint8_t)(85*intensity); rgb[head][1]=(uint8_t)(201*intensity); rgb[head][2]=(uint8_t)(255*intensity);
}
