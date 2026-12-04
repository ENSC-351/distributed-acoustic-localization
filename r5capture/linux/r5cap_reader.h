/**
 * @file r5cap_reader.h
 * @brief Linux side of the shared-memory ring: reads the R5's blocks in order
 * @details Reads the blocks the R5 capture firmware publishes (r5cap_shared.h),
 *          in order, and reports any it missed.
 *
 *          Each reader keeps its own position, so several readers (DSP, meter,
 *          recorder) can read the same ring independently. Reading never blocks
 *          and never slows the R5 down. Used by the node's audio module
 *          (audio/src/audio_capture_r5.c) and the tools in linux/.
 * @note A reader must only be used by one thread.
 */
#ifndef R5CAP_READER_H
#define R5CAP_READER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** One reader's position in the ring */
struct R5CapReader {
    void *region;             // the mapped shared region
    uint32_t nextBlock;       // block number this reader wants next
    uint32_t pendingSkipped;  // blocks lost since the last block returned
};

/** What R5CAPREADER_read() returns besides the samples */
struct R5CapBlockInfo {
    uint32_t blockNumber;     // number of the block returned
    uint64_t firstTick;       // R5 timer tick of frame 0's first conversion
    uint32_t flags;           // R5CAP_BLOCK_*
    uint32_t skipped;         // blocks this reader missed just before this one
};

/** Result of R5CAPREADER_read() */
enum R5CapReadResult {
    R5CAP_READ_OK,            // a block was copied
    R5CAP_READ_NONE,          // no new block yet; try again later
    R5CAP_READ_STOPPED,       // capture is not running and no blocks are left
};

/**
 * @brief Checks the region and starts the reader at the next block the R5 will publish
 * @param reader Reader to set up
 * @param region The mapped shared region (uncached)
 * @param regionSize Bytes mapped
 * @return true on success; false if the region isn't a valid ring (magic,
 *         version or sizes wrong, or it's bigger than regionSize)
 */
bool R5CAPREADER_open(struct R5CapReader *reader, void *region, size_t regionSize);

/**
 * @brief Copies the reader's next block, if there is one. Never blocks.
 * @param reader Reader from R5CAPREADER_open()
 * @param samples Room for numChannels * blockFrames values; filled frame by
 *        frame: [f0 ch0, f0 ch1, f1 ch0, ...]
 * @param info Filled in when a block is returned
 * @return R5CAP_READ_OK (a block was copied), R5CAP_READ_NONE (try again later),
 *         or R5CAP_READ_STOPPED (capture stopped and nothing is left)
 */
enum R5CapReadResult R5CAPREADER_read(struct R5CapReader *reader, uint16_t *samples,
                                      struct R5CapBlockInfo *info);

#endif
