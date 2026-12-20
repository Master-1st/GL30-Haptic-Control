#include "gl30_menu_session.h"
#include "gl30_model.h"
#include "foc.h"
#include "haptics.h"
#include "safety_supervisor.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks,sequence;
#define CHECK(x) do { ++checks; if(!(x)) { fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static void feed(gl30_esp_link_t *link,uint8_t type,const uint8_t *payload,size_t length,uint64_t now) {
    uint8_t frame[128]; size_t size;
    CHECK(gl30_frame_encode(type,0,++sequence,now,payload,length,frame,sizeof(frame),&size)==0);
    /* All split boundaries exercise the real incremental byte parser. */
    for(size_t i=0;i<size;i++) CHECK(gl30_esp_link_feed(link,frame+i,1,now)==0);
}
static void publish_fast(gl30_esp_link_t *link,uint32_t motor_state,uint32_t fault_bits,
                         uint16_t encoder_status,float angle,uint64_t now) {
    gl30_motor_state_fast_t state={0}; uint8_t payload[GL30_MOTOR_STATE_FAST_LEN];
    state.angleRad=angle; state.encoderStatus=encoder_status;
    state.motorState=motor_state; state.faultBits=fault_bits;
    CHECK(gl30_encode_motor_state_fast(&state,payload,sizeof(payload))==0);
    feed(link,GL30_V6_FRAME_PAYLOAD_MOTOR_STATE_FAST,payload,sizeof(payload),now);
}
static void fast(gl30_esp_link_t *link,float angle,uint64_t now) {
    publish_fast(link,GL30_STARTUP_ACTIVE,0,1,angle,now);
}
static void haptic(gl30_esp_link_t *link,const gl30_menu_session *session,int32_t q,float f,uint64_t now) {
    gl30_haptic_state_t h={.profileId=GL30_MENU_PROFILE_ID,
        .commandNonce=session->command.commandNonce,.modeFlags=GL30_HAPTIC_DETENT,
        .logicalPosition=q,.subPosition=f,.detentWidthRad=GL30_MENU_WIDTH_RAD,.motorState=7,.status=3};
    uint8_t payload[GL30_HAPTIC_STATE_LEN];
    CHECK(gl30_encode_haptic_state(&h,payload,sizeof(payload))==0);
    feed(link,GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,payload,sizeof(payload),now);
}
#define ZERO_TEST_NONCE 0x1235u
static void publish_fast_state(gl30_esp_link_t *link,const gl30_motor_state_fast_t *state,
                               uint64_t now) {
    uint8_t payload[GL30_MOTOR_STATE_FAST_LEN];
    CHECK(gl30_encode_motor_state_fast(state,payload,sizeof(payload))==0);
    feed(link,GL30_V6_FRAME_PAYLOAD_MOTOR_STATE_FAST,payload,sizeof(payload),now);
}
static void publish_haptic_state(gl30_esp_link_t *link,const gl30_haptic_state_t *state,
                                 uint64_t now) {
    uint8_t payload[GL30_HAPTIC_STATE_LEN];
    CHECK(gl30_encode_haptic_state(state,payload,sizeof(payload))==0);
    feed(link,GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,payload,sizeof(payload),now);
}
static gl30_motor_state_fast_t zero_ready_fast(void) {
    return (gl30_motor_state_fast_t){.angleRad=0.25f,.encoderStatus=1u,
        .motorState=GL30_STARTUP_READY};
}
static gl30_haptic_state_t zero_ready_haptic(uint32_t nonce) {
    return (gl30_haptic_state_t){.commandNonce=nonce,.subPosition=0.25f,
        .motorState=GL30_STARTUP_READY,.status=GL30_HAPTIC_STATE_ENCODER_VALID};
}
static bool zero_result(const gl30_motor_state_fast_t *fast_state,
                        const gl30_haptic_state_t *haptic_state,
                        uint64_t sent_us,uint64_t fast_at,uint64_t haptic_at,
                        uint64_t now_us,uint32_t sent_nonce) {
    gl30_esp_link_t link; gl30_menu_session session;
    gl30_esp_link_init(&link); gl30_menu_session_init(&session,0x1234u);
    if(fast_state) publish_fast_state(&link,fast_state,fast_at);
    if(haptic_state) publish_haptic_state(&link,haptic_state,haptic_at);
    return gl30_menu_session_zero_confirmed(&session,&link,sent_nonce,sent_us,now_us);
}
static int mod_menu(int32_t q) { int n=q%GL30_MENU_APP_COUNT; return n<0?n+GL30_MENU_APP_COUNT:n; }
static float circular_delta(float a,float b) {
    float count=(float)GL30_MENU_APP_COUNT;
    float d=fmodf(a-b,count); if(d>count/2)d-=count; if(d< -count/2)d+=count; return d;
}
static void haptic_wire_validation(void) {
    gl30_esp_link_t receiver; gl30_esp_link_init(&receiver);
    gl30_haptic_state_t state={.profileId=GL30_MENU_PROFILE_ID,.commandNonce=17,
        .modeFlags=GL30_HAPTIC_DETENT,.logicalPosition=-13,.subPosition=0.375f,
        .detentWidthRad=GL30_MENU_WIDTH_RAD,.motorState=7,.status=3};
    uint8_t payload[GL30_HAPTIC_STATE_LEN],frame[128]; size_t length;
    CHECK(gl30_encode_haptic_state(&state,payload,sizeof(payload))==0);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,100,10000,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0 &&
        length==GL30_FRAME_HEADER_BYTES+GL30_HAPTIC_STATE_LEN);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,20000)==0);
    CHECK(receiver.has_haptic && receiver.latest_haptic.logicalPosition==-13);
    CHECK(receiver.latest_haptic.commandNonce==17 && receiver.latest_haptic.subPosition==0.375f);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,21000)==0); /* Duplicate cannot refresh age. */
    CHECK(receiver.last_haptic_us==20000 && receiver.stats.haptic_frames==1);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,99,11000,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,22000)==0);
    CHECK(receiver.last_haptic_us==20000);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,101,10000,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,23000)==0); /* Same measurement, new envelope. */
    CHECK(receiver.stats.haptic_frames==1);
    state.status=4;
    CHECK(gl30_encode_haptic_state(&state,payload,sizeof(payload))==0);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,102,12000,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,24000)==0);
    CHECK(receiver.stats.haptic_frames==2 && receiver.stats.bad_float_frames==0);
    CHECK(receiver.latest_haptic.status==GL30_HAPTIC_STATE_CONTROL_RELEASED);
    gl30_motor_state_fast_t ready={.angleRad=0.25f,.motorState=GL30_STARTUP_READY,
        .encoderStatus=1u};
    uint8_t fast_payload[GL30_MOTOR_STATE_FAST_LEN];
    CHECK(gl30_encode_motor_state_fast(&ready,fast_payload,sizeof(fast_payload))==0);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_MOTOR_STATE_FAST,0,103,13000,
        fast_payload,sizeof(fast_payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,24100)==0);
    gl30_menu_session session;
    gl30_menu_session_init(&session,0x1234u);
    session.menu=true; session.armed=true; session.configured=true;
    session.ui_updated_us=24500u; session.requested_us=24500u;
    session.command=(gl30_haptic_command_t){.profileId=GL30_MENU_PROFILE_ID,
        .commandNonce=17u,.detentWidthRad=GL30_MENU_WIDTH_RAD,
        .modeFlags=GL30_HAPTIC_DETENT};
    gl30_menu_sample sample={0};
    CHECK(gl30_menu_session_step(&session,&receiver,24500u,&sample));
    CHECK(!sample.valid && !session.acknowledged);

    state.status=3u; /* Craft malformed wire bits after the encoder rejects them. */
    CHECK(gl30_encode_haptic_state(&state,payload,sizeof(payload))==0);
    payload[32]=16u;
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,104,14000,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,24600)==0);
    CHECK(receiver.stats.haptic_frames==2 && receiver.stats.bad_float_frames==1);
    state.status=3; state.subPosition=NAN;
    CHECK(gl30_encode_haptic_state(&state,payload,sizeof(payload))==0);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,105,15000,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,24700)==0);
    CHECK(receiver.stats.haptic_frames==2 && receiver.stats.bad_float_frames==2);
    /* An STM reboot (both its sequence and clock go backwards) invalidates
     * the old applied-state snapshot before a new session may be armed. */
    sequence=199; fast(&receiver,2,26000); CHECK(receiver.has_haptic);
    gl30_motor_state_fast_t rebooted={.encoderStatus=1,.motorState=7};
    uint8_t reboot_fast_payload[GL30_MOTOR_STATE_FAST_LEN];
    CHECK(gl30_encode_motor_state_fast(&rebooted,reboot_fast_payload,sizeof(reboot_fast_payload))==0);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_MOTOR_STATE_FAST,0,1,1000,
        reboot_fast_payload,sizeof(reboot_fast_payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,30000)==0);
    CHECK(!receiver.has_haptic && receiver.has_fast);
    state.subPosition=0; state.logicalPosition=0;
    CHECK(gl30_encode_haptic_state(&state,payload,sizeof(payload))==0);
    CHECK(gl30_frame_encode(GL30_V6_FRAME_PAYLOAD_HAPTIC_STATE,0,2,1500,
        payload,sizeof(payload),frame,sizeof(frame),&length)==0);
    CHECK(gl30_esp_link_feed(&receiver,frame,length,31000)==0 && receiver.has_haptic);
    CHECK(receiver.latest_haptic.logicalPosition==0);
}

