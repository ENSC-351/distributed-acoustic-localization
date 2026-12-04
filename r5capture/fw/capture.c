/*
 * Capture core (see capture.h). The ring layout and the publishing protocol
 * (a seqlock per slot) are described in r5cap_shared.h.
 *
 * Everything that runs on every frame is marked R5CAP_FAST_CODE / R5CAP_FAST_DATA,
 * which puts it in the R5's TCM (r5cap_fastmem.h): DRAM accesses were too slow
 * and too variable for 20,000 frames/s.
 */
#include "capture.h"
#include "mcp3208.h"
#include "r5_hal.h"
#include "r5cap_fastmem.h"
#include <string.h>

// A tick is late if more than 1.5 frame periods passed since the previous one
#define LATE_RATIO_NUM 3
#define LATE_RATIO_DEN 2
#define MIN_RING_BLOCKS 2
#define REGION_ALIGNMENT 8

// Measuring the time between conversions: warm up first, then keep the fastest batch
// (the one no interrupt stretched)
#define OFFSET_WARMUP_FRAMES 16
#define OFFSET_BATCHES 8
#define OFFSET_BATCH_FRAMES 16

static R5CAP_FAST_DATA void *region = NULL;               // shared memory: header, then the ring
static R5CAP_FAST_DATA struct r5cap_header *header = NULL;  // start of region
static R5CAP_FAST_DATA struct CaptureConfig config;
static R5CAP_FAST_DATA bool isRunning = false;

static R5CAP_FAST_DATA uint32_t blockNumber = 0;     // block being filled
static R5CAP_FAST_DATA uint32_t frameInBlock = 0;    // next frame to fill in that block
static R5CAP_FAST_DATA uint64_t blockFirstTick = 0;  // when that block's frame 0 started
static R5CAP_FAST_DATA uint32_t blockFlags = 0;      // R5CAP_BLOCK_* for that block
static R5CAP_FAST_DATA uint16_t *blockSamples = NULL;  // samples of that block's slot (found once per block,
                                       // not per frame: the header is in uncached shared memory)
static R5CAP_FAST_DATA uint32_t pendingFlags = 0;      // R5CAP_BLOCK_* for the block the next tick belongs to
static R5CAP_FAST_DATA bool hasPreviousTick = false;      // false until the first tick of a run
static R5CAP_FAST_DATA uint64_t previousTickStart = 0;    // for checkTickTiming()

/**
 * @brief Checks that x is a power of two (so a slot is blockNumber & (ringBlocks - 1))
 */
static bool isPowerOfTwo(uint32_t x)
{
    return x != 0 && (x & (x - 1)) == 0;
}

/**
 * @brief Checks a config against the limits in capture.h
 * @return true if every field is in range
 */
static bool isValidConfig(const struct CaptureConfig *c)
{
    if (c->numChannels < 1 || c->numChannels > R5CAP_MAX_CHANNELS) {
        return false;
    }
    for (uint32_t i = 0; i < c->numChannels; i++) {
        if (c->channels[i] >= MCP3208_NUM_CHANNELS) {
            return false;
        }
    }
    return c->blockFrames >= 1 && c->ringBlocks >= MIN_RING_BLOCKS &&
           isPowerOfTwo(c->ringBlocks) && c->framePeriodTicks > 0;
}

/**
 * @brief One MCP3208 conversion through the HAL
 * @param channel ADC channel to convert
 * @param value Set to the reading on success
 * @return true on success, false if the transfer failed
 */
R5CAP_FAST_CODE static bool convertChannel(uint8_t channel, uint16_t *value)
{
    uint8_t tx[MCP3208_TRANSFER_BYTES];
    uint8_t rx[MCP3208_TRANSFER_BYTES];
    if (!MCP3208_encodeCommand(channel, tx) ||
        !R5HAL_spiTransfer(tx, rx, MCP3208_TRANSFER_BYTES)) {
        return false;
    }
    *value = MCP3208_decodeResult(rx);
    return true;
}

/**
 * @brief Converts the first count configured channels once into frame
 * @param frame Filled with one reading per channel (0 where a transfer failed)
 * @param count Number of channels to convert
 * @return Number of failed transfers
 * @note Not inlined, so that timeFrames() times exactly the code CAPTURE_tick() runs
 */
