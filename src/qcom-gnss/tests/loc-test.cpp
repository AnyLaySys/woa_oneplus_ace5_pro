#include "../nmea.h"
#include <ntstatus.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <limits>

static ULONG failures,checks;

static void Check(bool value,const char *name) {
    checks++;if(!value){printf("FAIL %s\n",name);failures++;}
}

static QCOM_QMI_MSG Message(UCHAR *bytes,dm_u32 length) {
    QcomQmiFinish(bytes,length);QCOM_QMI_MSG message={};
    Check(QcomQmiDecode(bytes,length,&message)!=0,"QMI framing");return message;
}

static GNSS_FIXDATA Position(dm_u32 technology=1,dm_u32 state=0) {
    UCHAR bytes[512],session=7,confidence=68;dm_u64 utc=1796430000000ULL;
    dm_u32 length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x24);
    double latitude=0,longitude=0;float accuracy=5.2f,dop[]={1.5f,0.75f,1.25f};
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,1,&state,4);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,2,&session,1);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x10,&latitude,8);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x11,&longitude,8);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x12,&accuracy,4);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x16,&confidence,1);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x23,&technology,4);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x24,dop,sizeof(dop));
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x25,&utc,8);
    auto message=Message(bytes,length);GNSS_FIXDATA fix;
    auto status=QcomGnssPosition(message,session,&fix);
    if(technology!=1||state==1)Check(status==STATUS_PENDING,"cell and searching reports stay pending");
    else {
        Check(status==STATUS_SUCCESS,"valid equator position");Check(fix.AccuracyData.HorizontalAccuracy==6,"conservative accuracy");
        Check(fix.AccuracyData.PositionDilutionOfPrecision==1.5&&fix.AccuracyData.HorizontalDilutionOfPrecision==0.75&&
            fix.AccuracyData.VerticalDilutionOfPrecision==1.25,"DOP float conversion");
        Check(QcomGnssPosition(message,8,&fix)==STATUS_PENDING,"foreign session ignored");
        QcomGnssPosition(message,session,&fix);
    }
    return fix;
}

static void SatelliteTests(bool modern) {
    UCHAR bytes[512],list[1+29*2]={};list[0]=2;ULONG stride=modern?29u:28u;
    ULONG valid=0xfb,systems[]={1,5};USHORT ids[]={10,16};float elevation=52.67f,azimuth=156.78f,signal=31.5f;
    for(ULONG i=0;i<2;i++) {
        UCHAR *entry=list+1+i*stride;memcpy(entry,&valid,4);memcpy(entry+4,&systems[i],4);memcpy(entry+8,&ids[i],2);
        memcpy(entry+16,&elevation,4);memcpy(entry+20,&azimuth,4);memcpy(entry+24,&signal,4);
    }
    dm_u32 length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x25);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,modern?0x11:0x10,list,static_cast<dm_u16>(1+stride*2));
    auto message=Message(bytes,length);GNSS_FIXDATA_SATELLITE satellites;
    Check(QcomGnssSatellites(message,&satellites)==STATUS_SUCCESS,"legacy and current satellite lists");
    Check(satellites.SatelliteCount==2&&satellites.SatelliteArray[0].SatelliteId==10&&satellites.SatelliteArray[1].SatelliteId==80,"constellation IDs");
    Check(std::fabs(satellites.SatelliteArray[0].SignalToNoiseRatio-31.5)<0.01,"satellite signal");
    length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x25);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,modern?0x11:0x10,list,static_cast<dm_u16>(stride*2));
    message=Message(bytes,length);Check(QcomGnssSatellites(message,&satellites)==STATUS_DATA_ERROR,"truncated satellite list");
    valid=0x7b;memcpy(list+1,&valid,4);signal=std::numeric_limits<float>::quiet_NaN();memcpy(list+25,&signal,4);
    length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x25);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,modern?0x11:0x10,list,static_cast<dm_u16>(1+stride*2));
    message=Message(bytes,length);Check(QcomGnssSatellites(message,&satellites)==STATUS_SUCCESS,"unavailable signal field ignored");
    Check(satellites.SatelliteArray[0].SignalToNoiseRatio==0,"unknown signal not fabricated");
    memcpy(list+1+stride+4,&systems[0],4);memcpy(list+1+stride+8,&ids[0],2);
    signal=25.4f;memcpy(list+1+stride+24,&signal,4);
    length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x25);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,modern?0x11:0x10,list,static_cast<dm_u16>(1+stride*2));
    message=Message(bytes,length);
    Check(QcomGnssSatellites(message,&satellites)==STATUS_SUCCESS&&satellites.SatelliteCount==1,"frequency reports count one satellite");
    Check(std::fabs(satellites.SatelliteArray[0].SignalToNoiseRatio-25.4)<0.01,"frequency reports preserve strongest available signal");
    memcpy(list+1+stride+4,&systems[1],4);memcpy(list+1+stride+8,&ids[1],2);
    length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x25);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,modern?0x11:0x10,list,static_cast<dm_u16>(1+stride*2));
    message=Message(bytes,length);QcomGnssSatellites(message,&satellites);
    UCHAR used[]={1,80,0};length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x24);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,0x2c,used,sizeof(used));message=Message(bytes,length);
    Check(QcomGnssUsedSatellites(message,&satellites)==STATUS_SUCCESS&&satellites.SatelliteArray[1].UsedInPositiong&&
        !satellites.SatelliteArray[0].UsedInPositiong,"used satellite mapping");
}

