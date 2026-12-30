// StreamFix tray controller and one-shot recovery helper.
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <wintrust.h>
#include <softpub.h>
#include <shlobj.h>
#include <shldisp.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <cstdio>
#include <string>
#include <vector>
#include <stdexcept>
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>
#include <algorithm>
#include <deque>
#include <utility>
#include <array>
#include <cmath>
#include <type_traits>
#include "version.h"

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using Str = std::wstring;
static constexpr DWORD accessQuery = SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
static constexpr wchar_t settings[] = L"Software\\StreamFix";
static Str executable,logPath;
static Handle single(nullptr,CloseHandle);
static std::atomic_bool ending=false;
static bool alive(HANDLE h) { return h && WaitForSingleObject(h,0)==WAIT_TIMEOUT; }
static Str directory(const Str& path) { return path.substr(0,path.find_last_of(L'\\')); }
static void logLine(const Str& text) {
    if (logPath.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (GetFileAttributesExW(logPath.c_str(),GetFileExInfoStandard,&attr) &&
        attr.nFileSizeLow>65536)
        MoveFileExW(logPath.c_str(),(logPath+L".old").c_str(),MOVEFILE_REPLACE_EXISTING);
    Handle file(CreateFileW(logPath.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,
                          nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr),CloseHandle);
    if (file.get()==INVALID_HANDLE_VALUE) { file.release(); return; }
    SYSTEMTIME t; GetLocalTime(&t);
    wchar_t time[64];
    swprintf_s(time,L"%04u-%02u-%02u %02u:%02u:%02u [%lu] ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,GetCurrentProcessId());
    auto line=time+text+L"\r\n";
    char utf8[4096];
    int bytes=WideCharToMultiByte(CP_UTF8,0,line.c_str(),-1,utf8,sizeof(utf8),nullptr,nullptr);
    DWORD written;
    if (bytes>1) WriteFile(file.get(),utf8,bytes-1,&written,nullptr);
}

static void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static bool signedBy(const wchar_t* path, const wchar_t* publisher) {
    WINTRUST_FILE_INFO file{};
    file.cbStruct=sizeof(file);
    file.pcwszFilePath=path;
    WINTRUST_DATA data{};
    data.cbStruct=sizeof(data);
    data.dwUIChoice=WTD_UI_NONE;
    data.fdwRevocationChecks=WTD_REVOKE_NONE;
    data.dwUnionChoice=WTD_CHOICE_FILE;
    data.pFile=&file;
    data.dwStateAction=WTD_STATEACTION_VERIFY;
    data.dwProvFlags=WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID policy=WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool valid=false;
    if (WinVerifyTrust(nullptr,&policy,&data)==ERROR_SUCCESS) {
        auto provider=WTHelperProvDataFromStateData(data.hWVTStateData);
        auto signer=provider ? WTHelperGetProvSignerFromChain(provider,0,FALSE,0) : nullptr;
        auto cert=signer ? WTHelperGetProvCertFromChain(signer,0) : nullptr;
        wchar_t subject[256]{};
        if (cert && CertGetNameStringW(cert->pCert,CERT_NAME_SIMPLE_DISPLAY_TYPE,0,nullptr,subject,256)>1)
            valid=_wcsicmp(subject,publisher)==0;
    }
    data.dwStateAction=WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr,&policy,&data);
    return valid;
}

static std::wstring pathOf(HANDLE p) {
    wchar_t file[2048]{};
    DWORD len=ARRAYSIZE(file);
    require(QueryFullProcessImageNameW(p,0,file,&len),"Cannot read process path");
    return file;
}

static LUID login(HANDLE process) {
    HANDLE raw{};
    require(OpenProcessToken(process,TOKEN_QUERY,&raw),"Cannot query process token");
    Handle token(raw,CloseHandle);
    TOKEN_STATISTICS stat{};
    DWORD n=0;
    TOKEN_ELEVATION elevation{};
    alignas(TOKEN_MANDATORY_LABEL) BYTE label[256]{};
    require(GetTokenInformation(raw,TokenStatistics,&stat,sizeof(stat),&n) &&
        GetTokenInformation(raw,TokenElevation,&elevation,sizeof(elevation),&n) &&
        GetTokenInformation(raw,TokenIntegrityLevel,label,sizeof(label),&n),"Cannot read token");
    auto sid=reinterpret_cast<TOKEN_MANDATORY_LABEL*>(label)->Label.Sid;
    require(!IsTokenRestricted(raw) && !elevation.TokenIsElevated &&
        *GetSidSubAuthority(sid,*GetSidSubAuthorityCount(sid)-1)==SECURITY_MANDATORY_MEDIUM_RID,
        "Expected normal, unrestricted, non-elevated desktop process");
    return stat.AuthenticationId;
}

static bool loaded(DWORD id,const wchar_t* name) {
    Handle h(nullptr,CloseHandle);
    for (int i=0;i<3;i++) {
        HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,id);
        if (snap!=INVALID_HANDLE_VALUE) { h.reset(snap); break; }
        if (GetLastError()!=ERROR_BAD_LENGTH) break;
    }
    if (!h) return false;
    MODULEENTRY32W m{};
    m.dwSize=sizeof(m);
    if (Module32FirstW(h.get(),&m)) do {
        if (!_wcsicmp(m.szModule,name)) return true;
    } while (Module32NextW(h.get(),&m));
    return false;
}


