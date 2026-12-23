#ifndef DRV_SOUND_H
#define DRV_SOUND_H

#include "../core/kernel.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SOUND_DRV_NONE    0
#define SOUND_DRV_AC97    1
#define SOUND_DRV_SB16    2
#define SOUND_DRV_SPEAKER 3
#define SOUND_DRV_ES1371  4
#define SOUND_DRV_HDA     5

#define SOUND_STARTUP  1
#define SOUND_NOTIFY   2
#define SOUND_ERROR    3
#define SOUND_CLICK    4
#define SOUND_LOGOUT   5
#define SOUND_WARNING  6

void drv_sound_init(void);
void drv_sound_tick(void);
int  sound_is_available(void);
int  sound_is_muted(void);
void sound_set_muted(int muted);
int  sound_get_volume(void);
void sound_set_volume(int vol);
const char* sound_driver_name(void);
void sound_play(int sound_id);
void sound_play_tone(int freq_hz, int duration_ms);
/* Play a pre-rendered 48 kHz 16-bit stereo buffer (frames = sample pairs) */
void sound_play_pcm(const short* buf, int frames);

/* Maximum frames for one PCM submission (1 second @ 48 kHz) */
#define SND_BUF_FRAMES_MAX 48000

#ifdef __cplusplus
}
#endif

#endif /* DRV_SOUND_H */
