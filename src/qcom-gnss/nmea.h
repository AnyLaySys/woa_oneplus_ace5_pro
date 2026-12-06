#pragma once
#include "loc.h"

size_t QcomGnssNmeaEncode(const GNSS_FIXDATA *fix,const GNSS_FIXDATA_SATELLITE *satellites,GNSS_NMEA_DATA *sentences,size_t capacity);
