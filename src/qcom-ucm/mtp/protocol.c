#include "mtp.h"

#define MAX_ITEMS 131072u
#define BUCKETS 8192u
#define MAX_BODY (32u*1024*1024)
#define MAX_NAMES (24u*1024*1024)
#define MAX_NAME 254
#define OK 0x2001
#define ERROR_IO 0x2002
#define BAD_HANDLE 0x2009
#define DENIED 0x200f
#define INVALID_DATA 0x2007
#define ROOT_ID(n) ((((n)+1u)<<16)|1u)

typedef struct {
    HANDLE root;
    WCHAR label[44];
    BOOLEAN readonly;
} DISK;

typedef struct {
    PWSTR name;
    ULONG parent,store,next;
    USHORT length;
    BOOLEAN folder;
    ULONGLONG size,created,uid;
} ITEM;

typedef struct {
    PUCHAR data;
    ULONG used,capacity;
    BOOLEAN failed;
} BODY;

struct _SESSION {
    PORT *port;
    PUCHAR buffer;
    ULONG id,pending,tx,count,names;
    USHORT op;
    DISK disks[26];
    ITEM *items;
    ULONG slots;
    ULONG known[BUCKETS];
    BODY body;
    WCHAR path[32768];
    DECLSPEC_ALIGN(8) UCHAR directory[MTP_CHUNK];
};

static ULONG U32(const UCHAR *b){ULONG v;RtlCopyMemory(&v,b,4);return v;}
static USHORT U16(const UCHAR *b){USHORT v;RtlCopyMemory(&v,b,2);return v;}
static void Store(PUCHAR b,ULONG v){RtlCopyMemory(b,&v,4);}
static ULONG Narrow(ULONGLONG n){return (ULONG)min(n,MAXULONG);}
static void *Pool(SIZE_T size){return ExAllocatePool2(POOL_FLAG_PAGED,size,MTP_TAG);}
static void Drop(void *p){if(p)ExFreePool(p);}
static void Close(HANDLE h){if(h)ZwClose(h);}

static void Append(BODY *b,const void *src,ULONG n)
{
    if(b->failed)return;
    if(n>MAX_BODY-b->used){b->failed=TRUE;return;}
    if(b->used+n>b->capacity){
        ULONG cap=max(512u,b->capacity);
        while(cap<b->used+n)cap*=2;
        PUCHAR p=Pool(cap);
        if(!p){b->failed=TRUE;return;}
        if(b->used)RtlCopyMemory(p,b->data,b->used);
        Drop(b->data);b->data=p;b->capacity=cap;
    }
    if(n)RtlCopyMemory(b->data+b->used,src,n);
    b->used+=n;
}
static void Byte(BODY *b,UCHAR v){Append(b,&v,1);}
static void Word(BODY *b,USHORT v){Append(b,&v,2);}
static void Put(BODY *b,ULONG v){Append(b,&v,4);}
static void Wide(BODY *b,ULONGLONG v){Append(b,&v,8);}
static void Text(BODY *b,PCWSTR name,ULONG n)
{
    Byte(b,(UCHAR)(n?n+1:0));
    if(n)Append(b,name,(n+1)*2);
}
static void String(BODY *b,PCWSTR name){Text(b,name,(ULONG)wcslen(name));}
static void Header(PUCHAR data,ULONG length,USHORT type,USHORT code,ULONG tx)
{
    Store(data,length);Store(data+4,type|((ULONG)code<<16));Store(data+8,tx);
}

static void Clear(SESSION *s)
{
    for(ULONG i=0;i<26;i++){Close(s->disks[i].root);s->disks[i].root=NULL;}
    for(ULONG i=1;i<=s->count;i++)Drop(s->items[i].name);
    Drop(s->items);s->items=NULL;
    RtlZeroMemory(s->known,sizeof(s->known));
    s->count=s->names=s->slots=s->pending=s->id=0;
}
void FreeSession(SESSION *s)
{
    if(!s)return;
    Clear(s);
    Drop(s->body.data);Drop(s);
}
SESSION *NewSession(PORT *port,PUCHAR buffer)
{
    SESSION *s=Pool(sizeof(*s));
    if(s){s->port=port;s->buffer=buffer;}
    return s;
}

