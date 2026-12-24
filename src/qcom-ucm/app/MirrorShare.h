#pragma once
#include <shlobj.h>
#include <shlguid.h>
#include <exdisp.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <deque>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>

namespace fs=std::filesystem;
using Microsoft::WRL::ComPtr;

struct Exchange {
    enum : BYTE { Text=0xe0,Files,Drop,Folder,File,Data,End,Abort };
    static constexpr DWORD chunk=16378;
    struct Batch {
        BYTE kind;
        POINT point{};
        std::wstring text;
        std::deque<fs::path> files;
    };
    DWORD sequence=GetClipboardSequenceNumber();
    HWND owner=nullptr;
    std::deque<Batch> pending;
    fs::recursive_directory_iterator tree;
    std::ifstream reader;
    size_t offset=0;
    bool sending=false;
    BYTE receiving=0;
    std::wstring text;
    fs::path stage,destination,dropHere,clipboardFiles;
    std::vector<fs::path> parents,items;
    std::ofstream sink;

    using Packet=std::vector<BYTE>;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Packet> incoming,outgoing;
    std::deque<Batch> drops;
    bool stopped=false;
    BYTE sendBit=0,receiveBit=0,ack=0;
    ULONGLONG retry=0;
    const bool host;
    std::thread worker;

    explicit Exchange(bool local):host(local),worker([this]{run();}){}
    ~Exchange(){
        {
            std::lock_guard lock(mutex);
            stopped=true;
        }
        wake.notify_one();
        worker.join();
    }

