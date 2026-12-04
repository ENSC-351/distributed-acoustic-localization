// demo_source.h
// Made-up sounds for the web GUI's Demo mode (no nodes needed).
// Every DEMO_PERIOD_MS (or on DemoSource_trigger()) a sound happens at a random
// spot, mostly inside the nodes. Each node "hears" it with a few degrees of
// noise and a random network delay, and sometimes misses it. Reports go through
// Fusion_addEvent() like real EVENTs, so only the input is fake. The true
// positions are printed to stdout for comparison.
#ifndef DEMO_SOURCE_H
#define DEMO_SOURCE_H

#include <stdbool.h>

#define DEMO_PERIOD_MS 3000

// Switches between demo data and the live nodes: starts or stops the demo
// thread and clears the fixes (Dashboard_setDemo()). Safe from any thread;
// switching to the current mode does nothing.
// Call Dashboard_init() and Fusion_init() first.
void DemoSource_setEnabled(bool isEnabled);

// Stops and joins the demo thread if it is running.
void DemoSource_cleanup(void);

// Makes a sound happen now. Returns false if demo mode is off.
bool DemoSource_trigger(void);

#endif
