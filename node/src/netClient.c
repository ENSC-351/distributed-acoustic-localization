// netClient.c
// Connects to the master, says HELLO, then sends EVENTs and HEARTBEATs until
// the connection drops or the program shuts down.

#include "node/netClient.h"
#include "node/dspLink.h"
#include "common/framing.h"
#include "common/protocol.h"
#include "common/shutdown.h"
#include "common/timing.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/timex.h>
#include <unistd.h>

// Longest wait on the socket before checking the DSP and shutdown (so also the
// longest an event waits to be sent)
#define POLL_PERIOD_MS 20

// Placeholder until the build fills in part of the git hash
#define BUILD_ID 0

static pthread_t netClientThread;
static bool isRunning = false;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static struct sockaddr_in masterAddress;
static uint16_t myNodeId = 0;
static uint32_t nextSeq = 0;
static long long heartbeatPeriodMs = PROTO_HEARTBEAT_MS;

static bool isThreadRunning(void);

static int connectToMaster(void);
static bool setSocketOptions(int socketFd);
static int waitForConnect(int socketFd);

static bool sayHello(int socketFd, Framing_reader_t *pReader);
static bool handleHelloAck(const struct proto_header *pHeader, const uint8_t *pPayload);
static const char *describeHelloStatus(uint8_t status);

static void runSession(int socketFd, Framing_reader_t *pReader);
static bool readFromMaster(int socketFd, Framing_reader_t *pReader);
static bool handleMessagesFromMaster(Framing_reader_t *pReader);
static void handleBye(const uint8_t *pPayload, size_t payloadLen);
static bool sendDspEvents(int socketFd, long long *pLastSendMs);
static bool sendHeartbeat(int socketFd);
static void fillClockStatus(struct proto_heartbeat *pHeartbeat);
static bool sendBye(int socketFd, uint8_t reason);
static bool sendMessage(int socketFd, uint8_t *pMessage, uint8_t msgType, size_t payloadLen);
static bool reportFramingError(Framing_result_t result);

static void waitToReconnect(void);
static void discardDspEvents(void);

// Connect, say HELLO, run the session, close, wait, repeat. Every step returns
// on failure, so any failure ends at the close.
static void *netClientThreadFn(void *pArg)
{
	(void)pArg;
	while (isThreadRunning()) {
		int socketFd = connectToMaster();
		if (socketFd >= 0) {
			// Fresh reader per connection. A half message left from a dead
			// connection would fail every later one with FRAMING_BAD_MAGIC.
			Framing_reader_t reader;
			Framing_initReader(&reader);
			if (sayHello(socketFd, &reader)) {
				runSession(socketFd, &reader);
			}
			close(socketFd);
		}
		waitToReconnect();
	}
	return NULL;
}

void NetClient_init(uint16_t nodeId, const char *pMasterIp, uint16_t port)
{
	assert(pMasterIp != NULL);
	// Only one net client per node
	pthread_mutex_lock(&lock);
	if (isRunning) {
		pthread_mutex_unlock(&lock);
		fprintf(stderr, "The netClient thread is already running.\n");
		return;
	}
	isRunning = true;
	pthread_mutex_unlock(&lock);

	// Written before pthread_create() and never after, so no lock is needed
	myNodeId = nodeId;
	masterAddress = (struct sockaddr_in){0};
	masterAddress.sin_family = AF_INET;
	masterAddress.sin_port = htons(port);
	if (inet_pton(AF_INET, pMasterIp, &masterAddress.sin_addr) != 1) {
		fprintf(stderr, "'%s' is not a valid IPv4 address.\n", pMasterIp);
		exit(EXIT_FAILURE);
	}

	int result = pthread_create(&netClientThread, NULL, netClientThreadFn, NULL);
	if (result != 0) {
		fprintf(stderr, "Failed to create netClient thread!\n");
		pthread_mutex_lock(&lock);
		isRunning = false;
		pthread_mutex_unlock(&lock);
	}
}

