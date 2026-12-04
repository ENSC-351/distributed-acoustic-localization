// udp.h
// UDP server on port 12345 for the web GUI (ported from Assignment 3).
// One command per packet, one reply each (case-insensitive):
//   status            the dashboard as one line of JSON
//   sound             demo mode only: make a sound now
//   mode demo|live    switch the page's data source
//   help              the list of commands
//   stop              reply, then stop the master
// Only the Node.js server on the same board is meant to talk to it.
#ifndef UDP_H
#define UDP_H

#define UDP_PORT 12345

// Opens the socket and starts the server thread.
void UDP_init(void);

// Stops the server thread and closes the socket (safe even after "stop").
void UDP_cleanup(void);

#endif