static Str versionOf(const Str& path) {
    DWORD unused=0;
    DWORD size=GetFileVersionInfoSizeW(path.c_str(),&unused);
    if (!size || size>1024*1024) return {};
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info=nullptr;
    UINT n=0;
    if (!GetFileVersionInfoW(path.c_str(),0,size,data.data()) ||
        !VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&info),&n) ||
        n<sizeof(*info) || info->dwSignature!=VS_FFI_SIGNATURE) return {};
    // Phoenix build numbers can exceed 65535, the fixed version field truncates them.
    struct Translation { WORD lang,code; };
    Translation* languages=nullptr;
    if (VerQueryValueW(data.data(),L"\\VarFileInfo\\Translation",
                       reinterpret_cast<void**>(&languages),&n) && n>=sizeof(Translation)) {
        wchar_t key[80];
        swprintf_s(key,L"\\StringFileInfo\\%04x%04x\\FileVersion",languages->lang,languages->code);
        wchar_t* value=nullptr;
        if (VerQueryValueW(data.data(),key,reinterpret_cast<void**>(&value),&n) && n>1 && n<64)
            return Str(value,n-1);
    }
    wchar_t version[64];
    swprintf_s(version,L"%u.%u.%u.%u",HIWORD(info->dwFileVersionMS),LOWORD(info->dwFileVersionMS),
        HIWORD(info->dwFileVersionLS),LOWORD(info->dwFileVersionLS));
    return version;
}

static void sameLogin(HANDLE p) {
    auto self=login(GetCurrentProcess()), other=login(p);
    require(self.LowPart==other.LowPart && self.HighPart==other.HighPart,"Different login session");
}

struct Process {
    DWORD id=0, parent=0;
    Str path;
    ULONGLONG born=0;
    explicit operator bool() const { return id!=0; }
    bool operator==(const Process& p) const { return id==p.id && born==p.born; }
    bool childOf(const Process& p) const { return p && parent==p.id && born>=p.born; }
};

static ULONGLONG creation(HANDLE h) {
    FILETIME a,b,c,d;
    require(GetProcessTimes(h,&a,&b,&c,&d),"Process exited");
    return (ULONGLONG(a.dwHighDateTime)<<32)|a.dwLowDateTime;
}
static Handle openProc(const Process& p,DWORD extra=0) {
    Handle h(OpenProcess(accessQuery|extra,FALSE,p.id),CloseHandle);
    require(alive(h.get()) && creation(h.get())==p.born && pathOf(h.get())==p.path,
            "Process has changed");
    sameLogin(h.get());
    return h;
}

struct Apps {
    Process fx,phoenix,classic;
    bool pending=false;
    explicit Apps(bool onlyFx=false) {
        Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0),CloseHandle);
        if (snapshot.get()==INVALID_HANDLE_VALUE) {
            snapshot.release();
            throw std::runtime_error("Process snapshot unavailable");
        }
        PROCESSENTRY32W e{};
        e.dwSize=sizeof(e);
        require(Process32FirstW(snapshot.get(),&e),"Process snapshot");
        DWORD session;
        require(ProcessIdToSessionId(GetCurrentProcessId(),&session),"Desktop session");
        do {
            bool isFx=!_wcsicmp(e.szExeFile,L"FxSound.exe");
            bool helper=!_wcsicmp(e.szExeFile,L"discord_media.exe");
            if (!isFx && (onlyFx || (!helper && _wcsicmp(e.szExeFile,L"Discord.exe")))) continue;
            DWORD id=e.th32ProcessID,s;
            if (!ProcessIdToSessionId(id,&s) || s!=session) continue;
            Handle h(OpenProcess(accessQuery,FALSE,id),CloseHandle);
            if (!alive(h.get())) {
                if (isFx) throw std::runtime_error("FxSound unavailable");
                continue;
            }
            Process p;
            try {
                p={id,e.th32ParentProcessID,pathOf(h.get()),creation(h.get())};
            } catch (const std::runtime_error&) {
                // Discord may exit between the snapshot and QueryFullProcessImageName.
                if (!isFx && !alive(h.get())) continue;
                throw;
            }
            if (isFx) {
                require(!fx,"Multiple FxSound processes");
                fx=p;
            } else {
                bool ph=loaded(id,L"discord_media_core.dll");
                if (!ph && (helper || !loaded(id,L"discord_voice.node"))) { pending=true; continue; }
                auto& slot=ph ? phoenix : classic;
                // On split Phoenix, group FxSound beside discord_media.exe. On
                // this Windows build the root capture still hears grandchildren.
                // Resolve the pair in either enumeration order and retain the
                // standalone engine fallback when no matching host is loaded.
                if (!slot || (ph && !helper && slot.childOf(p) &&
                              !_wcsicmp(directory(slot.path).c_str(),directory(p.path).c_str())))
                    slot=p;
            }
        } while (Process32NextW(snapshot.get(),&e));
    }
};

