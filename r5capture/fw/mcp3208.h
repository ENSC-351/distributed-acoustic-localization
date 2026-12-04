/**
 * @file mcp3208.h
 * @brief Builds the SPI command for one MCP3208 conversion and decodes the reply
 * @details One conversion is a 3-byte SPI transfer (bit layout in mcp3208.c).
 */
#ifndef MCP3208_H
#define MCP3208_H

#include <stdbool.h>
#include <stdint.h>

#define MCP3208_NUM_CHANNELS 8
#define MCP3208_MAX_READING 4095
#define MCP3208_TRANSFER_BYTES 3

/**
 * @brief Fills tx with the command for a single-ended conversion of one channel
 * @param channel ADC channel, 0 to 7
 * @param tx Filled with the 3 bytes to send
 * @return true on success; false if the channel is out of range
 */
bool MCP3208_encodeCommand(uint8_t channel, uint8_t tx[MCP3208_TRANSFER_BYTES]);

/**
 * @brief Extracts the 12-bit result from the bytes received during the transfer
 * @param rx The 3 bytes received
 * @return Reading, 0 to MCP3208_MAX_READING
 */
uint16_t MCP3208_decodeResult(const uint8_t rx[MCP3208_TRANSFER_BYTES]);
#endif
