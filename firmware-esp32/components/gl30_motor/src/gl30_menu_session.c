#include "gl30_menu_session.h"
#include "foc.h"
#include "safety_supervisor.h"
#include <math.h>
#include <string.h>

#define GL30_TURN_RAD 6.2831853071795864769
#define GL30_TIMER_RAD_PER_MS (GL30_TURN_RAD/3600000.0)
#define GL30_APPLY_TIMEOUT_US 100000u
#define GL30_FOLLOW_PERIOD_US 25000u
#define GL30_FOLLOW_MAX_ERROR_RAD 0.12f
#define GL30_REVERSE_MIN_TRAVEL_RAD 0.12f
#define GL30_REVERSE_MIN_DURATION_US 75000u
#define GL30_MANUAL_IDLE_US 450000u

static uint32_t next_nonce(gl30_menu_session *s) {
    if(++s->nonce==0) ++s->nonce;
    return s->nonce;
}
static void zero_command(gl30_menu_session *s) {
    s->command=(gl30_haptic_command_t){.commandNonce=next_nonce(s),
        .leaseGeneration=s->command.leaseGeneration};
    s->configured=false; s->acknowledged=false;
    s->profile_sent_us=0;
    s->endstop_latched=0;
}
static void wait_for_zero(gl30_menu_session *s) {
    zero_command(s);
    s->waiting_zero=true; s->stop_pending=true;
    s->requested_us=s->zero_sent_us=0;
}
static void reset_timer_tracking(gl30_menu_session *s) {
    s->timer_manual=false; s->timer_expired=false;
    s->tracked_fast_us=s->reverse_started_us=s->manual_motion_us=0;
}
void gl30_menu_session_init(gl30_menu_session *s,uint32_t nonce_seed) {
    memset(s,0,sizeof(*s)); s->nonce=nonce_seed; zero_command(s);
}
void gl30_menu_session_desire(gl30_menu_session *s,bool menu,uint32_t epoch,uint64_t published_us) {
    s->ui_updated_us=published_us;
    if(s->menu==menu && s->epoch==epoch) return;
    s->menu=menu; s->epoch=epoch;
    s->stop_pending=s->stop_pending || s->armed;
    zero_command(s);
}
void gl30_menu_session_desire_dial(gl30_menu_session *s,const gl30_dial_request *dial,
                                  uint64_t published_us) {
    bool changed=!s->dial_published || s->dial.mode!=dial->mode ||
        s->dial.epoch!=dial->epoch || s->dial.step!=dial->step ||
        s->dial.feel!=dial->feel || s->dial.blocked!=dial->blocked;
    s->dial_published=true; s->dial=*dial; s->epoch=dial->epoch;
    s->ui_updated_us=published_us;
    if(!changed) return;
    reset_timer_tracking(s);
    /* Keep an in-progress zero across rapid page changes. Only the latest
     * foreground request may be configured after the echo. */
    if(!s->armed) zero_command(s);
    else if(!s->waiting_zero) wait_for_zero(s);
}
void gl30_menu_session_arm(gl30_menu_session *s,bool arm) {
    if(s->armed==arm) return;
    s->stop_pending=s->stop_pending || (s->armed && !arm);
    s->armed=arm; s->waiting_zero=false;
    reset_timer_tracking(s);
    if(arm && s->dial_published) wait_for_zero(s); else zero_command(s);
}
void gl30_menu_session_stop(gl30_menu_session *s) {
    s->stop_pending=s->stop_pending || s->armed;
    s->armed=false; s->waiting_zero=false;
    reset_timer_tracking(s);
    zero_command(s);
}
void gl30_menu_session_sent(gl30_menu_session *s) { s->stop_pending=false; }
void gl30_menu_session_frame_sent(gl30_menu_session *s,uint64_t at_us) {
    gl30_menu_session_sent(s);
    if(s->waiting_zero && s->zero_sent_us==0) s->zero_sent_us=at_us;
    if(s->configured) {
        if(s->command.profileId==GL30_TIMER_FOLLOW_PROFILE_ID &&
           (s->profile_sent_us==0 || s->sent_target_rad!=s->command.targetPositionRad))
            s->follow_updated_us=at_us;
        if(s->profile_sent_us==0) s->profile_sent_us=at_us;
        s->sent_target_rad=s->command.targetPositionRad;
    }
}
static bool fresh(uint64_t now,uint64_t at) { return now>=at && now-at<GL30_MOTOR_FAST_FRESH_US; }
static bool zero_applied(const gl30_menu_session *s,const gl30_esp_link_t *link,
                         uint32_t sent_nonce,uint64_t sent_us,uint64_t now_us) {
    if(sent_nonce==0u || sent_us==0u ||
       sent_us>now_us || sent_nonce!=s->command.commandNonce ||
       !gl30_menu_session_command_is_zero(&s->command) ||
       !link->has_fast || !link->has_haptic ||
       link->last_fast_us<sent_us || link->last_haptic_us<sent_us ||
       !fresh(now_us,link->last_fast_us) || !fresh(now_us,link->last_haptic_us)) {
        return false;
    }

    const gl30_motor_state_fast_t *fast_state=&link->latest_fast;
    const gl30_haptic_state_t *haptic=&link->latest_haptic;
    return fast_state->motorState==GL30_STARTUP_READY &&
        fast_state->encoderStatus==1u && fast_state->faultBits==0u &&
        isfinite(fast_state->angleRad) &&
        haptic->motorState==GL30_STARTUP_READY && haptic->faultBits==0u &&
        haptic->commandNonce==sent_nonce &&
        haptic->leaseGeneration==s->command.leaseGeneration &&
        haptic->profileId==0u && haptic->modeFlags==0u &&
        haptic->detentWidthRad==0.0f &&
        haptic->status==GL30_HAPTIC_STATE_ENCODER_VALID &&
        isfinite(haptic->subPosition);
}
bool gl30_menu_session_zero_confirmed(const gl30_menu_session *s,
                                      const gl30_esp_link_t *link,
                                      uint32_t sent_nonce,
                                      uint64_t sent_us,
                                      uint64_t now_us) {
    return s!=NULL && link!=NULL && !s->armed && zero_applied(s,link,sent_nonce,sent_us,now_us);
}
gl30_motor_feedback gl30_menu_session_feedback(const gl30_esp_link_t *link,uint64_t now_us) {
    gl30_motor_feedback value={0};
    if(!link->has_fast) return value;
    const gl30_motor_state_fast_t *fast_state=&link->latest_fast;
    value.received_us=link->last_fast_us; value.fault_bits=fast_state->faultBits;
    if(fast_state->faultBits || fast_state->motorState==GL30_STARTUP_FAULT_LATCHED) {
        value.state=GL30_MOTOR_FAULT;
    } else switch(fast_state->motorState) {
    case GL30_STARTUP_POWER_CHECK: case GL30_STARTUP_SELF_TEST:
    case GL30_STARTUP_ENCODER_CHECK: case GL30_STARTUP_DRIVER_CHECK:
    case GL30_STARTUP_ADC_ZERO_CHECK: value.state=GL30_MOTOR_CHECKING; break;
    case GL30_STARTUP_FOC_ALIGN: value.state=GL30_MOTOR_ALIGN; break;
    case GL30_STARTUP_READY: case GL30_STARTUP_ACTIVE:
        value.state=fast_state->encoderStatus==1u && isfinite(fast_state->angleRad)?
            (fast_state->motorState==GL30_STARTUP_READY?GL30_MOTOR_READY:GL30_MOTOR_ACTIVE):GL30_MOTOR_INVALID;
        break;
    default: value.state=GL30_MOTOR_INVALID; break;
    }
    return gl30_motor_feedback_current(value,now_us);
}

