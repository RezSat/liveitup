#pragma once
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <appmodel.h>
#include <shellapi.h>
#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <stdexcept>

namespace processes {
enum class Group { Dell, ChatGPT, Claude };
inline const wchar_t* label(Group group) {
    switch (group) {
    case Group::Dell: return L"Dell background utilities";
    case Group::ChatGPT: return L"ChatGPT desktop";
    default: return L"Claude desktop";
    }
}
inline std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) { return static_cast<wchar_t>(towlower(ch)); });
    return s;
}
inline bool starts(const std::wstring& s, const std::wstring& prefix) { return s.rfind(prefix, 0) == 0; }
inline bool ends(const std::wstring& s, const std::wstring& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size()-suffix.size(), suffix.size(), suffix) == 0;
}
inline std::wstring environment(const wchar_t* key) {
    wchar_t value[32768]{};
    const DWORD n = GetEnvironmentVariableW(key, value, ARRAYSIZE(value));
    return n && n < ARRAYSIZE(value) ? lower(value) : L"";
}
inline bool inRoot(const std::wstring& path, const std::wstring& root) {
    return !root.empty() && starts(path, root + L"\\");
}
inline bool dellName(const std::wstring& name) {
    static const wchar_t* allowed[] = {
        L"dell.techhub.instrumentation.subagent.exe",
        L"dell.techhub.instrumentation.userprocess.exe",
        L"dell.techhub.analytics.subagent.exe",
        L"dell.techhub.datamanager.subagent.exe",
        L"dell.coreservices.client.exe",
        L"dell.uca.manager.exe"
    };
    return std::any_of(std::begin(allowed), std::end(allowed), [&](const wchar_t* n){return name == n;});
}
inline bool match(Group group, std::wstring path, std::wstring family, DWORD session, DWORD currentSession) {
    path = lower(std::move(path));
    family = lower(std::move(family));
    const auto slash = path.find_last_of(L"\\/");
    const auto name = path.substr(slash == std::wstring::npos ? 0 : slash+1);
    if (group == Group::Dell) {
        const auto pf = environment(L"ProgramFiles");
        const auto pf86 = environment(L"ProgramFiles(x86)");
        return (session == 0 || session == currentSession) && dellName(name) &&
            (inRoot(path, pf.empty()?L"":pf+L"\\dell") || inRoot(path, pf86.empty()?L"":pf86+L"\\dell"));
    }
    if (session != currentSession) return false;
    if (group == Group::ChatGPT) return family == L"openai.chatgpt-desktop_2p2nqsd0c76g0";
    return family == L"claude_pzs8sxrjxfjjc";
}

struct Handle {
    HANDLE value{};
    explicit Handle(HANDLE h = nullptr): value(h) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept: value(other.value) { other.value = nullptr; }
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); value = other.value; other.value = nullptr; }
        return *this;
    }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};