static DISK *Disk(SESSION *s,ULONG store)
{
    ULONG n=store>>16;
    if(!n||n>26||(store&65535)!=1||!s->disks[n-1].root)return NULL;
    return s->disks+n-1;
}
static ITEM *Item(SESSION *s,ULONG h)
{
    return h&&h<=s->count&&s->items[h].name?&s->items[h]:NULL;
}
static USHORT Format(ITEM *f){return f->folder?0x3001:0x3000;}
static BOOLEAN Safe(PCWSTR name,ULONG chars)
{
    if(!chars||chars>MAX_NAME||name[chars-1]==L'.'||name[chars-1]==L' ')return FALSE;
    for(ULONG i=0;i<chars;i++)
        if(name[i]<32||wcschr(L"\\/:*?\"<>|",name[i]))return FALSE;
    return TRUE;
}

static HANDLE Open(HANDLE root,PWSTR path,ACCESS_MASK access,ULONG disposition,ULONG options)
{
    HANDLE h=NULL;
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES a;
    IO_STATUS_BLOCK io;
    RtlInitUnicodeString(&u,path);
    InitializeObjectAttributes(&a,&u,OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE|OBJ_FORCE_ACCESS_CHECK|
        (root?OBJ_DONT_REPARSE:0),root,NULL);
    NTSTATUS st=ZwCreateFile(&h,access|SYNCHRONIZE|FILE_READ_ATTRIBUTES,&a,&io,NULL,
        FILE_ATTRIBUTE_NORMAL,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,disposition,
        options|FILE_SYNCHRONOUS_IO_NONALERT|FILE_OPEN_REPARSE_POINT,NULL,0);
    if(!NT_SUCCESS(st))return NULL;
    FILE_BASIC_INFORMATION info;
    if(!NT_SUCCESS(ZwQueryInformationFile(h,&io,&info,sizeof(info),FileBasicInformation))||
       (info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)){ZwClose(h);return NULL;}
    return h;
}

static void Volumes(SESSION *s)
{
    for(ULONG i=0;i<26;i++){
        WCHAR path[]=L"\\GLOBAL??\\C:\\";
        path[10]=(WCHAR)(L'A'+i);
        HANDLE root=Open(NULL,path,FILE_LIST_DIRECTORY|FILE_TRAVERSE,FILE_OPEN,FILE_DIRECTORY_FILE);
        if(!root)continue;
        IO_STATUS_BLOCK io;
        FILE_FS_DEVICE_INFORMATION dev;
        if(!NT_SUCCESS(ZwQueryVolumeInformationFile(root,&io,&dev,sizeof(dev),FileFsDeviceInformation))||
           (dev.Characteristics&FILE_REMOTE_DEVICE)||
           (dev.DeviceType!=FILE_DEVICE_DISK&&dev.DeviceType!=FILE_DEVICE_DISK_FILE_SYSTEM)){
            ZwClose(root);continue;
        }
        DISK *d=&s->disks[i];d->root=root;
        d->readonly=(dev.Characteristics&FILE_READ_ONLY_DEVICE)!=0;
        WCHAR name[33]=L"Local Disk";
        PFILE_FS_VOLUME_INFORMATION v=(PVOID)s->directory;
        if(NT_SUCCESS(ZwQueryVolumeInformationFile(root,&io,v,1024,FileFsVolumeInformation))&&v->VolumeLabelLength){
            ULONG n=min(32u,v->VolumeLabelLength/2);
            RtlCopyMemory(name,v->VolumeLabel,n*2);name[n]=0;
        }
        RtlStringCchPrintfW(d->label,RTL_NUMBER_OF(d->label),L"%ws (%wc:)",name,path[10]);
    }
}

static PWSTR Path(SESSION *s,ULONG store,ULONG h)
{
    ULONG pos=32766,steps=0;
    s->path[pos]=0;
    while(h){
        ITEM *f=Item(s,h);
        if(!f||f->store!=store||++steps>1024||pos<=f->length)return NULL;
        if(steps>1)s->path[--pos]=L'\\';
        pos-=f->length;
        RtlCopyMemory(s->path+pos,f->name,f->length*2);
        h=f->parent;
    }
    return s->path+pos;
}
static HANDLE OpenItem(SESSION *s,ULONG h,ACCESS_MASK access,ULONG disposition)
{
    ITEM *f=Item(s,h);
    if(!f)return NULL;
    DISK *d=Disk(s,f->store);
    PWSTR name=Path(s,f->store,h);
    if(!d||!name)return NULL;
    return Open(d->root,name,access,disposition,f->folder?FILE_DIRECTORY_FILE:FILE_NON_DIRECTORY_FILE);
}

