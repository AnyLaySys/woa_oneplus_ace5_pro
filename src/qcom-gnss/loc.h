#pragma once
#define NOMINMAX
#include <windows.h>
typedef LONG NTSTATUS;
#include <winioctl.h>
#include <gnssdriver.h>
extern "C" {
#include "../qcom-modem/proto.h"
}

NTSTATUS QcomGnssPosition(const QCOM_QMI_MSG &message,UCHAR session,GNSS_FIXDATA *fix);
NTSTATUS QcomGnssSatellites(const QCOM_QMI_MSG &message,GNSS_FIXDATA_SATELLITE *satellites);
NTSTATUS QcomGnssUsedSatellites(const QCOM_QMI_MSG &message,GNSS_FIXDATA_SATELLITE *satellites);
