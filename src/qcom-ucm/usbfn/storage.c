#include "mtp.h"
#include <ntdddisk.h>

typedef struct {
    HANDLE file;
    ULONG sector,blocks,sense;
    BOOLEAN ro,ejected;
} UNIT;

static UNIT Units[16];
ULONG UnitCount;
SETTINGS Settings;

void ResetUnits(void)
{
    for(ULONG i=0;i<UnitCount;i++){
        Units[i].ejected=FALSE;
        Units[i].sense=0;
    }
}

void Unmount(void)
{
    while(UnitCount)ZwClose(Units[--UnitCount].file);
    RtlZeroMemory(&Settings,sizeof(Settings));
}

static NTSTATUS OpenUnit(UNIT *u,ULONG mode,ULONG gib,PCWSTR path)
{
    BOOLEAN raw=mode==VOLUMES;
    WCHAR name[1040];
    if(path[0]<L'A'||path[0]>L'Z'||path[1]!=L':'||
        (raw?path[2]!=0:path[2]!=L'\\'))return STATUS_INVALID_PARAMETER;
    NTSTATUS st=RtlStringCchPrintfW(name,RTL_NUMBER_OF(name),L"\\GLOBAL??\\%s",path);
    if(!NT_SUCCESS(st))return st;
    UNICODE_STRING nt;
    OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&nt,name);
    InitializeObjectAttributes(&oa,&nt,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE|OBJ_FORCE_ACCESS_CHECK,NULL,NULL);
    IO_STATUS_BLOCK io;
    BOOLEAN create=mode==IMAGE&&gib;
    u->ro=mode==OPTICAL||(raw&&path[0]==RtlUpcaseUnicodeChar(SharedUserData->NtSystemRoot[0]));
retry:
    st=ZwCreateFile(&u->file,SYNCHRONIZE|FILE_READ_DATA|FILE_READ_ATTRIBUTES|(u->ro?0:FILE_WRITE_DATA),
        &oa,&io,NULL,FILE_ATTRIBUTE_NORMAL,raw?FILE_SHARE_READ|FILE_SHARE_WRITE:0,
        create?FILE_CREATE:FILE_OPEN,FILE_SYNCHRONOUS_IO_NONALERT|FILE_NON_DIRECTORY_FILE|
        (u->ro?0:FILE_WRITE_THROUGH),NULL,0);
    if(NT_SUCCESS(st)&&raw&&!u->ro){
        st=ZwFsControlFile(u->file,NULL,NULL,NULL,&io,FSCTL_LOCK_VOLUME,NULL,0,NULL,0);
        if(!NT_SUCCESS(st))ZwClose(u->file);
    }
    if(!NT_SUCCESS(st)){
        if(raw&&!u->ro){u->ro=TRUE;goto retry;}
        return st;
    }
    LONGLONG size=0;
    if(raw){
        DISK_GEOMETRY geometry;
        st=ZwDeviceIoControlFile(u->file,NULL,NULL,NULL,&io,IOCTL_DISK_GET_DRIVE_GEOMETRY,
            NULL,0,&geometry,sizeof(geometry));
        if(NT_SUCCESS(st)){
            u->sector=geometry.BytesPerSector;
            st=ZwDeviceIoControlFile(u->file,NULL,NULL,NULL,&io,IOCTL_DISK_GET_LENGTH_INFO,NULL,0,&size,sizeof(size));
        }
    }else{
        u->sector=mode==OPTICAL?2048:512;
        if(create){
            size=(LONGLONG)gib<<30;
            st=ZwSetInformationFile(u->file,&io,&size,sizeof(size),FileEndOfFileInformation);
        }else{
            FILE_STANDARD_INFORMATION info;
            st=ZwQueryInformationFile(u->file,&io,&info,sizeof(info),FileStandardInformation);
            if(NT_SUCCESS(st))size=info.EndOfFile.QuadPart;
        }
    }
    if(NT_SUCCESS(st)){
        if((u->sector!=512&&u->sector!=2048&&u->sector!=4096)||size<=0||size%u->sector||
            size/u->sector>MAXULONG)st=STATUS_INVALID_PARAMETER;
        else u->blocks=(ULONG)(size/u->sector);
    }
    if(!NT_SUCCESS(st))ZwClose(u->file);
    return st;
}