static uint32_t timer_remaining(const gl30_menu_session *s,uint64_t now_us) {
    uint64_t elapsed_ms=now_us>=s->ui_updated_us?(now_us-s->ui_updated_us)/1000u:0u;
    return elapsed_ms<s->dial.value?s->dial.value-(uint32_t)elapsed_ms:0u;
}

static bool configure_bounded(gl30_menu_session *s,gl30_dial_mode mode,float angle,uint64_t now_us) {
    bool volume=mode==GL30_DIAL_VOLUME;
    bool following=mode==GL30_DIAL_TIMER_FOLLOW && !s->timer_manual;
    uint32_t step=s->dial.step;
    if(step!=1u && step!=5u && step!=10u) return false;
    s->step_units=volume?step:step*60000u;
    s->value_limit=volume?100u:GL30_TIMER_MAX_MS;
    if(s->dial.value>s->value_limit) return false;
    s->origin_value=mode==GL30_DIAL_TIMER_FOLLOW?timer_remaining(s,now_us):s->dial.value;
    float origin=s->timer_manual?s->manual_origin_rad:angle;
    double rad_per_unit=volume?GL30_TURN_RAD/100.0:GL30_TIMER_RAD_PER_MS;
    float width=(float)(rad_per_unit*s->step_units);
    if(nextafterf(origin,INFINITY)-origin>width*0.1f) return false;
    /* Round walls outwards so a boundary that lies exactly on a detent
     * remains reachable after STM32's ceil/floor in unwrapped coordinates. */
    double wall_unit=following?rad_per_unit:(double)width/s->step_units;
    double lo=(double)origin-s->origin_value*wall_unit;
    double hi=lo+s->value_limit*wall_unit;
    s->timer_zero_rad=(float)lo;
    s->follow_updated_us=now_us;
    s->manual_motion_us=now_us; s->manual_motion_rad=angle;
    s->command=(gl30_haptic_command_t){
        .profileId=volume?GL30_VOLUME_PROFILE_ID:following?GL30_TIMER_FOLLOW_PROFILE_ID:GL30_TIMER_EDIT_PROFILE_ID,
        .commandNonce=next_nonce(s),.leaseGeneration=s->command.leaseGeneration,
        .targetPositionRad=origin,.detentWidthRad=following?0.0f:width,
        .detentStrengthNm=following?0.0f:0.012f,
        .endstopMinRad=nextafterf((float)lo,-INFINITY),
        .endstopMaxRad=nextafterf((float)hi,INFINITY),
        .endstopStrengthNm=0.08f,.dampingNmPerRadS=following?0.003f:0.001f,
        .userTorqueLimitNm=following?0.012f:0.024f,.activeSpeedLimitRadS=12.5663706f,
        .modeFlags=GL30_HAPTIC_ENDSTOP|(following?GL30_HAPTIC_POSITION:GL30_HAPTIC_DETENT)
    };
    return true;
}