void NetClient_cleanup(void)
{
	pthread_mutex_lock(&lock);
	if (!isRunning) {
		pthread_mutex_unlock(&lock);
		return;
	}
	isRunning = false;
	pthread_mutex_unlock(&lock);

	// No shutdown() on the socket needed to unblock the thread (it never
	// blocks for long)
	pthread_join(netClientThread, NULL);
	printf("NetClient thread cleaned up successfully.\n");
}

static bool isThreadRunning(void)
{
	pthread_mutex_lock(&lock);
	bool shouldRun = isRunning;
	pthread_mutex_unlock(&lock);
	return shouldRun;
}

// Returns the connected socket, or -1 if we couldn't connect.
static int connectToMaster(void)
{
	int socketFd = socket(AF_INET, SOCK_STREAM, 0);
	if (socketFd < 0) {
		perror("NetClient socket");
		return -1;
	}

	bool isConnected = false;
	if (setSocketOptions(socketFd)) {
		int flags = fcntl(socketFd, F_GETFL);
		// Non-blocking so we pick the connect timeout. A blocking connect()
		// to a master that's off retries for about 2 minutes (holding up
		// retries and Ctrl+C).
		fcntl(socketFd, F_SETFL, flags | O_NONBLOCK);
		int error = 0;
		if (connect(socketFd, (struct sockaddr *)&masterAddress, sizeof(masterAddress)) < 0) {
			// EINPROGRESS means the handshake started (anything else failed)
			error = (errno == EINPROGRESS) ? waitForConnect(socketFd) : errno;
		}
		isConnected = (error == 0);
		if (!isConnected) {
			fprintf(stderr, "Can't connect to master: %s\n", strerror(error));
		}
		// Back to blocking, so send() never gives EAGAIN (sendAll() would spin)
		fcntl(socketFd, F_SETFL, flags);
	}

	if (!isConnected) {
		close(socketFd);
		socketFd = -1;
	}
	return socketFd;
}

static bool setSocketOptions(int socketFd)
{
	int isNoDelay = 1;
	unsigned int userTimeoutMs = PROTO_TIMEOUT_MS;
	// TCP_NODELAY turns off Nagle's algorithm, which would delay EVENTs
	bool isOk = (setsockopt(socketFd, IPPROTO_TCP, TCP_NODELAY, &isNoDelay,
	                        sizeof(isNoDelay)) == 0)
		// TCP_USER_TIMEOUT is how long sent data can go unacked before the
		// kernel drops the connection (default is about 15 min). The master
		// only sends BYE after HELLO_ACK, so we notice it died by sending.
		// HEARTBEATs force a send every period, so that takes about 4 s.
		&& (setsockopt(socketFd, IPPROTO_TCP, TCP_USER_TIMEOUT,
		               &userTimeoutMs, sizeof(userTimeoutMs)) == 0);
	if (!isOk) {
		perror("NetClient setsockopt");
	}
	return isOk;
}

// Returns 0 if the connection was made, otherwise an errno value.
// The socket turns writable (POLLOUT) when the handshake finishes either way,
// and SO_ERROR says how it went.
static int waitForConnect(int socketFd)
{
	struct pollfd pollEntry = {.fd = socketFd, .events = POLLOUT};
	int numReady = poll(&pollEntry, 1, PROTO_RECONNECT_MS);
	int error = ETIMEDOUT; // if poll() returns 0
	if (numReady < 0) {
		error = errno;
	} else if (numReady > 0) {
		socklen_t errorLen = sizeof(error);
		getsockopt(socketFd, SOL_SOCKET, SO_ERROR, &error, &errorLen);
	}
	return error;
}

