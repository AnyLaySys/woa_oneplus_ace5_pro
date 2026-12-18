#include "common.h"
#include <wincrypt.h>
#include <bcrypt.h>
#include "texture.h"
#include "illumination.h"
#include "../calibration/profile.h"
#include "ridges.h"
#pragma comment(lib,"crypt32.lib")
#pragma comment(lib,"advapi32.lib")
#pragma comment(lib,"bcrypt.lib")
using namespace texture;
struct Sealed {
    GUID format;
    DWORD calibration;
    WINBIO_IDENTITY id;
    BYTE finger;
    Bank bank;
    DWORD bytes;
    BYTE payload[4096];
};

struct EnrollmentWindow {
    Descriptor prior[4];
    bool linked[4][4];
    int used;
};
struct _WINIBIO_ENGINE_CONTEXT {
    jvcal::Profile cal;
    USHORT corrected[jvcal::N];
    Band sample,ref;
    illumination::Scratch illumination;
    Bank training;
    EnrollmentWindow window;
    bool enrolling,valid,sha256;
    int count;
    BYTE purpose;
    Sealed result;
    BYTE hash[32];
};
using Context=_WINIBIO_ENGINE_CONTEXT;
static bool ValidId(PWINBIO_IDENTITY id,BYTE sub){

    const bool named=sub>=WINBIO_ANSI_381_POS_RH_THUMB && sub<=WINBIO_ANSI_381_POS_LH_LITTLE_FINGER;
    const bool slot=sub>=WINBIO_FINGER_UNSPECIFIED_POS_01 && sub<=WINBIO_FINGER_UNSPECIFIED_POS_10;
    if(!id || id->Type!=WINBIO_ID_TYPE_SID || !(named || slot))return false;
    auto &s=id->Value.AccountSid;
    return s.Size>=8 && s.Size<=sizeof(s.Data) && IsValidSid(s.Data) && GetLengthSid(s.Data)==s.Size;
}
static HRESULT WINAPI Attach(Pipe p){
    if(!p || p->EngineContext)return E_INVALIDARG;
    auto c=(Context*)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(Context));
    if(!c)return E_OUTOFMEMORY;
    DWORD size=sizeof(c->cal);
    LSTATUS status=RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\HummerJfp\\Native31",
        L"Calibration",RRF_RT_REG_BINARY,nullptr,&c->cal,&size);
    if(status || size!=sizeof(c->cal) || !c->cal.valid()){
        HeapFree(GetProcessHeap(),0,c);return WINBIO_E_SENSOR_UNAVAILABLE;
    }
    p->EngineContext=c;
    return S_OK;
}
static HRESULT WINAPI Clear(Pipe p){
    if(!p || !p->EngineContext)return E_INVALIDARG;
    auto c=p->EngineContext;
    SecureZeroMemory(&c->sample,sizeof(c->sample));
    SecureZeroMemory(&c->ref,sizeof(c->ref));
    SecureZeroMemory(&c->result,sizeof(c->result));
    SecureZeroMemory(c->hash,sizeof(c->hash));
    c->valid=false;c->purpose=0;
    return S_OK;
}
static HRESULT WINAPI Detach(Pipe p){
    if(!p || !p->EngineContext)return E_INVALIDARG;
    SecureZeroMemory(p->EngineContext,sizeof(Context));
    HeapFree(GetProcessHeap(),0,p->EngineContext);p->EngineContext=nullptr;
    return S_OK;
}
static int ridgeStats(const USHORT *pixels){
    return countRidges(pixels,[](int,int,double,double,int,bool){});
}
static HRESULT WINAPI Accept(Pipe p,PWINBIO_BIR sample,SIZE_T n,BYTE purpose,PWINBIO_REJECT_DETAIL reject){
    if(FAILED(Clear(p)) || !reject)return E_INVALIDARG;
    *reject=0;
    if(!sample || n!=sizeof(JFP_VENDOR_BIR))return WINBIO_E_UNSUPPORTED_DATA_FORMAT;
    auto b=reinterpret_cast<JFP_VENDOR_BIR*>(sample);
    if(!ValidHeader(*b,purpose) ||
       (b->Frame.Exposure!=2048 && (purpose!=WINBIO_PURPOSE_IDENTIFY ||
         (b->Frame.Exposure!=4096 && b->Frame.Exposure!=8192))))return WINBIO_E_UNSUPPORTED_DATA_FORMAT;
    auto c=p->EngineContext;
    int clipped=0;
    for(auto v:b->Frame.Samples){
        if(v>4095)return WINBIO_E_UNSUPPORTED_DATA_FORMAT;
        if(v>=4070)clipped++;
    }
    if(clipped>282){*reject=WINBIO_FP_POOR_QUALITY;return WINBIO_E_BAD_CAPTURE;}
    if(!jvcal::apply(c->cal,b->Frame.Samples,c->corrected)){
        SecureZeroMemory(c->corrected,sizeof(c->corrected));return E_FAIL;
    }
    int tiles=ridgeStats(c->corrected);
    bool matching=purpose==WINBIO_PURPOSE_VERIFY || purpose==WINBIO_PURPOSE_IDENTIFY;
    if(matching){
        int level=illumination::normalize(c->corrected,c->illumination);
        SecureZeroMemory(&c->illumination,sizeof(c->illumination));
        int adjusted=level>=100 && level<950?ridgeStats(c->corrected):-1;
        if(adjusted>=tiles)tiles=adjusted;
        else if(!jvcal::apply(c->cal,b->Frame.Samples,c->corrected)){
            SecureZeroMemory(c->corrected,sizeof(c->corrected));return E_FAIL;
        }
    }
    bool ok=tiles>=12;
    if(ok){
        extract(c->corrected,c->sample);
        if(matching){
            Descriptor filtered={};
            quantize(c->sample,filtered);
            SecureZeroMemory(&filtered,sizeof(filtered));
        }
    }
    SecureZeroMemory(c->corrected,sizeof(c->corrected));
    if(!ok){*reject=WINBIO_FP_POOR_QUALITY;return WINBIO_E_BAD_CAPTURE;}
    c->purpose=purpose;c->valid=true;
    return S_OK;
}
static HRESULT WINAPI Discard(Pipe p){
    if(FAILED(Clear(p)))return E_INVALIDARG;
    auto c=p->EngineContext;
    SecureZeroMemory(&c->training,sizeof(Bank));
    SecureZeroMemory(&c->window,sizeof(c->window));
    c->enrolling=false;c->count=0;
    return S_OK;
}
static HRESULT WINAPI Create(Pipe p){
    if(!p || !p->EngineContext)return E_INVALIDARG;
    if(p->EngineContext->enrolling)return WINBIO_E_ENROLLMENT_IN_PROGRESS;
    Discard(p);p->EngineContext->enrolling=true;return S_OK;
}
static HRESULT WINAPI Progress(Pipe p,PWINBIO_REJECT_DETAIL detail){
    if(!p || !p->EngineContext || !p->EngineContext->enrolling || !detail)return E_INVALIDARG;
    *detail=0;return p->EngineContext->count==3?S_OK:WINBIO_I_MORE_DATA;
}
static HRESULT WINAPI Update(Pipe p,PWINBIO_REJECT_DETAIL detail){
    if(Progress(p,detail)!=WINBIO_I_MORE_DATA)return WINBIO_E_INVALID_DEVICE_STATE;
    auto c=p->EngineContext;
    if(!c->valid || (c->purpose!=WINBIO_PURPOSE_ENROLL && c->purpose!=WINBIO_PURPOSE_ENROLL_FOR_IDENTIFICATION && c->purpose!=WINBIO_PURPOSE_ENROLL_FOR_VERIFICATION))return WINBIO_E_INVALID_DEVICE_STATE;
    Descriptor d={};
    quantize(c->sample,d);
    auto &w=c->window;
    bool edge[4]={};
    int first=-1,second=-1;
    for(int i=0;i<w.used;i++){
        auto &prior=w.prior[i];
        if(!memcmp(&d,&prior,sizeof(d))){
            SecureZeroMemory(&d,sizeof(d));Clear(p);
            *detail=WINBIO_FP_MERGE_FAILURE;
            return WINBIO_E_BAD_CAPTURE;
        }
        transform(c->ref,prior,false);
        auto r=compare(c->ref,c->sample);
        edge[i]=r.score>=.65f && r.support>=14 && r.gradient>=12;

        for(int j=0;edge[i] && j<i;j++)if(edge[j] && w.linked[j][i]){
            first=j;second=i;
        }
    }
    if(first>=0){
        c->training.ref[0]=w.prior[first];
        c->training.ref[1]=w.prior[second];
        c->training.ref[2]=d;
        c->count=3;
        SecureZeroMemory(&w,sizeof(w));
    }else{
        if(w.used==4){
            for(int i=0;i<3;i++){
                w.prior[i]=w.prior[i+1];
                edge[i]=edge[i+1];
                for(int j=i+1;j<3;j++)w.linked[i][j]=w.linked[i+1][j+1];
            }
            --w.used;
        }
        for(int i=0;i<w.used;i++)w.linked[i][w.used]=edge[i];
        w.prior[w.used++]=d;
        c->count=1;
        for(int i=0;i<w.used;i++)for(int j=0;j<i;j++)
            if(w.linked[j][i])c->count=2;
    }
    SecureZeroMemory(&d,sizeof(d));Clear(p);
    return Progress(p,detail);
}
static HRESULT TemplateHash(Context *c,Bank &bank,PUCHAR *out,PSIZE_T size){
    *out=nullptr;*size=0;
    ULONG length=c->sha256?32:20;
    BCRYPT_ALG_HANDLE alg=nullptr;
    if(BCryptOpenAlgorithmProvider(&alg,c->sha256?BCRYPT_SHA256_ALGORITHM:BCRYPT_SHA1_ALGORITHM,nullptr,0)<0)return E_FAIL;
    auto rc=BCryptHash(alg,nullptr,0,(PUCHAR)&bank,sizeof(Bank),c->hash,length);
    BCryptCloseAlgorithmProvider(alg,0);
    if(rc<0)return E_FAIL;
    *out=c->hash;*size=length;return S_OK;
}
static HRESULT WINAPI Hash(Pipe p,PUCHAR *out,PSIZE_T size){
    if(!p || !p->EngineContext || !out || !size || p->EngineContext->count!=3)return E_INVALIDARG;
    return TemplateHash(p->EngineContext,p->EngineContext->training,out,size);
}
static bool Unseal(Context *c,WINBIO_STORAGE_RECORD &r,Sealed &data){
    if(!ValidId(r.Identity,r.SubFactor) || !r.TemplateBlob || !r.TemplateBlobSize || r.TemplateBlobSize>65536)return false;
    DATA_BLOB src={DWORD(r.TemplateBlobSize),r.TemplateBlob},dst={};
    if(!CryptUnprotectData(&src,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&dst))return false;
    bool ok=dst.cbData==sizeof(data);
    if(ok)memcpy(&data,dst.pbData,sizeof(data));
    SecureZeroMemory(dst.pbData,dst.cbData);LocalFree(dst.pbData);
    return ok && data.format==EngineId && data.calibration==c->cal.check &&
        data.bytes<=sizeof(data.payload) && ValidId(&data.id,data.finger) && data.finger==r.SubFactor &&
        EqualSid(data.id.Value.AccountSid.Data,r.Identity->Value.AccountSid.Data);
}