struct Target {
    DWORD pid{};
    std::wstring name;
    unsigned long long working{}, privateBytes{};
    bool memoryKnown{};
    Handle process;
};
inline std::wstring pathOf(HANDLE h) {
    wchar_t path[32768]{};
    DWORD len = ARRAYSIZE(path);
    return QueryFullProcessImageNameW(h, 0, path, &len) ? std::wstring(path,len) : L"";
}
inline std::wstring familyOf(HANDLE h) {
    UINT32 length = 0;
    if (GetPackageFamilyName(h,&length,nullptr) != ERROR_INSUFFICIENT_BUFFER || !length || length > 512) return L"";
    std::wstring family(length,L'\0');
    if (GetPackageFamilyName(h,&length,family.data()) != ERROR_SUCCESS) return L"";
    family.resize(wcslen(family.c_str()));
    return family;
}
inline std::vector<Target> scan(Group group) {
    DWORD session{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) throw std::runtime_error("Cannot identify Windows session");
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    if (!snapshot) throw std::runtime_error("Cannot enumerate processes");
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.value,&entry)) throw std::runtime_error("Cannot read process list");
    std::vector<Target> targets;
    do {
        if (!entry.th32ProcessID || entry.th32ProcessID == GetCurrentProcessId()) continue;
        if (group == Group::Dell && !dellName(lower(entry.szExeFile))) continue;
        DWORD targetSession{};
        if (!ProcessIdToSessionId(entry.th32ProcessID,&targetSession)) continue;
        if (targetSession != session && !(group == Group::Dell && targetSession == 0)) continue;
        Handle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE,
            FALSE,entry.th32ProcessID));
        if (!h) h = Handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,FALSE,entry.th32ProcessID));
        if (!h) continue;
        const auto path = pathOf(h.value);
        if (path.empty() || !match(group,path,group==Group::Dell?L"":familyOf(h.value),targetSession,session)) continue;
        PROCESS_MEMORY_COUNTERS_EX info{};
        info.cb = sizeof(info);
        const bool measured = K32GetProcessMemoryInfo(h.value,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info),sizeof(info)) != FALSE;
        targets.push_back({entry.th32ProcessID,entry.szExeFile,info.WorkingSetSize,info.PrivateUsage,measured,std::move(h)});
    } while (Process32NextW(snapshot.value,&entry));
    return targets;
}
inline std::wstring memoryText(unsigned long long bytes) {
    std::wostringstream s;
    s << std::fixed << std::setprecision(1) << bytes / 1048576.0 << L" MiB";
    return s.str();
}
inline std::wstring describe(const std::vector<Target>& targets) {
    unsigned long long working{}, committed{};
    unsigned unknown{};
    std::wstring result;
    for (const auto& p : targets) {
        working += p.working; committed += p.privateBytes;
        if (!p.memoryKnown) ++unknown;
        result += p.name + L" (PID " + std::to_wstring(p.pid) + L") - " +
            (p.memoryKnown?memoryText(p.working):L"memory unavailable") + L"\n";
    }
    return std::to_wstring(targets.size()) + L" matched processes\nWorking sets: " + memoryText(working) +
        L"; private commit: " + memoryText(committed) + (unknown?L" (partial)":L"") +
        L"\nShared pages may be counted more than once.\n\n" + result;
}
inline bool sameProcess(HANDLE before,HANDLE after) {
    FILETIME a{},b{},c{},d{}, e{},f{},g{},h{};
    return GetProcessTimes(before,&a,&b,&c,&d) && GetProcessTimes(after,&e,&f,&g,&h) &&
        CompareFileTime(&a,&e)==0;
}
struct CloseRequest { DWORD pid; };
inline BOOL CALLBACK closeWindow(HWND window, LPARAM param) {
    DWORD pid{};
    GetWindowThreadProcessId(window,&pid);
    const auto* request = reinterpret_cast<const CloseRequest*>(param);
    if (pid == request->pid && IsWindowVisible(window)) PostMessageW(window,WM_CLOSE,0,0);
    return TRUE;
}
inline std::wstring terminate(const std::vector<Target>& targets, Group group) {
    DWORD session{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(),&session)) throw std::runtime_error("Cannot identify Windows session");
    unsigned closed{}, already{}, failed{};
    for (const auto& p : targets) {
        if (WaitForSingleObject(p.process.value,0)==WAIT_OBJECT_0) { ++already; continue; }
        Handle h(OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,FALSE,p.pid));
        DWORD targetSession{};
        if (!h || !sameProcess(p.process.value,h.value) || !ProcessIdToSessionId(p.pid,&targetSession) ||
            !match(group,pathOf(h.value),group==Group::Dell?L"":familyOf(h.value),targetSession,session)) { ++failed; continue; }
        if (group != Group::Dell) {
            CloseRequest request{p.pid};
            EnumWindows(closeWindow,reinterpret_cast<LPARAM>(&request));
            if (WaitForSingleObject(h.value,350)==WAIT_OBJECT_0) { ++closed; continue; }
        }
        if (TerminateProcess(h.value,0) && WaitForSingleObject(h.value,800)==WAIT_OBJECT_0) ++closed;
        else ++failed;
    }
    return L"Closed: "+std::to_wstring(closed)+L"\nAlready exited: "+std::to_wstring(already)+
        L"\nCould not close: "+std::to_wstring(failed)+
        L"\n\nActual memory recovered varies. Applications or services may restart.";
}
struct ServiceHandle {
    SC_HANDLE value{};
    explicit ServiceHandle(SC_HANDLE h):value(h){}
    ~ServiceHandle(){if(value)CloseServiceHandle(value);}
    ServiceHandle(const ServiceHandle&)=delete;
    ServiceHandle& operator=(const ServiceHandle&)=delete;
};
inline std::wstring stopDellServices() {
    std::wstring result;
    ServiceHandle scm(OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT));
    for (const auto* name : {L"SupportAssistAgent",L"DellTechHub"}) {
        result += std::wstring(name)+L": ";
        if (!scm.value) { result += L"access denied\n"; continue; }
        ServiceHandle service(OpenServiceW(scm.value,name,SERVICE_STOP|SERVICE_QUERY_STATUS));
        if (!service.value) { result += L"not accessible or not installed\n"; continue; }
        SERVICE_STATUS status{};
        if (!QueryServiceStatus(service.value,&status)) { result+=L"status unavailable\n"; continue; }
        if (status.dwCurrentState != SERVICE_STOPPED && status.dwCurrentState != SERVICE_STOP_PENDING &&
            !ControlService(service.value,SERVICE_CONTROL_STOP,&status)) { result+=L"stop denied or dependencies active\n";continue; }
        for (unsigned i=0; i<30 && status.dwCurrentState!=SERVICE_STOPPED; ++i) {
            Sleep(100);
            if (!QueryServiceStatus(service.value,&status)) break;
        }
        result += status.dwCurrentState==SERVICE_STOPPED?L"stopped\n":L"stop requested; not confirmed\n";
    }
    return result;
}
inline void review(HWND owner,Group group,bool cleanup) {
    auto targets = scan(group);
    auto description = describe(targets);
    if (!cleanup || targets.empty()) {
        MessageBoxW(owner,description.c_str(),label(group),MB_OK|MB_ICONINFORMATION);
        return;
    }
    description += L"\nClose these exact processes? Unsaved work may be lost. Nothing is uninstalled or disabled at startup.";
    if(MessageBoxW(owner,description.c_str(),label(group),MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES) return;
    const auto result=terminate(targets,group);
    MessageBoxW(owner,result.c_str(),label(group),MB_OK|MB_ICONINFORMATION);
}
inline int elevatedDellCleanup() {
    if (MessageBoxW(nullptr,L"Stop Dell SupportAssist and TechHub for this session, then close their allowlisted background agents? Dell diagnostics and management utilities may be unavailable until restarted. Driver updates and Free Fall Data Protection are not targeted. No startup settings are changed.",L"LiveItUp - Dell cleanup",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES) return 0;
    try {
        auto serviceResult=stopDellServices();
        auto targets=scan(Group::Dell);
        auto result=serviceResult+L"\n"+terminate(targets,Group::Dell);
        MessageBoxW(nullptr,result.c_str(),L"LiveItUp - Dell cleanup",MB_OK|MB_ICONINFORMATION);
        return 0;
    } catch (...) {
        MessageBoxW(nullptr,L"Could not complete cleanup. Some services may already have stopped.",L"LiveItUp",MB_OK|MB_ICONERROR);
        return 1;
    }
}
inline std::wstring exePath() {
    wchar_t path[32768]{};
    DWORD len=GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    if(!len || len>=ARRAYSIZE(path)) throw std::runtime_error("Cannot locate executable");
    return std::wstring(path,len);
}
inline void requestDellCleanup(HWND owner) {
    const auto path=exePath();
    SHELLEXECUTEINFOW request{};
    request.cbSize=sizeof(request);
    request.hwnd=owner;
    request.lpVerb=L"runas";
    request.lpFile=path.c_str();
    request.lpParameters=L"--dell-cleanup";
    request.nShow=SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request) && GetLastError()!=ERROR_CANCELLED)
        throw std::runtime_error("Windows could not start elevated cleanup");
}

