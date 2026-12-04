/**
 * @file hal_sim.h
 * @brief Simulated hardware for unit tests on a PC (implements r5_hal.h)
 * @details Provides:
 *            - a fake timer that only moves when the test says so
 *            - a fake MCP3208 that answers each SPI command with a value the
 *              test can predict, and checks the command is valid
 *          Tests can also make transfers slow or fail.
 * @note Single-threaded: only the thread running the capture core may call these.
 */
#ifndef HAL_SIM_H
#define HAL_SIM_H

#include <stdint.h>

#define SIM_TICK_HZ 1000000u   // 1 tick = 1 us, so test numbers read as microseconds

/**
 * The analog signal on each ADC channel: the 12-bit value the fake chip reports
 * for a conversion of this channel that starts at this tick.
 */
typedef uint16_t (*SimSignalFn)(uint8_t channel, uint64_t tick);

/** @brief Back to time 0, the default signal, no delays, counters cleared */
void SIM_reset(void);

/** @brief Sets the fake timer to tick */
void SIM_setTime(uint64_t tick);

/** @brief Moves the fake timer forward by ticks */
void SIM_advance(uint64_t ticks);

/** @brief Sets how long each SPI transfer takes, in ticks (default 0) */
void SIM_setConversionTicks(uint64_t ticks);

/** @brief Sets the signal on every channel; NULL restores the default signal */
void SIM_setSignal(SimSignalFn signal);

/** @brief Makes the next count transfers return false */
void SIM_failNextTransfers(uint32_t count);

/** @brief Gets the number of transfers attempted since reset */
uint32_t SIM_getTransferCount(void);

/** @brief Gets the number of transfers that weren't a valid MCP3208 command */
uint32_t SIM_getProtocolErrors(void);

/**
 * @brief The default signal: different on every channel, and changes every tick
 * @param channel ADC channel
 * @param tick Time the conversion starts
 * @return 12-bit reading
 */
uint16_t SIM_defaultSignal(uint8_t channel, uint64_t tick);

#endif