static void healthy_unarmed_zero_heartbeat(void) {
    gl30_esp_link_t link; gl30_menu_session session; gl30_menu_sample sample;
    gl30_esp_link_init(&link); gl30_menu_session_init(&session,91);
    gl30_menu_session_desire(&session,false,4,1000);
    fast(&link,0.8f,1000);
    link.latest_fast.motorState=GL30_STARTUP_READY;
    CHECK(gl30_menu_session_step(&session,&link,1000,&sample));
    CHECK(!session.armed && !sample.valid && session.command.modeFlags==0 &&
          session.command.userTorqueLimitNm==0);
    uint32_t nonce=session.command.commandNonce;
    fast(&link,0.9f,2000); /* Active is also a healthy receiver state. */
    CHECK(gl30_menu_session_step(&session,&link,2000,&sample));
    CHECK(!session.armed && !sample.valid && session.command.commandNonce==nonce &&
          session.command.userTorqueLimitNm==0);
}

static void leased_startup_keeps_sending_zero_without_arming(void) {
    gl30_esp_link_t link; gl30_menu_session session; gl30_menu_sample sample;
    const uint64_t generation=UINT64_C(0x100000001);
    const gl30_dial_request home={.mode=GL30_DIAL_NONE,.epoch=7u};
    gl30_esp_link_init(&link);
    gl30_menu_session_init(&session,91u);
    session.command.leaseGeneration=generation;
    gl30_menu_session_desire_dial(&session,&home,1000000u);
    gl30_menu_session_frame_sent(&session,1000000u);
    const uint32_t nonce=session.command.commandNonce;
    const uint32_t states[]={GL30_STARTUP_POWER_CHECK,GL30_STARTUP_POWER_CHECK,
        GL30_STARTUP_SELF_TEST,GL30_STARTUP_ENCODER_CHECK,GL30_STARTUP_DRIVER_CHECK,
        GL30_STARTUP_ADC_ZERO_CHECK,GL30_STARTUP_FOC_ALIGN,GL30_STARTUP_FOC_ALIGN};
    uint64_t now=1000000u;

    for(unsigned i=0;i<sizeof(states)/sizeof(states[0]);i++) {
        now+=10000u;
        gl30_menu_session_desire_dial(&session,&home,now);
        const bool encoder_ready=states[i]>=GL30_STARTUP_DRIVER_CHECK;
        publish_fast(&link,states[i],0u,encoder_ready?1u:0u,0.25f,now);
        const gl30_haptic_state_t applied={.commandNonce=nonce,.subPosition=0.25f,
            .motorState=states[i],.status=encoder_ready?GL30_HAPTIC_STATE_ENCODER_VALID:0u,
            .leaseGeneration=generation};
        publish_haptic_state(&link,&applied,now);
        CHECK(gl30_menu_session_step(&session,&link,now,&sample));
        CHECK(!session.armed && !sample.valid && gl30_menu_session_command_is_zero(&session.command));
        CHECK(session.command.commandNonce==nonce && session.command.leaseGeneration==generation);
        gl30_menu_session_frame_sent(&session,now);
    }
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,1000000u,now));
    const gl30_dial_request menu={.mode=GL30_DIAL_MENU,.epoch=8u};
    gl30_menu_session_desire_dial(&session,&menu,now);
    CHECK(gl30_menu_session_step(&session,&link,now,&sample));
    CHECK(!session.armed && !sample.valid && gl30_menu_session_command_is_zero(&session.command));
    gl30_menu_session_arm(&session,true);
    (void)gl30_menu_session_step(&session,&link,now,&sample);
    CHECK(!session.armed && !sample.valid && gl30_menu_session_command_is_zero(&session.command));
}

static void startup_zero_requires_fresh_unfaulted_owned_feedback(void) {
    const uint64_t now=1000000u;
    const uint64_t generation=UINT64_C(0x100000001);
    const gl30_dial_request dial={.mode=GL30_DIAL_MENU,.epoch=7u};
    const struct {
        uint64_t ui_age,fast_age,haptic_age;
        uint32_t fast_fault,haptic_fault,lease_status;
        bool legacy,unleased,wrong_generation,haptic_fault_latched;
    } cases[]={
        {.legacy=true},
        {.unleased=true},
        {.wrong_generation=true},
        {.ui_age=GL30_MENU_UI_TIMEOUT_US},
        {.fast_age=GL30_MOTOR_FAST_FRESH_US},
        {.haptic_age=GL30_MOTOR_FAST_FRESH_US},
        {.fast_fault=GL30_FAULT_STARTUP},
        {.haptic_fault=GL30_FAULT_DRIVER_SPI},
        {.haptic_fault_latched=true},
        {.lease_status=GL30_HAPTIC_STATE_CONTROL_RELEASED},
        {.lease_status=GL30_HAPTIC_STATE_CONTROL_WAITING_ZERO}
    };
    for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
        gl30_esp_link_t link; gl30_menu_session session; gl30_menu_sample sample;
        gl30_esp_link_init(&link);
        gl30_menu_session_init(&session,91u);
        session.command.leaseGeneration=cases[i].unleased?0u:generation;
        const uint64_t ui_at=now-cases[i].ui_age;
        if(cases[i].legacy) gl30_menu_session_desire(&session,true,dial.epoch,ui_at);
        else gl30_menu_session_desire_dial(&session,&dial,ui_at);
        gl30_menu_session_frame_sent(&session,now-30000u);

        const uint64_t fast_at=now-cases[i].fast_age;
        const uint64_t haptic_at=now-cases[i].haptic_age;
        const gl30_haptic_state_t applied={.commandNonce=session.command.commandNonce,
            .subPosition=0.25f,.motorState=cases[i].haptic_fault_latched?
                GL30_STARTUP_FAULT_LATCHED:GL30_STARTUP_FOC_ALIGN,.faultBits=cases[i].haptic_fault,
            .status=GL30_HAPTIC_STATE_ENCODER_VALID|cases[i].lease_status,
            .leaseGeneration=session.command.leaseGeneration+(cases[i].wrong_generation?1u:0u)};
        if(haptic_at<fast_at) publish_haptic_state(&link,&applied,haptic_at);
        publish_fast(&link,GL30_STARTUP_FOC_ALIGN,cases[i].fast_fault,1u,0.25f,fast_at);
        if(haptic_at>=fast_at) publish_haptic_state(&link,&applied,haptic_at);
        CHECK(link.has_fast && link.has_haptic && link.last_fast_us==fast_at && link.last_haptic_us==haptic_at);
        CHECK(!gl30_menu_session_step(&session,&link,now,&sample));
        CHECK(!session.armed && !sample.valid && gl30_menu_session_command_is_zero(&session.command));
    }
}