// Lock the signed image against replacement between validation and launch.
static Handle verify(const Str& path,bool fx) {
    auto base=path.substr(path.find_last_of(L'\\')+1);
    require(path.size()<2048 && path.size()>3 && path[1]==L':' && path[2]==L'\\' &&
            (fx ? !_wcsicmp(base.c_str(),L"FxSound.exe") :
            (!_wcsicmp(base.c_str(),L"Discord.exe") || !_wcsicmp(base.c_str(),L"discord_media.exe"))),
            "Unexpected executable name");
    Handle lock(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL,nullptr),CloseHandle);
    if (lock.get()==INVALID_HANDLE_VALUE) { lock.release(); throw std::runtime_error("Image unavailable"); }
    require(!versionOf(path).empty() && signedBy(path.c_str(),fx ? L"FxSound, LLC" : L"Discord Inc."),
            "File version or publisher mismatch");
    return lock;
}

// Ask the desktop shell to restore its usual lifecycle on rollback.
static bool startNormally(const wchar_t* fxPath) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IShellWindows> windows;
    ComPtr<IDispatch> desktop, background, app;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IShellFolderViewDual> folder;
    ComPtr<IShellDispatch2> shell;
    VARIANT location{},empty{};
    location.vt=VT_I4;
    location.lVal=CSIDL_DESKTOP;
    long hwnd=0;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows,nullptr,CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&windows))) ||
        windows->FindWindowSW(&location,&empty,SWC_DESKTOP,&hwnd,SWFO_NEEDDISPATCH,&desktop)!=S_OK ||
        !desktop || FAILED(IUnknown_QueryService(desktop.Get(),SID_STopLevelBrowser,IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND,IID_PPV_ARGS(&background))) ||
        FAILED(background.As(&folder)) || FAILED(folder->get_Application(&app)) ||
        FAILED(app.As(&shell))) return false;
    BSTR file=SysAllocString(fxPath);
    if (!file) return false;
    HRESULT hr=shell->ShellExecute(file,empty,empty,empty,empty);
    SysFreeString(file);
    if (FAILED(hr)) return false;
    return true;
}

static DWORD fxThread(DWORD pid) {
    struct Target { DWORD pid,thread; } target{pid,0};
    EnumWindows([](HWND w, LPARAM context) -> BOOL {
        auto& t=*reinterpret_cast<Target*>(context);
        DWORD id;
        DWORD tid=GetWindowThreadProcessId(w,&id);
        wchar_t type[128]{};
        if (id==t.pid && GetClassNameW(w,type,128) && !wcsncmp(type,L"FXSOUND_",8)) {
            t.thread=tid;
            return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&target));
    return target.thread;
}

static void shutdownFx(const Process& fx) {
    auto process=openProc(fx);
    DWORD tid=fxThread(fx.id);
    require(!ending && tid && alive(process.get()) && PostThreadMessageW(tid,WM_QUIT,0,0),
            "FxSound not ready for shutdown");
    require(WaitForSingleObject(process.get(),10000)==WAIT_OBJECT_0,"FxSound did not exit; no forced stop");
}

static bool waitReady(const Process& fx,int ms) {
    auto h=openProc(fx);
    while (ms>0 && alive(h.get())) {
        if (fxThread(fx.id)) return WaitForSingleObject(h.get(),550)==WAIT_TIMEOUT;
        WaitForSingleObject(h.get(),100);
        ms-=100;
    }
    return false;
}

struct Launch {
    Handle media;
    HANDLE parent;
    STARTUPINFOEXW si{};
    std::vector<BYTE> storage;
    bool job=false;
    explicit Launch(const Process& p) : media(openProc(p,PROCESS_CREATE_PROCESS)),parent(media.get()) {
        BOOL inJob=FALSE;
        PROCESS_MITIGATION_CHILD_PROCESS_POLICY policy{};
        require(IsProcessInJob(parent,nullptr,&inJob) &&
            GetProcessMitigationPolicy(parent,ProcessChildProcessPolicy,&policy,sizeof(policy)) &&
            !policy.NoChildProcessCreation,"Discord child policy does not allow launch");
        job=inJob!=FALSE;
        SIZE_T size=0;
        InitializeProcThreadAttributeList(nullptr,1,0,&size);
        storage.resize(size);
        si.StartupInfo.cb=sizeof(si);
        si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        require(InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size),"Startup attributes");
        if (!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                       &parent,sizeof(parent),nullptr,nullptr)) {
            DeleteProcThreadAttributeList(si.lpAttributeList);
            throw std::runtime_error("Cannot configure audio tree");
        }
    }
    ~Launch() { if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList); }
    Process start(const Str& path) {
        require(!ending && alive(parent),"Discord exited before launch");
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(path.c_str(),nullptr,nullptr,nullptr,FALSE,EXTENDED_STARTUPINFO_PRESENT,
                            nullptr,directory(path).c_str(),&si.StartupInfo,&pi)) {
            logLine(L"CreateProcess error "+std::to_wstring(GetLastError()));
            throw std::runtime_error("Cannot launch grouped FxSound");
        }
        CloseHandle(pi.hThread);
        Handle child(pi.hProcess,CloseHandle);
        Process fx{pi.dwProcessId,GetProcessId(parent),path,creation(child.get())};
        require(waitReady(fx,7500) && alive(parent),"Launch did not stabilize");
        auto actual=Apps(true).fx;
        require(actual==fx && actual.parent==fx.parent,"Unexpected FxSound parent");
        return actual;
    }
};

struct Recovery {
    DWORD media=0, previous=0;
    ULONGLONG born=0;
    wchar_t file[2048]{};
    bool owns(const Process& p) const { return media && p.parent==media && p.born>=born && p.path==file; }
};