    void run(){
        CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        owner=CreateWindowW(L"STATIC",nullptr,0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
        BYTE data[16384]{};
        for(;;){
            MSG msg;
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE))DispatchMessageW(&msg);
            std::unique_lock lock(mutex);
            wake.wait_for(lock,std::chrono::milliseconds(10),[&]{
                return stopped||!incoming.empty()||!drops.empty()||(!pending.empty()&&outgoing.size()<8);
            });
            if(stopped)break;
            if(!drops.empty()){
                pending.push_back(std::move(drops.front()));
                drops.pop_front();
            }
            Packet packet;
            if(!incoming.empty()){
                packet=std::move(incoming.front());
                incoming.pop_front();
            }
            bool ready=outgoing.size()<8;
            lock.unlock();
            if(!packet.empty()){
                try{receive(packet.data(),DWORD(packet.size()));}
                catch(...){reset();}
            }
            clipboard();
            if(ready&&!pending.empty()){
                DWORD size;
                try{size=next(data);}
                catch(...){finish();data[0]=Abort;size=4;}
                lock.lock();
                outgoing.emplace_back(data,data+size);
            }
        }
        reset();
        DestroyWindow(owner);
        CoUninitialize();
    }

    void setDropTarget(POINT pt){
        auto path=folder(pt);
        std::lock_guard lock(mutex);
        dropHere=std::move(path);
    }

    static ComPtr<IFolderView> explorer(HWND hwnd){
        ComPtr<IShellWindows> windows;
        if(!hwnd||FAILED(CoCreateInstance(CLSID_ShellWindows,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&windows))))return {};
        LONG count=0;
        windows->get_Count(&count);
        for(LONG i=-1;i<count;i++){
            ComPtr<IDispatch> dispatch;
            VARIANT index{},root{};
            SHANDLE_PTR handle=0;
            if(i<0){
                LONG desktop;
                if(windows->FindWindowSW(&index,&root,SWC_DESKTOP,&desktop,SWFO_NEEDDISPATCH,&dispatch)!=S_OK)continue;
                handle=desktop;
            }else{
                index.vt=VT_I4;
                index.lVal=i;
                ComPtr<IWebBrowserApp> app;
                if(windows->Item(index,&dispatch)!=S_OK||!dispatch||FAILED(dispatch.As(&app))||FAILED(app->get_HWND(&handle)))continue;
            }
            if(!dispatch||reinterpret_cast<HWND>(handle)!=hwnd)continue;
            ComPtr<IServiceProvider> service;
            ComPtr<IShellBrowser> browser;
            ComPtr<IShellView> view;
            if(SUCCEEDED(dispatch.As(&service))&&SUCCEEDED(service->QueryService(SID_STopLevelBrowser,IID_PPV_ARGS(&browser)))&&
               SUCCEEDED(browser->QueryActiveShellView(&view))){
                ComPtr<IFolderView> result;
                view.As(&result);
                return result;
            }
        }
        return {};
    }

    static POINT screen(WORD x,WORD y){
        return {MulDiv(x,GetSystemMetrics(SM_CXSCREEN)-1,65535),MulDiv(y,GetSystemMetrics(SM_CYSCREEN)-1,65535)};
    }

    static fs::path folder(POINT p){
        HWND hwnd=GetAncestor(WindowFromPoint(p),GA_ROOT);
        wchar_t name[64]{},path[MAX_PATH];
        GetClassNameW(hwnd,name,64);
        if(!wcscmp(name,L"Progman")||!wcscmp(name,L"WorkerW")){
            if(SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_DESKTOPDIRECTORY,nullptr,0,path)))return path;
        }
        auto view=explorer(hwnd);
        ComPtr<IPersistFolder2> current;
        PIDLIST_ABSOLUTE id=nullptr;
        if(!view||FAILED(view->GetFolder(IID_PPV_ARGS(&current)))||FAILED(current->GetCurFolder(&id)))return {};
        BOOL ok=SHGetPathFromIDListW(id,path);
        CoTaskMemFree(id);
        return ok?path:L"";
    }

    void enqueue(HDROP h,BYTE kind,POINT pt={}){
        Batch batch{kind};
        batch.point=pt;
        UINT count=DragQueryFileW(h,UINT_MAX,nullptr,0);
        for(UINT i=0;i<count;i++){
            std::wstring path(DragQueryFileW(h,i,nullptr,0)+1,0);
            path.resize(DragQueryFileW(h,i,path.data(),UINT(path.size())));
            if(!path.empty())batch.files.emplace_back(path);
        }
        if(batch.files.empty())return;
        if(kind==Drop){
            std::lock_guard lock(mutex);
            drops.push_back(std::move(batch));
            wake.notify_one();
        }else pending.push_back(std::move(batch));
    }

    static void discard(fs::path &path){
        if(path.empty())return;
        std::error_code ec;
        fs::remove_all(path,ec);
        path.clear();
    }

    void clipboard(){
        if(sequence==GetClipboardSequenceNumber()||!OpenClipboard(owner))return;
        if(GetClipboardOwner()==owner){
            sequence=GetClipboardSequenceNumber();
            CloseClipboard();
            return;
        }
        if(auto h=GetClipboardData(CF_HDROP))enqueue(static_cast<HDROP>(h),Files);
        else if(auto data=GetClipboardData(CF_UNICODETEXT)){
            if(auto p=static_cast<wchar_t*>(GlobalLock(data))){
                Batch batch{Text};
                batch.text.assign(p,wcsnlen(p,GlobalSize(data)/2));
                GlobalUnlock(data);
                pending.push_back(std::move(batch));
            }
        }
        sequence=GetClipboardSequenceNumber();
        CloseClipboard();
        if(!IsClipboardFormatAvailable(CF_HDROP))discard(clipboardFiles);
    }

    DWORD next(BYTE *out){
        auto &batch=pending.front();
        auto packet=[&](BYTE kind,DWORD length=0,WORD depth=0){
            out[0]=kind;
            memcpy(out+2,&depth,2);
            DWORD size=length+4;
            if(!(size%512)){out[0]|=16;out[size++]=0;}
            return size;
        };
        if(!sending){
            sending=true;
            if(batch.kind==Drop){
                WORD xy[]={WORD(batch.point.x),WORD(batch.point.y)};
                memcpy(out+4,xy,4);
                return packet(Drop,4);
            }
            return packet(batch.kind);
        }
        if(batch.kind==Text){
            size_t n=std::min<size_t>(batch.text.size()-offset,chunk/2);
            if(n){
                memcpy(out+4,batch.text.data()+offset,n*2);
                offset+=n;
                return packet(Data,DWORD(n*2));
            }
        }
        if(reader.is_open()){
            reader.read(reinterpret_cast<char*>(out+4),chunk);
            if(reader.bad())throw std::ios_base::failure("read");
            if(reader.gcount())return packet(Data,DWORD(reader.gcount()));
            reader.close();
        }
        if(tree!=fs::recursive_directory_iterator{}||!batch.files.empty()){
            bool nested=tree!=fs::recursive_directory_iterator{};
            auto path=nested?tree->path():batch.files.front();
            WORD depth=nested?WORD(tree.depth()+1):0;
            DWORD attr=GetFileAttributesW(path.c_str());
            if(attr==INVALID_FILE_ATTRIBUTES||(attr&FILE_ATTRIBUTE_REPARSE_POINT))throw std::ios_base::failure("path");
            bool dir=(attr&FILE_ATTRIBUTE_DIRECTORY)!=0;
            if(!dir){
                reader.open(path,std::ios::binary);
                if(!reader)throw std::ios_base::failure("open");
            }
            if(nested)++tree;
            else{
                batch.files.pop_front();
                if(dir)tree=fs::recursive_directory_iterator(path);
            }
            auto name=path.filename().wstring();
            if(name.empty()||name.size()>255)throw std::ios_base::failure("name");
            memcpy(out+4,name.data(),name.size()*2);
            return packet(dir?Folder:File,DWORD(name.size()*2),depth);
        }
        finish();
        return packet(End);
    }

    void finish(){
        reader.close();
        tree={};
        offset=0;
        sending=false;
        pending.pop_front();
    }

    void reset(){
        sink.close();
        discard(stage);
        receiving=0;
        text.clear();
        parents.clear();
        items.clear();
        destination.clear();
    }

    void publish(){
        bool files=receiving!=Text;
        if(files){
            for(auto &path:items){
                text+=path.native();
                text+=L'\0';
            }
        }
        size_t bytes=(text.size()+1)*2,header=files?sizeof(DROPFILES):0;
        HGLOBAL data=GlobalAlloc(GHND,header+bytes);
        if(!data)return;
        auto p=static_cast<BYTE*>(GlobalLock(data));
        if(p){
            if(files){
                auto drop=reinterpret_cast<DROPFILES*>(p);
                drop->pFiles=sizeof(DROPFILES);
                drop->fWide=TRUE;
            }
            memcpy(p+header,text.c_str(),bytes);
            GlobalUnlock(data);
            for(int i=0;i<10;i++){
                if(!OpenClipboard(owner)){Sleep(5);continue;}
                if(EmptyClipboard()&&SetClipboardData(files?CF_HDROP:CF_UNICODETEXT,data)){
                    data=nullptr;
                    stage.swap(clipboardFiles);
                }
                sequence=GetClipboardSequenceNumber();
                CloseClipboard();
                break;
            }
        }
        if(data)GlobalFree(data);
    }

    void receive(const BYTE *in,DWORD size){
        BYTE kind=in[0]&0xef;
        DWORD n=size-4-((in[0]>>4)&1);
        if(n>chunk)return reset();
        WORD depth;
        memcpy(&depth,in+2,2);
        auto p=in+4;
        if(kind<=Drop){
            reset();
            if(kind!=Text){
                if(kind==Drop){
                    if(n!=4)return;
                    DWORD xy;
                    memcpy(&xy,p,4);
                    if(host){
                        std::lock_guard lock(mutex);
                        destination.swap(dropHere);
                    }else destination=folder(screen(LOWORD(xy),HIWORD(xy)));
                }
                GUID id;
                wchar_t name[40];
                if(FAILED(CoCreateGuid(&id)))return;
                StringFromGUID2(id,name,40);
                auto dir=(destination.empty()?fs::temp_directory_path():destination)/name;
                if(!fs::create_directory(dir))return;
                stage=dir;
                parents.push_back(stage);
            }
            receiving=kind;
        }else if(receiving){
            if(kind==Data){
                if(receiving==Text&&!(n&1)&&text.size()+n/2<=16777216)text.append(reinterpret_cast<const wchar_t*>(p),n/2);
                else if(!sink.is_open()||!sink.write(reinterpret_cast<const char*>(p),n))reset();
                return;
            }
            if(sink.is_open()){
                sink.close();
                if(!sink)return reset();
            }
            if(kind==End){
                if(!destination.empty()){
                    for(auto &path:items){
                        auto target=destination/path.filename();
                        for(int i=2;fs::exists(target);i++)target=destination/(path.stem().wstring()+L" ("+std::to_wstring(i)+L")"+path.extension().wstring());
                        if(!MoveFileW(path.c_str(),target.c_str()))return reset();
                    }
                }else if(receiving==Text||!items.empty())publish();
                reset();
            }else if((kind==Folder||kind==File)&&depth<parents.size()&&n&&n<=510&&!(n&1)){
                std::wstring name(reinterpret_cast<const wchar_t*>(p),n/2);
                if(name.find_first_of(L"\\/:*?\"<>|")!=name.npos||name.find(L'\0')!=name.npos||name.back()=='.'||name.back()==' ')return reset();
                parents.resize(depth+1);
                auto path=parents.back()/name;
                if(fs::exists(path))return reset();
                if(!depth)items.push_back(path);
                if(kind==Folder){
                    if(!fs::create_directory(path))return reset();
                    parents.push_back(path);
                }else{
                    sink.open(path,std::ios::binary);
                    if(!sink)reset();
                }
            }else reset();
        }
    }
};

