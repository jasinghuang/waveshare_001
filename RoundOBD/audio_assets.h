#pragma once
#include <stdint.h>
static constexpr uint32_t AUDIO_SAMPLE_RATE = 48000;
struct AudioClip { const int16_t *samples; uint32_t count; };
static constexpr unsigned AUDIO_CLIP_COUNT = 14;
extern const AudioClip kAudioClips[AUDIO_CLIP_COUNT];