struct Comparison {
    Descriptor *descriptor;
    const Band *probe;
    Result result;
};
static void CALLBACK CompareOne(PTP_CALLBACK_INSTANCE,void *arg,PTP_WORK){
    auto &job=*static_cast<Comparison*>(arg);
    Band decoded;
    transform(decoded,*job.descriptor,false);
    job.result=compare(decoded,*job.probe);
    SecureZeroMemory(&decoded,sizeof(decoded));
}
static HRESULT Search(Pipe p,PWINBIO_IDENTITY id,BYTE *sub,bool verify,bool duplicate){
    if(!p || !p->EngineContext || !p->StorageInterface || !id || !sub)return E_INVALIDARG;
    auto c=p->EngineContext;
    auto s=p->StorageInterface;
    SecureZeroMemory(&c->result,sizeof(c->result));
    if(duplicate){
        if(c->count!=3)return WINBIO_E_INVALID_DEVICE_STATE;
        transform(c->sample,c->training.ref[1],false);
    }else if(!c->valid || c->purpose!=(verify?WINBIO_PURPOSE_VERIFY:WINBIO_PURPOSE_IDENTIFY))
        return WINBIO_E_INVALID_DEVICE_STATE;
    HRESULT hr=verify?s->QueryBySubject(p,id,*sub):s->QueryByContent(p,WINBIO_SUBTYPE_ANY,nullptr,0);
    if(hr==WINBIO_E_DATABASE_NO_RESULTS || hr==WINBIO_E_DATABASE_NO_SUCH_RECORD)return WINBIO_E_NO_MATCH;
    if(FAILED(hr))return hr;
    SIZE_T n=0;
    hr=s->GetRecordCount(p,&n);
    if(FAILED(hr))return hr;
    if(n>64)return WINBIO_E_DATABASE_FULL;
    bool found=false;
    for(SIZE_T i=0;i<n;i++){
        hr=i?s->NextRecord(p):s->FirstRecord(p);
        if(FAILED(hr))return hr;
        WINBIO_STORAGE_RECORD r={};
        hr=s->GetCurrentRecord(p,&r);
        if(FAILED(hr))return hr;
        Sealed data={};
        if(!Unseal(c,r,data) || (verify && (*sub!=data.finger || !EqualSid(id->Value.AccountSid.Data,data.id.Value.AccountSid.Data)))){
            SecureZeroMemory(&data,sizeof(data));return WINBIO_E_DATABASE_CORRUPTED;
        }
        int votes=0;
        Comparison jobs[3]={};
        PTP_WORK work[2]={};
        for(int k=0;k<3;k++){
            jobs[k].descriptor=&data.bank.ref[k];
            jobs[k].probe=&c->sample;
            if(k<2){
                work[k]=CreateThreadpoolWork(CompareOne,&jobs[k],nullptr);
                if(work[k]){SubmitThreadpoolWork(work[k]);continue;}
            }
            CompareOne(nullptr,&jobs[k],nullptr);
        }
        for(auto task:work)if(task){
            WaitForThreadpoolWorkCallbacks(task,FALSE);
            CloseThreadpoolWork(task);
        }
        for(const auto &job:jobs){
            const auto &m=job.result;
            if(m.score>=.75f && m.support>=15 && m.gradient>=12)votes++;
        }
        bool ambiguous=found && votes>=2;
        if(votes>=2){c->result=data;found=true;}
        SecureZeroMemory(&data,sizeof(data));
        if(ambiguous)return WINBIO_E_DUPLICATE_ENROLLMENT;
    }
    if(!found)return WINBIO_E_NO_MATCH;
    *id=c->result.id;*sub=c->result.finger;return S_OK;
}
static HRESULT WINAPI Duplicate(Pipe p,PWINBIO_IDENTITY id,PBYTE sub,PBOOLEAN duplicate){
    if(!duplicate)return E_INVALIDARG;
    *duplicate=FALSE;
    auto hr=Search(p,id,sub,false,true);
    if(hr==WINBIO_E_NO_MATCH)return S_OK;
    if(hr==S_OK)*duplicate=TRUE;
    return hr;
}
static HRESULT WINAPI Commit(Pipe p,PWINBIO_IDENTITY id,BYTE sub,PUCHAR payload,SIZE_T bytes){
    if(!p || !p->EngineContext || !p->StorageInterface || !ValidId(id,sub) || bytes>4096 || (bytes&&!payload))return E_INVALIDARG;
    auto c=p->EngineContext;
    if(!c->enrolling || c->count!=3)return WINBIO_E_INVALID_DEVICE_STATE;
    WINBIO_IDENTITY other={};BYTE finger=0;BOOLEAN duplicate=FALSE;
    auto hr=Duplicate(p,&other,&finger,&duplicate);
    if(FAILED(hr))return hr;
    if(duplicate)return WINBIO_E_DUPLICATE_ENROLLMENT;
    Sealed data={};
    data.format=EngineId;data.calibration=c->cal.check;data.id=*id;data.finger=sub;
    data.bank=c->training;data.bytes=DWORD(bytes);
    if(bytes)memcpy(data.payload,payload,bytes);
    DATA_BLOB raw={sizeof(data),(BYTE*)&data},cipher={};
    BOOL ok=CryptProtectData(&raw,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&cipher);
    SecureZeroMemory(&data,sizeof(data));
    if(!ok)return E_FAIL;
    WINBIO_STORAGE_RECORD record={};
    record.Identity=id;record.SubFactor=sub;record.TemplateBlob=cipher.pbData;record.TemplateBlobSize=cipher.cbData;
    hr=p->StorageInterface->AddRecord(p,&record);
    LocalFree(cipher.pbData);
    if(SUCCEEDED(hr))Discard(p);
    return hr;
}
static HRESULT Match(Pipe p,bool verify,PWINBIO_IDENTITY id,PBYTE sub,PUCHAR *payload,PSIZE_T bytes,
                     PUCHAR *hash,PSIZE_T hashSize,PWINBIO_REJECT_DETAIL detail){
    if(!payload || !bytes || !hash || !hashSize || !detail || !sub || !id || (verify&&!ValidId(id,*sub)))return E_INVALIDARG;
    *detail=0;*payload=*hash=nullptr;*bytes=*hashSize=0;
    auto hr=Search(p,id,sub,verify,false);
    if(p && p->EngineContext)p->EngineContext->valid=false;
    if(hr==S_OK){
        auto &data=p->EngineContext->result;
        auto hashed=TemplateHash(p->EngineContext,data.bank,hash,hashSize);
        if(FAILED(hashed))return hashed;
        *bytes=data.bytes;if(*bytes)*payload=data.payload;
    }
    return hr;
}
static HRESULT WINAPI Verify(Pipe p,PWINBIO_IDENTITY id,BYTE sub,PBOOLEAN match,PUCHAR *payload,PSIZE_T bytes,
                     PUCHAR *hash,PSIZE_T size,PWINBIO_REJECT_DETAIL detail){
    if(!match)return E_INVALIDARG;
    *match=FALSE;
    auto hr=Match(p,true,id,&sub,payload,bytes,hash,size,detail);
    if(hr==S_OK)*match=TRUE;
    return hr;
}
static HRESULT WINAPI Identify(Pipe p,PWINBIO_IDENTITY id,PBYTE sub,PUCHAR *payload,PSIZE_T bytes,
                     PUCHAR *hash,PSIZE_T size,PWINBIO_REJECT_DETAIL detail){
    auto hr=Match(p,false,id,sub,payload,bytes,hash,size,detail);
    return hr==WINBIO_E_NO_MATCH?WINBIO_E_UNKNOWN_ID:hr;
}
HRESULT WINAPI WbioQueryEngineInterface(PWINBIO_ENGINE_INTERFACE *out){
    if(!out)return E_POINTER;
    static WINBIO_ENGINE_INTERFACE api=[]{
        WINBIO_ENGINE_INTERFACE a={};
        a.Version=WINBIO_ENGINE_INTERFACE_VERSION_1;a.Type=WINBIO_ADAPTER_TYPE_ENGINE;
        a.Size=offsetof(WINBIO_ENGINE_INTERFACE,NotifyPowerChange);a.AdapterId=EngineId;
        a.Attach=Attach;a.Detach=Detach;

        a.ClearContext=Discard;
        a.QueryPreferredFormat=[](Pipe,PWINBIO_REGISTERED_FORMAT f,PWINBIO_UUID u){
            if(!f||!u)return E_POINTER;
            *f={};*u=JfpVendorFormat;return S_OK;};
        a.QueryIndexVectorSize=[](Pipe,PSIZE_T n){if(!n)return E_POINTER;*n=0;return S_OK;};
        a.QuerySampleHint=[](Pipe,PSIZE_T n){if(!n)return E_POINTER;*n=3;return S_OK;};
        a.QueryHashAlgorithms=[](Pipe,PSIZE_T n,PSIZE_T len,PUCHAR *alg){
            if(!n||!len||!alg)return E_POINTER;
            static BYTE name[]=szOID_OIWSEC_sha1 "\0" szOID_NIST_sha256 "\0";*n=2;*len=sizeof(name);*alg=name;return S_OK;};
        a.SetHashAlgorithm=[](Pipe p,SIZE_T n,PUCHAR alg){
            if(!p||!p->EngineContext||!alg)return E_INVALIDARG;
            if(n==sizeof(szOID_OIWSEC_sha1) && !memcmp(alg,szOID_OIWSEC_sha1,n))p->EngineContext->sha256=false;
            else if(n==sizeof(szOID_NIST_sha256) && !memcmp(alg,szOID_NIST_sha256,n))p->EngineContext->sha256=true;
            else return E_INVALIDARG;
            return S_OK;
        };
        a.AcceptSampleData=Accept;
        a.ExportEngineData=[](Pipe,BYTE,PWINBIO_BIR*,PSIZE_T){return E_ACCESSDENIED;};
        a.CreateEnrollment=Create;a.UpdateEnrollment=Update;a.GetEnrollmentStatus=Progress;
        a.GetEnrollmentHash=Hash;a.CheckForDuplicate=Duplicate;a.CommitEnrollment=Commit;a.DiscardEnrollment=Discard;
        a.VerifyFeatureSet=Verify;a.IdentifyFeatureSet=Identify;
        a.ControlUnit=Control;a.ControlUnitPrivileged=Control;
        return a;
    }();
    *out=&api;return S_OK;
}
