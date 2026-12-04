/**
 * @file hal_r5_spi.h
 * @brief Extra SPI controls for the shell and diagnostics, beyond fw/r5_hal.h
 * @details Implemented by whichever SPI HAL is built (hal_r5_mcspi.c or hal_r5_gpio.c).
 */
#ifndef HAL_R5_SPI_H
#define HAL_R5_SPI_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Gets the short name of the SPI implementation
 * @return "mcspi" or "gpio"
 */
const char *R5SPI_name(void);

/**
 * @brief Asks for an SPI clock
 * @param hz Requested clock
 * @return The clock actually set (from the divider), or 0 if not supported
 * @warning Only call while capture is stopped
 */
uint32_t R5SPI_setClockHz(uint32_t hz);

/**
 * @brief One timed conversion, for "r5cap spitest"
 * @param channel ADC channel, 0 to 7
 * @param value Set to the reading
 * @param shiftTicks Set to the time spent shifting bits (TX write to RX word ready), in timer ticks
 * @param totalTicks Set to the time for the whole transfer, in timer ticks
 * @return true on success, false if the transfer failed
 */
bool R5SPI_measure(uint8_t channel, uint16_t *value, uint32_t *shiftTicks, uint32_t *totalTicks);

// Profiling (capture_main.c, R5CAP_CTL_PROFILE): while r5spiProfileOn,
// R5HAL_spiTransfer() adds the time it takes, and the bit-shifting part of it,
// to these sums (timer ticks).
extern volatile bool r5spiProfileOn;
extern uint32_t r5spiProfileTicks;
extern uint32_t r5spiProfileShiftTicks;

#endif
