#pragma once
#include "isp-gamma.h"

/* Exact shared mode11 native Gamma reference from allfour tuning roots.
   Original IQ/config/DMI packing are tested; production selection is separate. */
static inline BOOLEAN CamIspGammaNativeReference(CAM_ISP_GAMMA *output,ULONG bank) {
    static const ULONG points[65]={
        0,64,108,144,176,205,232,258,282,304,326,347,367,
        386,405,423,441,458,475,491,507,523,538,553,568,583,
        597,611,625,638,651,665,678,690,703,715,728,740,752,
        764,775,787,798,810,821,832,843,854,865,875,886,896,
        907,917,927,937,947,957,967,977,987,996,1006,1015,1023,
    };
    return CamIspGammaBuild(output,points,bank);
}

static inline BOOLEAN CamIspGammaPianoReference(CAM_ISP_GAMMA *output,ULONG bank) {
    static const ULONG points[65]={
        0,135,199,245,284,317,346,373,398,421,442,462,481,499,517,534,550,565,580,595,
        609,622,636,649,661,674,686,697,709,720,731,742,753,763,773,783,793,803,813,822,
        831,841,850,859,867,876,885,893,901,910,918,926,934,942,950,957,965,973,980,987,
        995,1002,1009,1016,1023
    };
    return CamIspGammaBuild(output,points,bank);
}