static ULONG *Bucket(SESSION *s,ULONG parent,PCWSTR name,ULONG length)
{
    ULONG hash=2166136261u^parent;
    for(ULONG i=0;i<length;i++)hash=(hash^name[i])*16777619u;
    return &s->known[hash%BUCKETS];
}
static void Index(SESSION *s,ULONG h)
{
    ITEM *f=&s->items[h];
    ULONG *bucket=Bucket(s,f->parent,f->name,f->length);
    f->next=*bucket;*bucket=h;
}
static void Forget(SESSION *s,ITEM *f)
{
    ULONG *link=Bucket(s,f->parent,f->name,f->length);
    while(*link && &s->items[*link]!=f)link=&s->items[*link].next;
    if(*link)*link=f->next;
    s->names-=(f->length+1u)*2;
    Drop(f->name);f->name=NULL;
}
static PWSTR CopyName(SESSION *s,PCWSTR name,ULONG length)
{
    ULONG bytes=(length+1)*2;
    if(bytes>MAX_NAMES-s->names)return NULL;
    PWSTR copy=Pool(bytes);
    if(copy){RtlCopyMemory(copy,name,length*2);copy[length]=0;s->names+=bytes;}
    return copy;
}
static ULONG Add(SESSION *s,ULONG store,ULONG parent,PCWSTR name,ULONG length,BOOLEAN folder)
{
    if(s->count>=MAX_ITEMS)return 0;
    if(s->count+1>=s->slots){
        ULONG slots=min(MAX_ITEMS+1,max(256u,2*s->slots));
        ITEM *items=Pool(slots*sizeof(ITEM));
        if(!items)return 0;
        if(s->count)RtlCopyMemory(items,s->items,(s->count+1)*sizeof(ITEM));
        Drop(s->items);s->items=items;s->slots=slots;
    }
    PWSTR copy=CopyName(s,name,length);
    if(!copy)return 0;
    ITEM *f=&s->items[++s->count];
    f->name=copy;f->length=(USHORT)length;f->parent=parent;f->store=store;f->folder=folder;
    Index(s,s->count);
    return s->count;
}

