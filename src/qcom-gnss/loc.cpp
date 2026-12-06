#include "loc.h"
#include <cmath>
#include <cstring>
#include <ntstatus.h>

template<class T> static bool Read(const QCOM_QMI_TLV &tlv,T *value) {
    if(tlv.Len!=sizeof(T))return false;
    memcpy(value,tlv.Val,sizeof(T));return true;
}

static ULONG Accuracy(float value) {
    return std::isfinite(value)&&value>=0&&static_cast<double>(value)<MAXDWORD?static_cast<ULONG>(std::ceil(value)):MAXDWORD;
}

NTSTATUS QcomGnssPosition(const QCOM_QMI_MSG &message,UCHAR session,GNSS_FIXDATA *fix) {
    if(message.Flags!=QCOM_QMI_INDICATION||message.MsgId!=0x24)return STATUS_DATA_ERROR;
    *fix={};fix->Size=sizeof(*fix);fix->Version=GNSS_DRIVER_VERSION_4;
    auto &basic=fix->BasicData;auto &accuracy=fix->AccuracyData;
    basic.Size=sizeof(basic);basic.Version=GNSS_DRIVER_VERSION_4;
    accuracy.Size=sizeof(accuracy);accuracy.Version=GNSS_DRIVER_VERSION_4;
    accuracy.HorizontalAccuracy=accuracy.HorizontalErrorMajorAxis=accuracy.HorizontalErrorMinorAxis=MAXDWORD;
    accuracy.AltitudeAccuracy=accuracy.SpeedAccuracy=accuracy.HeadingAccuracy=MAXDWORD;
    fix->SatelliteData.Size=sizeof(fix->SatelliteData);fix->SatelliteData.Version=GNSS_DRIVER_VERSION_4;
    dm_u32 cursor=0,status=MAXDWORD,technology=1,fields=0;
    dm_u64 utc=0;UCHAR id=0;QCOM_QMI_TLV tlv;
    while(QcomQmiTlvNext(message.Tlvs,message.TlvLen,&cursor,&tlv)) {
        float value=0;UCHAR confidence=0;
        switch(tlv.Type) {
        case 1: if(!Read(tlv,&status))return STATUS_DATA_ERROR;fields|=1;break;
        case 2: if(!Read(tlv,&id))return STATUS_DATA_ERROR;fields|=2;break;
        case 0x10: if(!Read(tlv,&basic.Latitude))return STATUS_DATA_ERROR;fields|=4;break;
        case 0x11: if(!Read(tlv,&basic.Longitude))return STATUS_DATA_ERROR;fields|=8;break;
        case 0x12: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.HorizontalAccuracy=Accuracy(value);break;
        case 0x13: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.HorizontalErrorMinorAxis=Accuracy(value);break;
        case 0x14: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.HorizontalErrorMajorAxis=Accuracy(value);break;
        case 0x15: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.HorizontalErrorAngle=Accuracy(value);break;
        case 0x16: if(!Read(tlv,&confidence)||confidence>100)return STATUS_DATA_ERROR;accuracy.HorizontalConfidence=confidence;break;
        case 0x18: if(!Read(tlv,&value)||!std::isfinite(value)||value<0)return STATUS_DATA_ERROR;basic.Speed=value;break;
        case 0x19: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.SpeedAccuracy=Accuracy(value);break;
        case 0x1B: if(!Read(tlv,&value)||!std::isfinite(value))return STATUS_DATA_ERROR;basic.Altitude=value;break;
        case 0x1C: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.AltitudeAccuracy=Accuracy(value);break;
        case 0x1D: if(!Read(tlv,&confidence)||confidence>100)return STATUS_DATA_ERROR;accuracy.AltitudeConfidence=confidence;break;
        case 0x20: if(!Read(tlv,&value)||!std::isfinite(value)||value<0||value>=360)return STATUS_DATA_ERROR;basic.Heading=value;break;
        case 0x21: if(!Read(tlv,&value))return STATUS_DATA_ERROR;accuracy.HeadingAccuracy=Accuracy(value);break;
        case 0x23: if(!Read(tlv,&technology))return STATUS_DATA_ERROR;break;
        case 0x24:
            if(tlv.Len!=12)return STATUS_DATA_ERROR;
            for(ULONG i=0;i<3;i++) {
                memcpy(&value,tlv.Val+i*4,4);
                if(!std::isfinite(value)||value<0)return STATUS_DATA_ERROR;
                if(i==0)accuracy.PositionDilutionOfPrecision=value;
                else if(i==1)accuracy.HorizontalDilutionOfPrecision=value;
                else accuracy.VerticalDilutionOfPrecision=value;
            }break;
        case 0x25: if(!Read(tlv,&utc))return STATUS_DATA_ERROR;fields|=16;break;
        }
    }
    if(cursor!=message.TlvLen||(fields&3)!=3)return STATUS_DATA_ERROR;
    if(id!=session)return STATUS_PENDING;
    if(status==1||!(technology&1))return STATUS_PENDING;
    if(status==3)return STATUS_IO_TIMEOUT;
    if(status==6)return STATUS_DEVICE_NOT_READY;
    if(status==7)return STATUS_ACCESS_DENIED;
    if(status!=0)return STATUS_UNSUCCESSFUL;
    if(fields!=31||!std::isfinite(basic.Latitude)||!std::isfinite(basic.Longitude)||
       basic.Latitude< -90||basic.Latitude>90||basic.Longitude< -180||basic.Longitude>180||
       utc<946684800000ULL||utc>4102444800000ULL)return STATUS_DATA_ERROR;
    if(accuracy.HorizontalAccuracy==MAXDWORD)accuracy.HorizontalAccuracy=accuracy.HorizontalErrorMajorAxis;
    if(accuracy.HorizontalAccuracy==MAXDWORD||!accuracy.HorizontalConfidence)return STATUS_DATA_ERROR;
    ULARGE_INTEGER time;time.QuadPart=utc*10000ULL+116444736000000000ULL;
    fix->FixTimeStamp={time.LowPart,time.HighPart};fix->FixStatus=STATUS_SUCCESS;
    fix->FixLevelOfDetails=GNSS_FIXDETAIL_BASIC|GNSS_FIXDETAIL_ACCURACY;
    return STATUS_SUCCESS;
}

