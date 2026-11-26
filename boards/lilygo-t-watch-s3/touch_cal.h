#pragma once
#include <globals.h>

// Linear touch calibration and tap filtering for the T-Watch-S3 (FT6336)

// Calibrated, filtered read in screen coordinates. Returns true on a new tap and then repeats
// while the finger stays down; while LongPress is set it returns true on every read.
bool watchTouchRead(BruceTouchPoint &out);

// Five point calibration, saved in NVS. Gives up (keeping the old values) after 20 s without a touch
void calibrateWatchTouch();

// Starts the calibration when none is stored yet (first boot)
void calibrateWatchTouchIfMissing();
