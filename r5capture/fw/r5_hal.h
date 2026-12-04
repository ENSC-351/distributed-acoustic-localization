/**
 * @file r5_hal.h
 * @brief Hardware abstraction layer: the only hardware the capture core uses
 * @details The core (capture.c) calls these three functions and nothing else
 *          hardware-specific, so it builds and runs unchanged on the R5 and in
 *          tests on a PC.
 *
 *          Implementations:
 *            - On the R5F: zephyr_app/src/hal_r5_mcspi.c (MCU_SPI0 hardware SPI)
 *              or hal_r5_gpio.c (bit-banged), and hal_r5_timer.c (MCU_TIMER0)
 *            - On a PC: test/hal_sim.c (a fake timer and a fake MCP3208)
 *
 *          Not in here on purpose: frame pacing. The core doesn't run a timer;
 *          the platform's frame loop calls CAPTURE_tick() once per frame. That
 *          way tests can call CAPTURE_tick() directly and control time exactly.
 */
#ifndef R5_HAL_H
#define R5_HAL_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief One SPI transfer (mode 0): one complete MCP3208 conversion
 * @details Chip select goes low before the first bit and high after the last.
 *          Sends len bytes from tx while receiving len bytes into rx. Blocks until done.
 * @param tx Bytes to send
 * @param rx Filled with the bytes received
 * @param len Number of bytes in each direction
 * @return true on success; false if the transfer failed (rx is then undefined)
 */
bool R5HAL_spiTransfer(const uint8_t *tx, uint8_t *rx, uint32_t len);

/**
 * @brief Reads the free-running timer
 * @details 64 bits so it never wraps in practice; on hardware with a 32-bit
 *          timer the implementation extends it by counting wraps.
 * @return Ticks of R5HAL_tickHz(); never goes backwards
 */
uint64_t R5HAL_nowTicks(void);

/**
 * @brief Gets the frequency of R5HAL_nowTicks()
 * @return Ticks per second; constant while running
 */
uint32_t R5HAL_tickHz(void);

#endif