static bool confirmed_profile(const gl30_menu_session *s,const gl30_esp_link_t *link,uint64_t now_us) {
    const gl30_haptic_state_t *h=&link->latest_haptic;
    bool detent=(s->command.modeFlags&GL30_HAPTIC_DETENT)!=0u;
    uint32_t status=GL30_HAPTIC_STATE_ENCODER_VALID|(detent?GL30_HAPTIC_STATE_DETENT_READY:0u);
    bool width_matches=detent?fabsf(h->detentWidthRad-s->command.detentWidthRad)<0.000001f:
        h->detentWidthRad==0.0f;
    return link->has_haptic && fresh(now_us,link->last_haptic_us) &&
        (!s->dial_published || (s->profile_sent_us!=0 && link->last_haptic_us>=s->profile_sent_us)) &&
        h->profileId==s->command.profileId && h->commandNonce==s->command.commandNonce &&
        h->modeFlags==s->command.modeFlags && h->leaseGeneration==s->command.leaseGeneration &&
        h->status==status && !h->faultBits &&
        (h->motorState==GL30_STARTUP_READY || h->motorState==GL30_STARTUP_ACTIVE) &&
        isfinite(h->subPosition) && width_matches;
}

static bool bounded_sample(gl30_menu_session *s,const gl30_haptic_state_t *h,
                           gl30_dial_sample *sample) {
    double width=s->command.detentWidthRad,origin=s->command.targetPositionRad;
    double lo=ceil((s->command.endstopMinRad-origin)/width);
    double hi=floor((s->command.endstopMaxRad-origin)/width);
    int32_t q=h->logicalPosition;
    if(q<lo || q>hi) return false;
    double raw=s->origin_value+((double)q+h->subPosition)*s->step_units;
    int64_t value=(int64_t)s->origin_value+(int64_t)q*s->step_units;
    /* An unaligned wall can sit between detents. Keep the reached endpoint
     * through passive settling at that detent, and release on the first
     * inward detent without accumulating rotation past the wall. */
    if(raw<=0.0 || raw>=s->value_limit) {
        s->endstop_latched=raw<=0.0?-1:1; s->endstop_position=q;
    } else if(q!=s->endstop_position) s->endstop_latched=0;
    if(s->endstop_latched<0) value=0;
    else if(s->endstop_latched>0) value=s->value_limit;
    sample->position=s->timer_manual?q:(int32_t)value;
    double margin=0.05*s->step_units;
    sample->endstop=s->timer_manual?s->endstop_latched:raw < -margin?-1:raw>s->value_limit+margin?1:0;
    return true;
}

