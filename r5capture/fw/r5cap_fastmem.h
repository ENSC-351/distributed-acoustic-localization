/**
 * @file r5cap_fastmem.h
 * @brief Markers that put the sampling path's code and data in the R5's TCM
 * @details The TCM is 32 KB of fast memory inside the R5 at address 0: about
 *          1 cycle per access, vs ~150 ns for the uncached DRAM where normal
 *          variables live. Layout in zephyr_app/r5fast.ld. On other builds
 *          (unit tests on a PC) both markers do nothing.
 *
 *          - R5CAP_FAST_DATA: variables used on every frame (section .r5fast at 0x1000).
 *          - R5CAP_FAST_CODE: functions on the sampling path (section .r5fast_text
 *            at 0x200, loaded from the firmware file). Code in DRAM competes with
 *            Linux for memory even with the instruction cache on: with three
 *            Linux cores writing memory, 1 % of frames at 20,000 frames/s and
 *            28 % at 22,000 were late.
 *
 * @warning R5CAP_FAST_DATA only for variables whose initial value is 0 / false /
 *          NULL. The fast data section isn't loaded from the firmware file; the
 *          firmware zeroes it at boot (zephyr_app/src/fastmem.c), so non-zero
 *          initializers would be lost.
 */
#ifndef R5CAP_FASTMEM_H
#define R5CAP_FASTMEM_H

#if defined(R5CAP_USE_FASTMEM)
#define R5CAP_FAST_DATA __attribute__((section(".r5fast")))
#define R5CAP_FAST_CODE __attribute__((section(".r5fast_text")))
#else
#define R5CAP_FAST_DATA
#define R5CAP_FAST_CODE
#endif

#endif
