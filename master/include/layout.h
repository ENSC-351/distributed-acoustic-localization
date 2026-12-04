// layout.h
// Where the nodes sit on the map: from a layout file (master/layout.txt), or a
// built-in equilateral triangle with every node facing the centre.
// Map units are metres, x right, y up (any origin; the GUI centres on the
// nodes). Angles are degrees CCW from +x. A node's heading is its broadside
// direction (straight out of the front of the mic pair).
// The DSP (dsp/include/dsp/tdoa.h) reports theta: 0 = broadside, positive
// toward mic B. Seen from above, facing out, mic B is on the right, so
// map bearing = heading - theta. Mount every node that way round.
#ifndef LAYOUT_H
#define LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

#define LAYOUT_MAX_NODES 8   // most nodes a layout file can list
#define LAYOUT_MARGIN_M 0.5f  // built-in triangle only: gap from the origin to its bottom-left node
#define LAYOUT_SIDE_M 2.0f  // built-in triangle only: distance between nodes (use a layout file for the real setup)

// One node's place on the map
typedef struct {
    uint16_t id;
    float x;
    float y;
    float headingDeg;
} LayoutNode;

// Returns the node at index 0 .. Layout_count()-1.
const LayoutNode *Layout_getByIndex(int index);

// Returns the node with this protocol node_id, or NULL if it isn't in the layout.
const LayoutNode *Layout_getById(uint16_t nodeId);

// Converts a node's reported theta to a map bearing (degrees CCW from +x,
// wrapped to (-180, 180]).
float Layout_thetaToBearingDeg(const LayoutNode *node, float thetaDeg);

// Inverse of Layout_thetaToBearingDeg() (used by the demo source).
float Layout_bearingToThetaDeg(const LayoutNode *node, float bearingDeg);

// Wraps an angle in degrees to (-180, 180].
float Layout_wrapDeg(float angleDeg);

// Loads node positions from a file, replacing the built-in triangle. One node
// per line: "<id> <x m> <y m> <heading deg>"; '#' starts a comment.
// Returns false (keeping the built-in triangle) if it can't be read or is empty.
bool Layout_load(const char *path);

// Number of nodes in the layout.
int Layout_count(void);

#endif
