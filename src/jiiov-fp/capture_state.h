#pragma once
#include "gpi_cycle.h"
#include "power_pulse.h"
#include "raw12.h"
typedef struct {
    JV_FRAME_STATS Scan;
    JFP_PULSE Power;
    JFP_CYCLE Cycle;
    ULONG Before[4], Io[4], Restored, Count, IdentityStatus, Phase, Polarity, Loopback, Cs, Invert;
} JFP_PAD_RESULT;
