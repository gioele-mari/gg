#pragma once
#include "hal/device.h"
#include <globals.h>

// Linear touch calibration and tap filtering for the T-Watch-S3 (FT6336)

// Calibrated, filtered read in screen coordinates. Returns true once per new tap;
// while LongPress is set it keeps returning true for as long as the finger stays down.
bool watchTouchRead(const DeviceTouch &cfg, BruceTouchPoint &out);

// Five point calibration, saved in NVS. Gives up (keeping the old values) after 20 s without a touch
void calibrateWatchTouch();

// Starts the calibration when none is stored yet (first boot)
void calibrateWatchTouchIfMissing();
