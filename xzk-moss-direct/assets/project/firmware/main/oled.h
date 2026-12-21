#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void oled_start(void);
typedef enum { FACE_IDLE, FACE_WAIT, FACE_LISTEN, FACE_ERROR, FACE_SETUP } Face;
void oled_face(Face value);
void oled_note_playback(void);
bool oled_has_frame(void);

#ifdef __cplusplus
}
#endif