R5CAP_FAST_CODE __attribute__((noinline)) static uint32_t convertChannels(uint16_t *frame, uint32_t count)
{
    uint32_t failed = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (!convertChannel(config.channels[i], &frame[i])) {
            frame[i] = 0;
            failed++;
        }
    }
    return failed;
}

/**
 * @brief Times OFFSET_BATCHES batches of OFFSET_BATCH_FRAMES frames and keeps the fastest
 * @param count Channels per frame
 * @param fastest Set to the fastest batch's time, in ticks
 * @return true on success, false if a transfer failed
 * @note Uses slot 0 as scratch space: no reader trusts it yet
 */
R5CAP_FAST_CODE static bool timeFrames(uint32_t count, uint64_t *fastest)
{
    uint16_t *scratch = r5cap_slotSamples(region, 0);
    for (uint32_t f = 0; f < OFFSET_WARMUP_FRAMES; f++) {
        if (convertChannels(scratch, count) != 0) {
            return false;
        }
    }
    *fastest = UINT64_MAX;
    for (uint32_t batch = 0; batch < OFFSET_BATCHES; batch++) {
        uint64_t start = R5HAL_nowTicks();
        for (uint32_t f = 0; f < OFFSET_BATCH_FRAMES; f++) {
            if (convertChannels(scratch, count) != 0) {
                return false;
            }
        }
        uint64_t elapsed = R5HAL_nowTicks() - start;
        if (elapsed < *fastest) {
            *fastest = elapsed;
        }
    }
    return true;
}

/**
 * @brief Measures how long after mic 0 each mic is converted, into the header
 * @details This is the inter-mic skew the estimator corrects (17.5 us between
 *          two mics on the board), so readers need it before the first block.
 *          Mic i starts as much later as a frame of i + 1 channels takes longer
 *          than a frame of 1 channel, which cancels the cost of starting a frame.
 *          (Timing one cold frame, with a timer read per conversion, came out
 *          2 to 5 us too long on the board.)
 * @return true on success, false if a transfer failed
 */
static bool measureChannelOffsets(void)
{
    uint64_t oneChannel = 0;
    for (uint32_t i = 0; i < config.numChannels; i++) {
        uint64_t elapsed = 0;
        if (!timeFrames(i + 1, &elapsed)) {
            return false;
        }
        if (i == 0) {
            oneChannel = elapsed;
        }
        uint64_t later = (elapsed > oneChannel) ? elapsed - oneChannel : 0;
        header->channelOffsetTicks[i] = (uint32_t)((later + OFFSET_BATCH_FRAMES / 2) / OFFSET_BATCH_FRAMES);
    }
    uint16_t *scratch = r5cap_slotSamples(region, 0);
    for (uint32_t i = 0; i < config.numChannels; i++) {
        scratch[i] = 0;
    }
    return true;
}

bool CAPTURE_init(void *sharedRegion, size_t regionSize, const struct CaptureConfig *userConfig)
{
    isRunning = false;
    if (sharedRegion == NULL || userConfig == NULL || !isValidConfig(userConfig) ||
        ((uintptr_t)sharedRegion % REGION_ALIGNMENT) != 0) {
        return false;
    }
    size_t needed = r5cap_regionSize(userConfig->numChannels, userConfig->blockFrames,
                                     userConfig->ringBlocks);
    if (regionSize < needed) {
        return false;
    }

    config = *userConfig;
    region = sharedRegion;
    header = (struct r5cap_header *)sharedRegion;
    memset(region, 0, needed);   // also sets state = STOPPED while we set up

    header->magic = R5CAP_MAGIC;
    header->version = R5CAP_VERSION;
    header->numChannels = config.numChannels;
    header->blockFrames = config.blockFrames;
    header->ringBlocks = config.ringBlocks;
    header->tickHz = R5HAL_tickHz();
    header->framePeriodTicks = config.framePeriodTicks;
    for (uint32_t i = 0; i < config.numChannels; i++) {
        header->channels[i] = config.channels[i];
    }

    // No slot holds a valid block yet. Leaving seq at 0 would look like
    // "this slot holds block 0", so mark every slot as being written.
    for (uint32_t slot = 0; slot < config.ringBlocks; slot++) {
        r5cap_meta(region, slot)->seq = R5CAP_SEQ_WRITING;
    }

    if (!measureChannelOffsets()) {
        header->state = R5CAP_STATE_ERROR;
        return false;
    }

    blockNumber = config.firstBlockNumber;
    frameInBlock = 0;
    blockFlags = 0;
    pendingFlags = 0;
    hasPreviousTick = false;
    header->writeSeq = blockNumber;

    R5CAP_BARRIER();   // everything above is visible before readers see RUNNING
    header->state = R5CAP_STATE_RUNNING;
    isRunning = true;
    return true;
}

