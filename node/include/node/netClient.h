#ifndef NET_CLIENT_H
#define NET_CLIENT_H

#include <stdint.h>

// Network client: keeps a TCP connection to the master and sends it the DSP's
// events. While disconnected it retries every second and drops events.
// If another node has the same ID, it calls Shutdown_request() (ending the
// whole program).

// Starts the networking thread (only one per node). nodeId must be unique and
// port must match the master's. Exits if pMasterIp isn't a valid IPv4 address.
void NetClient_init(uint16_t nodeId, const char *pMasterIp, uint16_t port);

// Stops the networking thread, saying BYE first if connected so the master
// doesn't wait for a timeout.
void NetClient_cleanup(void);

#endif