// Called only after taking responsibility for an already running FxSound.
// Leave any independently relaunched copy alone, including after an update.
static bool restore(const Recovery& r,bool crash=false) {
    if (!r.media || ending) return true;
    try {
        Str path=r.file;
        auto fx=Apps(true).fx;
        if (crash && fx && fx.id==r.previous) {
            auto h=openProc(fx);
            WaitForSingleObject(h.get(),10000);
            fx=Apps(true).fx;
        }
        if (fx && !r.owns(fx)) return true;
        auto image=verify(path,true);
        if (fx) {
            if (!waitReady(fx,5000)) fx=Apps(true).fx;
            if (fx && r.owns(fx)) shutdownFx(fx);
        }
        if (ending || Apps(true).fx) return true;
        logLine(L"Restoring normal FxSound");
        if (startNormally(path.c_str())) {
            for (int i=0;i<30 && !ending;i++) {
                Sleep(150);
                auto p=Apps(true).fx;
                if (p && waitReady(p,6000)) return true;
            }
        }
        if (ending) return true;
        if (auto present=Apps(true).fx) return waitReady(present,3000);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        require(CreateProcessW(path.c_str(),nullptr,nullptr,nullptr,FALSE,0,nullptr,
                directory(path).c_str(),&si,&pi),"Normal launch failed");
        CloseHandle(pi.hThread);
        Handle process(pi.hProcess,CloseHandle);
        return WaitForSingleObject(process.get(),1800)==WAIT_TIMEOUT;
    } catch (const std::exception& e) {
        auto msg=std::string(e.what());
        logLine(L"Restore: "+Str(msg.begin(),msg.end()));
        return false;
    }
}

static int rescue(const Str& args) {
    // Both handles belong to this process and are inherited from the controller.
    if (!args.starts_with(L"--recovery ")) return 2;
    wchar_t* end=nullptr;
    auto input=wcstoull(args.c_str()+11,&end,10);
    if (!input || *end!=L' ') return 2;
    auto signal=wcstoull(end+1,&end,10);
    if (!signal || *end) return 2;
    HANDLE pipe=reinterpret_cast<HANDLE>(input);
    if (!pipe || GetFileType(pipe)!=FILE_TYPE_PIPE) return 2;
    ULONG server=0;
    if (!GetNamedPipeServerProcessId(pipe,&server)) return 2;
    Handle source(OpenProcess(accessQuery,FALSE,server),CloseHandle);
    if (!source || pathOf(source.get())!=executable) return 2;
    sameLogin(source.get());
    Handle ready(reinterpret_cast<HANDLE>(signal),CloseHandle);
    if (!SetEvent(ready.get())) return 2;
    ready.reset();
    Recovery r{},next{};
    DWORD n,used=0;
    while (ReadFile(pipe,reinterpret_cast<BYTE*>(&next)+used,sizeof(next)-used,&n,nullptr) && n) {
        used+=n;
        if (used!=sizeof(next)) continue;
        used=0;
        if (!next.media) return 0;
        r=next;
        r.file[ARRAYSIZE(r.file)-1]=0;
    }
    if (!r.media || GetSystemMetrics(SM_SHUTTINGDOWN)) return 0;
    auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    logLine(L"Controller disconnected; checking FxSound");
    for (int i=0;i<3 && !GetSystemMetrics(SM_SHUTTINGDOWN);i++) {
        if (restore(r,true)) { if (SUCCEEDED(com)) CoUninitialize(); return 0; }
        Sleep(2000);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 1;
}

struct Guard {
    Handle write{nullptr,CloseHandle}, child{nullptr,CloseHandle};
    Recovery state{};
    bool up() const { return alive(child.get()); }
    void arm(const Recovery& r) {
        if (!up()) {
            SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
            HANDLE a,b;
            require(CreatePipe(&a,&b,&sa,16384),"Recovery pipe");
            Handle read(a,CloseHandle);
            write.reset(b);
            require(SetHandleInformation(b,HANDLE_FLAG_INHERIT,0),"Recovery pipe flags");
            Handle ready(CreateEventW(&sa,TRUE,FALSE,nullptr),CloseHandle);
            require(ready!=nullptr,"Recovery event");
            // Keep the single-instance lock through crash recovery. Never pass the writer.
            HANDLE inherited[]={read.get(),ready.get(),single.get()};
            STARTUPINFOEXW si{};
            si.StartupInfo.cb=sizeof(si);
            SIZE_T size=0;
            InitializeProcThreadAttributeList(nullptr,1,0,&size);
            std::vector<BYTE> storage(size);
            si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
            require(InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size),"Recovery attributes");
            std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,decltype(&DeleteProcThreadAttributeList)>
                attrs(si.lpAttributeList,DeleteProcThreadAttributeList);
            require(UpdateProcThreadAttribute(attrs.get(),0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                    inherited,sizeof(inherited),nullptr,nullptr),"Recovery handle list");
            PROCESS_INFORMATION pi{};
            auto cmd=L"\""+executable+L"\" --recovery "+std::to_wstring(reinterpret_cast<UINT_PTR>(a))+
                     L" "+std::to_wstring(reinterpret_cast<UINT_PTR>(ready.get()));
            require(CreateProcessW(executable.c_str(),cmd.data(),nullptr,nullptr,TRUE,
                    EXTENDED_STARTUPINFO_PRESENT,nullptr,directory(executable).c_str(),
                    &si.StartupInfo,&pi),"Cannot start recovery");
            CloseHandle(pi.hThread);
            child.reset(pi.hProcess);
            read.reset();
            HANDLE wait[]={child.get(),ready.get()};
            if (WaitForMultipleObjects(2,wait,FALSE,5000)!=WAIT_OBJECT_0+1) {
                write.reset();
                child.reset();
                throw std::runtime_error("Recovery did not confirm readiness");
            }
        }
        DWORD n=0;
        require(WriteFile(write.get(),&r,sizeof(r),&n,nullptr) && n==sizeof(r),"Recovery disconnected");
        state=r;
    }
    void release() {
        if (up()) {
            Recovery clear{};
            DWORD n;
            WriteFile(write.get(),&clear,sizeof(clear),&n,nullptr);
            write.reset();
            WaitForSingleObject(child.get(),1500);
        }
        child.reset();
        write.reset();
        state={};
    }
    bool rollback() {
        if (!state.media) return true;
        if (!restore(state)) return false;
        release();
        return true;
    }
};