static void NmeaTests() {
    GNSS_FIXDATA_SATELLITE satellites={};satellites.Size=sizeof(satellites);satellites.Version=GNSS_DRIVER_VERSION_4;satellites.SatelliteCount=5;
    ULONG ids[]={10,80,307,212,401};
    for(ULONG i=0;i<5;i++) {
        auto &satellite=satellites.SatelliteArray[i];satellite.SatelliteId=ids[i];satellite.Elevation=52;satellite.Azimuth=157;
        satellite.SignalToNoiseRatio=31; satellite.UsedInPositiong=TRUE;
    }
    GNSS_NMEA_DATA output[32];auto fix=Position();fix.SatelliteData=satellites;
    size_t count=QcomGnssNmeaEncode(&fix,&satellites,output,ARRAYSIZE(output));
    Check(count>=8,"position and sky sentences generated");
    Check(strstr(output[0].NmeaSentences,",0000.00000,N,00000.00000,E,1,05,")!=nullptr,"NMEA coordinates and used count");
    bool glonass=false,galileo=false,beidou=false,navic=false;
    for(size_t i=0;i<count;i++) {
        const char *sentence=output[i].NmeaSentences,*end=strchr(sentence,'*');unsigned checksum=0,expected=0;
        for(const char *p=sentence+1;end&&p<end;p++)checksum^=static_cast<unsigned char>(*p);
        Check(sentence[0]=='$'&&end&&sscanf_s(end+1,"%2x",&expected)==1&&checksum==expected,"NMEA checksum");
        Check(strlen(sentence)<=82,"standard sentence length");
        glonass|=strstr(output[i].NmeaSentences,"$GLGSV")!=nullptr;galileo|=strstr(output[i].NmeaSentences,"$GAGSV")!=nullptr;
        beidou|=strstr(output[i].NmeaSentences,"$GBGSV")!=nullptr;navic|=strstr(output[i].NmeaSentences,"$GIGSV")!=nullptr;
    }
    Check(glonass&&galileo&&beidou&&navic,"constellation talkers");
    count=QcomGnssNmeaEncode(nullptr,&satellites,output,ARRAYSIZE(output));
    Check(count>0&&strstr(output[0].NmeaSentences,",,,,,0,00,")!=nullptr,"no fix has no coordinates");
    Check(strstr(output[1].NmeaSentences,",V,")!=nullptr,"no fix RMC invalid");
    Check(QcomGnssNmeaEncode(&fix,&satellites,output,1)==1,"output capacity respected");
}

static void EmptySatelliteTests() {
    UCHAR bytes[32],assumed=0;
    dm_u32 length=QcomQmiBegin(bytes,sizeof(bytes),QCOM_QMI_INDICATION,0,0x25);
    length=QcomQmiAddTlv(bytes,sizeof(bytes),length,1,&assumed,1);
    auto message=Message(bytes,length);GNSS_FIXDATA_SATELLITE satellites={};satellites.SatelliteCount=1;
    Check(QcomGnssSatellites(message,&satellites)==STATUS_SUCCESS,"optional satellite list absent");
    Check(satellites.SatelliteCount==0&&satellites.Size==sizeof(satellites),"empty report clears old satellites");
    bytes[length++]=0x11;message=Message(bytes,length);
    Check(QcomGnssSatellites(message,&satellites)==STATUS_DATA_ERROR,"truncated optional TLV rejected");
}

int main() {
    Position();Position(2);Position(1,1);SatelliteTests(false);SatelliteTests(true);EmptySatelliteTests();NmeaTests();
    printf("checks=%lu failures=%lu\n",checks,failures);return failures?1:0;
}
