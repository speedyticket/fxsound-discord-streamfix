// Standalone test processes. No audio, no access to the user's Discord or FxSound.
#define UNICODE
#include <windows.h>
#include <string>
#include <cwchar>
int wmain(int argc, wchar_t** argv) {
    std::wstring mode=argc>1 ? argv[1] : L"";
    if (mode==L"command" && argc==4) {
        auto hwnd=FindWindowW(argv[2],L"StreamFix");
        return hwnd && PostMessageW(hwnd,WM_COMMAND,_wtoi(argv[3]),0) ? 0 : 1;
    }
    if (mode==L"media") {
        Sleep(240000);
        return 0;
    }
    auto file=std::wstring(2048,L'\0');
    file.resize(GetModuleFileNameW(nullptr,file.data(),2048));
    auto dir=file.substr(0,file.find_last_of(L'\\'));
    if (mode==L"job") {
        HANDLE job=CreateJobObject(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION config{};
        config.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job,JobObjectExtendedLimitInformation,&config,sizeof(config))
                 || !AssignProcessToJobObject(job,GetCurrentProcess())) return 5;
        // Simulate split Phoenix and one media process restart inside the same job.
        auto engine=dir+L"\\SFTestMedia.exe";
        for (int attempt=0;attempt<2;++attempt) {
            STARTUPINFOW si{sizeof(si)};
            PROCESS_INFORMATION pi{};
            wchar_t args[]=L"SFTestMedia.exe media";
            if (!CreateProcessW(engine.c_str(),args,nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                                nullptr,nullptr,&si,&pi)) return 6;
            CloseHandle(pi.hThread);
            DWORD result=WaitForSingleObject(pi.hProcess,240000);
            CloseHandle(pi.hProcess);
            if (result!=WAIT_OBJECT_0) return 7;
        }
        return 0;
    }
    if (GetFileAttributesW((dir+L"\\fail.once").c_str())!=INVALID_FILE_ATTRIBUTES) {
        DeleteFileW((dir+L"\\fail.once").c_str());
        return 4;
    }
    WNDCLASSW wc{};
    wc.lpszClassName=L"FXSOUND_StreamFixFixture";
    wc.lpfnWndProc=DefWindowProcW;
    wc.hInstance=GetModuleHandleW(nullptr);
    if (!RegisterClassW(&wc) || !CreateWindowExW(0,wc.lpszClassName,L"Fixture",WS_POPUP,
                       0,0,1,1,nullptr,nullptr,wc.hInstance,nullptr)) return 3;
    SetTimer(nullptr,1,240000,nullptr);
    MSG msg{};
    while (GetMessageW(&msg,nullptr,0,0)>0) {
        if (msg.message==WM_TIMER) return 0;
        DispatchMessageW(&msg);
    }
    return 0;
}
