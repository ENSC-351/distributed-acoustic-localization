/**
 * @file audio_capture_r5.h
 * @brief R5 backend of AudioCapture (internal to the audio library)
 * @details Reads the ring the MCU R5F firmware publishes in shared memory
 *          (r5capture/include/r5cap_shared.h). audio_capture.c forwards every
 *          public call here while this backend is active; functions without
 *          their own description mean the same as the AudioCapture_ function
 *          of the same name in audio/audio_capture.h.
 */
#ifndef AUDIO_CAPTURE_R5_H
#define AUDIO_CAPTURE_R5_H

#include "audio/audio_capture.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Checks whether the R5 firmware is sampling (used by the AUTO backend choice)
 * @return true if the ring can be mapped, is valid and is RUNNING
 * @note Quiet on failure (for example when not root)
 */
bool AudioCaptureR5_isSampling(void);

/**
 * @brief Maps the ring (and, if possible, the R5's timer) through /dev/mem and starts reading
 * @return true on success; false if not root or no capture is running
 */
bool AudioCaptureR5_init(void);

/**
 * @brief For tests: uses the given memory as the ring instead of /dev/mem
 * @param region Ring region (r5cap_shared.h layout)
 * @param regionSize Its size in bytes
 * @param timerCounter Where to read the timer's 32-bit counter (NULL: no timer,
 *        use block arrival times)
 * @return true on success, false if the ring isn't valid and RUNNING
 */
bool AudioCaptureR5_initWithRegion(void *region, size_t regionSize, const volatile uint32_t *timerCounter);

void AudioCaptureR5_cleanup(void);

double AudioCaptureR5_getFramePeriodNs(void);
double AudioCaptureR5_getChannelOffsetNs(int mic);
int AudioCaptureR5_getNumChannels(void);
int AudioCaptureR5_getBlockFrames(void);
uint32_t AudioCaptureR5_getSpiSpeedHz(void);
void AudioCaptureR5_getStats(AudioCapture_Stats *stats);

AudioCapture_Reader *AudioCaptureR5_openReader(void);
void AudioCaptureR5_closeReader(AudioCapture_Reader *reader);
AudioCapture_Result AudioCaptureR5_readBlock(AudioCapture_Reader *reader, uint16_t *samples,
                                             AudioCapture_BlockInfo *info, int timeoutMs);

/**
 * @brief Tells how block times are found
 * @return true if from reading the R5's timer directly (precise to ~1 us);
 *         false if from block arrival times (precise to ~1 ms)
 */
bool AudioCaptureR5_hasTimerClock(void);

#endif
