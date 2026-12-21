#include "audio.h"
#include "history.h"
#include "echo.h"
#include <stdlib.h>
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define DESCRIPTORS 3
typedef struct { uint32_t seq; int16_t pcm[FRAME]; } MicBlock;
typedef struct { uint32_t seq; Render audio; } PlayedBlock;
typedef struct { void *dma; uint32_t epoch, chunk, end; } Slot;
static Slot slots[DESCRIPTORS];
static QueueHandle_t mic_queue, played_queue, pending;
static CaptureHistory *upstream;
static portMUX_TYPE history_lock=portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t dsp;
static Echo filter;
static volatile unsigned processed, played_frames, stops, peak, max_us, gaps, skipped;
static i2s_chan_handle_t tx, rx;
static uint32_t rx_seq;
static volatile uint32_t tx_seq;
static volatile uint32_t epoch;
static volatile unsigned fault;
static volatile unsigned speech_starts, overlaps;
static volatile unsigned suppressed_frames;
static volatile bool playing;
static volatile uint32_t duck_until;
static int gain;

void audio_speech(bool active) {
    if (!active) { duck_until=0; return; }
    speech_starts++;
    if (playing) {
        overlaps++;
        duck_until=tx_seq+200; // bound any missing speech.stopped to 2 s
    }
}

static bool received(i2s_chan_handle_t handle, i2s_event_data_t *event, void *ctx) {
    if (event->size != FRAME * 8) { fault = true; return false; }
    const int32_t *stereo = event->dma_buf;
    MicBlock block = {.seq = rx_seq++};
    for (int i=0; i<FRAME; ++i) block.pcm[i] = stereo[2*i] >> 16;
    BaseType_t wake = pdFALSE;
    if (!xQueueSendFromISR(mic_queue, &block, &wake)) fault = 2;
    return wake;
}

static bool sent(i2s_chan_handle_t handle, i2s_event_data_t *event, void *ctx) {
    if (event->size != FRAME * 8) { fault = true; return false; }
    int32_t *stereo = event->dma_buf;
    Slot *slot = NULL;
    for (int i=0; i<DESCRIPTORS; ++i) {
        if (!slots[i].dma || slots[i].dma == stereo) { slot = &slots[i]; break; }
    }
    if (!slot) { fault = true; return false; }
    slot->dma = stereo;
    PlayedBlock done = {.seq = tx_seq++, .audio = {
        .epoch = slot->epoch, .chunk = slot->chunk, .end_sample = slot->end}};
    for (int i=0; i<FRAME; ++i) done.audio.pcm[i] = stereo[2*i] >> 16;
    BaseType_t wake = pdFALSE;
    if (!xQueueSendFromISR(played_queue, &done, &wake)) fault = 3;
    Render next;
    if (!xQueueReceiveFromISR(pending, &next, &wake) || next.epoch != epoch) {
        memset(&next, 0, sizeof(next));
        next.epoch = epoch;
    }
    slot->epoch = next.epoch;
    slot->chunk = next.chunk;
    slot->end = next.end_sample;
    playing=done.audio.chunk!=0;
    gain=speaker_gain(gain,tx_seq<duck_until);
    for (int i=0; i<FRAME; ++i) {
        // Capture the same, reduced speaker signal as AEC reference next cycle.
        stereo[2*i] = stereo[2*i+1] = (int32_t)next.pcm[i] * gain * 256;
    }
    return wake;
}

// This worker has no TLS calls. Preserve the played cursor even when the
// network task is blocked. Never shift only one side of the AEC input pair.
static void process(void *unused) {
    MicBlock mic;
    PlayedBlock done;
    int16_t clean[FRAME];
    bool was_playing=false;
    for (;;) {
        if (!xQueueReceive(mic_queue,&mic,portMAX_DELAY) ||
            !xQueueReceive(played_queue,&done,portMAX_DELAY)) continue;
        if (fault) continue;
        if (mic.seq!=done.seq) { fault=4; continue; }
        uint32_t start=(uint32_t)esp_timer_get_time();
        echo_clean(&filter,mic.pcm,done.audio.pcm,clean);
        suppressed_frames=filter.suppressed;
        unsigned us=(uint32_t)esp_timer_get_time()-start;
        if (us>max_us) max_us=us;
        if (done.audio.chunk) played_frames++;
        else if (was_playing) gaps++;
        was_playing=done.audio.chunk!=0;
        processed++;
        portENTER_CRITICAL(&history_lock);
        if (!history_push(upstream,&done.audio,clean)) fault=5;
        unsigned n=history_size(upstream);
        portEXIT_CRITICAL(&history_lock);
        if (n>peak) peak=n;
    }
}