static bool reverse_takeover(gl30_menu_session *s,const gl30_esp_link_t *link,uint64_t now_us) {
    const gl30_motor_state_fast_t *fast_state=&link->latest_fast;
    if(link->last_fast_timestamp_us<=s->tracked_fast_us) return false;
    s->tracked_fast_us=link->last_fast_timestamp_us;
    float angle=fast_state->angleRad;
    /* Sustained physical travel against the return, beyond its transmitted
     * target and while STM32 is applying no positive drive. A stalled or
     * normally returning shaft cannot start this handover. */
    if(fast_state->motorState!=GL30_STARTUP_ACTIVE || fast_state->velocityRadPerSec<0.10f ||
       fast_state->torqueCmdNm>0.001f || angle<=s->command.endstopMinRad ||
       angle<s->sent_target_rad+0.04f) {
        s->reverse_started_us=0;
        return false;
    }
    if(s->reverse_started_us==0) {
        s->reverse_started_us=now_us;
        s->reverse_origin_rad=angle;
    }
    return now_us-s->reverse_started_us>=GL30_REVERSE_MIN_DURATION_US &&
        angle-s->reverse_origin_rad>=GL30_REVERSE_MIN_TRAVEL_RAD;
}

static void update_follow_target(gl30_menu_session *s,float angle,uint64_t now_us) {
    if(now_us<s->follow_updated_us || now_us-s->follow_updated_us<GL30_FOLLOW_PERIOD_US) return;
    float ideal=(float)((double)s->timer_zero_rad+GL30_TIMER_RAD_PER_MS*timer_remaining(s,now_us));
    /* The clock requests one turn per hour. If held or lagging, limit the
     * position error instead of building up a distant catch-up target. */
    float target=fminf(angle,fmaxf(angle-GL30_FOLLOW_MAX_ERROR_RAD,ideal));
    s->command.targetPositionRad=fminf(s->command.endstopMaxRad,fmaxf(s->command.endstopMinRad,target));
    s->follow_updated_us=now_us;
}

static bool manual_idle(gl30_menu_session *s,const gl30_esp_link_t *link,uint64_t now_us) {
    if(link->last_fast_timestamp_us>s->tracked_fast_us) {
        s->tracked_fast_us=link->last_fast_timestamp_us;
        float angle=link->latest_fast.angleRad;
        if(fabsf(angle-s->manual_motion_rad)>0.018f || fabsf(link->latest_fast.velocityRadPerSec)>0.15f) {
            s->manual_motion_us=now_us;
            s->manual_motion_rad=angle;
        }
    }
    return now_us-s->manual_motion_us>=GL30_MANUAL_IDLE_US;
}

