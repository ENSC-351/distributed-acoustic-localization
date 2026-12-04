/**
 * @file capture.h
 * @brief Capture core: converts every mic once per frame and fills the shared-memory ring
 * @details On every frame tick, converts each microphone's ADC channel once and
 *          stores the samples in the shared-memory ring (r5cap_shared.h),
 *          publishing each block when it is full.
 *
 *          Portable: uses only r5_hal.h for hardware, so the same code runs on
 *          the R5 and in unit tests on a PC.
 *
 *          Who calls what:
 *            - CAPTURE_init()      once, before the frame loop starts
 *            - CAPTURE_markLate()  when a frame starts late, just before its tick
 *            - CAPTURE_tick()      once per frame, from the frame loop
 *                                  (capture_main.c); must finish before the next frame
 *            - CAPTURE_stop()      to stop; later ticks do nothing
 */
#ifndef CAPTURE_H
#define CAPTURE_H

#include "r5cap_shared.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Capture settings, fixed for one run */
struct CaptureConfig {
    uint32_t numChannels;                    // 1 to R5CAP_MAX_CHANNELS
    uint8_t channels[R5CAP_MAX_CHANNELS];    // ADC channel of each mic, in frame order
    uint32_t blockFrames;                    // frames per block
    uint32_t ringBlocks;                     // slots in the ring; a power of two, at least 2
    uint32_t framePeriodTicks;               // time between ticks, in R5HAL_tickHz() ticks
    uint32_t firstBlockNumber;               // normally 0; tests set it near the 32-bit wrap
};

/**
 * @brief Lays out the shared region, writes its header, and measures the time
 *        between channel conversions (from throwaway frames)
 * @param region Shared memory for the header and ring: at least
 *        r5cap_regionSize(numChannels, blockFrames, ringBlocks) bytes, 8-byte aligned
 * @param regionSize Size of region in bytes
 * @param config Capture settings (copied)
 * @return true on success; false on a bad config, a region too small, or a
 *         failed ADC transfer (the header state then shows the error)
 */
bool CAPTURE_init(void *region, size_t regionSize, const struct CaptureConfig *config);

/**
 * @brief Converts one frame (every channel once) and stores it in the ring
 * @warning Call once per frame period, after a successful CAPTURE_init(). It
 *          must return before the next frame is due.
 */
void CAPTURE_tick(void);

/**
 * @brief Records that the next frame started too late against its schedule
 * @details Counts it in lateTicks and flags the block that frame is in. Needed
 *          because CAPTURE_tick() only compares a tick with the previous one, so
 *          a loop that is steadily slightly too slow (overload) would otherwise
 *          drop frames without anyone noticing.
 * @param missedFrames Whole frame slots skipped (0 = started late but missed none)
 * @note Call just before that frame's CAPTURE_tick()
 */
void CAPTURE_markLate(uint32_t missedFrames);

/**
 * @brief Marks the capture stopped; ticks after this do nothing
 */
void CAPTURE_stop(void);

#endif
