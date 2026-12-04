// adc.h
// MCP3208 8-channel, 12-bit ADC over SPI (/dev/spidev0.0), from Linux.
// Thread-safe and reference-counted: each module may call ADC_init() and
// ADC_cleanup(); SPI opens on the first init and closes on the last cleanup.
// Reads from several threads are serialized, so a long ADC_read_frames()
// delays other readers.
#ifndef ADC_H
#define ADC_H

#include <stdbool.h>
#include <stdint.h>

// Returned by ADC_read_channel() when the read fails
#define ADC_READ_ERROR (-1)

// Largest value of a 12-bit conversion
#define ADC_MAX_READING 4095

// A signal centered in the input range reads about this much
#define ADC_MIDPOINT ((ADC_MAX_READING + 1) / 2)

// Number of input channels on the MCP3208 (0 through 7)
#define ADC_NUM_CHANNELS 8

// SPI clock. The MCP3208 is specified for 1 MHz at VDD = 2.7 V and 2 MHz at
// 5 V; at 3.3 V a straight-line estimate between the two is about 1.25 MHz.
// The default is the guaranteed 1 MHz. Faster clocks give a higher sample
// rate, but above the chip's limit the readings lose accuracy.
#define ADC_DEFAULT_SPI_SPEED_HZ 1000000
#define ADC_MAX_SPI_SPEED_HZ 2000000

// Most conversions one ADC_read_frames() call can ever do (a Linux limit on
// transfers per SPI message). The real limit on a given system is usually
// lower: see ADC_getMaxConversionsPerRead().
#define ADC_MAX_CONVERSIONS_PER_READ 511

// Opens SPI if not already open: /dev/spidev0.0, or $ADC_SPI_DEVICE.
// Returns false if it couldn't be set up.
bool ADC_init(void);

// Releases one ADC_init(); closes SPI when the last user cleans up.
void ADC_cleanup(void);

// Reads one channel (0 to 7, single-ended) at the default SPI clock.
// Returns 0..ADC_MAX_READING, or ADC_READ_ERROR (not initialized, bad channel,
// or SPI error).
int ADC_read_channel(uint8_t channel);

// Reads several channels once each in one SPI message (ADC_read_frames() with
// one frame at the default clock). Returns true if every channel was read.
bool ADC_read_channels(const uint8_t *channels, int count, uint16_t *values);

// Most conversions one ADC_read_frames() call can do on this system. spidev
// rounds each transfer up to 128 bytes in a spidev.bufsiz buffer (4096 by
// default), so only 32 fit; spidev.bufsiz=65536 allows the full
// ADC_MAX_CONVERSIONS_PER_READ. Call after ADC_init().
int ADC_getMaxConversionsPerRead(void);

// Describes how conversions are sent: one 24-bit word if the driver supports
// it (faster: the driver spends time per word), otherwise three 8-bit words.
// Call after ADC_init().
const char *ADC_getTransferMode(void);

// Reads numFrames frames (one conversion of each channel, in order) in one SPI
// message, for audio. The conversions run back to back, so the SPI hardware,
// not software timing, spaces the samples evenly.
// numFrames * numChannels may not exceed ADC_getMaxConversionsPerRead()
// (fails with EMSGSIZE). spiSpeedHz is up to ADC_MAX_SPI_SPEED_HZ, or 0 for the
// default. values gets the results frame by frame: [f0 ch0, f0 ch1, f1 ch0, ...].
// Returns true if every conversion was done. Doesn't print on failure.
bool ADC_read_frames(const uint8_t *channels, int numChannels, int numFrames,
                     uint32_t spiSpeedHz, uint16_t *values);

#endif
