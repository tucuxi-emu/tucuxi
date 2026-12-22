/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/audio.h"

#include <string.h>

#include <coreinit/cache.h>
#include <sndcore2/core.h>
#include <sndcore2/voice.h>

#include "wii/audio_ring.h"
#include "wii/audio_stretch.h"

#define CHANNELS 2u
#define VOLUME_FULL 0x8000u /* 1.0 */
/* AX mixes a voice into up to six channels of the TV and four of the
 * GamePad; the first two are left and right. */
#define MIX_CHANNELS 6u

static struct
{
   wii_audio_ring ring;
   wii_dsp *dsp;
   wii_memory *guest;
   AXVoice *voices[CHANNELS];
   float host_rate;
   bool ready;
} s_audio;

static int16_t s_samples[CHANNELS][WII_AUDIO_RING_SIZE] __attribute__((aligned(64)));

static wii_audio_stretch s_stretch;

static void
flush(uint32_t first, uint32_t count)
{
   for (unsigned channel = 0; channel < CHANNELS; channel++) {
      DCStoreRange(&s_samples[channel][first], count * sizeof(int16_t));
   }
}

static void
send_to_ring(const int16_t *left, const int16_t *right, uint32_t rate)
{
   wii_audio_ring *ring = &s_audio.ring;
   const uint32_t first = ring->written % WII_AUDIO_RING_SIZE;
   const uint32_t to_end = WII_AUDIO_RING_SIZE - first;
   const uint32_t count =
      wii_audio_ring_write(ring, left, right, WII_AUDIO_STRETCH_BLOCK, rate);
   if (count > to_end) {
      flush(first, to_end);
      flush(0, count - to_end);
   } else if (count > 0) {
      flush(first, count);
   }
   wii_audio_ring_commit(ring, count);
}

/* Guest thread, wii_dsp_audio_fn. */
static void
play_block(void *ctx, uint32_t address, uint32_t bytes, uint32_t rate)
{
   (void) ctx;
   static uint8_t chunk[WII_AUDIO_STRETCH_INPUT * 4u];
   static int16_t left[WII_AUDIO_STRETCH_BLOCK];
   static int16_t right[WII_AUDIO_STRETCH_BLOCK];

   while (bytes > 0) {
      const uint32_t size = bytes < sizeof(chunk) ? bytes : (uint32_t) sizeof(chunk);
      if (!wii_mem_read_bytes(s_audio.guest, address, chunk, size)) {
         return;
      }
      wii_audio_stretch_follow(&s_stretch, &s_audio.ring, size / 4u);
      wii_audio_stretch_put(&s_stretch, chunk, size / 4u);
      while (wii_audio_stretch_get(&s_stretch, left, right)) {
         send_to_ring(left, right, rate);
      }
      address += size;
      bytes -= size;
   }
}

/* AX's callback, every 3 ms. Both voices change in the same callback, so
 * they stay together; the first one's position stands for both. */
static void
audio_frame(void)
{
   AXVoiceOffsets offsets;
   AXGetVoiceOffsets(s_audio.voices[0], &offsets);
   const wii_audio_ring_action action =
      wii_audio_ring_frame(&s_audio.ring, offsets.currentOffset);
   const float ratio = wii_audio_ring_speed(&s_audio.ring) / s_audio.host_rate;

   for (unsigned channel = 0; channel < CHANNELS; channel++) {
      AXVoice *voice = s_audio.voices[channel];
      AXVoiceBegin(voice);
      AXSetVoiceSrcRatio(voice, ratio);
      if (action == WII_AUDIO_RING_START) {
         AXSetVoiceCurrentOffset(voice, wii_audio_ring_position(&s_audio.ring));
         AXSetVoiceState(voice, AX_VOICE_STATE_PLAYING);
      } else if (action == WII_AUDIO_RING_STOP) {
         AXSetVoiceState(voice, AX_VOICE_STATE_STOPPED);
      }
      AXVoiceEnd(voice);
   }
}

static void
setup_voice(unsigned channel)
{
   AXVoice *voice = s_audio.voices[channel];
   AXVoiceVeData volume = { .volume = VOLUME_FULL };
   AXVoiceDeviceMixData mix[MIX_CHANNELS];
   memset(mix, 0, sizeof(mix));
   mix[channel].bus[0].volume = VOLUME_FULL;
   AXVoiceOffsets offsets = {
      .dataType = AX_VOICE_FORMAT_LPCM16,
      .loopingEnabled = AX_VOICE_LOOP_ENABLED,
      .loopOffset = 0,
      .endOffset = WII_AUDIO_RING_SIZE - 1u, /* the last sample */
      .currentOffset = 0,
      .data = s_samples[channel],
   };

   AXVoiceBegin(voice);
   AXSetVoiceType(voice, 0);
   AXSetVoiceVe(voice, &volume);
   AXSetVoiceDeviceMix(voice, AX_DEVICE_TYPE_TV, 0, mix);
   AXSetVoiceDeviceMix(voice, AX_DEVICE_TYPE_DRC, 0, mix);
   AXSetVoiceSrcType(voice, AX_VOICE_SRC_TYPE_LINEAR);
   AXSetVoiceSrcRatio(voice, 48000.0f / s_audio.host_rate);
   AXSetVoiceOffsets(voice, &offsets);
   AXSetVoiceState(voice, AX_VOICE_STATE_STOPPED);
   AXVoiceEnd(voice);
}

static void
free_voices(void)
{
   for (unsigned channel = 0; channel < CHANNELS; channel++) {
      if (s_audio.voices[channel]) {
         AXFreeVoice(s_audio.voices[channel]);
         s_audio.voices[channel] = NULL;
      }
   }
   AXQuit();
}

bool
vm_audio_init(wii_dsp *dsp, wii_memory *guest)
{
   AXInitParams params = {
      .renderer = AX_INIT_RENDERER_48KHZ,
      .pipeline = AX_INIT_PIPELINE_SINGLE,
   };

   if (s_audio.ready) {
      return false;
   }
   memset(&s_audio, 0, sizeof(s_audio));
   memset(s_samples, 0, sizeof(s_samples));
   DCStoreRange(s_samples, sizeof(s_samples));
   wii_audio_ring_init(&s_audio.ring, s_samples[0], s_samples[1]);
   wii_audio_stretch_init(&s_stretch);
   s_audio.dsp = dsp;
   s_audio.guest = guest;

   AXInitWithParams(&params);
   s_audio.host_rate = (float) AXGetInputSamplesPerSec();
   for (unsigned channel = 0; channel < CHANNELS; channel++) {
      s_audio.voices[channel] = AXAcquireVoice(31, NULL, NULL);
      if (!s_audio.voices[channel]) {
         free_voices();
         return false;
      }
      setup_voice(channel);
   }
   if (AXRegisterAppFrameCallback(audio_frame) != AX_RESULT_SUCCESS) {
      free_voices();
      return false;
   }
   wii_dsp_set_audio_sink(dsp, play_block, NULL);
   s_audio.ready = true;
   return true;
}

void
vm_audio_shutdown(void)
{
   if (!s_audio.ready) {
      return;
   }
   wii_dsp_set_audio_sink(s_audio.dsp, NULL, NULL);
   AXDeregisterAppFrameCallback(audio_frame);
   free_voices();
   s_audio.ready = false;
}

void
vm_audio_stats(uint32_t *starts, uint32_t *dropped, uint32_t *jumps)
{
   *jumps = s_stretch.jumps;
   *starts = s_audio.ring.starts;
   *dropped = s_audio.ring.dropped;
}