inline constexpr wchar_t runKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t runName[]=L"LiveItUp";
inline std::wstring startupCommand() { return L"\"" + exePath() + L"\" --startup"; }
inline bool startupEnabled() {
    wchar_t value[32768]{};
    DWORD bytes=sizeof(value);
    if(RegGetValueW(HKEY_CURRENT_USER,runKey,runName,RRF_RT_REG_SZ,nullptr,value,&bytes)!=ERROR_SUCCESS) return false;
    return std::wstring(value)==startupCommand();
}
inline void setStartup(bool enabled) {
    const auto cmd=startupCommand();
    HKEY key{};
    if(RegCreateKeyExW(HKEY_CURRENT_USER,runKey,0,nullptr,0,KEY_QUERY_VALUE|KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)
        throw std::runtime_error("Cannot open current-user startup settings");
    LONG result{};
    if(enabled) result=RegSetValueExW(key,runName,0,REG_SZ,reinterpret_cast<const BYTE*>(cmd.c_str()),
        static_cast<DWORD>((cmd.size()+1)*sizeof(wchar_t)));
    else result=RegDeleteValueW(key,runName);
    RegCloseKey(key);
    if(result!=ERROR_SUCCESS && !(result==ERROR_FILE_NOT_FOUND && !enabled))
        throw std::runtime_error("Cannot change startup setting");
}
inline int selfTest() {
    const auto root=environment(L"ProgramFiles");
    if(root.empty()) return 10;
    if(!match(Group::Dell,root+L"\\Dell\\DTP\\Dell.TechHub.Instrumentation.SubAgent.exe",L"",0,1))return 11;
    if(match(Group::Dell,root+L"\\Dell\\DellFFDPWmiService.exe",L"",0,1))return 12;
    if(match(Group::Dell,root+L"\\Other\\Dell.TechHub.Instrumentation.SubAgent.exe",L"",0,1))return 13;
    if(!match(Group::ChatGPT,L"C:\\app\\helper.exe",L"OpenAI.ChatGPT-Desktop_2p2nqsd0c76g0",1,1))return 14;
    if(match(Group::ChatGPT,L"C:\\app\\ChatGPT.exe",L"",1,1))return 15;
    if(match(Group::Claude,L"C:\\app\\Claude.exe",L"Claude_pzs8sxrjxfjjc",2,1))return 16;
    if(!match(Group::Claude,L"C:\\app\\Claude.exe",L"Claude_pzs8sxrjxfjjc",1,1))return 17;
    if(match(Group::Dell,root+L"\\Dell\\Dell.Update.SubAgent.exe",L"",0,1))return 18;
    return 0;
}
}