static void zero_confirmation_requires_post_tx_fresh_matching_echo(void) {
    const uint64_t sent=100000u;
    gl30_motor_state_fast_t fast_state=zero_ready_fast();
    gl30_haptic_state_t haptic_state=zero_ready_haptic(ZERO_TEST_NONCE);
    CHECK(!zero_result(NULL,NULL,sent,sent,sent,sent,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,NULL,sent,sent+2u,sent+2u,sent+2u,ZERO_TEST_NONCE));
    CHECK(!zero_result(NULL,&haptic_state,sent,sent+2u,sent+2u,sent+2u,ZERO_TEST_NONCE));

    /* The TX time is a lower bound, not a 20 ms arrival deadline. */
    CHECK(zero_result(&fast_state,&haptic_state,sent,sent+100000u,sent+100000u,
                      sent+100000u,ZERO_TEST_NONCE));
    CHECK(zero_result(&fast_state,&haptic_state,sent,sent+2u,sent+2u,
                      sent+2u+GL30_MOTOR_FAST_FRESH_US-1u,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent+2u,sent+2u,
                       sent+2u+GL30_MOTOR_FAST_FRESH_US,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent+2u,sent+2u,
                       sent+2u+GL30_MOTOR_FAST_FRESH_US+1u,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent-1u,sent+1u,
                       sent+2u,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent+1u,sent-1u,
                       sent+2u,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent+1u,sent+1u,
                       sent-1u,ZERO_TEST_NONCE));

    /* Check each input's freshness independently at the exact 20 ms edge. */
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent+1u,sent+20001u,
                       sent+20001u,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,sent+20001u,sent+1u,
                       sent+20001u,ZERO_TEST_NONCE));
}

static void zero_confirmation_rejects_future_samples_and_zero_arguments(void) {
    const uint64_t sent=700000u,now=sent+10u;
    gl30_motor_state_fast_t fast_state=zero_ready_fast();
    gl30_haptic_state_t haptic_state=zero_ready_haptic(ZERO_TEST_NONCE);
    CHECK(!zero_result(&fast_state,&haptic_state,sent,now+1u,now,now,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,sent,now,now+1u,now,ZERO_TEST_NONCE));
    CHECK(!zero_result(&fast_state,&haptic_state,0u,now,now,now,ZERO_TEST_NONCE));

    gl30_esp_link_t link; gl30_menu_session session;
    gl30_esp_link_init(&link); gl30_menu_session_init(&session,0x1234u);
    const uint64_t at=sent+1u;
    fast_state=zero_ready_fast();
    haptic_state=zero_ready_haptic(0u);
    publish_fast_state(&link,&fast_state,at);
    publish_haptic_state(&link,&haptic_state,at);
    session.command.commandNonce=0u;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,0u,sent,at));
}

static void zero_confirmation_rejects_nonfinite_mutated_parsed_link(void) {
    gl30_esp_link_t link; gl30_menu_session session;
    gl30_esp_link_init(&link); gl30_menu_session_init(&session,0x1234u);
    const uint32_t nonce=session.command.commandNonce;
    const uint64_t sent=710000u,at=sent+1u;
    gl30_motor_state_fast_t fast_state=zero_ready_fast();
    gl30_haptic_state_t haptic_state=zero_ready_haptic(nonce);
    publish_fast_state(&link,&fast_state,at);
    publish_haptic_state(&link,&haptic_state,at);
    CHECK(gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));

    link.latest_fast.angleRad=NAN;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
    link.latest_fast.angleRad=INFINITY;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
    link.latest_fast.angleRad=0.25f;
    link.latest_haptic.subPosition=NAN;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
    link.latest_haptic.subPosition=INFINITY;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
}

static void zero_confirmation_rejects_unhealthy_wire_fields(void) {
    const uint64_t sent=300000u,at=sent+1u;
    gl30_motor_state_fast_t fast_state=zero_ready_fast();
    gl30_haptic_state_t haptic_state=zero_ready_haptic(ZERO_TEST_NONCE);

    fast_state.motorState=GL30_STARTUP_ACTIVE;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    fast_state=zero_ready_fast(); fast_state.faultBits=1u;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    fast_state=zero_ready_fast(); fast_state.encoderStatus=0u;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    fast_state=zero_ready_fast(); fast_state.angleRad=NAN;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));

    fast_state=zero_ready_fast(); haptic_state=zero_ready_haptic(ZERO_TEST_NONCE);
    haptic_state.motorState=GL30_STARTUP_ACTIVE;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE); haptic_state.faultBits=1u;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE); haptic_state.profileId=1u;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE); haptic_state.modeFlags=1u;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE); haptic_state.detentWidthRad=0.1f;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE); haptic_state.status=0u;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE);
    haptic_state.status|=GL30_HAPTIC_STATE_DETENT_READY;
    haptic_state.detentWidthRad=GL30_MENU_WIDTH_RAD;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE+1u);
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
    haptic_state=zero_ready_haptic(ZERO_TEST_NONCE); haptic_state.subPosition=NAN;
    CHECK(!zero_result(&fast_state,&haptic_state,sent,at,at,at,ZERO_TEST_NONCE));
}

static void zero_confirmation_requires_every_command_config_field_zero_and_is_read_only(void) {
    gl30_menu_session session; gl30_esp_link_t link;
    gl30_menu_session_init(&session,0x1234u); gl30_esp_link_init(&link);
    const uint32_t nonce=session.command.commandNonce;
    const uint64_t sent=500000u,at=sent+1u;
    gl30_motor_state_fast_t fast_state=zero_ready_fast();
    gl30_haptic_state_t haptic_state=zero_ready_haptic(nonce);
    publish_fast_state(&link,&fast_state,at);
    publish_haptic_state(&link,&haptic_state,at);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    const gl30_menu_session session_before=session;
    const gl30_esp_link_t link_before=link;
    CHECK(gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
    CHECK(memcmp(&session,&session_before,sizeof(session))==0);
    CHECK(memcmp(&link,&link_before,sizeof(link))==0);

    float *float_fields[]={&session.command.targetPositionRad,
        &session.command.targetVelocityRadS,&session.command.detentWidthRad,
        &session.command.detentStrengthNm,&session.command.endstopMinRad,
        &session.command.endstopMaxRad,&session.command.endstopStrengthNm,
        &session.command.dampingNmPerRadS,&session.command.inertiaKgM2,
        &session.command.frictionNm,&session.command.userTorqueLimitNm,
        &session.command.activeSpeedLimitRadS};
    for(size_t i=0u;i<sizeof(float_fields)/sizeof(float_fields[0]);++i) {
        *float_fields[i]=0.001f;
        CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
        *float_fields[i]=0.0f;
    }
    uint32_t *integer_fields[]={&session.command.profileId,&session.command.modeFlags,
        &session.command.textureId};
    for(size_t i=0u;i<sizeof(integer_fields)/sizeof(integer_fields[0]);++i) {
        *integer_fields[i]=1u;
        CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
        *integer_fields[i]=0u;
    }
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce+1u,sent,at));
    session.command.commandNonce=nonce+1u;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
    session.command.commandNonce=nonce;

    session.armed=true;
    const gl30_menu_session armed_before=session;
    CHECK(!gl30_menu_session_zero_confirmed(&session,&link,nonce,sent,at));
    CHECK(memcmp(&session,&armed_before,sizeof(session))==0);
    CHECK(memcmp(&link,&link_before,sizeof(link))==0);
}