void audio_stats(char *dst, unsigned len) {
    snprintf(dst,len,"AUDIO 018 %u %u %u %u %u %u %u %u %u %u %u\n",
             processed,played_frames,stops,peak,max_us,gaps,fault,skipped,speech_starts,overlaps,suppressed_frames);
}

bool audio_start(void) {
    processed=played_frames=stops=peak=max_us=gaps=skipped=suppressed_frames=0;
    gain=182; playing=false; duck_until=speech_starts=overlaps=0;
    memset(&filter,0,sizeof filter);
    mic_queue = xQueueCreate(8, sizeof(MicBlock));
    played_queue = xQueueCreate(8, sizeof(PlayedBlock));
    upstream = calloc(1,sizeof(*upstream));
    pending = xQueueCreate(20, sizeof(Render));
    if (!mic_queue || !played_queue || !pending || !upstream) goto failed;
    xQueueReset(mic_queue); xQueueReset(played_queue); xQueueReset(pending);
    memset(slots, 0, sizeof(slots));
    fault = false; epoch = 1; rx_seq = tx_seq = 0;
    if (xTaskCreate(process,"mic_aec",4096,NULL,9,&dsp)!=pdPASS) goto failed;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = DESCRIPTORS; chan.dma_frame_num = FRAME;
    if (i2s_new_channel(&chan, &tx, &rx)!=ESP_OK) goto failed;
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk=I2S_GPIO_UNUSED, .bclk=GPIO_NUM_7, .ws=GPIO_NUM_10,
                     .dout=GPIO_NUM_21, .din=GPIO_NUM_20},
    };
    if (i2s_channel_init_std_mode(tx,&cfg)!=ESP_OK ||
        i2s_channel_init_std_mode(rx,&cfg)!=ESP_OK) goto failed;
    i2s_event_callbacks_t tx_cb={.on_sent=sent}, rx_cb={.on_recv=received};
    if (i2s_channel_register_event_callback(tx,&tx_cb,NULL)!=ESP_OK ||
        i2s_channel_register_event_callback(rx,&rx_cb,NULL)!=ESP_OK ||
        i2s_channel_enable(rx)!=ESP_OK || i2s_channel_enable(tx)!=ESP_OK) goto failed;
    return true;
failed:
    audio_stop();
    return false;
}

bool audio_ready(void) {
    portENTER_CRITICAL(&history_lock);
    bool available=fault || history_size(upstream);
    portEXIT_CRITICAL(&history_lock);
    return available;
}
bool audio_space(void) { return uxQueueSpacesAvailable(pending)>0; }

bool audio_render(const Render *frame) {
    if (!frame->chunk) {
        if (frame->epoch <= epoch) return false;
        stops++;
        duck_until=0;
        xQueueReset(pending);
        epoch = frame->epoch;
        return true;
    }
    return frame->epoch == epoch && xQueueSend(pending, frame, 0) == pdTRUE;
}

bool audio_capture(Capture *out) {
    portENTER_CRITICAL(&history_lock);
    bool ok=!fault && history_pop(upstream,out);
    portEXIT_CRITICAL(&history_lock);
    if (ok && out->stale) skipped++;
    return ok;
}

void audio_stop(void) {
    if (tx) i2s_channel_disable(tx);
    if (rx) i2s_channel_disable(rx);
    if (dsp) { vTaskDelete(dsp); dsp=NULL; }
    if (upstream) { memset(upstream,0,sizeof(*upstream)); free(upstream); upstream=NULL; }
    memset(&filter,0,sizeof filter);
    if (tx) i2s_del_channel(tx);
    if (rx) i2s_del_channel(rx);
    tx = rx = NULL;
    if (mic_queue) vQueueDelete(mic_queue);
    if (played_queue) vQueueDelete(played_queue);
    if (pending) vQueueDelete(pending);
    mic_queue = played_queue = pending = NULL;
}
