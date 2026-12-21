#pragma once
#include <stdint.h>
#include <stdbool.h>
#define FRAME 160
// end_sample counts valid PCM samples in this chunk. Only the cursor is
// returned to playback tracking, because the DSP worker consumes the reference.
typedef struct { uint32_t epoch, chunk, end_sample; int16_t pcm[FRAME]; } Render;
typedef struct { uint32_t sequence; Render rendered; int16_t mic[FRAME]; bool stale; } Capture;
_Static_assert(sizeof(Render)==332, "frame layout");
bool audio_space(void);
void audio_stats(char *dst, unsigned len);
bool audio_start(void);
bool audio_ready(void);
void audio_stop(void);
bool audio_render(const Render *frame);
bool audio_capture(Capture *out);
void audio_speech(bool active);
// Q8 speaker gain. Base gain 182/256 puts 35% at approximately 25%.
// Ease down over 30 ms and back up over 120 ms without muting playback.
static inline int speaker_gain(int current, bool speech) {
    if (speech) return current>94 ? current-46 : 48;
    return current<170 ? current+12 : 182;
}
