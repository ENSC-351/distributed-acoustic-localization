// dashboard.h
// Thread-safe snapshot of what the master knows, for the web GUI.
// Networking (or the demo source) and fusion write into it; the UDP server
// reads it as JSON. Coordinates and angles follow layout.h.
// A "fix" is one sound: the nodes' direction lines for it and, if at least two
// crossed, the estimated position. The last DASHBOARD_FIX_HISTORY are kept.
#ifndef DASHBOARD_H
#define DASHBOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DASHBOARD_MAX_NODES 8
#define DASHBOARD_FIX_HISTORY 10

// One node's direction line within a fix
typedef struct {
    uint16_t nodeId;
    float thetaDeg;     // as the node reported it
    float bearingDeg;   // on the map (layout.h)
    float confidence;
} DashboardBearing;

// One sound, as fused from the nodes' reports
typedef struct {
    int numBearings;
    DashboardBearing bearings[DASHBOARD_MAX_NODES];
    bool hasPosition;   // false if fewer than 2 lines or they were parallel
    float x;
    float y;
    float rmsM;         // spread: RMS distance from the point to the lines
    bool isInFront;     // point is in front of every node that reported
} DashboardFix;

// Starts empty (no nodes, no fixes). isDemo marks the data as synthetic (a
// badge on the page).
void Dashboard_init(bool isDemo);

// Frees the dashboard
void Dashboard_cleanup(void);

// Switches between demo and live data. Forgets the recent fixes and event
// counts so the two never mix; node positions and link states are kept. In demo
// mode every node shows as up.
void Dashboard_setDemo(bool isDemo);

// True while the page is showing demo data.
bool Dashboard_isDemo(void);

// Adds a node or moves it. headingDeg is its broadside direction, degrees CCW
// from +x. Returns false if the table is full or nodeId is 0.
bool Dashboard_setNodePose(uint16_t nodeId, float x, float y, float headingDeg);

// Marks a node connected or disconnected
void Dashboard_setNodeConnected(uint16_t nodeId, bool isConnected);

// Records that a message (any type) arrived from a node
void Dashboard_touchNode(uint16_t nodeId);

// Records a node's latest estimate for the node table (theta as reported,
// confidence 0 to 1, PROTO_EVENT_* flags as received).
void Dashboard_recordEvent(uint16_t nodeId, float thetaDeg, float confidence, uint16_t flags);

// Adds a fix to the history; the dashboard numbers and timestamps it
void Dashboard_addFix(const DashboardFix *fix);

// Writes the whole state as one line of JSON into buffer (always terminated).
// Returns false if it didn't fit (buffer then holds "{}").
bool Dashboard_toJson(char *buffer, size_t size);

#endif