// Returns true if the master accepted this node.
static bool sayHello(int socketFd, Framing_reader_t *pReader)
{
	uint8_t message[PROTO_HEADER_LEN + PROTO_HELLO_LEN];
	struct proto_hello hello = {
		.mic_count = DspLink_getMicCount(),
		.build_id = BUILD_ID,
	};
	size_t payloadLen = proto_pack_hello(message + PROTO_HEADER_LEN, &hello);
	bool isConnected = sendMessage(socketFd, message, PROTO_MSG_HELLO, payloadLen);
	struct proto_header header;
	const uint8_t *pPayload = NULL;
	Framing_result_t result = FRAMING_NEED_MORE_BYTES;
	long long deadlineMs = Timing_getMonotonicMs() + PROTO_TIMEOUT_MS;
	// Wait until the connection drops, a message (or framing error) arrives,
	// shutdown is requested, or PROTO_TIMEOUT_MS passes (so a master that
	// never answers can't hang us)
	while (isConnected
	       && result == FRAMING_NEED_MORE_BYTES
	       && isThreadRunning()
	       && Timing_getMonotonicMs() < deadlineMs)
	{
		// Waits at most POLL_PERIOD_MS
		isConnected = readFromMaster(socketFd, pReader);
		result = Framing_getMessage(pReader, &header, &pPayload);
	}
	bool isAccepted = false;
	if (result == FRAMING_MESSAGE_READY) {
		isAccepted = handleHelloAck(&header, pPayload);
	} else if (result != FRAMING_NEED_MORE_BYTES) {
		reportFramingError(result);
	} else if (isConnected && isThreadRunning()) {
		fprintf(stderr, "Master didn't answer HELLO within %d ms.\n", PROTO_TIMEOUT_MS);
	}
	return isAccepted;
}

// Checks the reply is a valid HELLO_ACK. If accepted, stores the master's
// heartbeat period (0 means the default, not a HEARTBEAT every loop).
static bool handleHelloAck(const struct proto_header *pHeader, const uint8_t *pPayload)
{
	struct proto_hello_ack ack;
	if (pHeader->msg_type != PROTO_MSG_HELLO_ACK
	    || proto_unpack_hello_ack(pPayload, pHeader->payload_len, &ack) != PROTO_OK)
	{
		fprintf(stderr, "Master answered HELLO with message type 0x%02x, not HELLO_ACK.\n",
		        pHeader->msg_type);
		return false;
	}

	bool isAccepted = (ack.status == PROTO_HELLO_OK);
	if (isAccepted) {
		heartbeatPeriodMs = (ack.heartbeat_ms > 0) ? ack.heartbeat_ms : PROTO_HEARTBEAT_MS;
		printf("Connected to master as node %u (heartbeat every %lld ms).\n",
		       myNodeId, heartbeatPeriodMs);
	} else {
		fprintf(stderr, "Master rejected HELLO: %s.\n", describeHelloStatus(ack.status));
	}
	return isAccepted;
}

static const char *describeHelloStatus(uint8_t status)
{
	const char *pDescription = "unknown status";
	switch (status) {
	case PROTO_HELLO_OK:
		pDescription = "OK";
		break;
	case PROTO_HELLO_UNKNOWN_ID:
		pDescription = "the master doesn't know this node ID";
		break;
	case PROTO_HELLO_DUPLICATE:
		pDescription = "another node already has this ID";
		break;
	case PROTO_HELLO_VERSION:
		pDescription = "protocol version mismatch";
		break;
	default:
		// No assert(false). The status comes off the network (a newer master
		// could add one), and another machine shouldn't be able to crash us.
		break;
	}
	return pDescription;
}

// Sends events and heartbeats until the connection drops or shutdown.
// Reuses sayHello()'s reader, since bytes after the HELLO_ACK may have come
// in the same recv().
static void runSession(int socketFd, Framing_reader_t *pReader)
{
	// Events from while we were connecting are too old to localize with
	discardDspEvents();

	long long lastSendMs = Timing_getMonotonicMs();
	bool isConnected = true;
	while (isConnected && isThreadRunning()) {
		isConnected = readFromMaster(socketFd, pReader)
		              && handleMessagesFromMaster(pReader)
		              && sendDspEvents(socketFd, &lastSendMs);

		// Any message shows we're alive, so HEARTBEAT only after a quiet period
		bool isHeartbeatDue = (Timing_getMonotonicMs() - lastSendMs >= heartbeatPeriodMs);
		if (isConnected && isHeartbeatDue) {
			isConnected = sendHeartbeat(socketFd);
			lastSendMs = Timing_getMonotonicMs();
		}
	}

	// Still connected means we're shutting down. BYE spares the master a timeout.
	if (isConnected) {
		sendBye(socketFd, PROTO_BYE_SHUTDOWN);
	}
	printf("Disconnected from master.\n");
}