static HWND window;
static constexpr UINT refreshIcon=WM_APP+10, trayEvent=WM_APP+11;
static std::atomic_bool enabled=true,quit=false,preferClassic=false;
static Handle wake(nullptr,CloseHandle);
static std::mutex statusLock;
struct View {
    Str status=L"Checking…",client=L"Discord",details;
    bool both=false,active=false;
    bool operator==(const View&) const = default;
};
static View display;
static void publish(const View& v) {
    std::lock_guard lock(statusLock);
    if (display==v) return;
    display=v;
    logLine(v.status+L" | "+v.client+L" | "+v.details);
    PostMessageW(window,refreshIcon,0,0);
}

static Str describe(const Process& p) {
    return p ? versionOf(p.path)+L" (PID "+std::to_wstring(p.id)+L")" : L"not running";
}
static Str errorText(const std::exception& e) {
    std::string s=e.what();
    return Str(s.begin(),s.end());
}

// All process transitions are serialized on this worker. The UI only posts intent.
struct Controller {
    Guard guard;
    Handle fxWait{nullptr,CloseHandle},mediaWait{nullptr,CloseHandle};
    Process fx,media,failedTarget,rejectedFx,rejectedTarget;
    std::deque<ULONGLONG> attempts;
    ULONGLONG blockedUntil=0, missingSince=0;
    bool lastEnabled=false,lastClassic=false;
    View view;
    DWORD report(const Str& s,DWORD delay=30000,bool active=false) {
        view.status=s;
        view.active=active;
        publish(view);
        return delay;
    }
    void watch(const Process& f,const Process& m) {
        if (!(f==fx)) {
            fxWait.reset(); fx={};
            if (f) { fxWait=openProc(f); fx=f; }
        }
        if (!(m==media)) {
            mediaWait.reset(); media={};
            if (m) { mediaWait=openProc(m); media=m; }
        }
    }
    DWORD reconcile() {
        const auto now=GetTickCount64();
        bool on=enabled && !quit,classic=preferClassic;
        if (lastEnabled!=on || lastClassic!=classic) {
            blockedUntil=0; attempts.clear(); missingSince=0;
            rejectedFx={}; rejectedTarget={}; failedTarget={};
            lastEnabled=on; lastClassic=classic;
        }
        if (!on && guard.state.media) {
            report(L"Restoring FxSound…");
            if (!guard.rollback()) return report(L"Restore pending",5000);
        }
        Apps a;
        auto target=classic && a.classic ? a.classic : (a.phoenix ? a.phoenix : a.classic);
        // A disappearing updater must not put a different, healthy client on cooldown.
        // Keep the rolling cap across all automatic switches.
        if (failedTarget && target && !(target==failedTarget)) {
            blockedUntil=0;
            failedTarget={};
        }
        view.both=a.phoenix && a.classic;
        Str kind=!target ? L"Not detected" : target==a.phoenix ? L"Phoenix" : L"Classic";
        view.client=L"Discord: "+kind+(view.both ? L" only (both running)" : L"");
        view.details=L"Discord "+describe(target)+L" | FxSound "+describe(a.fx);
        if (!on) { watch({},{}); return report(L"Disabled",60000); }
        auto owned=guard.state.owns(a.fx);
        if (owned && !guard.up()) guard.arm(guard.state);
        if (owned && target && a.fx.childOf(target)) {
            watch(a.fx,target);
            missingSince=0;
            return report(L"Active",30000,true);
        }
        if (guard.state.media && !owned && a.fx) guard.release();
        if (guard.state.media && (!a.fx || !target || !a.fx.childOf(target))) {
            if (owned && alive(mediaWait.get()) && !target) {
                // A failed module snapshot during an update is not a process exit.
                return report(L"Checking Discord…",3000,true);
            }
            // Let an updater or the FxSound singleton finish its own relaunch.
            if (!missingSince) missingSince=now;
            auto elapsed=now-missingSince;
            DWORD grace=a.fx ? 3200 : 1100;
            if (elapsed<grace) {
                watch(a.fx,target);
                return report(L"Waiting for restart…",400);
            }
            if (!target || now<blockedUntil) {
                report(L"Restoring FxSound…");
                if (!guard.rollback()) return report(L"Restore pending",5000);
                missingSince=0;
                return 600;
            }
        }
        watch(a.fx,target);
        if (!target) return report(L"Waiting for Discord",a.pending ? 5000 : 15000);
        if (!a.fx && !guard.state.media) return report(L"Waiting for FxSound",15000);
        if (rejectedFx && rejectedFx==a.fx && rejectedTarget==target)
            return report(L"Suspended · toggle to retry");
        if (now<blockedUntil) return report(L"Retry paused",DWORD(blockedUntil-now));
        if (a.fx && !fxThread(a.fx.id)) return report(L"FxSound starting…",2000);
        while (!attempts.empty() && now-attempts.front()>60000) attempts.pop_front();
        if (attempts.size()>=3) {
            failedTarget={};
            blockedUntil=now+120000;
            guard.rollback();
            return report(L"Restart limit reached",120000);
        }
        const Str path=a.fx ? a.fx.path : Str(guard.state.file);
        auto fxImage=verify(path,true);
        auto dcImage=verify(target.path,false);
        Launch launch(target);
        Recovery record{target.id,a.fx.id,target.born};
        wcscpy_s(record.file,path.c_str());
        // Verify everything, including recovery readiness, before requesting a quit.
        if (!owned) guard.arm(record);
        if (a.fx.childOf(target)) {
            missingSince=0;
            return report(L"Active",30000,true);
        }
        if (!enabled || quit || ending || classic!=preferClassic) return 1;
        report(L"Applying…");
        attempts.push_back(now);
        logLine(launch.job ? L"Discord in Job; monitoring both processes" : L"Discord without Job");
        if (a.fx) shutdownFx(a.fx);
        if (quit || !enabled || ending) return 1;
        if (owned || !guard.up()) guard.arm(record);
        auto child=launch.start(path);
        watch(child,target);
        missingSince=0;
        view.details=L"Discord "+describe(target)+L" | FxSound "+describe(child);
        return report(L"Active",30000,true);
    }
    void loop() {
        while (!quit && !ending) {
            DWORD timeout=30000;
            try {
                timeout=reconcile();
            } catch (const std::exception& e) {
                logLine(L"Transition: "+errorText(e));
                // A failed observation alone must not tear down a working tree.
                bool stable=guard.state.owns(fx) && alive(fxWait.get()) &&
                            alive(mediaWait.get()) && guard.up() && fx.childOf(media);
                if (!stable && guard.state.media && guard.rollback()) {
                    // A failed attach must never keep bouncing the same healthy playback process.
                    try {
                        rejectedFx=Apps(true).fx;
                        rejectedTarget=media;
                    } catch (...) { rejectedFx={}; }
                }
                failedTarget=media;
                blockedUntil=GetTickCount64()+60000;
                view.details=errorText(e);
                timeout=report(L"Check diagnostics",stable ? 15000 : 5000);
            }
            HANDLE list[4]={wake.get()};
            DWORD n=1;
            if (fxWait) list[n++]=fxWait.get();
            if (mediaWait) list[n++]=mediaWait.get();
            if (guard.child && guard.state.media) list[n++]=guard.child.get();
            DWORD result=WaitForMultipleObjects(n,list,FALSE,timeout);
            if (result==WAIT_FAILED) Sleep(1000);
            if (guard.child && !guard.up()) guard.child.reset();
            if (fxWait && !alive(fxWait.get())) { fxWait.reset(); fx={}; }
            if (mediaWait && !alive(mediaWait.get())) { mediaWait.reset(); media={}; }
        }
        if (ending) guard.release();
        else {
            report(L"Restoring FxSound…");
            if (!guard.rollback()) {
                Sleep(1000);
                guard.rollback(); // Broken pipe hands the final retry to recovery.
            }
        }
    }
};

