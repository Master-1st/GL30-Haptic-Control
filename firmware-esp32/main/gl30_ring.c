#include "gl30_ring.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include <string.h>

/* Waveshare J1.6 -> 5 V level shifter -> DIN. The two B.J4 pins are power
 * only. Use the UI's logical order, pixel 0 at the top, clockwise. */
static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;
static uint64_t next_us;
static bool enabled, busy, sent;
static uint8_t last_frame[24][3];

bool gl30_ring_enable(bool on) {
    enabled=false;
    if(!on) return true;
    if(!channel) {
        const rmt_tx_channel_config_t tx={
            .gpio_num=GPIO_NUM_2,.clk_src=RMT_CLK_SRC_DEFAULT,
            .resolution_hz=20000000,.mem_block_symbols=96,.trans_queue_depth=1
        };
        /* Worldsemi WS2812B-2020-V6, 50 ns ticks, 1.25 us per bit. */
        const rmt_bytes_encoder_config_t bits={
            .bit0={.level0=1,.duration0=6,.level1=0,.duration1=19},
            .bit1={.level0=1,.duration0=13,.level1=0,.duration1=12},
            .flags.msb_first=1
        };
        if(rmt_new_tx_channel(&tx,&channel)!=ESP_OK) return false;
        if(rmt_new_bytes_encoder(&bits,&encoder)!=ESP_OK || rmt_enable(channel)!=ESP_OK) {
            if(encoder) rmt_del_encoder(encoder);
            rmt_del_channel(channel);
            encoder=NULL; channel=NULL;
            return false;
        }
    }
    enabled=true;
    return true;
}

bool gl30_ring_enabled(void) { return enabled; }

/* Single UI owner. The RMT driver references the payload until completion.
 * No waits or ISR callbacks in the UI path, including during flash service. */
void gl30_ring_service(const gl30_model *model,uint64_t now,bool display_ok) {
    if(!channel) return;
    if(busy) {
        esp_err_t result=rmt_tx_wait_all_done(channel,0);
        if(result==ESP_ERR_TIMEOUT) return;
        if(result!=ESP_OK) { enabled=false; return; }
        busy=false;
        next_us=now+350u; /* reset interval after actual completion */
        return;
    }
    if(now<next_us) return;
    next_us=now+16667u;
    uint8_t rgb[24][3]={0},grb[24][3];
    if(enabled && display_ok) gl30_model_leds(model,rgb);
    for(unsigned i=0;i<24u;++i) {
        /* Limited first-board brightness. This does not replace a fuse. */
        grb[i][0]=(uint8_t)((rgb[i][1]*48u+127u)/255u);
        grb[i][1]=(uint8_t)((rgb[i][0]*48u+127u)/255u);
        grb[i][2]=(uint8_t)((rgb[i][2]*48u+127u)/255u);
    }
    if(sent && memcmp(grb,last_frame,sizeof(grb))==0) return;
    memcpy(last_frame,grb,sizeof(grb));
    const rmt_transmit_config_t config={.flags.queue_nonblocking=1};
    sent=rmt_transmit(channel,encoder,last_frame,sizeof(last_frame),&config)==ESP_OK;
    busy=sent;
    if(!sent) enabled=false;
}