static void motor_feedback_projection_contract(void) {
    static const struct { uint32_t raw; gl30_motor_feedback_state projected; } cases[]={
        {GL30_STARTUP_POWER_CHECK,GL30_MOTOR_CHECKING},
        {GL30_STARTUP_SELF_TEST,GL30_MOTOR_CHECKING},
        {GL30_STARTUP_ENCODER_CHECK,GL30_MOTOR_CHECKING},
        {GL30_STARTUP_DRIVER_CHECK,GL30_MOTOR_CHECKING},
        {GL30_STARTUP_ADC_ZERO_CHECK,GL30_MOTOR_CHECKING},
        {GL30_STARTUP_FOC_ALIGN,GL30_MOTOR_ALIGN},
        {GL30_STARTUP_READY,GL30_MOTOR_READY},
        {GL30_STARTUP_ACTIVE,GL30_MOTOR_ACTIVE},
        {GL30_STARTUP_FAULT_LATCHED,GL30_MOTOR_FAULT},
        {99u,GL30_MOTOR_INVALID},
    };
    gl30_esp_link_t link; gl30_esp_link_init(&link);
    gl30_motor_feedback value=gl30_menu_session_feedback(&link,10000u);
    CHECK(!link.has_fast && value.state==GL30_MOTOR_OFFLINE &&
          value.fault_bits==0 && value.received_us==0);

    for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
        gl30_esp_link_init(&link);
        uint64_t at=1000u+(uint64_t)i*1000u;
        publish_fast(&link,cases[i].raw,0,1,0.75f,at);
        value=gl30_menu_session_feedback(&link,at);
        CHECK(value.state==cases[i].projected && value.received_us==at &&
              value.fault_bits==0);
    }

    gl30_esp_link_init(&link);
    publish_fast(&link,GL30_STARTUP_READY,0x52u,1,0.75f,30000u);
    value=gl30_menu_session_feedback(&link,30000u);
    CHECK(value.state==GL30_MOTOR_FAULT && value.fault_bits==0x52u);

    gl30_esp_link_init(&link);
    publish_fast(&link,GL30_STARTUP_READY,0,0,0.75f,40000u);
    CHECK(gl30_menu_session_feedback(&link,40000u).state==GL30_MOTOR_INVALID);
    gl30_esp_link_init(&link);
    publish_fast(&link,GL30_STARTUP_ACTIVE,0,2,0.75f,41000u);
    CHECK(gl30_menu_session_feedback(&link,41000u).state==GL30_MOTOR_INVALID);
    gl30_esp_link_init(&link);
    publish_fast(&link,GL30_STARTUP_READY,0,1,0.75f,42000u);
    link.latest_fast.angleRad=NAN;
    CHECK(gl30_menu_session_feedback(&link,42000u).state==GL30_MOTOR_INVALID);
    link.latest_fast.angleRad=INFINITY;
    CHECK(gl30_menu_session_feedback(&link,42000u).state==GL30_MOTOR_INVALID);

    gl30_esp_link_init(&link);
    publish_fast(&link,GL30_STARTUP_ACTIVE,0,1,1.0f,50000u);
    value=gl30_menu_session_feedback(&link,69999u);
    CHECK(value.state==GL30_MOTOR_ACTIVE && value.received_us==50000u);
    value=gl30_menu_session_feedback(&link,70000u);
    CHECK(value.state==GL30_MOTOR_OFFLINE && value.fault_bits==0);
    value=gl30_menu_session_feedback(&link,49999u);
    CHECK(value.state==GL30_MOTOR_OFFLINE && value.fault_bits==0);

    const gl30_motor_feedback captured={50000u,0x1234u,GL30_MOTOR_FAULT};
    value=gl30_motor_feedback_current(captured,69999u);
    CHECK(value.state==GL30_MOTOR_FAULT && value.fault_bits==0x1234u);
    value=gl30_motor_feedback_current(captured,70000u);
    CHECK(value.state==GL30_MOTOR_OFFLINE && value.fault_bits==0);
    value=gl30_motor_feedback_current(captured,49999u);
    CHECK(value.state==GL30_MOTOR_OFFLINE && value.fault_bits==0);
    CHECK(captured.state==GL30_MOTOR_FAULT && captured.fault_bits==0x1234u &&
          captured.received_us==50000u);

    gl30_menu_session session; gl30_menu_session_init(&session,77u);
    gl30_menu_session_arm(&session,true);
    const gl30_menu_session session_before=session;
    const gl30_esp_link_t link_before=link;
    (void)gl30_menu_session_feedback(&link,50000u);
    CHECK(memcmp(&link,&link_before,sizeof(link))==0 &&
          memcmp(&session,&session_before,sizeof(session))==0 && session.armed);
}

static void motor_feedback_latched_fault_freshness_contract(void) {
    gl30_esp_link_t link; gl30_menu_session session;
    gl30_esp_link_init(&link); gl30_menu_session_init(&session,78u);
    gl30_menu_session_arm(&session,true);
    const uint64_t received_us=100000u;
    publish_fast(&link,GL30_STARTUP_FAULT_LATCHED,0x52u,1,0.75f,received_us);
    CHECK(link.has_fast && link.latest_fast.motorState==GL30_STARTUP_FAULT_LATCHED &&
          link.latest_fast.faultBits==0x52u && link.last_fast_us==received_us);
    const gl30_motor_state_fast_t raw_fast=link.latest_fast;
    const gl30_menu_session session_before=session;

    gl30_motor_feedback feedback=gl30_menu_session_feedback(&link,received_us+19999u);
    CHECK(feedback.state==GL30_MOTOR_FAULT && feedback.fault_bits==0x52u &&
          feedback.received_us==received_us);
    feedback=gl30_menu_session_feedback(&link,received_us+20000u);
    CHECK(feedback.state==GL30_MOTOR_OFFLINE && feedback.fault_bits==0);
    feedback=gl30_menu_session_feedback(&link,received_us+20001u);
    CHECK(feedback.state==GL30_MOTOR_OFFLINE && feedback.fault_bits==0);

    CHECK(link.has_fast && link.last_fast_us==received_us &&
          link.latest_fast.motorState==raw_fast.motorState &&
          link.latest_fast.faultBits==raw_fast.faultBits);
    CHECK(session.armed && memcmp(&session,&session_before,sizeof(session))==0);
}

static void publish_dial_echo(gl30_esp_link_t *link,const gl30_haptic_command_t *command,
                              int32_t position,float fraction,uint64_t now) {
    gl30_haptic_state_t state={.profileId=command->profileId,
        .commandNonce=command->commandNonce,.modeFlags=command->modeFlags,
        .logicalPosition=position,.subPosition=fraction,.detentWidthRad=command->detentWidthRad,
        .motorState=command->modeFlags?GL30_STARTUP_ACTIVE:GL30_STARTUP_READY,
        .status=GL30_HAPTIC_STATE_ENCODER_VALID,.leaseGeneration=command->leaseGeneration};
    if(command->modeFlags&GL30_HAPTIC_DETENT) state.status|=GL30_HAPTIC_STATE_DETENT_READY;
    publish_haptic_state(link,&state,now);
}

static void publish_dial_request(gl30_menu_session *session,const gl30_model *ui,uint64_t now) {
    gl30_dial_request request=gl30_model_dial_request(ui);
    gl30_menu_session_desire_dial(session,&request,now);
}

static gl30_menu_sample step_dial(gl30_menu_session *session,const gl30_esp_link_t *link,uint64_t now) {
    gl30_menu_sample sample;
    CHECK(gl30_menu_session_step(session,link,now,&sample));
    return sample;
}

static void arm_dial(gl30_menu_session *session,gl30_esp_link_t *link,const gl30_model *ui,
                     float angle,uint64_t now) {
    gl30_menu_session_init(session,91u);
    gl30_esp_link_init(link);
    session->command.leaseGeneration=UINT64_C(0x100000001);
    publish_fast(link,GL30_STARTUP_READY,0,1,angle,now);
    publish_dial_echo(link,&session->command,0,angle,now);
    publish_dial_request(session,ui,now);
    gl30_menu_session_arm(session,true);
}

