#include "nmea.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>

static bool Sentence(const CHAR *body,GNSS_NMEA_DATA *output) {
    size_t length=strlen(body);if(length+7>sizeof(output->NmeaSentences))return false;
    UCHAR checksum=0;for(size_t i=0;i<length;i++)checksum^=static_cast<UCHAR>(body[i]);
    *output={};output->Size=sizeof(*output);output->Version=GNSS_DRIVER_VERSION_4;
    return sprintf_s(output->NmeaSentences,"$%s*%02X\r\n",body,checksum)>0;
}

static ULONG Group(ULONG id) {
    if(id>=1&&id<=32)return 0;
    if(id>=120&&id<=158)return 0;
    if(id>=65&&id<=96)return 1;
    if(id>=301&&id<=364)return 2;
    if(id>=201&&id<=263)return 3;
    if(id>=193&&id<=200)return 4;
    if(id>=401&&id<=414)return 5;
    return MAXDWORD;
}

static ULONG Prn(ULONG id,ULONG group) {
    if(group==0&&id>=120)return id-87;
    if(group==2)return id-300;
    if(group==3)return id-200;
    if(group==5)return id-400;
    return id;
}

size_t QcomGnssNmeaEncode(const GNSS_FIXDATA *fix,const GNSS_FIXDATA_SATELLITE *satellites,GNSS_NMEA_DATA *sentences,size_t capacity) {
    if(!capacity)return 0;
    bool valid=fix&&fix->FixStatus>=0&&(fix->FixLevelOfDetails&GNSS_FIXDETAIL_BASIC)&&
        std::isfinite(fix->BasicData.Latitude)&&std::isfinite(fix->BasicData.Longitude);
    SYSTEMTIME utc={};FILETIME now;
    if(valid)now=fix->FixTimeStamp;else GetSystemTimeAsFileTime(&now);
    if(!FileTimeToSystemTime(&now,&utc))return 0;
    CHAR time[16],date[8],latitude[24]={},longitude[24]={},body[240];
    sprintf_s(time,"%02u%02u%02u.%02u",utc.wHour,utc.wMinute,utc.wSecond,utc.wMilliseconds/10);
    sprintf_s(date,"%02u%02u%02u",utc.wDay,utc.wMonth,utc.wYear%100);
    CHAR north='N',east='E';
    if(valid) {
        double lat=std::fabs(fix->BasicData.Latitude),lon=std::fabs(fix->BasicData.Longitude);
        double latMinutes=std::round((lat-std::floor(lat))*60*100000)/100000;
        double lonMinutes=std::round((lon-std::floor(lon))*60*100000)/100000;
        ULONG latDegrees=static_cast<ULONG>(lat),lonDegrees=static_cast<ULONG>(lon);
        if(latMinutes>=60){latDegrees++;latMinutes=0;}if(lonMinutes>=60){lonDegrees++;lonMinutes=0;}
        sprintf_s(latitude,"%02lu%08.5f",latDegrees,latMinutes);sprintf_s(longitude,"%03lu%08.5f",lonDegrees,lonMinutes);
        if(fix->BasicData.Latitude<0)north='S';if(fix->BasicData.Longitude<0)east='W';
    }
    size_t count=0;ULONG satelliteCount=satellites?std::min(satellites->SatelliteCount,static_cast<ULONG>(GNSS_MAXSATELLITE)):0;
    ULONG used=0;for(ULONG i=0;i<satelliteCount;i++)if(valid&&satellites->SatelliteArray[i].UsedInPositiong)used++;
    if(valid) {
        CHAR hdop[24]={},altitude[24]={};
        if(fix->AccuracyData.HorizontalDilutionOfPrecision>0)sprintf_s(hdop,"%.1f",fix->AccuracyData.HorizontalDilutionOfPrecision);
        if(fix->AccuracyData.AltitudeAccuracy!=MAXDWORD)sprintf_s(altitude,"%.1f",fix->BasicData.Altitude);
        sprintf_s(body,"GPGGA,%s,%s,%c,%s,%c,1,%02lu,%s,%s,M,,M,,",time,latitude,north,longitude,east,used,hdop,altitude);
    } else sprintf_s(body,"GPGGA,%s,,,,,0,00,,,M,,M,,",time);
    if(Sentence(body,&sentences[count]))count++;
    if(count==capacity)return count;
    if(valid)sprintf_s(body,"GPRMC,%s,A,%s,%c,%s,%c,%.2f,%.2f,%s,,,A",time,latitude,north,longitude,east,
        fix->BasicData.Speed*1.943844492,fix->BasicData.Heading,date);
    else sprintf_s(body,"GPRMC,%s,V,,,,,,,%s,,,N",time,date);
    if(Sentence(body,&sentences[count]))count++;
    if(count==capacity)return count;
    if(valid)sprintf_s(body,"GPVTG,%.2f,T,,M,%.2f,N,%.2f,K,A",fix->BasicData.Heading,fix->BasicData.Speed*1.943844492,fix->BasicData.Speed*3.6);
    else strcpy_s(body,"GPVTG,,T,,M,,N,,K,N");
    if(Sentence(body,&sentences[count]))count++;
    const CHAR *talkers[]={"GP","GL","GA","GB","GQ","GI"};
    for(ULONG group=0;group<ARRAYSIZE(talkers)&&count<capacity;group++) {
        ULONG indices[GNSS_MAXSATELLITE],n=0;
        for(ULONG i=0;i<satelliteCount;i++)if(Group(satellites->SatelliteArray[i].SatelliteId)==group)indices[n++]=i;
        if(!n&&group!=0)continue;
        sprintf_s(body,"%sGSA,A,%u",talkers[group],valid&&used?3u:1u);
        ULONG j=0;
        for(ULONG i=0;i<12;i++) {
            while(j<n&&(!valid||!satellites->SatelliteArray[indices[j]].UsedInPositiong))j++;
            CHAR field[16];
            if(j<n)sprintf_s(field,",%02lu",Prn(satellites->SatelliteArray[indices[j++]].SatelliteId,group));else strcpy_s(field,",");
            strcat_s(body,field);
        }
        CHAR dilution[64];
        if(valid&&fix->AccuracyData.PositionDilutionOfPrecision>0)sprintf_s(dilution,",%.1f,%.1f,%.1f",
            fix->AccuracyData.PositionDilutionOfPrecision,fix->AccuracyData.HorizontalDilutionOfPrecision,fix->AccuracyData.VerticalDilutionOfPrecision);
        else strcpy_s(dilution,",,,");strcat_s(body,dilution);
        if(Sentence(body,&sentences[count]))count++;
        ULONG pages=std::max(1ul,(n+3)/4);
        for(ULONG page=0;page<pages&&count<capacity;page++) {
            sprintf_s(body,"%sGSV,%lu,%lu,%02lu",talkers[group],pages,page+1,n);
            for(ULONG i=page*4;i<std::min(n,(page+1)*4);i++) {
                auto &satellite=satellites->SatelliteArray[indices[i]];CHAR field[64],signal[16]={};
                if(satellite.SignalToNoiseRatio>0)sprintf_s(signal,"%02ld",std::lround(satellite.SignalToNoiseRatio));
                sprintf_s(field,",%02lu,%02ld,%03ld,%s",Prn(satellite.SatelliteId,group),std::lround(satellite.Elevation),
                    std::lround(satellite.Azimuth),signal);strcat_s(body,field);
            }
            if(Sentence(body,&sentences[count]))count++;
        }
    }
    return count;
}