static constexpr wchar_t runKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr wchar_t className[]=L"StreamFix.Tray.1";
static UINT taskbarMessage,shellMessage;
static HICON icons[2]{};
static NOTIFYICONDATAW tray{};
static UINT dpi=96;

static bool readSetting(const wchar_t* name,bool fallback) {
    DWORD v=0,n=sizeof(v);
    return RegGetValueW(HKEY_CURRENT_USER,settings,name,RRF_RT_REG_DWORD,nullptr,&v,&n)==ERROR_SUCCESS
        ? v!=0 : fallback;
}
static void saveSetting(const wchar_t* name,bool b) {
    DWORD v=b;
    if (RegSetKeyValueW(HKEY_CURRENT_USER,settings,name,REG_DWORD,&v,sizeof(v))!=ERROR_SUCCESS)
        logLine(L"Cannot save preference");
}
static Str startupEntry() {
    wchar_t cmd[4096]{};
    DWORD n=sizeof(cmd);
    if (RegGetValueW(HKEY_CURRENT_USER,runKey,L"StreamFix",RRF_RT_REG_SZ,nullptr,cmd,&n)==ERROR_SUCCESS)
        return cmd;
    return {};
}
static void toggleStartup() {
    auto entry=startupEntry(),desired=L"\""+executable+L"\"";
    if (!entry.empty() && entry!=desired) {
        MessageBoxW(window,L"The StreamFix startup entry points to another installation.",
                    L"StreamFix",MB_ICONWARNING);
        return;
    }
    auto rc=entry.empty() ? RegSetKeyValueW(HKEY_CURRENT_USER,runKey,L"StreamFix",REG_SZ,
                            desired.c_str(),DWORD((desired.size()+1)*sizeof(wchar_t))) :
                            RegDeleteKeyValueW(HKEY_CURRENT_USER,runKey,L"StreamFix");
    if (rc!=ERROR_SUCCESS) MessageBoxW(window,L"Could not change startup.",L"StreamFix",MB_ICONWARNING);
}

