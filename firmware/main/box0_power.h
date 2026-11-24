/* BOX0 battery gauge adapter for the 240×240 status bar. */
#pragma once

#include <stdbool.h>

/* Configure the battery divider gate, charge detect input, and ADC sampler. */
void box0_power_init(void);

/* Latest smoothed battery percentage, or -1 while no valid sample exists. */
int box0_power_level(void);

/* True while the board reports external power / charging on CHRG_PIN. */
bool box0_power_charging(void);
