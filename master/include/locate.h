// locate.h
// Finds the source from two or more direction lines (each starts at a node and
// points along its bearing). Returns the point with the smallest weighted sum
// of squared perpendicular distances to the lines (least squares); with two
// lines that's their crossing. Pure math, no state.
#ifndef LOCATE_H
#define LOCATE_H

#include <stdbool.h>

// One direction line
typedef struct {
    float x;            // where the line starts (node position), metres
    float y;
    float bearingDeg;   // map bearing, degrees CCW from +x
    float weight;       // > 0; the node's confidence
} LocateLine;

// Result of an intersection
typedef struct {
    float x;
    float y;
    float rmsM;         // weighted RMS distance from the point to the lines, metres
    bool isInFront;     // point is in front of every node (not behind any of them)
} LocateResult;

// Least-squares intersection of numLines lines. Fills result and returns true,
// or returns false if there are fewer than 2 lines or they're (nearly) parallel.
bool Locate_intersect(const LocateLine *lines, int numLines, LocateResult *result);

#endif