// Five rounded faders, drawn at 4x resolution for a crisp small monochrome glyph.
static HICON makeIcon(bool active) {
    int n=GetSystemMetricsForDpi(SM_CXSMICON,dpi);
    BITMAPINFO bi{};
    bi.bmiHeader={sizeof(BITMAPINFOHEADER),n,-n,1,32,BI_RGB};
    DWORD* bits=nullptr;
    auto bmp=CreateDIBSection(nullptr,&bi,DIB_RGB_COLORS,reinterpret_cast<void**>(&bits),nullptr,0);
    if (!bmp) return nullptr;
    DWORD light=0,size=sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&size);
    int heights[]={2,4,7,4,2};
    for (int y=0;y<n;y++) for (int x=0;x<n;x++) {
        unsigned count=0;
        for (int a=0;a<4;a++) for (int b=0;b<4;b++) {
            double u=(x*4+a+0.5)*4/n-8, v=(y*4+b+0.5)*4/n-8;
            for (int j=0;j<5;j++) {
                double dx=u-(j-2)*3,dy=std::max(0.,std::abs(v)-(active ? heights[j]-1 : 0));
                if (dx*dx+dy*dy<=1.05) { ++count; break; }
            }
        }
        unsigned alpha=(count*255+8)/16;
        bits[y*n+x]=(alpha<<24)|(light ? 0 : alpha*0x010101);
    }
    std::vector<BYTE> zero(((n+15)/16)*2*n);
    auto mask=CreateBitmap(n,n,1,1,zero.data());
    ICONINFO ii{TRUE,0,0,mask,bmp};
    auto icon=CreateIconIndirect(&ii);
    DeleteObject(mask); DeleteObject(bmp);
    return icon;
}
static View snapshot() {
    std::lock_guard lock(statusLock);
    return display;
}
static void updateTray(bool add=false) {
    auto v=snapshot();
    tray.cbSize=sizeof(tray);
    tray.hWnd=window;
    tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE|NIF_SHOWTIP;
    tray.uCallbackMessage=trayEvent;
    tray.hIcon=icons[v.active];
    wcsncpy_s(tray.szTip,(L"StreamFix " SF_VERSION L" · "+v.status+L"\n"+v.client).c_str(),_TRUNCATE);
    if (add || !Shell_NotifyIconW(NIM_MODIFY,&tray)) {
        if (!Shell_NotifyIconW(NIM_ADD,&tray)) { SetTimer(window,2,4000,nullptr); return; }
        tray.uVersion=NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION,&tray);
    }
    KillTimer(window,2);
}
static void drawIcons() {
    dpi=GetDpiForSystem();
    for (int i=0;i<2;++i) {
        if (icons[i]) DestroyIcon(icons[i]);
        icons[i]=makeIcon(i!=0);
    }
}
enum Menu { Toggle=101, Startup, Diagnostics, ExitApp, Phoenix, Classic };
static void command(UINT id) {
    if (quit) return;
    switch (id) {
    case Toggle:
        enabled=!enabled;
        saveSetting(L"Enabled",enabled);
        SetEvent(wake.get());
        break;
    case Classic: case Phoenix:
        preferClassic=id==Classic;
        saveSetting(L"PreferClassic",preferClassic);
        SetEvent(wake.get());
        break;
    case Startup: toggleStartup(); break;
    case Diagnostics: {
        auto v=snapshot();
        auto msg=v.status+L"\n"+v.client+L"\n"+v.details+
            L"\n\nOnly one Discord client can be protected at a time.\n"
            L"Switching clients briefly restarts FxSound.\n"
            L"Disable before closing FxSound intentionally.\n\nLog: "+logPath+L"\n\nOpen log?";
        if (MessageBoxW(window,msg.c_str(),L"StreamFix " SF_VERSION,MB_YESNO|MB_ICONINFORMATION)==IDYES)
            ShellExecuteW(window,L"open",logPath.c_str(),nullptr,nullptr,SW_SHOW);
        break;
    }
    case ExitApp:
        quit=true;
        SetEvent(wake.get());
        break;
    }
}
static void menuAt(POINT pt) {
    auto v=snapshot();
    HMENU m=CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m,MF_STRING|MF_DISABLED,0,L"StreamFix " SF_VERSION);
    AppendMenuW(m,MF_STRING|MF_DISABLED,0,v.status.c_str());
    AppendMenuW(m,MF_STRING|MF_DISABLED,0,v.client.c_str());
    if (v.both) {
        AppendMenuW(m,MF_STRING,Phoenix,L"Use Phoenix");
        AppendMenuW(m,MF_STRING,Classic,L"Use Classic");
        CheckMenuRadioItem(m,Phoenix,Classic,preferClassic ? Classic : Phoenix,MF_BYCOMMAND);
    }
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);
    AppendMenuW(m,MF_STRING,Toggle,enabled ? L"Disable" : L"Enable");
    AppendMenuW(m,MF_STRING|(startupEntry()==L"\""+executable+L"\"" ? MF_CHECKED : 0),
                Startup,L"Start with Windows");
    AppendMenuW(m,MF_STRING,Diagnostics,L"Diagnostics…");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);
    AppendMenuW(m,MF_STRING,ExitApp,L"Exit");
    SetForegroundWindow(window);
    auto id=TrackPopupMenuEx(m,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_BOTTOMALIGN,
                             pt.x,pt.y,window,nullptr);
    DestroyMenu(m);
    PostMessageW(window,WM_NULL,0,0);
    Shell_NotifyIconW(NIM_SETFOCUS,&tray);
    command(id);
}
static LRESULT CALLBACK wndProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==taskbarMessage && taskbarMessage) { updateTray(true); return 0; }
    if (msg==shellMessage && shellMessage && wp==HSHELL_WINDOWCREATED && enabled) {
        DWORD id=0;
        GetWindowThreadProcessId(reinterpret_cast<HWND>(lp),&id);
        Handle p(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,id),CloseHandle);
        wchar_t path[2048];
        DWORD n=ARRAYSIZE(path);
        if (p && QueryFullProcessImageNameW(p.get(),0,path,&n)) {
            auto name=PathFindFileNameW(path);
            if (!_wcsicmp(name,L"Discord.exe") || !_wcsicmp(name,L"discord_media.exe") ||
                !_wcsicmp(name,L"FxSound.exe")) SetTimer(w,1,1300,nullptr);
        }
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        KillTimer(w,wp);
        if (wp==1) SetEvent(wake.get());
        if (wp==2) updateTray();
        return 0;
    case trayEvent:
        if (!quit && (LOWORD(lp)==WM_CONTEXTMENU || LOWORD(lp)==NIN_SELECT || LOWORD(lp)==NIN_KEYSELECT)) {
            POINT pt{SHORT(LOWORD(wp)),SHORT(HIWORD(wp))};
            if (pt.x==-1 && pt.y==-1) GetCursorPos(&pt);
            menuAt(pt);
        }
        return 0;
    case WM_DISPLAYCHANGE: case WM_SETTINGCHANGE: case WM_THEMECHANGED:
        if (window) { drawIcons(); updateTray(); }
        return 0;
    case WM_POWERBROADCAST:
        if (wp==PBT_APMRESUMEAUTOMATIC) SetEvent(wake.get());
        return TRUE;
    case refreshIcon: updateTray(); return 0;
    case WM_COMMAND: command(LOWORD(wp)); return 0;
    case WM_CLOSE: command(ExitApp); return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION:
        if (wp) { ending=true; quit=true; SetEvent(wake.get()); }
        return 0;
    case WM_APP+12: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