// Waits up to POLL_PERIOD_MS and reads anything the master sent.
// Returns false if the connection is gone.
static bool readFromMaster(int socketFd, Framing_reader_t *pReader)
{
	struct pollfd pollEntry = {.fd = socketFd, .events = POLLIN};
	int numReady = poll(&pollEntry, 1, POLL_PERIOD_MS);

	bool isConnected = true;
	if (numReady < 0) {
		isConnected = (errno == EINTR);
	} else if (numReady > 0) {
		// Read even on POLLHUP or POLLERR so recv() says why. 0 means the
		// master closed, -1 sets errno (ETIMEDOUT when the master is dead).
		ssize_t numBytesRead = Framing_readFromSocket(pReader, socketFd);
		if (numBytesRead == 0) {
			fprintf(stderr, "Master closed the connection.\n");
			isConnected = false;
		} else if (numBytesRead < 0 && errno != EINTR) {
			perror("NetClient recv");
			isConnected = false;
		}
	}
	return isConnected;
}

// Handles every complete message in the reader, since poll() won't wake us for
// ones already buffered. Returns false if the connection should close.
static bool handleMessagesFromMaster(Framing_reader_t *pReader)
{
	struct proto_header header;
	const uint8_t *pPayload = NULL;
	bool isConnected = true;
	Framing_result_t result = Framing_getMessage(pReader, &header, &pPayload);
	while (isConnected && result == FRAMING_MESSAGE_READY) {
		switch (header.msg_type) {
		case PROTO_MSG_BYE:
			handleBye(pPayload, header.payload_len);
			isConnected = false;
			break;
		default:
			// Skipped instead of disconnecting, so a newer master can add
			// commands (0x40 to 0x4F are reserved for them)
			fprintf(stderr, "Ignoring message type 0x%02x from master.\n", header.msg_type);
			break;
		}
		result = Framing_getMessage(pReader, &header, &pPayload);
	}

	// After a framing error the stream can't be trusted
	if (isConnected && result != FRAMING_NEED_MORE_BYTES) {
		isConnected = reportFramingError(result);
	}
	return isConnected;
}

// The caller closes the connection on every BYE. The reason only decides
// whether we reconnect.
static void handleBye(const uint8_t *pPayload, size_t payloadLen)
{
	struct proto_bye bye;
	if (proto_unpack_bye(pPayload, payloadLen, &bye) != PROTO_OK) {
		fprintf(stderr, "Master said BYE.\n");
	} else if (bye.reason == PROTO_BYE_REPLACED) {
		// A node that really rebooted never sees REPLACED, so another live
		// node has our ID. Reconnecting would knock it off, and the two would
		// swap every second.
		fprintf(stderr, "Another node connected as node %u, so this one is shutting down. "
		                "Check that every node has its own ID.\n", myNodeId);
		Shutdown_request();
	} else {
		fprintf(stderr, "Master said BYE (reason %u).\n", bye.reason);
	}
}

// Sends every event the DSP has ready. Returns false if the connection failed.
static bool sendDspEvents(int socketFd, long long *pLastSendMs)
{
	struct proto_event event;
	bool isConnected = true;
	while (isConnected && DspLink_takeEvent(&event)) {
		// Stamped right before sending so the master can measure latency
		// (once chrony has synced us)
		event.t_send_ns = Timing_getRealtimeNs();
		uint8_t message[PROTO_HEADER_LEN + PROTO_EVENT_LEN];
		size_t payloadLen = proto_pack_event(message + PROTO_HEADER_LEN, &event);
		isConnected = sendMessage(socketFd, message, PROTO_MSG_EVENT, payloadLen);
		*pLastSendMs = Timing_getMonotonicMs();
	}
	return isConnected;
}