bool gl30_menu_session_step(gl30_menu_session *s,const gl30_esp_link_t *link,
                           uint64_t now_us,gl30_menu_sample *sample) {
    gl30_dial_mode mode=s->dial_published?s->dial.mode:s->menu?GL30_DIAL_MENU:GL30_DIAL_NONE;
    bool unbounded_detents=mode==GL30_DIAL_MENU || mode==GL30_DIAL_ADJUST;
    *sample=(gl30_menu_sample){.mode=mode,.epoch=s->epoch,.session=s->command.commandNonce};
    bool current=now_us>=s->ui_updated_us && now_us-s->ui_updated_us<GL30_MENU_UI_TIMEOUT_US &&
        link->has_fast && fresh(now_us,link->last_fast_us) && !link->latest_fast.faultBits;
    bool healthy=current &&
        (link->latest_fast.motorState==GL30_STARTUP_READY || link->latest_fast.motorState==GL30_STARTUP_ACTIVE) &&
        link->latest_fast.encoderStatus==1u && isfinite(link->latest_fast.angleRad);
    const gl30_haptic_state_t *h=&link->latest_haptic;
    bool lease_current=link->has_haptic && fresh(now_us,link->last_haptic_us) &&
        h->leaseGeneration==s->command.leaseGeneration && !h->faultBits &&
        (h->status&(GL30_HAPTIC_STATE_CONTROL_RELEASED|GL30_HAPTIC_STATE_CONTROL_WAITING_ZERO))==0u;
    bool healthy_lease=lease_current &&
        (h->motorState==GL30_STARTUP_READY || h->motorState==GL30_STARTUP_ACTIVE) &&
        (h->status&GL30_HAPTIC_STATE_ENCODER_VALID)!=0u;
    if(s->armed && (!healthy || (s->dial_published && (!healthy_lease || s->dial.blocked))))
        gl30_menu_session_arm(s,false);
    if(!s->armed) {
        /* The first zero starts the peer watchdog before PD negotiation and
         * phase checks may have finished. Only extend a live lease with zeros. */
        bool starting=current && s->dial_published && lease_current &&
            h->leaseGeneration!=0 && h->motorState<GL30_STARTUP_READY &&
            link->latest_fast.motorState<GL30_STARTUP_READY &&
            gl30_menu_session_command_is_zero(&s->command);
        return healthy || starting || s->stop_pending;
    }
    if(mode==GL30_DIAL_TIMER_FOLLOW && !s->timer_expired && timer_remaining(s,now_us)==0u) {
        reset_timer_tracking(s);
        s->timer_expired=true;
        if(s->configured) wait_for_zero(s);
    }
    if(s->waiting_zero) {
        if(!zero_applied(s,link,s->command.commandNonce,s->zero_sent_us,now_us)) {
            if(s->requested_us==0) s->requested_us=now_us;
            if(now_us-s->requested_us>=GL30_APPLY_TIMEOUT_US) gl30_menu_session_arm(s,false);
            return true;
        }
        s->waiting_zero=false;
    }
    if(mode==GL30_DIAL_NONE || s->timer_expired) return true;
    if(!s->configured) {
        if(unbounded_detents) {
            /* Keep the existing menu effect. Narrower adjustment detents
             * use a lower spring torque and share the 30 mNm cap. */
            bool menu=mode==GL30_DIAL_MENU;
            s->command=(gl30_haptic_command_t){
                .profileId=GL30_MENU_PROFILE_ID,.commandNonce=next_nonce(s),
                .leaseGeneration=s->command.leaseGeneration,
                .targetPositionRad=link->latest_fast.angleRad,
                .detentWidthRad=menu?GL30_MENU_WIDTH_RAD:GL30_ADJUST_WIDTH_RAD,
                .detentStrengthNm=menu?0.020f:0.012f,
                .dampingNmPerRadS=0.001f,.userTorqueLimitNm=0.030f,
                .activeSpeedLimitRadS=12.5663706f,.modeFlags=GL30_HAPTIC_DETENT
            };
        } else if(!configure_bounded(s,mode,link->latest_fast.angleRad,now_us)) {
            gl30_menu_session_arm(s,false);
            return true;
        }
        if(s->dial_published && (s->command.modeFlags&GL30_HAPTIC_DETENT)!=0u) {
            static const float detent_scale[]={0.75f,0.90f,1.00f};
            static const float damping_scale[]={1.00f,0.90f,0.70f};
            uint8_t feel=s->dial.feel<3u?s->dial.feel:0u;
            s->command.detentStrengthNm*=detent_scale[feel];
            s->command.dampingNmPerRadS*=damping_scale[feel];
        }
        s->configured=true; s->requested_us=now_us; s->stop_pending=false;
    }
    bool confirmed=confirmed_profile(s,link,now_us);
    sample->session=s->command.commandNonce;
    sample->received_us=link->last_fast_us<link->last_haptic_us?link->last_fast_us:link->last_haptic_us;
    if(confirmed && unbounded_detents) {
        confirmed=fabsf(h->subPosition)<=0.56f;
        sample->position=h->logicalPosition; sample->fraction=h->subPosition;
    } else if(confirmed && (mode!=GL30_DIAL_TIMER_FOLLOW || s->timer_manual)) {
        confirmed=bounded_sample(s,h,sample);
    }
    if(confirmed) {
        s->acknowledged=true;
        if(mode==GL30_DIAL_TIMER_FOLLOW && !s->timer_manual) {
            if(reverse_takeover(s,link,now_us)) {
                s->timer_manual=true;
                s->manual_origin_rad=s->reverse_origin_rad;
                wait_for_zero(s);
            } else update_follow_target(s,link->latest_fast.angleRad,now_us);
        } else if(mode==GL30_DIAL_TIMER_FOLLOW && manual_idle(s,link,now_us)) {
            reset_timer_tracking(s);
            wait_for_zero(s);
        } else sample->valid=true;
    } else if(s->acknowledged || now_us<s->requested_us || now_us-s->requested_us>=GL30_APPLY_TIMEOUT_US) {
        /* Lost/mismatched feedback never silently resumes torque. */
        gl30_menu_session_arm(s,false); return true;
    }
    return true;
}