static int mainApp(HINSTANCE instance,Str args) {
    executable=pathOf(GetCurrentProcess());
    wchar_t local[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,0,local))) {
        auto dir=Str(local)+L"\\StreamFix";
        CreateDirectoryW(dir.c_str(),nullptr);
        logPath=dir+L"\\StreamFix.log";
    }
    if (args.starts_with(L"--recovery")) return rescue(args);
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    auto mutex=CreateMutexW(&sa,FALSE,L"Local\\StreamFix.Controller.1");
    auto error=GetLastError();
    single.reset(mutex);
    if (!single || error==ERROR_ALREADY_EXISTS) return 0;
    login(GetCurrentProcess());
    wake.reset(CreateEventW(nullptr,FALSE,FALSE,nullptr));
    require(wake!=nullptr,"Event creation failed");
    enabled=readSetting(L"Enabled",true);
    preferClassic=readSetting(L"PreferClassic",false);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpszClassName=className;
    wc.lpfnWndProc=wndProc;
    wc.hInstance=instance;
    require(RegisterClassW(&wc)!=0,"RegisterClass");
    window=CreateWindowExW(WS_EX_TOOLWINDOW,className,L"StreamFix",WS_POPUP,
        0,0,0,0,nullptr,nullptr,instance,nullptr);
    require(window!=nullptr,"Tray window creation");
    taskbarMessage=RegisterWindowMessageW(L"TaskbarCreated");
    shellMessage=RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(window);
    logLine(L"StreamFix " SF_VERSION L" started");
    drawIcons();
    updateTray(true);
    std::thread worker([] {
        HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        Controller{}.loop();
        if (SUCCEEDED(hr)) CoUninitialize();
        PostMessageW(window,WM_APP+12,0,0);
    });
    MSG m{};
    while (GetMessageW(&m,nullptr,0,0)>0) { TranslateMessage(&m); DispatchMessageW(&m); }
    quit=true; SetEvent(wake.get());
    worker.join();
    DeregisterShellHookWindow(window);
    Shell_NotifyIconW(NIM_DELETE,&tray);
    DestroyWindow(window);
    for (auto icon:icons) if (icon) DestroyIcon(icon);
    logLine(L"Stopped");
    return 0;
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR args,int) {
    bool recovery=Str(args).starts_with(L"--recovery");
    HRESULT hr=recovery ? E_FAIL : CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int result=1;
    try { result=mainApp(instance,args); }
    catch (const std::exception& e) {
        logLine(errorText(e));
        if (!recovery) MessageBoxW(nullptr,errorText(e).c_str(),L"StreamFix",MB_ICONERROR);
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    return result;
}