// Tells the master we're alive, plus how synced our clock is and how the DSP
// is doing.
static bool sendHeartbeat(int socketFd)
{
	struct proto_heartbeat heartbeat = {
		.t_send_ns = Timing_getRealtimeNs(),
		.dsp_alive = DspLink_isDspAlive(),
		.ring_drops = DspLink_getDropCount(),
	};
	fillClockStatus(&heartbeat);

	uint8_t message[PROTO_HEADER_LEN + PROTO_HEARTBEAT_LEN];
	size_t payloadLen = proto_pack_heartbeat(message + PROTO_HEADER_LEN, &heartbeat);
	return sendMessage(socketFd, message, PROTO_MSG_HEARTBEAT, payloadLen);
}

// chrony keeps the kernel's clock status current, so adjtimex() gives our sync
// without talking to chrony.
static void fillClockStatus(struct proto_heartbeat *pHeartbeat)
{
	// modes = 0 is read only (no clock change, no root needed)
	struct timex clockInfo = {0};
	int clockState = adjtimex(&clockInfo);
	pHeartbeat->clock_synced = (clockState >= 0 && clockState != TIME_ERROR);
	// The kernel's estimate of our clock error (µs)
	pHeartbeat->clock_err_us = (uint32_t)clockInfo.esterror;
}

static bool sendBye(int socketFd, uint8_t reason)
{
	uint8_t message[PROTO_HEADER_LEN + PROTO_BYE_LEN];
	struct proto_bye bye = {.reason = reason};
	size_t payloadLen = proto_pack_bye(message + PROTO_HEADER_LEN, &bye);
	return sendMessage(socketFd, message, PROTO_MSG_BYE, payloadLen);
}

// Sends a message whose payload is already packed at
// pMessage + PROTO_HEADER_LEN. Every send goes through here, so this is the
// only place that sets our node ID and seq.
static bool sendMessage(int socketFd, uint8_t *pMessage, uint8_t msgType, size_t payloadLen)
{
	struct proto_header header = proto_make_header(msgType, (uint16_t)payloadLen,
	                                               myNodeId, nextSeq);
	nextSeq++;
	bool isSent = Framing_sendMessage(socketFd, pMessage, &header);
	if (!isSent) {
		perror("NetClient send");
	}
	return isSent;
}

// Always returns false (the connection should close), so callers can write
// isConnected = reportFramingError(result).
static bool reportFramingError(Framing_result_t result)
{
	switch (result) {
	case FRAMING_BAD_MAGIC:
		fprintf(stderr, "Bad magic from master, the stream is out of sync.\n");
		break;
	case FRAMING_BAD_VERSION:
		fprintf(stderr, "Master speaks a different protocol version.\n");
		break;
	case FRAMING_BAD_LENGTH:
		fprintf(stderr, "Master sent a payload longer than %d bytes.\n", PROTO_MAX_PAYLOAD);
		break;
	default:
		// Only called with an error, so anything else is our bug
		assert(false);
	}
	return false;
}

// Sleeps PROTO_RECONNECT_MS in short steps so shutdown isn't held up.
static void waitToReconnect(void)
{
	long long endMs = Timing_getMonotonicMs() + PROTO_RECONNECT_MS;
	while (isThreadRunning() && Timing_getMonotonicMs() < endMs) {
		// Keep draining the DSP's queue, or it fills and the DSP counts drops
		// that aren't its fault
		discardDspEvents();
		Timing_sleepForMs(POLL_PERIOD_MS);
	}
}

static void discardDspEvents(void)
{
	struct proto_event event;
	while (DspLink_takeEvent(&event)) {
		// No master to send it to
	}
}