NTSTATUS QcomGnssSatellites(const QCOM_QMI_MSG &message,GNSS_FIXDATA_SATELLITE *satellites) {
    if(message.Flags!=QCOM_QMI_INDICATION||message.MsgId!=0x25)return STATUS_DATA_ERROR;
    GNSS_FIXDATA_SATELLITE data={};data.Size=sizeof(data);data.Version=GNSS_DRIVER_VERSION_4;
    dm_u32 cursor=0;QCOM_QMI_TLV tlv;const UCHAR *list=nullptr;ULONG count=0,stride=0;
    while(QcomQmiTlvNext(message.Tlvs,message.TlvLen,&cursor,&tlv))if(tlv.Type==0x10||tlv.Type==0x11) {
        ULONG step=tlv.Type==0x10?28u:29u;
        if(!tlv.Len||tlv.Len!=1+static_cast<ULONG>(tlv.Val[0])*step)return STATUS_DATA_ERROR;
        if(!list||tlv.Type==0x11){list=tlv.Val+1;count=tlv.Val[0];stride=step;}
    }
    if(cursor!=message.TlvLen)return STATUS_DATA_ERROR;
    for(ULONG i=0;i<count;i++) {
        const UCHAR *entry=list+i*stride;ULONG valid=0,system=0;USHORT id=0;
        memcpy(&valid,entry,4);memcpy(&system,entry+4,4);memcpy(&id,entry+8,2);
        if((valid&3)!=3||!id||!system)continue;
        if(system==2&&id<=64)id+=300;
        else if((system==4||system==6)&&id<=63)id+=200;
        else if(system==5&&id<=32)id+=64;
        else if(system==7&&id<=8)id+=192;
        else if(system==8&&id<=14)id+=400;
        float elevation=0,azimuth=0,signal=0;
        memcpy(&elevation,entry+16,4);memcpy(&azimuth,entry+20,4);memcpy(&signal,entry+24,4);
        if((valid&0x20)&&(!std::isfinite(elevation)||elevation< -90||elevation>90))return STATUS_DATA_ERROR;
        if((valid&0x40)&&(!std::isfinite(azimuth)||azimuth<0||azimuth>360))return STATUS_DATA_ERROR;
        if((valid&0x80)&&(!std::isfinite(signal)||signal<0||signal>100))return STATUS_DATA_ERROR;
        ULONG index=0;
        while(index<data.SatelliteCount&&data.SatelliteArray[index].SatelliteId!=id)index++;
        if(index==data.SatelliteCount) {
            if(index==GNSS_MAXSATELLITE)continue;
            data.SatelliteCount++;
        }
        auto &satellite=data.SatelliteArray[index];satellite.SatelliteId=id;
        if(valid&0x20)satellite.Elevation=elevation;
        if(valid&0x40)satellite.Azimuth=azimuth;
        if(valid&0x80)satellite.SignalToNoiseRatio=std::fmax(satellite.SignalToNoiseRatio,signal);
    }
    *satellites=data;return STATUS_SUCCESS;
}

NTSTATUS QcomGnssUsedSatellites(const QCOM_QMI_MSG &message,GNSS_FIXDATA_SATELLITE *satellites) {
    if(message.Flags!=QCOM_QMI_INDICATION||message.MsgId!=0x24)return STATUS_DATA_ERROR;
    dm_u32 cursor=0;QCOM_QMI_TLV tlv;bool found=false;
    for(ULONG i=0;i<satellites->SatelliteCount&&i<GNSS_MAXSATELLITE;i++)satellites->SatelliteArray[i].UsedInPositiong=FALSE;
    while(QcomQmiTlvNext(message.Tlvs,message.TlvLen,&cursor,&tlv))if(tlv.Type==0x2c) {
        if(found||!tlv.Len||tlv.Len!=1+static_cast<ULONG>(tlv.Val[0])*2)return STATUS_DATA_ERROR;
        found=true;
        for(ULONG j=0;j<tlv.Val[0];j++) {
            USHORT id;memcpy(&id,tlv.Val+1+j*2,2);
            for(ULONG i=0;i<satellites->SatelliteCount&&i<GNSS_MAXSATELLITE;i++)
                if(satellites->SatelliteArray[i].SatelliteId==id)satellites->SatelliteArray[i].UsedInPositiong=TRUE;
        }
    }
    return cursor==message.TlvLen?STATUS_SUCCESS:STATUS_DATA_ERROR;
}