/**
 * @brief Frame 0 of a new block: takes over its slot
 * @param slot Ring slot the block goes in
 * @param now Start time of the block's first frame
 */
R5CAP_FAST_CODE static void startBlock(uint32_t slot, uint64_t now)
{
    blockFirstTick = now;
    blockFlags = 0;
    blockSamples = r5cap_slotSamples(region, slot);
    // Readers must stop trusting the old block in this slot before we overwrite it
    r5cap_meta(region, slot)->seq = R5CAP_SEQ_WRITING;
    R5CAP_BARRIER();
}

/**
 * @brief Flags this block if the tick came more than 1.5 periods after the previous one
 * @param now Start time of this tick
 */
R5CAP_FAST_CODE static void checkTickTiming(uint64_t now)
{
    if (hasPreviousTick) {
        uint64_t elapsed = now - previousTickStart;
        uint64_t period = config.framePeriodTicks;
        if (elapsed * LATE_RATIO_DEN > period * LATE_RATIO_NUM) {
            // Whole frames that never happened (rounded); at least 1
            uint64_t missed = (elapsed + period / 2) / period - 1;
            header->lateTicks += (uint32_t)(missed > 0 ? missed : 1);
            blockFlags |= R5CAP_BLOCK_LATE_TICK;
        }
    }
    hasPreviousTick = true;
    previousTickStart = now;
}

/**
 * @brief Last frame of a block done: makes it visible to readers
 * @details Seqlock order (r5cap_shared.h): samples and meta, then the slot's
 *          seq, then writeSeq, with a barrier between each step.
 * @param slot Ring slot of the finished block
 */
R5CAP_FAST_CODE static void publishBlock(uint32_t slot)
{
    struct r5cap_block_meta *meta = r5cap_meta(region, slot);
    meta->firstTick = blockFirstTick;
    meta->flags = blockFlags;
    R5CAP_BARRIER();          // samples + meta written before the slot is marked valid
    meta->seq = blockNumber;
    R5CAP_BARRIER();          // slot valid before readers are told the block exists
    blockNumber++;
    header->writeSeq = blockNumber;
    frameInBlock = 0;
}

R5CAP_FAST_CODE void CAPTURE_tick(void)
{
    if (!isRunning) {
        return;
    }
    uint64_t now = R5HAL_nowTicks();
    uint32_t slot = blockNumber & (config.ringBlocks - 1);
    if (frameInBlock == 0) {
        startBlock(slot, now);   // resets blockFlags, so it must run before checkTickTiming
    }
    blockFlags |= pendingFlags;   // after startBlock, which clears blockFlags
    pendingFlags = 0;
    checkTickTiming(now);

    uint16_t *frame = blockSamples + (size_t)frameInBlock * config.numChannels;
    uint32_t failed = convertChannels(frame, config.numChannels);
    if (failed > 0) {
        blockFlags |= R5CAP_BLOCK_ADC_ERROR;
        header->adcErrors += failed;
    }

    frameInBlock++;
    if (frameInBlock == config.blockFrames) {
        publishBlock(slot);
    }
}

R5CAP_FAST_CODE void CAPTURE_markLate(uint32_t missedFrames)
{
    if (!isRunning) {
        return;
    }
    header->lateTicks += (missedFrames > 0) ? missedFrames : 1;
    pendingFlags |= R5CAP_BLOCK_LATE_TICK;
}

void CAPTURE_stop(void)
{
    isRunning = false;
    if (header != NULL) {
        R5CAP_BARRIER();   // the last writeSeq is visible before STOPPED (readers rely on this)
        header->state = R5CAP_STATE_STOPPED;
    }
}
