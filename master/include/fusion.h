// fusion.h
// Groups the nodes' reports of one sound and locates it.
// Reports arriving within FUSION_WINDOW_MS of the first belong to the same
// sound. A group closes when every node has reported, a node reports twice, or
// the window runs out; it then becomes one dashboard fix (located if two lines
// crossed, see locate.h).
// Grouping uses arrival time at the master, not t_event_ns, so it doesn't need
// synced clocks. Sound crosses a 2 m triangle in ~6 ms, so the window mostly
// covers detection and network delay.
#ifndef FUSION_H
#define FUSION_H

#include <stdint.h>

#define FUSION_WINDOW_MS 150

// Starts the thread that closes groups when their window runs out.
// Call Dashboard_init() first.
void Fusion_init(void);

// Closes any open group and stops the thread
void Fusion_cleanup(void);

// Drops the reports collected so far without making a fix (used when switching
// between demo and live data).
void Fusion_reset(void);

// Adds one node's report. nodeId must be in the layout (others only show in the
// node table). theta is as reported (tdoa.h convention); confidence (0 to 1)
// weights the line.
void Fusion_addEvent(uint16_t nodeId, float thetaDeg, float confidence, uint16_t flags);

#endif