static void echo_dial_zero(gl30_menu_session *session,gl30_esp_link_t *link,float angle,uint64_t now) {
    CHECK(!step_dial(session,link,now-1u).valid);
    CHECK(gl30_menu_session_command_is_zero(&session->command));
    gl30_menu_session_frame_sent(session,now-1u);
    publish_fast(link,GL30_STARTUP_READY,0,1,angle,now);
    publish_dial_echo(link,&session->command,0,angle,now);
    CHECK(!step_dial(session,link,now).valid);
}

static void dial_requires_current_echo_on_arm_and_mode_switch(void) {
    gl30_menu_session session; gl30_esp_link_t link; gl30_model ui;
    const uint64_t start=1000000u;
    gl30_model_init(&ui,1000u,0);
    gl30_model_open(&ui,GL30_VOLUME);
    arm_dial(&session,&link,&ui,0.25f,start);
    CHECK(!step_dial(&session,&link,start).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    const gl30_haptic_command_t first_zero=session.command;
    publish_dial_echo(&link,&session.command,0,0.25f,start+1u);
    CHECK(!step_dial(&session,&link,start+1u).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    gl30_menu_session_frame_sent(&session,start+2u);
    publish_fast(&link,GL30_STARTUP_READY,0,1,0.25f,start+2u);
    CHECK(!step_dial(&session,&link,start+2u).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    echo_dial_zero(&session,&link,0.25f,start+3u);
    CHECK(session.command.profileId==GL30_VOLUME_PROFILE_ID);

    publish_dial_echo(&link,&session.command,0,0.0f,start+4u);
    gl30_menu_session_frame_sent(&session,start+5u);
    CHECK(!step_dial(&session,&link,start+5u).valid);
    fast(&link,0.25f+session.command.detentWidthRad,start+6u);
    publish_dial_echo(&link,&session.command,1,0.0f,start+6u);
    gl30_menu_sample old_sample=step_dial(&session,&link,start+6u);
    CHECK(old_sample.valid && old_sample.mode==GL30_DIAL_VOLUME && old_sample.position==43);

    gl30_model_back(&ui);
    publish_dial_request(&session,&ui,start+7u);
    CHECK(!step_dial(&session,&link,start+7u).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    const uint32_t switch_nonce=session.command.commandNonce;
    gl30_menu_session_frame_sent(&session,start+7u);
    gl30_model_open(&ui,GL30_TIMER);
    publish_dial_request(&session,&ui,start+8u);
    publish_fast(&link,GL30_STARTUP_READY,0,1,0.25f,start+8u);
    publish_dial_echo(&link,&first_zero,0,0.25f,start+8u);
    CHECK(!step_dial(&session,&link,start+8u).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    CHECK(session.command.commandNonce==switch_nonce);
    CHECK(!gl30_model_motor_dial(&ui,&old_sample) && ui.remaining_ms==0u);

    echo_dial_zero(&session,&link,0.75f,start+9u);
    CHECK(session.command.profileId==GL30_TIMER_EDIT_PROFILE_ID);
    gl30_menu_session_frame_sent(&session,start+9u);
    fast(&link,0.75f+session.command.detentWidthRad,start+10u);
    publish_dial_echo(&link,&session.command,1,0.0f,start+10u);
    gl30_menu_sample sample=step_dial(&session,&link,start+10u);
    CHECK(sample.valid && sample.mode==GL30_DIAL_TIMER_EDIT);
    CHECK(gl30_model_motor_dial(&ui,&sample) && ui.remaining_ms==60000u);
    gl30_model_open(&ui,GL30_VOLUME);
    CHECK(!gl30_model_motor_dial(&ui,&old_sample) && ui.volume==42);
}

static void dial_volume_holds_endpoints_through_detent_settling(void) {
    gl30_menu_session session; gl30_esp_link_t link; gl30_model ui;
    uint64_t now=1000000u;
    const float origin=7.25f;
    gl30_model_init(&ui,1000u,0);
    gl30_model_open(&ui,GL30_VOLUME);
    ui.volume_step_percent=5; /* A 42% origin does not sit on a 5% grid from either wall. */
    arm_dial(&session,&link,&ui,origin,now);
    echo_dial_zero(&session,&link,origin,now+1000u);
    CHECK(session.command.profileId==GL30_VOLUME_PROFILE_ID);
    CHECK(session.command.modeFlags==(GL30_HAPTIC_DETENT|GL30_HAPTIC_ENDSTOP));
    CHECK(fabsf(session.command.endstopMaxRad-session.command.endstopMinRad-6.2831853f)<0.00001f);
    const uint32_t nonce=session.command.commandNonce;
    const struct { int32_t detent; float fraction; int value,wall; } samples[]={
        {0,0.0f,42,0}, {-8,-0.5f,0,-1}, {-8,0.0f,0,0}, {-7,0.0f,7,0},
        {11,0.7f,100,1}, {11,0.0f,100,0}, {10,0.0f,92,0}
    };
    now+=1000u;
    for(unsigned i=0;i<sizeof(samples)/sizeof(samples[0]);i++) {
        gl30_menu_session_frame_sent(&session,now);
        now+=1000u;
        gl30_model_tick(&ui,(uint32_t)(now/1000u));
        publish_dial_request(&session,&ui,now);
        float angle=origin+(samples[i].detent+samples[i].fraction)*session.command.detentWidthRad;
        fast(&link,angle,now);
        publish_dial_echo(&link,&session.command,samples[i].detent,samples[i].fraction,now);
        gl30_menu_sample sample=step_dial(&session,&link,now);
        CHECK(sample.valid && sample.session==nonce);
        gl30_model_motor_dial(&ui,&sample);
        CHECK(ui.volume==samples[i].value && ui.endstop==samples[i].wall);
    }
}

static void dial_timer_follows_clock_yields_to_hand_and_returns_to_zero(void) {
    gl30_menu_session session; gl30_esp_link_t link; gl30_model ui;
    const uint64_t start=1000000u;
    const float origin=2.0f;
    gl30_model_init(&ui,1000u,0);
    gl30_model_open(&ui,GL30_TIMER);
    gl30_model_rotate(&ui,2);
    gl30_model_primary(&ui);
    arm_dial(&session,&link,&ui,origin,start);
    echo_dial_zero(&session,&link,origin,start+1000u);
    CHECK(session.command.profileId==GL30_TIMER_FOLLOW_PROFILE_ID);
    CHECK(session.command.modeFlags==(GL30_HAPTIC_POSITION|GL30_HAPTIC_ENDSTOP));
    gl30_menu_session_frame_sent(&session,start+1000u);

    uint64_t now=start+250000u;
    gl30_model_tick(&ui,1250u);
    publish_dial_request(&session,&ui,now);
    gl30_motor_state_fast_t motion={.angleRad=origin-0.0001f,.velocityRadPerSec=-0.002f,
        .encoderStatus=1u,.motorState=GL30_STARTUP_ACTIVE,.torqueCmdNm=-0.001f};
    publish_fast_state(&link,&motion,now);
    publish_dial_echo(&link,&session.command,0,motion.angleRad,now);
    gl30_menu_sample sample=step_dial(&session,&link,now);
    CHECK(!sample.valid && !gl30_model_motor_dial(&ui,&sample));
    CHECK(ui.remaining_ms==119750u);
    const float expected_target=origin-249.0f*6.2831853f/3600000.0f;
    CHECK(fabsf(session.command.targetPositionRad-expected_target)<0.00001f);
    gl30_menu_session_frame_sent(&session,now);

    /* Travel clears the distance threshold before the minimum takeover duration. */
    motion.velocityRadPerSec=1.8f;
    for(unsigned i=0;i<=8u;i++) {
        now+=10000u;
        motion.angleRad=origin+0.05f+0.018f*i;
        publish_fast_state(&link,&motion,now);
        publish_dial_echo(&link,&session.command,0,motion.angleRad,now);
        CHECK(!step_dial(&session,&link,now).valid);
        if(i<8u) {
            CHECK(session.command.profileId==GL30_TIMER_FOLLOW_PROFILE_ID);
            gl30_menu_session_frame_sent(&session,now);
        }
    }
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    echo_dial_zero(&session,&link,motion.angleRad,now+1000u);
    CHECK(session.command.profileId==GL30_TIMER_EDIT_PROFILE_ID);
    gl30_menu_session_frame_sent(&session,now+1000u);

    now+=2000u;
    gl30_model_tick(&ui,(uint32_t)(now/1000u));
    publish_dial_request(&session,&ui,now);
    publish_fast_state(&link,&motion,now);
    publish_dial_echo(&link,&session.command,1,0.375f,now);
    const gl30_menu_sample manual=step_dial(&session,&link,now);
    CHECK(manual.valid && manual.mode==GL30_DIAL_TIMER_FOLLOW);
    CHECK(gl30_model_motor_dial(&ui,&manual));
    CHECK(ui.remaining_ms==180000u-(now-start)/1000u);

    now+=449000u;
    gl30_model_tick(&ui,(uint32_t)(now/1000u));
    publish_dial_request(&session,&ui,now);
    fast(&link,motion.angleRad,now);
    publish_dial_echo(&link,&session.command,1,0.375f,now);
    sample=step_dial(&session,&link,now);
    CHECK(sample.valid && !gl30_model_motor_dial(&ui,&sample));
    CHECK(ui.remaining_ms==180000u-(now-start)/1000u);
    now+=1000u;
    fast(&link,motion.angleRad,now);
    publish_dial_echo(&link,&session.command,1,0.375f,now);
    CHECK(!step_dial(&session,&link,now).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    echo_dial_zero(&session,&link,motion.angleRad,now+1000u);
    CHECK(session.command.profileId==GL30_TIMER_FOLLOW_PROFILE_ID);
    gl30_menu_session_frame_sent(&session,now+1000u);

    /* Even a shaft still lagging near zero cannot keep the clock running. */
    uint32_t last_ms=ui.now_ms+ui.remaining_ms-1u;
    now=(uint64_t)last_ms*1000u;
    gl30_model_tick(&ui,last_ms);
    publish_dial_request(&session,&ui,now);
    float physical_zero=session.command.endstopMinRad;
    float lagging_angle=physical_zero+0.01f;
    fast(&link,lagging_angle,now);
    publish_dial_echo(&link,&session.command,0,lagging_angle,now);
    CHECK(!step_dial(&session,&link,now).valid && ui.remaining_ms==1u);
    CHECK(fabsf(session.command.targetPositionRad-physical_zero)<0.00001f);
    now+=1000u;
    fast(&link,lagging_angle,now);
    publish_dial_echo(&link,&session.command,0,lagging_angle,now);
    CHECK(!step_dial(&session,&link,now).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
    gl30_model_tick(&ui,last_ms+1u);
    CHECK(!gl30_model_motor_dial(&ui,&manual) && ui.phase==GL30_DONE && ui.remaining_ms==0u);
    publish_dial_request(&session,&ui,now);
    echo_dial_zero(&session,&link,lagging_angle,now+1000u);
    CHECK(session.command.profileId==GL30_TIMER_EDIT_PROFILE_ID);
    CHECK(fabsf(session.command.endstopMinRad-lagging_angle)<0.00001f);
}

static void running_timer_can_reach_zero_at_a_wall_between_detents(void) {
    gl30_model ui;
    gl30_model_init(&ui,0u,0);
    gl30_model_open(&ui,GL30_TIMER);
    gl30_model_rotate(&ui,2);
    gl30_model_primary(&ui);
    gl30_model_tick(&ui,1000u);
    CHECK(ui.remaining_ms==119000u);
    gl30_dial_request dial=gl30_model_dial_request(&ui);
    const gl30_dial_sample wall={.epoch=dial.epoch,.session=17u,.position=-1,
        .valid=true,.mode=GL30_DIAL_TIMER_FOLLOW,.endstop=-1};
    CHECK(gl30_model_motor_dial(&ui,&wall));
    CHECK(ui.phase==GL30_DONE && ui.remaining_ms==0u);
}

static void dial_stop_retries_offline_and_fresh_frames_do_not_rearm(void) {
    gl30_menu_session session; gl30_esp_link_t link; gl30_model ui;
    uint64_t now=1000000u;
    gl30_model_init(&ui,1000u,0);
    gl30_model_open(&ui,GL30_VOLUME);
    arm_dial(&session,&link,&ui,0.25f,now);
    echo_dial_zero(&session,&link,0.25f,now+1000u);
    gl30_menu_session_frame_sent(&session,now+1000u);
    now+=2000u;
    fast(&link,0.25f,now);
    const gl30_haptic_command_t old_command=session.command;
    publish_dial_echo(&link,&old_command,0,0.0f,now);
    CHECK(step_dial(&session,&link,now).valid);

    now+=GL30_MOTOR_FAST_FRESH_US;
    gl30_menu_session_stop(&session);
    const uint32_t stop_nonce=session.command.commandNonce;
    CHECK(stop_nonce!=old_command.commandNonce);
    CHECK(!step_dial(&session,&link,now).valid && gl30_menu_session_command_is_zero(&session.command));
    CHECK(!step_dial(&session,&link,now+1u).valid && session.command.commandNonce==stop_nonce);
    gl30_menu_session_frame_sent(&session,now+1u);
    gl30_menu_sample sample;
    CHECK(!gl30_menu_session_step(&session,&link,now+2u,&sample));

    now+=1000u;
    fast(&link,0.25f,now);
    publish_dial_echo(&link,&old_command,0,0.0f,now);
    CHECK(!step_dial(&session,&link,now).valid && gl30_menu_session_command_is_zero(&session.command));
    CHECK(!session.armed);
    gl30_menu_session_arm(&session,true);
    echo_dial_zero(&session,&link,0.25f,now+1000u);
    gl30_menu_session_frame_sent(&session,now+1000u);
    now+=2000u;
    fast(&link,0.25f,now);
    publish_dial_echo(&link,&session.command,0,0.0f,now);
    CHECK(step_dial(&session,&link,now).valid);

    now+=GL30_MOTOR_FAST_FRESH_US;
    fast(&link,0.25f,now); /* Fresh FAST cannot substitute for an expired applied profile. */
    CHECK(!step_dial(&session,&link,now).valid && gl30_menu_session_command_is_zero(&session.command));
    CHECK(!session.armed);
}

static void start_adjust_detents(gl30_menu_session *session,gl30_esp_link_t *link,
                                 gl30_foc_state_t *motor,float angle,uint64_t now) {
    echo_dial_zero(session,link,angle,now);
    CHECK(session->command.profileId==GL30_MENU_PROFILE_ID);
    CHECK(session->command.modeFlags==GL30_HAPTIC_DETENT);
    CHECK(fabsf(session->command.detentWidthRad-0.26179939f)<0.000001f);
    gl30_foc_init(motor);
    gl30_foc_observer_tick_4k(motor,angle,true);
    CHECK(gl30_foc_apply_command(motor,&session->command));
    gl30_menu_session_frame_sent(session,now);
}

static gl30_dial_sample adjust_shaft_sample(gl30_menu_session *session,gl30_esp_link_t *link,
                                           gl30_foc_state_t *motor,int detent,uint64_t now) {
    float angle=session->command.targetPositionRad+detent*session->command.detentWidthRad;
    gl30_foc_observer_tick_4k(motor,angle,true);
    gl30_haptic_tick_2k(motor,true);
    fast(link,motor->theta_unwrapped_rad,now);
    publish_dial_echo(link,&session->command,motor->detent_position,motor->detent_fraction,now);
    gl30_dial_sample sample=step_dial(session,link,now);
    CHECK(sample.valid && sample.mode==GL30_DIAL_ADJUST && sample.position==detent);
    return sample;
}

static int adjusted_value(const gl30_model *ui) {
    if(ui->app==GL30_ALARM) return gl30_model_alarm_minute(ui);
    if(ui->app==GL30_FEEL) return ui->feel_profile;
    if(ui->app==GL30_LIGHTING || ui->settings_page==GL30_SETTINGS_LIGHT) return ui->light_effect;
    return ui->settings_item;
}

static void dial_adjust_applies_signed_physical_steps_once(void) {
    const struct { gl30_app app; bool light; int initial,forward,reverse; } cases[]={
        {GL30_SETTINGS,false,0,1,4},
        {GL30_ALARM,false,7*60,8*60,6*60},
        {GL30_FEEL,false,0,1,2},
        {GL30_LIGHTING,false,0,1,3},
        {GL30_SETTINGS,true,0,1,3}
    };
    for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
        gl30_model ui; gl30_menu_session session; gl30_esp_link_t link; gl30_foc_state_t motor;
        uint64_t now=1000000u;
        gl30_model_init(&ui,1000u,0);
        gl30_model_open(&ui,cases[i].app);
        if(cases[i].app==GL30_ALARM || cases[i].app==GL30_LIGHTING) gl30_model_primary(&ui);
        if(cases[i].light) {
            gl30_model_rotate(&ui,1);
            gl30_model_primary(&ui);
            gl30_model_primary(&ui);
        }
        CHECK(gl30_model_dial_request(&ui).mode==GL30_DIAL_ADJUST);
        arm_dial(&session,&link,&ui,0.25f,now);
        start_adjust_detents(&session,&link,&motor,0.25f,now+=1000u);

        /* The shaft already moved before the owner received its first detent. */
        gl30_dial_sample first=adjust_shaft_sample(&session,&link,&motor,2,now+=5000u);
        gl30_model_tick(&ui,(uint32_t)(now/1000u));
        CHECK(!gl30_model_motor_dial(&ui,&first) && adjusted_value(&ui)==cases[i].initial);
        gl30_dial_sample next=adjust_shaft_sample(&session,&link,&motor,3,now+=5000u);
        gl30_model_tick(&ui,(uint32_t)(now/1000u));
        CHECK(gl30_model_motor_dial(&ui,&next) && adjusted_value(&ui)==cases[i].forward);
        CHECK(!gl30_model_motor_dial(&ui,&first)); /* An earlier frame cannot undo the turn. */
        gl30_model_rotate(&ui,1);
        CHECK(adjusted_value(&ui)==cases[i].forward);

        if(cases[i].app==GL30_FEEL) {
            gl30_dial_request feel=gl30_model_dial_request(&ui);
            feel.feel=(uint8_t)ui.feel_profile;
            gl30_menu_session_desire_dial(&session,&feel,now);
            start_adjust_detents(&session,&link,&motor,motor.theta_unwrapped_rad,now+=1000u);
        }
        next=adjust_shaft_sample(&session,&link,&motor,3,now+=5000u);
        gl30_model_tick(&ui,(uint32_t)(now/1000u));
        CHECK(!gl30_model_motor_dial(&ui,&next) && adjusted_value(&ui)==cases[i].forward);
        next=adjust_shaft_sample(&session,&link,&motor,1,now+=5000u);
        gl30_model_tick(&ui,(uint32_t)(now/1000u));
        CHECK(gl30_model_motor_dial(&ui,&next) && adjusted_value(&ui)==cases[i].reverse);
    }
}

static void dial_adjust_rejects_queued_turn_after_subpage_change_or_expiry(void) {
    gl30_model ui; gl30_menu_session session; gl30_esp_link_t link; gl30_foc_state_t motor;
    uint64_t now=1000000u;
    gl30_model_init(&ui,1000u,0);
    gl30_model_open(&ui,GL30_SETTINGS);
    gl30_model_rotate(&ui,1);
    arm_dial(&session,&link,&ui,0.25f,now);
    start_adjust_detents(&session,&link,&motor,0.25f,now+=1000u);
    gl30_dial_sample old=adjust_shaft_sample(&session,&link,&motor,2,now+=5000u);
    gl30_model_tick(&ui,(uint32_t)(now/1000u));
    CHECK(!gl30_model_motor_dial(&ui,&old));

    gl30_model_primary(&ui);
    CHECK(ui.settings_page==GL30_SETTINGS_LIGHT);
    gl30_dial_request light=gl30_model_dial_request(&ui);
    CHECK(light.mode==GL30_DIAL_ADJUST && light.epoch!=old.epoch);
    CHECK(!gl30_model_motor_dial(&ui,&old));
    gl30_model_rotate(&ui,1);
    CHECK(ui.light_field==1);
    gl30_menu_session_desire_dial(&session,&light,now);
    start_adjust_detents(&session,&link,&motor,motor.theta_unwrapped_rad,now+=1000u);
    gl30_dial_sample sample=adjust_shaft_sample(&session,&link,&motor,2,now+=5000u);
    gl30_model_tick(&ui,(uint32_t)(now/1000u));
    CHECK(sample.session!=old.session && sample.epoch==light.epoch);
    CHECK(!gl30_model_motor_dial(&ui,&sample) && ui.light_field==1);

    sample=adjust_shaft_sample(&session,&link,&motor,3,now+=5000u);
    now+=GL30_MOTOR_FAST_FRESH_US-1000u;
    gl30_model_tick(&ui,(uint32_t)(now/1000u));
    CHECK(gl30_model_motor_dial(&ui,&sample) && ui.light_field==2);
    sample=adjust_shaft_sample(&session,&link,&motor,4,now+=1000u);
    now+=GL30_MOTOR_FAST_FRESH_US;
    gl30_model_tick(&ui,(uint32_t)(now/1000u));
    CHECK(!gl30_model_motor_dial(&ui,&sample) && ui.light_field==2);
    gl30_model_rotate(&ui,-1);
    CHECK(ui.light_field==1);

    fast(&link,motor.theta_unwrapped_rad,now);
    CHECK(!step_dial(&session,&link,now).valid);
    CHECK(gl30_menu_session_command_is_zero(&session.command));
}

int main(void) {
    motor_feedback_projection_contract();
    motor_feedback_latched_fault_freshness_contract();
    haptic_wire_validation();
    healthy_unarmed_zero_heartbeat();
    leased_startup_keeps_sending_zero_without_arming();
    startup_zero_requires_fresh_unfaulted_owned_feedback();
    zero_confirmation_requires_post_tx_fresh_matching_echo();
    zero_confirmation_rejects_future_samples_and_zero_arguments();
    zero_confirmation_rejects_nonfinite_mutated_parsed_link();
    zero_confirmation_rejects_unhealthy_wire_fields();
    zero_confirmation_requires_every_command_config_field_zero_and_is_read_only();
    dial_requires_current_echo_on_arm_and_mode_switch();
    dial_volume_holds_endpoints_through_detent_settling();
    dial_timer_follows_clock_yields_to_hand_and_returns_to_zero();
    running_timer_can_reach_zero_at_a_wall_between_detents();
    dial_stop_retries_offline_and_fresh_frames_do_not_rearm();
    dial_adjust_applies_signed_physical_steps_once();
    dial_adjust_rejects_queued_turn_after_subpage_change_or_expiry();
    gl30_esp_link_t link; gl30_menu_session session; gl30_menu_sample sample; gl30_model ui;
    gl30_esp_link_init(&link); gl30_menu_session_init(&session,UINT32_MAX-1);
    gl30_model_init(&ui,0,0); gl30_model_primary(&ui);
    gl30_menu_session_desire(&session,true,ui.menu_epoch,1000);
    CHECK(!gl30_menu_session_step(&session,&link,1000,&sample)); CHECK(!sample.valid);
    gl30_menu_session_arm(&session,true);
    CHECK(gl30_menu_session_step(&session,&link,2000,&sample));
    CHECK(!session.armed && session.command.userTorqueLimitNm==0);

    fast(&link,1.2f,3000); gl30_menu_session_arm(&session,true);
    CHECK(gl30_menu_session_step(&session,&link,3000,&sample));
    CHECK(!sample.valid && session.armed && session.command.commandNonce!=0);
    CHECK(session.command.modeFlags==GL30_HAPTIC_DETENT);
    CHECK(session.command.userTorqueLimitNm<=0.030f && session.command.targetPositionRad==1.2f);
    uint32_t nonce=session.command.commandNonce;

    /* Actual STM haptics produce q/f, encoded through the real protocol into
     * the ESP session and the same model used by the screen. */
    gl30_foc_state_t motor; gl30_foc_init(&motor);
    gl30_foc_observer_tick_4k(&motor,1.2f,true);
    CHECK(gl30_foc_apply_command(&motor,&session.command));
    gl30_haptic_tick_2k(&motor,true);
    CHECK(motor.detent_initialized && motor.detent_position==0);
    haptic(&link,&session,motor.detent_position,motor.detent_fraction,4000);
    CHECK(gl30_menu_session_step(&session,&link,4000,&sample) && sample.valid);
    CHECK(gl30_model_motor_menu(&ui,sample.epoch,sample.session,sample.position,sample.fraction,sample.valid));
    CHECK(ui.menu_index==0);
    CHECK(gl30_menu_session_step(&session,&link,5000,&sample)); CHECK(session.command.commandNonce==nonce);

    float prior=0;
    for(int i=0;i<=550;i++) {
        float phase=i/1000.0f;
        uint64_t now=6000+(uint64_t)i*500;
        gl30_foc_observer_tick_4k(&motor,1.2f+phase*GL30_MENU_WIDTH_RAD,true);
        gl30_haptic_tick_2k(&motor,true);
        fast(&link,motor.theta_unwrapped_rad,now);
        haptic(&link,&session,motor.detent_position,motor.detent_fraction,now+1);
        CHECK(gl30_menu_session_step(&session,&link,now+1,&sample) && sample.valid);
        gl30_model_motor_menu(&ui,sample.epoch,sample.session,sample.position,sample.fraction,true);
        CHECK(ui.menu_index==mod_menu(motor.detent_position));
        CHECK(fabsf(circular_delta(ui.menu_visual,prior))<0.002f);
        prior=ui.menu_visual;
    }
    /* Synthetic large q tests integer remainder without float precision loss. */
    int32_t positions[]={INT32_MAX,INT32_MIN,2000000001,-2000000001,-1,0,1,9,-9};
    for(unsigned i=0;i<sizeof(positions)/sizeof(*positions);i++) {
        gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,positions[i],0.54f,true);
        CHECK(ui.menu_index==mod_menu(positions[i]));
        CHECK(fabsf(ui.menu_visual-(mod_menu(positions[i])+0.54f))<0.00001f);
    }
    int selected=ui.menu_index;
    CHECK(!gl30_model_motor_menu(&ui,ui.menu_epoch+1,nonce,4,0,true));
    CHECK(!gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,4,NAN,true)); CHECK(ui.menu_index==selected);
    gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,0,0.549f,true); prior=ui.menu_visual;
    gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,1,-0.449f,true);
    CHECK(fabsf(circular_delta(ui.menu_visual,prior)-0.002f)<0.00001f && ui.menu_index==1);
    gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,1,-0.54f,true); CHECK(ui.menu_index==1);
    gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,0,0.449f,true); CHECK(ui.menu_index==0);
    CHECK(!gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,0,0,false));
    gl30_model_motor_menu(&ui,ui.menu_epoch,nonce,1,0,true); CHECK(ui.menu_index==1);
    gl30_model_rotate(&ui,5); CHECK(ui.menu_index==1); /* One angle owner. */

    /* Wrong mode/nonce is rejected before UI use, and latches the session off. */
    fast(&link,2,400000); haptic(&link,&session,0,0,400001);
    link.latest_haptic.commandNonce++;
    CHECK(gl30_menu_session_step(&session,&link,400001,&sample));
    CHECK(!session.armed && !sample.valid && session.command.userTorqueLimitNm==0);
    /* Busy transport may defer a zero: do not lose it or re-arm implicitly. */
    CHECK(gl30_menu_session_step(&session,&link,400002,&sample));
    gl30_menu_session_sent(&session);
    uint32_t stop_nonce=session.command.commandNonce;
    CHECK(gl30_menu_session_step(&session,&link,400002,&sample) && !session.armed &&
          session.command.modeFlags==0 && session.command.userTorqueLimitNm==0 &&
          session.command.commandNonce==stop_nonce);
    fast(&link,2,400003);
    CHECK(gl30_menu_session_step(&session,&link,400003,&sample) && !session.armed &&
          session.command.userTorqueLimitNm==0 && session.command.commandNonce==stop_nonce);

    gl30_menu_session_arm(&session,true); gl30_menu_session_step(&session,&link,400004,&sample);
    haptic(&link,&session,0,0,400005); gl30_menu_session_step(&session,&link,400005,&sample);
    CHECK(sample.valid);
    fast(&link,2,420005);
    CHECK(gl30_menu_session_step(&session,&link,420005,&sample));
    CHECK(!session.armed && !sample.valid && session.command.userTorqueLimitNm==0);

    /* A pending mode must not run forever without its applied-state reply. */
    gl30_menu_session_desire(&session,true,ui.menu_epoch,500000);
    fast(&link,2,500000); gl30_menu_session_arm(&session,true);
    gl30_menu_session_step(&session,&link,500000,&sample);
    fast(&link,2,600000); CHECK(gl30_menu_session_step(&session,&link,600000,&sample));
    CHECK(!session.armed && !sample.valid && session.command.userTorqueLimitNm==0);
    fast(&link,2,700000); gl30_menu_session_arm(&session,true);
    gl30_menu_session_step(&session,&link,700000,&sample);
    gl30_menu_session_desire(&session,false,ui.menu_epoch,700000);
    CHECK(gl30_menu_session_step(&session,&link,700001,&sample));
    CHECK(session.armed && session.command.modeFlags==0 && session.command.userTorqueLimitNm==0);

    /* GUI heartbeat uses its real publication time, never the 1 kHz sender's
     * time. Normal 250 ms drawing is allowed; a 500 ms stall latches off. */
    gl30_menu_session_desire(&session,true,ui.menu_epoch,800000);
    fast(&link,2,800000); gl30_menu_session_step(&session,&link,800000,&sample);
    haptic(&link,&session,0,0,800001); gl30_menu_session_step(&session,&link,800001,&sample);
    CHECK(sample.valid && session.armed);
    fast(&link,2,1050000); haptic(&link,&session,0,0,1050001);
    gl30_menu_session_step(&session,&link,1050001,&sample); CHECK(sample.valid && session.armed);
    fast(&link,2,1300000); haptic(&link,&session,0,0,1300001);
    CHECK(gl30_menu_session_step(&session,&link,1300001,&sample));
    CHECK(!session.armed && !sample.valid && session.command.userTorqueLimitNm==0);
    gl30_menu_session_desire(&session,true,ui.menu_epoch,1300002);
    CHECK(gl30_menu_session_step(&session,&link,1300002,&sample)); CHECK(!session.armed);
    uint32_t feedback_stop_nonce=session.command.commandNonce;
    gl30_menu_session_sent(&session);
    CHECK(gl30_menu_session_step(&session,&link,1300003,&sample) && !session.armed &&
          !sample.valid && session.command.userTorqueLimitNm==0 &&
          session.command.commandNonce==feedback_stop_nonce);
    /* Valid angle alone must not arm an encoder-check/alignment state. */
    link.latest_fast.motorState=2; gl30_menu_session_arm(&session,true);
    CHECK(gl30_menu_session_step(&session,&link,1300004,&sample)); CHECK(!session.armed);
    gl30_menu_session_sent(&session);
    CHECK(!gl30_menu_session_step(&session,&link,1300005,&sample) && !session.armed);

    gl30_foc_force_zero(&motor); CHECK(!motor.detent_initialized && motor.detent_fraction==0);
    printf("motor-menu: %u checks passed\n",checks);
    return 0;
}
