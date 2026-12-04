#include "udp.h"
#include "dashboard.h"
#include "demo_source.h"
#include "common/shutdown.h"
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define DEFAULT_PROTOCOL 0
#define MAX_PACKET_SIZE 1500
// Status JSON (nodes + fix history) is a few KB; loopback UDP allows up to 64 KB.
#define STATUS_REPLY_SIZE 8192
#define NO_FLAGS 0
#define WORD_SEPARATORS " \t\r\n"
#define UNKNOWN_COMMAND "Unknown command.\n"
#define STOP_REPLY "Program terminating.\n"
#define HELP_REPLY "Commands: status, sound, mode <demo|live>, help, stop\n"
#define MODE_REPLY "ok"
#define MODE_USAGE_REPLY "Usage: mode <demo|live>\n"
#define SOUND_REPLY "ok"
#define NOT_DEMO_REPLY "Not in demo mode.\n"
// How often the thread wakes to check whether UDP_cleanup() wants it to end
#define RECEIVE_TIMEOUT_US 200000

static int socketFd = -1;
static pthread_t udpThread;
static bool isInitialized = false;
static atomic_bool isRunning = false;

// Creates the socket, binds it to UDP_PORT, and sets a receive timeout
static void openSocket(void)
{
    socketFd = socket(AF_INET, SOCK_DGRAM, DEFAULT_PROTOCOL);
    if (socketFd < 0) {
        perror("Unable to create UDP socket");
        exit(EXIT_FAILURE);
    }

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(UDP_PORT);

    if (bind(socketFd, (struct sockaddr *)&address, sizeof(address)) != 0) {
        perror("Unable to bind UDP port");
        close(socketFd);
        exit(EXIT_FAILURE);
    }

    // Without a timeout, recvfrom() would block forever and a stop from
    // Ctrl+C could never join this thread.
    struct timeval timeout = {.tv_sec = 0, .tv_usec = RECEIVE_TIMEOUT_US};
    if (setsockopt(socketFd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
        perror("Unable to set UDP receive timeout");
        close(socketFd);
        exit(EXIT_FAILURE);
    }
}

// Sends a text reply back to the client that sent the command.
static void sendReply(const char *message, const struct sockaddr_in *sender)
{
    sendto(socketFd, message, strlen(message), NO_FLAGS,
           (const struct sockaddr *)sender, sizeof(*sender));
}

/* Command handlers */
// A command handler: applies the command (arg is the text after the command
// word) and sends one reply. Returns false to stop the server.
typedef bool (*CommandHandler)(const char *arg, const struct sockaddr_in *sender);

// Pairs a command word with its handler
typedef struct {
    const char *name;
    CommandHandler handler;
} Command;

// "status": replies with the dashboard as JSON
static bool handleStatusCommand(const char *arg, const struct sockaddr_in *sender)
{
    (void)arg;
    char reply[STATUS_REPLY_SIZE];
    if (!Dashboard_toJson(reply, sizeof(reply))) {
        fprintf(stderr, "Dashboard JSON did not fit in the reply buffer\n");
    }
    sendReply(reply, sender);
    return true;
}

// "sound": demo mode only, makes a pretend sound happen now
static bool handleSoundCommand(const char *arg, const struct sockaddr_in *sender)
{
    (void)arg;
    sendReply(DemoSource_trigger() ? SOUND_REPLY : NOT_DEMO_REPLY, sender);
    return true;
}

// "mode demo" / "mode live": switches the page between made-up sounds
// and the real nodes (clears the recent sounds)
static bool handleModeCommand(const char *arg, const struct sockaddr_in *sender)
{
    char word[8] = "";
    if (sscanf(arg, " %7s", word) == 1 && strcasecmp(word, "demo") == 0) {
        DemoSource_setEnabled(true);
        sendReply(MODE_REPLY, sender);
    } else if (strcasecmp(word, "live") == 0) {
        DemoSource_setEnabled(false);
        sendReply(MODE_REPLY, sender);
    } else {
        sendReply(MODE_USAGE_REPLY, sender);
    }
    return true;
}

// "help": replies with the list of commands
static bool handleHelpCommand(const char *arg, const struct sockaddr_in *sender)
{
    (void)arg;
    sendReply(HELP_REPLY, sender);
    return true;
}

// "stop": replies "Program terminating." and asks the program to stop
static bool handleStopCommand(const char *arg, const struct sockaddr_in *sender)
{
    (void)arg;
    sendReply(STOP_REPLY, sender);
    Shutdown_request();
    return false;
}

/* Command LUT */
static const Command Commands[] = {
    {"status", handleStatusCommand},
    {"sound", handleSoundCommand},
    {"mode", handleModeCommand},
    {"help", handleHelpCommand},
    {"stop", handleStopCommand},
};

#define NUM_COMMANDS (sizeof(Commands) / sizeof(Commands[0]))

// Looks up a packet's first word (wordLength chars) in the command LUT.
// Returns the entry, or NULL if unknown.
static const Command *findCommand(const char *word, size_t wordLength)
{
    for (size_t i = 0; i < NUM_COMMANDS; i++) {
        const char *name = Commands[i].name;
        bool sameLength = (strlen(name) == wordLength);
        bool sameCharacters = (strncasecmp(word, name, wordLength) == 0);
        if (sameLength && sameCharacters) {
            return &Commands[i];
        }
    }
    return NULL;
}

// Runs the command in one received packet and replies to the sender.
// Returns false if the server should stop.
static bool handleIncomingCommand(const char *command, const struct sockaddr_in *sender)
{
    size_t wordLength = strcspn(command, WORD_SEPARATORS);
    const Command *toRun = findCommand(command, wordLength);
    if (toRun == NULL) {
        sendReply(UNKNOWN_COMMAND, sender);
        return true;
    }
    const char *arg = command + wordLength;
    return toRun->handler(arg, sender);
}

// UDP server thread: receives one command per packet and replies
static void *udpThreadFn(void *arg)
{
    (void)arg;
    char command[MAX_PACKET_SIZE + 1];

    while (atomic_load(&isRunning)) {
        struct sockaddr_in sender;
        socklen_t senderLength = sizeof(sender);
        ssize_t numBytes = recvfrom(socketFd, command, MAX_PACKET_SIZE, NO_FLAGS,
                                    (struct sockaddr *)&sender, &senderLength);
        if (numBytes < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                perror("UDP receive failed");
            }
            continue;
        }
        command[numBytes] = '\0';
        if (!handleIncomingCommand(command, &sender)) {
            atomic_store(&isRunning, false);
        }
    }
    return NULL;
}

void UDP_init(void)
{
    if (isInitialized) {
        return;
    }
    openSocket();
    atomic_store(&isRunning, true);
    int err = pthread_create(&udpThread, NULL, udpThreadFn, NULL);
    if (err != 0) {
        fprintf(stderr, "Unable to create UDP thread: %s\n", strerror(err));
        exit(EXIT_FAILURE);
    }
    isInitialized = true;
}

void UDP_cleanup(void)
{
    if (!isInitialized) {
        return;
    }
    atomic_store(&isRunning, false);
    pthread_join(udpThread, NULL);
    close(socketFd);
    socketFd = -1;
    isInitialized = false;
}