NTSTATUS Mount(ULONG mode,ULONG gib,PWCHAR path)
{
    NTSTATUS st=STATUS_INVALID_PARAMETER;
    if(gib>1024||!*path)return st;
    do{
        if(UnitCount==RTL_NUMBER_OF(Units)||(UnitCount&&*path<=path[-1])){st=STATUS_INVALID_PARAMETER;break;}
        WCHAR letter[]={*path,L':',0};
        UNIT *u=&Units[UnitCount];
        st=OpenUnit(u,mode,gib,mode==VOLUMES?letter:path);
        if(!NT_SUCCESS(st))break;
        if(u->ro)Settings.flags|=1u<<UnitCount;
        UnitCount++;
    }while(mode==VOLUMES&&*++path);
    if(!NT_SUCCESS(st))Unmount();
    return st;
}

static ULONG Be32(PUCHAR p)
{
    return RtlUlongByteSwap(*(UNALIGNED ULONG *)p);
}

static void Put32(PUCHAR p,ULONG value)
{
    *(UNALIGNED ULONG *)p=RtlUlongByteSwap(value);
}

BOOLEAN Storage(PORT *port,PUCHAR data)
{
    PUCHAR cbw=data+2*MTP_CHUNK,c=cbw+15;
    if(Transfer(port,cbw,512,RxCommand)!=31||*(ULONG *)cbw!=0x43425355||
        !cbw[14]||cbw[14]>16)return FALSE;
    ULONG left=*(ULONG *)(cbw+8),index=cbw[13],error=0,n=0,tail=0;
    BOOLEAN input=cbw[12]==128,cd=Settings.mode==OPTICAL;
    UNIT *u=&Units[index<UnitCount?index:0];
    IO_STATUS_BLOCK io;
    RtlZeroMemory(data,256);
    if(index>=UnitCount)error=0x052500;
    else if(u->ejected&&c[0]!=3&&c[0]!=18&&c[0]!=27&&c[0]!=160)error=0x023a00;
    else switch(c[0]){
    case 0:case 0x1e:break;
    case 3:
        data[0]=0x70;data[2]=(UCHAR)(u->sense>>16);data[7]=10;
        data[12]=(UCHAR)(u->sense>>8);data[13]=(UCHAR)u->sense;
        u->sense=0;n=min(18u,c[4]);break;
    case 0xa0:
        data[3]=(UCHAR)(UnitCount*8);
        for(UCHAR i=0;i<UnitCount;i++)data[9+8*i]=i;
        n=8+data[3];break;
    case 0x12:
        data[0]=cd?5:0;
        if(c[1]&1){
            data[1]=c[2];
            if(!c[2]){data[3]=2;data[5]=128;n=6;}
            else if(c[2]==128){
                RtlStringCchPrintfA((PCHAR)data+4,35,"%ws%02X",DeviceSerial,index);
                data[3]=34;n=38;
            }else error=0x052400;
        }else{
            data[1]=128;data[2]=5;data[3]=2;data[4]=31;
            RtlStringCchPrintfA((PCHAR)data+8,25,cd?"%-8.8ws%.9ws CD-ROM":"%-8.8ws%.11ws Disk",Manufacturer,Model);
            SIZE_T end=strlen((PCHAR)data+8)+8;
            RtlFillMemory(data+end,32-end,' ');
            RtlCopyMemory(data+32,"1.00",4);
            n=36;
        }
        n=min(n,c[4]);break;
    case 0x1b:case 0x35:
        if(!u->ro&&!NT_SUCCESS(ZwFlushBuffersFile(u->file,&io)))error=0x030c00;
        else if(c[0]==0x1b&&(c[4]&2))u->ejected=!(c[4]&1);
        break;
    case 0x1a:case 0x5a:{
        BOOLEAN wide=c[0]==0x5a;
        ULONG page=c[2]&63;
        n=wide?8:4;
        if(u->ro)data[wide?3:2]=128;
        if(page==63||page==(cd?42u:8u)){
            data[n]=cd?42:8;data[n+1]=18;
            if(cd)data[n+6]=0x29;
            n+=20;
        }else if(page)error=0x052400;
        data[wide?1:0]=(UCHAR)(n-(wide?2:1));
        break;
    }
    case 0x23:
        data[3]=8;Put32(data+4,u->blocks);Put32(data+8,0x02000000|u->sector);n=12;break;
    case 0x25:
        Put32(data,u->blocks-1);Put32(data+4,u->sector);n=8;break;
    case 0x43:{
        ULONG format=c[2]&15;
        if(!cd||format>1){error=0x052400;break;}
        BOOLEAN lead=c[6]==0xaa;
        n=format==1||lead?12:20;
        data[1]=(UCHAR)(n-2);data[2]=data[3]=1;
        for(ULONG i=4;i<n;i+=8){
            data[i+1]=0x14;data[i+2]=lead?0xaa:1;
            ULONG address=lead?u->blocks:0;
            if(c[1]&2){
                address+=150;
                data[i+5]=(UCHAR)(address/4500);
                data[i+6]=(UCHAR)(address/75%60);
                data[i+7]=(UCHAR)(address%75);
            }else Put32(data+i+4,address);
            lead=TRUE;
        }
        break;
    }
    case 0x46:
        if(!cd)error=0x052000;
        else{data[3]=4;data[7]=8;n=8;}
        break;
    case 0x28:case 0x2a:case 0xa8:case 0xaa:case 0x88:case 0x8a:{
        BOOLEAN read=!(c[0]&2),wide=c[0]==0x88||c[0]==0x8a;
        ULONG lba=Be32(c+(wide?6:2));
        ULONG length=c[0]<128?((ULONG)c[7]<<8)|c[8]:Be32(c+(wide?10:6));
        if(!read&&u->ro)error=0x072700;
        else if((wide&&Be32(c+2))||lba>u->blocks||length>u->blocks-lba)error=0x052100;
        else if(read!=input||(ULONGLONG)length*u->sector!=left)error=0x052400;
        else{
            LARGE_INTEGER offset;
            offset.QuadPart=(LONGLONG)lba*u->sector;
            while(left){
                ULONG size=min(left,MTP_CHUNK);
                if(read&&(!NT_SUCCESS(ZwReadFile(u->file,NULL,NULL,NULL,&io,data,size,&offset,NULL))||
                    io.Information!=size)){error=0x031100;break;}
                if(read&&size==left){tail=size;left=0;break;}
                if(Transfer(port,data,size,read?Tx:Rx)!=(LONG)size)return FALSE;
                left-=size;
                if(!read&&(!NT_SUCCESS(ZwWriteFile(u->file,NULL,NULL,NULL,&io,data,size,&offset,NULL))||
                    io.Information!=size)){error=0x030c00;break;}
                offset.QuadPart+=size;
            }
        }
        break;
    }
    default:error=0x052000;break;
    }
    if(left){
        if(input&&n&&!error){
            n=min(left,n);
            if(Transfer(port,data,n,n<left?TxEnd:Tx)!=(LONG)n)return FALSE;
            left-=n;
        }else{
            if(!error)error=0x052400;
            if(input)RtlZeroMemory(data,MTP_CHUNK);
            for(ULONG rest=left;rest;rest-=n){
                n=min(rest,MTP_CHUNK);
                if(Transfer(port,data,n,input?Tx:Rx)!=(LONG)n)return FALSE;
            }
        }
    }
    if(error)u->sense=error;
    cbw[3]='S';*(ULONG *)(cbw+8)=left;cbw[12]=error!=0;
    RtlCopyMemory(data+tail,cbw,13);
    return Transfer(port,data,tail+13,Tx)==(LONG)(tail+13);
}