extern "C" __declspec(dllexport) DWORD MirrorTransfer(Exchange *state,const BYTE *in,DWORD size,BYTE *out){
    std::lock_guard lock(state->mutex);
    if(in&&size>=4&&size<=16384){
        if(in[0]==0xd8){
            if(state->retry&&in[2]==state->sendBit){
                state->outgoing.pop_front();
                state->sendBit^=8;
                state->retry=0;
                state->wake.notify_one();
            }
        }else if(in[0]>=0xe0&&state->incoming.size()<8){
            BYTE bit=in[0]&8;
            if(bit==state->receiveBit){
                state->incoming.emplace_back(in,in+size);
                state->incoming.back()[0]&=0xf7;
                state->receiveBit^=8;
                state->wake.notify_one();
            }
            state->ack=0x80|bit;
        }
    }
    if(!out)return 0;
    if(state->ack){
        out[0]=0xd8;
        out[2]=state->ack&8;
        out[3]=0;
        state->ack=0;
        return 4;
    }
    if(state->outgoing.empty()||GetTickCount64()<state->retry)return 0;
    auto &packet=state->outgoing.front();
    memcpy(out,packet.data(),packet.size());
    out[0]|=state->sendBit;
    state->retry=GetTickCount64()+500;
    return DWORD(packet.size());
}