static const USHORT Props[]={0xdc01,0xdc02,0xdc03,0xdc04,0xdc07,0xdc0b,0xdc41,0xdc44};
static USHORT Type(ULONG code)
{
    switch(code){
    case 0xdc01:case 0xdc0b:return 6;
    case 0xdc02:case 0xdc03:return 4;
    case 0xdc04:return 8;
    case 0xdc41:return 10;
    case 0xdc07:case 0xdc44:return 0xffff;
    default:return 0;
    }
}
static void Property(SESSION *s,ULONG h,USHORT code)
{
    ITEM *f=&s->items[h];BODY *b=&s->body;
    switch(code){
    case 0xdc01:Put(b,f->store);break;
    case 0xdc02:Word(b,Format(f));break;
    case 0xdc03:Word(b,0);break;
    case 0xdc04:Wide(b,f->size);break;
    case 0xdc0b:Put(b,f->parent);break;
    case 0xdc41:
        if(!f->uid){
            ULONGLONG hash=14695981039346656037ull^f->store;
            PWSTR path=Path(s,f->store,h);
            if(!path){b->failed=TRUE;return;}
            while(*path)hash=(hash^*path++)*1099511628211ull;
            f->uid=hash;
        }
        Wide(b,f->created);Wide(b,f->uid);break;
    default:Text(b,f->name,f->length);break;
    }
}
static void Emit(SESSION *s,ULONG h,ULONG prop,ULONG *count)
{
    if(s->op!=0x9805){
        if(s->op==0x1007)Put(&s->body,h);
        (*count)++;return;
    }
    ULONG n=prop==MAXULONG?RTL_NUMBER_OF(Props):1;
    for(ULONG i=0;i<n;i++){
        USHORT code=prop==MAXULONG?Props[i]:(USHORT)prop;
        Put(&s->body,h);Put(&s->body,code|((ULONG)Type(code)<<16));
        Property(s,h,code);
    }
    *count+=n;
}
static USHORT Scan(SESSION *s,ULONG store,ULONG parent,ULONG format,ULONG prop,ULONG *count)
{
    HANDLE dir=parent?OpenItem(s,parent,FILE_LIST_DIRECTORY,FILE_OPEN):Disk(s,store)->root;
    if(!dir)return DENIED;
    USHORT result=OK;
    BOOLEAN restart=TRUE;
    while(result==OK){
        if(Aborted(s->port)){result=INVALID_DATA;break;}
        IO_STATUS_BLOCK io;
        NTSTATUS st=ZwQueryDirectoryFile(dir,NULL,NULL,NULL,&io,s->directory,MTP_CHUNK,
            FileDirectoryInformation,FALSE,NULL,restart);
        restart=FALSE;
        if(st==STATUS_NO_MORE_FILES||st==STATUS_NO_SUCH_FILE)break;
        if(!NT_SUCCESS(st)||!io.Information||io.Information>MTP_CHUNK){result=ERROR_IO;break;}
        ULONG offset=0;
        for(;;){
            ULONG left=(ULONG)io.Information-offset;
            PFILE_DIRECTORY_INFORMATION info=(PVOID)(s->directory+offset);
            ULONG base=FIELD_OFFSET(FILE_DIRECTORY_INFORMATION,FileName);
            if(left<base||info->FileNameLength>left-base){result=ERROR_IO;break;}
            ULONG len=info->FileNameLength/2;
            if(!(info->FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&Safe(info->FileName,len)){
                BOOLEAN isDir=(info->FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
                ULONG h=*Bucket(s,parent,info->FileName,len);
                while(h){
                    ITEM *f=&s->items[h];
                    if(f->store==store&&f->parent==parent&&f->length==len&&f->folder==isDir&&RtlEqualMemory(f->name,info->FileName,len*2))break;
                    h=f->next;
                }
                if(!h)h=Add(s,store,parent,info->FileName,len,isDir);
                if(!h){result=ERROR_IO;break;}
                ITEM *f=&s->items[h];
                f->size=isDir?0:(ULONGLONG)info->EndOfFile.QuadPart;
                f->created=info->CreationTime.QuadPart;
                if(!format||format==Format(f))Emit(s,h,prop,count);
                if(s->body.failed){result=ERROR_IO;break;}
            }
            if(!info->NextEntryOffset)break;
            if(info->NextEntryOffset>=left||info->NextEntryOffset<base){result=ERROR_IO;break;}
            offset+=info->NextEntryOffset;
        }
    }
    if(parent)Close(dir);
    return result;
}

static USHORT Send(SESSION *s,HANDLE file,ULONGLONG remaining)
{
    PUCHAR buffer=s->buffer;
    Header(buffer,Narrow(remaining+12),2,s->op,s->tx);
    ULONG offset=12,cursor=0;
    do{
        ULONG n=(ULONG)min(remaining,MTP_WINDOW-offset);
        if(file&&n){
            IO_STATUS_BLOCK io;
            NTSTATUS st=ZwReadFile(file,NULL,NULL,NULL,&io,buffer+offset,n,NULL,NULL);
            if(!NT_SUCCESS(st)||io.Information!=n)return INVALID_DATA;
        }else if(n){
            RtlCopyMemory(buffer+offset,s->body.data+cursor,n);cursor+=n;
        }
        remaining-=n;
        ULONG used=offset+n;
        for(ULONG pos=0;pos<used;pos+=MTP_CHUNK){
            ULONG bytes=min(used-pos,MTP_CHUNK);
            if(Transfer(s->port,buffer+pos,bytes,!remaining&&pos+bytes==used?TxEnd:Tx)<0)return INVALID_DATA;
        }
        offset=0;
    }while(remaining);
    return OK;
}

static BOOLEAN DataHeader(SESSION *s,LONG got)
{
    return got>=12&&U16(s->buffer+4)==2&&U16(s->buffer+6)==s->op&&U32(s->buffer+8)==s->tx;
}
static NTSTATUS RemoveFile(HANDLE file)
{
    FILE_DISPOSITION_INFORMATION del={TRUE};
    IO_STATUS_BLOCK io;
    return ZwSetInformationFile(file,&io,&del,sizeof(del),FileDispositionInformation);
}
static USHORT Upload(SESSION *s)
{
    ULONG h=s->pending;s->pending=0;
    ITEM *f=Item(s,h);
    if(!f||f->folder)return 0x2015;
    BOOLEAN stream=f->size==MAXULONG;
    ULONGLONG remaining=f->size+12,total=0;
    ULONG used=0,skip=12;
    HANDLE file=NULL;
    USHORT result=INVALID_DATA;
    for(;;){
        ULONG request=remaining>=MTP_CHUNK?MTP_CHUNK-512:MTP_CHUNK;
        LONG got=Transfer(s->port,s->buffer+used,request,Rx);
        if(got<0||(!stream&&(!got||(ULONG)got>remaining)))break;
        if(!file){
            if(!DataHeader(s,got)||U32(s->buffer)!=Narrow(remaining))break;
            file=OpenItem(s,h,FILE_WRITE_DATA|DELETE,FILE_CREATE);
            if(!file){result=DENIED;break;}
        }
        used+=(ULONG)got;
        if(!stream)remaining-=(ULONG)got;
        BOOLEAN last=stream?(ULONG)got<request:!remaining;
        if(!last&&used<=MTP_WINDOW-MTP_CHUNK)continue;
        ULONG bytes=used-skip;
        IO_STATUS_BLOCK io;
        if(bytes&&(!NT_SUCCESS(ZwWriteFile(file,NULL,NULL,NULL,&io,s->buffer+skip,bytes,NULL,NULL))||
                   io.Information!=bytes))break;
        total+=bytes;
        if(last){f->size=total;result=OK;break;}
        used=skip=0;
    }
    if(result!=OK){if(file)RemoveFile(file);Forget(s,f);}
    Close(file);return result;
}
static BOOLEAN Decode(SESSION *s,ULONG pos,ULONG length,PWSTR name,ULONG *chars)
{
    if(pos>=length)return FALSE;
    ULONG count=s->buffer[pos++];
    if(count<2||count>(length-pos)/2)return FALSE;
    RtlCopyMemory(name,s->buffer+pos,count*2);
    *chars=count-1;
    return !name[count-1]&&Safe(name,*chars);
}
static USHORT CreateInfo(SESSION *s,ULONG store,ULONG parent,PULONG reply,ULONG *params)
{
    LONG got=Transfer(s->port,s->buffer,MTP_CHUNK,Rx);
    WCHAR name[MAX_NAME+1];ULONG len;
    if(got<65||!DataHeader(s,got)||U32(s->buffer)!=(ULONG)got||!Decode(s,64,(ULONG)got,name,&len))return 0x2015;
    if(!store)store=U32(s->buffer+12);
    DISK *d=Disk(s,store);
    if(!d)return 0x2008;
    if(d->readonly)return 0x200e;
    if(parent==MAXULONG)parent=0;
    ITEM *dir=Item(s,parent);
    if(parent&&(!dir||!dir->folder||dir->store!=store))return 0x201a;
    BOOLEAN folder=U16(s->buffer+16)==0x3001;
    ULONG h=Add(s,store,parent,name,len,folder);
    if(!h)return ERROR_IO;
    ITEM *f=Item(s,h);
    if(folder){
        HANDLE file=OpenItem(s,h,FILE_LIST_DIRECTORY,FILE_CREATE);
        if(!file){Forget(s,f);return DENIED;}
        Close(file);
    }else{
        f->size=U32(s->buffer+20);s->pending=h;
    }
    reply[0]=store;reply[1]=parent;reply[2]=h;*params=3;
    return OK;
}
static USHORT Move(SESSION *s,ULONG h,ULONG arg,ULONG dest)
{
    ITEM *f=Item(s,h);
    WCHAR name[MAX_NAME+1];
    ULONG len;
    if(s->op==0x9804){
        if(arg!=0xdc07)return 0xa803;
        LONG got=Transfer(s->port,s->buffer,1024,Rx);
        if(!DataHeader(s,got)||U32(s->buffer)!=(ULONG)got||!Decode(s,12,(ULONG)got,name,&len))return 0xa803;
        dest=f->parent;
    }else{
        if(arg!=f->store)return 0x2008;
        if(dest==MAXULONG)dest=0;
        ULONG depth=0;
        for(ULONG i=dest;i;){
            ITEM *dir=Item(s,i);
            if(!dir||!dir->folder||dir->store!=arg||i==h||++depth>1024)return 0x201a;
            i=dir->parent;
        }
        len=f->length;RtlCopyMemory(name,f->name,(len+1)*2);
    }
    HANDLE file=OpenItem(s,h,DELETE,FILE_OPEN);
    if(!file)return DENIED;
    HANDLE dir=dest?OpenItem(s,dest,FILE_TRAVERSE,FILE_OPEN):Disk(s,f->store)->root;
    PWSTR copy=dir?CopyName(s,name,len):NULL;
    USHORT result=DENIED;
    if(copy){
        PFILE_RENAME_INFORMATION info=(PVOID)s->directory;
        RtlZeroMemory(info,sizeof(*info));
        info->RootDirectory=dir;info->FileNameLength=len*2;
        RtlCopyMemory(info->FileName,name,len*2);
        IO_STATUS_BLOCK io;
        if(NT_SUCCESS(ZwSetInformationFile(file,&io,info,sizeof(*info)+len*2,FileRenameInformation))){
            Forget(s,f);f->name=copy;f->length=(USHORT)len;f->parent=dest;
            Index(s,h);
            if(f->folder)for(ULONG i=1;i<=s->count;i++)s->items[i].uid=0;
            else f->uid=0;
            result=OK;
        }else{Drop(copy);s->names-=(len+1)*2;}
    }
    if(dest)Close(dir);
    Close(file);return result;
}

static USHORT Execute(SESSION *s,ULONG *args,ULONG *reply,ULONG *params)
{
    ULONG a=args[0],arg=args[1],third=args[2],count=0;
    BODY *b=&s->body;
    if(s->pending&&s->op!=0x100d){
        Forget(s,&s->items[s->pending]);s->pending=0;
    }
    switch(s->op){
    case 0x1001:{
        static const USHORT ops[]={0x1001,0x1002,0x1003,0x1004,0x1005,0x1006,0x1007,0x1008,
            0x1009,0x100b,0x100c,0x100d,0x1019,0x9801,0x9802,0x9803,0x9804,0x9805};
        Word(b,100);Put(b,6);Word(b,100);String(b,L"microsoft.com: 1.0;");Word(b,0);
        Put(b,RTL_NUMBER_OF(ops));Append(b,ops,sizeof(ops));
        Put(b,0);Put(b,0);Put(b,0);Put(b,2);Word(b,0x3000);Word(b,0x3001);
        String(b,L"OnePlus");String(b,L"OnePlus Ace 5 Pro");String(b,L"1.1");String(b,L"HummerMTP01");
        return OK;
    }
    case 0x1002:
        if(!a)return 0x201d;
        if(s->id){reply[0]=s->id;*params=1;return 0x201e;}
        s->id=a;Volumes(s);return OK;
    default:break;
    }
    if(!s->id)return 0x2003;
    switch(s->op){
    case 0x1003:Clear(s);return OK;
    case 0x1004:
        Put(b,0);
        for(ULONG i=0;i<26;i++)if(s->disks[i].root){Put(b,ROOT_ID(i));count++;}
        if(!b->failed)Store(b->data,count);
        return OK;
    case 0x1005:{
        DISK *d=Disk(s,a);
        FILE_FS_SIZE_INFORMATION info;
        IO_STATUS_BLOCK io;
        if(!d||!NT_SUCCESS(ZwQueryVolumeInformationFile(d->root,&io,&info,sizeof(info),FileFsSizeInformation)))return 0x2008;
        ULONGLONG unit=(ULONGLONG)info.SectorsPerAllocationUnit*info.BytesPerSector;
        Word(b,3);Word(b,2);Word(b,d->readonly);Wide(b,unit*info.TotalAllocationUnits.QuadPart);
        Wide(b,unit*info.AvailableAllocationUnits.QuadPart);Put(b,MAXULONG);String(b,d->label);
        WCHAR serial[]=L"C:";serial[0]=(WCHAR)(L'A'+(a>>16)-1);String(b,serial);return OK;
    }
    case 0x1006:case 0x1007:case 0x9805:{
        BOOLEAN list=s->op==0x9805;
        ULONG store=list?MAXULONG:a,parent=list?a:third;
        if(list){
            if(!third){
                if(args[3]!=1)return 0xa807;
                third=MAXULONG;
            }
            if(args[4]>1||a==MAXULONG)return 0xa808;
            if(third!=MAXULONG&&!Type(third))return 0xa801;
        }
        if(parent==MAXULONG)parent=0;
        if(s->op!=0x1006)Put(b,0);
        ITEM *f=Item(s,parent);
        if(parent){
            if(!f||(!list&&!f->folder)||(store!=MAXULONG&&store!=f->store))return BAD_HANDLE;
            store=f->store;
            if(list&&(!arg||arg==Format(f)))Emit(s,parent,third,&count);
        }
        if(!list||(args[4]&&(!f||f->folder))){
            if(store!=MAXULONG&&!Disk(s,store))return 0x2008;
            for(ULONG i=0;i<26;i++){
                if(!s->disks[i].root||(store!=MAXULONG&&store!=ROOT_ID(i)))continue;
                USHORT rc=Scan(s,ROOT_ID(i),parent,arg,third,&count);
                if(rc!=OK)return rc;
            }
        }
        if(s->op==0x1006){reply[0]=count;*params=1;}
        else if(!b->failed)Store(b->data,count);
        return OK;
    }
    case 0x100c:return CreateInfo(s,a,arg,reply,params);
    case 0x100d:return Upload(s);
    case 0x9801:Put(b,RTL_NUMBER_OF(Props));Append(b,Props,sizeof(Props));return OK;
    case 0x9802:{
        USHORT type=Type(a);
        if(!type)return 0xa801;
        Word(b,(USHORT)a);Word(b,type);Byte(b,a==0xdc07);
        ULONG size=type==0xffff?1u:1u<<(type/2-1);
        static const UCHAR zero[16]={0};
        Append(b,zero,size);Put(b,1);Byte(b,0);
        return OK;
    }
    default:break;
    }
    ITEM *f=Item(s,a);
    if(!f)return BAD_HANDLE;
    switch(s->op){
    case 0x1008:
        Put(b,f->store);Word(b,Format(f));Word(b,0);Put(b,Narrow(f->size));
        Wide(b,0);Wide(b,0);Wide(b,0);Word(b,0);
        Put(b,f->parent);Word(b,f->folder);Wide(b,0);Text(b,f->name,f->length);
        Word(b,0);Byte(b,0);return OK;
    case 0x9803:
        if(!Type(arg))return 0xa801;
        Property(s,a,(USHORT)arg);return OK;
    case 0x9804:case 0x1019:return Move(s,a,arg,third);
    case 0x100b:{
        HANDLE file=OpenItem(s,a,DELETE,FILE_OPEN);
        if(!file)return DENIED;
        NTSTATUS st=RemoveFile(file);
        Close(file);
        if(!NT_SUCCESS(st))return DENIED;
        Forget(s,f);return OK;
    }
    case 0x1009:{
        if(f->folder)return BAD_HANDLE;
        HANDLE file=OpenItem(s,a,FILE_READ_DATA,FILE_OPEN);
        if(!file)return DENIED;
        FILE_STANDARD_INFORMATION info;
        IO_STATUS_BLOCK io;
        USHORT result=DENIED;
        if(NT_SUCCESS(ZwQueryInformationFile(file,&io,&info,sizeof(info),FileStandardInformation))&&
           info.EndOfFile.QuadPart>=0&&(ULONGLONG)info.EndOfFile.QuadPart==f->size)
            result=Send(s,file,f->size);
        Close(file);return result;
    }
    default:return 0x2005;
    }
}

ULONG Command(SESSION *s,ULONG length)
{
    PUCHAR cmd=s->buffer;
    if(length<12||length>32||(length%4)||U32(cmd)!=length||U16(cmd+4)!=1)return 0;
    ULONG args[5]={0},values[3],params=0;
    RtlCopyMemory(args,cmd+12,length-12);
    s->op=U16(cmd+6);s->tx=U32(cmd+8);
    s->body.used=0;s->body.failed=FALSE;
    USHORT result=Execute(s,args,values,&params);
    if(s->body.failed)result=ERROR_IO;
    if(result==OK&&s->body.used)result=Send(s,NULL,s->body.used);
    if(Aborted(s->port))return 0;
    Header(cmd,12+params*4,3,result,s->tx);
    if(params)RtlCopyMemory(cmd+12,values,params*4);
    return 12+params*4;
}
