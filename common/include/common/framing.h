// framing.h
// Sends and receives whole protocol messages over TCP.
// TCP is a byte stream, so a message can arrive split across recv() calls or
// merged with the next one. A Framing_reader_t buffers one socket's bytes and
// hands back one complete message at a time (so each connection needs its own).

#ifndef FRAMING_H
#define FRAMING_H

#include "common/protocol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
	uint8_t buffer[PROTO_MAX_MSG_LEN];
	size_t numBytesHeld;
	// Size of the last message handed out. It stays in the buffer (keeping
	// the caller's payload pointer valid) until the next reader call.
	size_t numBytesToDiscard;
} Framing_reader_t;

typedef enum {
	FRAMING_MESSAGE_READY,
	FRAMING_NEED_MORE_BYTES,
	// Errors: the stream can't be trusted, so close the connection
	FRAMING_BAD_MAGIC,      // stream is out of sync
	FRAMING_BAD_VERSION,    // header is filled in, so the master can reply first
	FRAMING_BAD_LENGTH,     // payload_len is over PROTO_MAX_PAYLOAD
} Framing_result_t;

// Call before first use and for every new connection.
void Framing_initReader(Framing_reader_t *pReader);

// Does one recv() into the reader. Returns the bytes read, 0 if the other side
// closed, or -1 on error (check errno).
// Only call after Framing_getMessage() returns FRAMING_NEED_MORE_BYTES, so the
// buffer is never full.
ssize_t Framing_readFromSocket(Framing_reader_t *pReader, int socketFd);

// Takes the next complete message out of the reader. On FRAMING_MESSAGE_READY,
// *ppPayload points at pHeader->payload_len bytes (valid until the next reader
// call). One read can hold several messages, so call until
// FRAMING_NEED_MORE_BYTES.
Framing_result_t Framing_getMessage(Framing_reader_t *pReader,
                                    struct proto_header *pHeader,
                                    const uint8_t **ppPayload);

// Packs pHeader into the start of pMessage and sends it with the payload the
// caller already packed at pMessage + PROTO_HEADER_LEN. Blocks until it's all
// sent. Returns false (with errno set) if the connection failed.
bool Framing_sendMessage(int socketFd,
                         uint8_t *pMessage,
                         const struct proto_header *pHeader);

#endif
