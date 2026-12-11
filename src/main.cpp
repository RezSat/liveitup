#include "cache_player.hpp"
#include "dxva_player.hpp"
#include "delta_player.hpp"
#include "screen_probe.hpp"
#include "planar_player.hpp"
#include "rgb_replay.hpp"
#include "frame_wait.hpp"
#include <chrono>
#include "media.hpp"
#include "processes.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <dwmapi.h>
#include <memory>
#include <thread>
#include <vector>
#include <sstream>
#include <iomanip>
#include <cwctype>

namespace fs = std::filesystem;
enum { Link = 101, Download, Import, Library, Apply, Rotate, Remove, Stop, Battery, ProgressBar, Status, Total, InspectDell, CleanDell, InspectChatGPT, CleanChatGPT, InspectClaude, CleanClaude, Startup };
constexpr UINT Tray = WM_APP + 1, Progress = WM_APP + 2, Complete = WM_APP + 3;
constexpr UINT_PTR PolicyTimer = 1, FrameTimer = 2;

enum class Renderer { Gpu, Lean, Cache, Dxva, Delta, Planar, Rgb };

class Playback {
    std::unique_ptr<PlanarPlayer> planar_;
    std::unique_ptr<RgbPlayer> rgb_;
    std::unique_ptr<Player> gpu_;
    std::unique_ptr<LeanPlayer> lean_;
    std::unique_ptr<CachePlayer> cache_;
    std::unique_ptr<DxvaPlayer> dxva_;
    std::unique_ptr<DeltaPlayer> delta_;
    unsigned rotation_{};
public:
    explicit Playback(Renderer mode, unsigned rotation = 0) : rotation_(rotation) {
        if (mode==Renderer::Rgb) rgb_=std::make_unique<RgbPlayer>();
        else if (mode==Renderer::Planar) planar_=std::make_unique<PlanarPlayer>();
        else if (mode==Renderer::Delta) delta_ = std::make_unique<DeltaPlayer>();
        else if (mode==Renderer::Dxva) dxva_ = std::make_unique<DxvaPlayer>();
        else if (mode==Renderer::Cache) cache_ = std::make_unique<CachePlayer>();
        else if (mode==Renderer::Lean) lean_ = std::make_unique<LeanPlayer>();
        else gpu_ = std::make_unique<Player>();
    }
    bool timed() const {return bool(planar_ || rgb_);}
    void wait(FrameWait& timer) {
        if(rgb_){rgb_->prefetch();timer.until(rgb_->deadline());return;}
        planar_->prefetch();
        timer.until(planar_->deadline());
    }
    int64_t loops() const {return rgb_ ? rgb_->loops() : planar_ ? planar_->loops() : dxva_ ? dxva_->loops() : gpu_ ? gpu_->loops() : -1;}
    int64_t dropped() const {return (planar_ || rgb_) ? 0 : dxva_ ? dxva_->dropped() : gpu_ ? gpu_->dropped() : -1;}
    void open(HWND hwnd, const std::wstring& path) {
        if (rgb_) rgb_->open(hwnd,path,rotation_);
        else if (planar_) planar_->open(hwnd,path);
        else if (delta_) delta_->open(hwnd,path,rotation_);
        else if (dxva_) dxva_->open(hwnd,path);
        else if (cache_) cache_->open(hwnd, path);
        else if (lean_) lean_->open(hwnd, path); else gpu_->open(hwnd, path);
    }
    void setPaused(bool paused) {
        if (rgb_) rgb_->setPaused(paused);
        else if (planar_) planar_->setPaused(paused);
        else if (delta_) delta_->setPaused(paused);
        else if (dxva_) dxva_->setPaused(paused);
        else if (cache_) cache_->setPaused(paused);
        else if (lean_) lean_->setPaused(paused); else gpu_->setPaused(paused);
    }
    bool draw(unsigned rotation) {
        if (rgb_) return rgb_->draw(rotation);
        if (planar_) return planar_->draw(rotation);
        if (delta_) return delta_->draw(rotation);
        if (dxva_) return dxva_->draw(rotation);
        if (cache_) return cache_->draw(rotation);
        return lean_ ? lean_->draw(rotation) : gpu_->draw(rotation);
    }
};

struct App {
    HWND window{}, wallpaper{}, worker{};
    HWND edit{}, list{}, bar{}, status{}, total{}, battery{};
    HINSTANCE instance{};
    HFONT font{};
    std::vector<fs::path> files;
    fs::path folder, settings, active;
    std::unique_ptr<Playback> player;
    Renderer renderer{Renderer::Gpu};
    bool startupLaunch{};
    std::thread job;
    std::atomic_bool cancel{false};
    std::wstring jobError;
    unsigned rotation{};
    bool frameTimerRunning{};
    bool allowBattery{}, locked{}, displayOff{}, suspended{}, fault{}, busy{}, tray{};
    UINT taskbar{};
    HPOWERNOTIFY power{}, saverPower{}, acPower{};
    int lastAC = -1;
    std::wstring policyStatus;
} app;

void status(const std::wstring& text) { SetWindowTextW(app.status, text.c_str()); }

std::wstring sizeText(unsigned long long bytes) {
    std::wostringstream s;
    s << std::fixed << std::setprecision(1);
    if (bytes < 1024) s << bytes << L" B";
    else if (bytes < 1024ull*1024) s << bytes / 1024.0 << L" KB";
    else s << bytes / (1024.0*1024) << L" MB";
    return s.str();
}

void save(const wchar_t* key, const std::wstring& value) {
    if (!WritePrivateProfileStringW(L"LiveItUp", key, value.c_str(), app.settings.c_str()))
        throw std::runtime_error("Could not save settings");
}
std::wstring setting(const wchar_t* key, const wchar_t* fallback = L"") {
    wchar_t result[512]{};
    GetPrivateProfileStringW(L"LiveItUp", key, fallback, result, ARRAYSIZE(result), app.settings.c_str());
    return result;
}
unsigned rotationOf(const fs::path& p) {
    return GetPrivateProfileIntW(L"Rotation", p.filename().c_str(), 0, app.settings.c_str()) % 4;
}
void setRotation(const fs::path& p, unsigned value) {
    if (!WritePrivateProfileStringW(L"Rotation", p.filename().c_str(), std::to_wstring(value).c_str(), app.settings.c_str()))
        throw std::runtime_error("Could not save rotation");
}

void refresh(const fs::path& select = {}) {
    app.files.clear();
    SendMessageW(app.list, LB_RESETCONTENT, 0, 0);
    unsigned long long total = 0;
    for (const auto& entry : fs::directory_iterator(app.folder)) {
        if (entry.is_regular_file() && !entry.is_symlink() && entry.path().extension() == L".mp4")
            app.files.push_back(entry.path());
    }
    std::sort(app.files.begin(), app.files.end());
    int selected = -1;
    for (size_t i = 0; i < app.files.size(); ++i) {
        const auto& p = app.files[i];
        auto bytes = media::allocated(p);
        const auto cached = cache::pathFor(p);
        if (fs::is_regular_file(cached) && !fs::is_symlink(cached)) bytes += media::allocated(cached);
        total += bytes;
        std::wstring row = (p == app.active ? L"[Active] " : L"") + p.stem().wstring() +
            L"   |   " + sizeText(bytes) + L"   |   " + std::to_wstring(rotationOf(p)*90) + L" deg";
        SendMessageW(app.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (p == select) selected = static_cast<int>(i);
    }
    if (selected >= 0) SendMessageW(app.list, LB_SETCURSEL, selected, 0);
    else if (!app.files.empty()) SendMessageW(app.list, LB_SETCURSEL, 0, 0);
    SetWindowTextW(app.total, (L"Library: " + std::to_wstring(app.files.size()) +
        L" videos / " + sizeText(total) + L" stored").c_str());
}

fs::path selection() {
    auto i = SendMessageW(app.list, LB_GETCURSEL, 0, 0);
    if (i == LB_ERR || static_cast<size_t>(i) >= app.files.size())
        throw std::runtime_error("Select a wallpaper first");
    return app.files[static_cast<size_t>(i)];
}
fs::path newPath() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t name[80]{};
    swprintf_s(name, L"Wallpaper-%04u%02u%02u-%02u%02u%02u", t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
    fs::path p = app.folder / (std::wstring(name) + L".mp4");
    for (unsigned n=2; fs::exists(p) || fs::exists(p.wstring()+L".part"); ++n)
        p = app.folder / (std::wstring(name) + L"-" + std::to_wstring(n) + L".mp4");
    return p;
}

BOOL CALLBACK findWorker(HWND hwnd, LPARAM data) {
    if (!FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr)) return TRUE;
    auto worker = FindWindowExW(nullptr, hwnd, L"WorkerW", nullptr);
    if (!worker) return TRUE;
    *reinterpret_cast<HWND*>(data) = worker;
    return FALSE;
}
HWND desktopWorker() {
    auto progman = FindWindowW(L"Progman", nullptr);
    if (!progman) throw std::runtime_error("Windows desktop is unavailable");
    HWND worker{};
    EnumWindows(findWorker, reinterpret_cast<LPARAM>(&worker));
    if (!worker) {
        DWORD_PTR result{};
        SendMessageTimeoutW(progman, 0x052c, 0, 0, SMTO_ABORTIFHUNG, 1000, &result);
        EnumWindows(findWorker, reinterpret_cast<LPARAM>(&worker));
    }
    if (!worker) throw std::runtime_error("Desktop wallpaper layer not found");
    return worker;
}

void releasePlayer() {
    KillTimer(app.window, FrameTimer);
    app.frameTimerRunning = false;
    app.player.reset();
    if (app.wallpaper && IsWindow(app.wallpaper)) DestroyWindow(app.wallpaper);
    app.wallpaper = nullptr;
    app.worker = nullptr;
}

bool desktopCovered() {
    const auto fg = GetForegroundWindow();
    if (!fg || fg == app.window || fg == app.wallpaper || fg == app.worker ||
        IsIconic(fg) || !IsWindowVisible(fg)) return false;
    wchar_t name[80]{};
    GetClassNameW(fg, name, ARRAYSIZE(name));
    if (wcscmp(name,L"Progman")==0 || wcscmp(name,L"WorkerW")==0 ||
        wcscmp(name,L"SHELLDLL_DefView")==0 || wcscmp(name,L"Shell_TrayWnd")==0) return false;
    RECT window{};
    if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &window, sizeof(window))) &&
        !GetWindowRect(fg, &window)) return false;
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    const auto& screen = monitor.rcWork;
    return window.left <= screen.left + 2 && window.top <= screen.top + 2 &&
           window.right >= screen.right - 2 && window.bottom >= screen.bottom - 2;
}
enum class PauseReason { None, Locked, DisplayOff, Suspended, Battery, Saver };
constexpr PauseReason powerPolicy(bool locked, bool displayOff, bool suspended,
                                  bool onBattery, bool saver, bool allowBattery) {
    if (locked) return PauseReason::Locked;
    if (displayOff) return PauseReason::DisplayOff;
    if (suspended) return PauseReason::Suspended;
    if (onBattery && !allowBattery) return PauseReason::Battery;
    if (saver && !allowBattery) return PauseReason::Saver;
    return PauseReason::None;
}
static_assert(powerPolicy(false,false,false,true,true,true)==PauseReason::None);
static_assert(powerPolicy(false,false,false,true,false,true)==PauseReason::None);
static_assert(powerPolicy(false,false,false,true,false,false)==PauseReason::Battery);
static_assert(powerPolicy(false,false,false,false,true,false)==PauseReason::Saver);
static_assert(powerPolicy(true,false,false,true,true,true)==PauseReason::Locked);
static_assert(powerPolicy(false,true,false,true,true,true)==PauseReason::DisplayOff);
static_assert(powerPolicy(false,false,true,true,true,true)==PauseReason::Suspended);

void policyMessage(const std::wstring& message) {
    if (app.policyStatus == message || app.busy) return;
    app.policyStatus = message;
    status(message);
}
void policy() {
    SYSTEM_POWER_STATUS power{};
    const bool known = GetSystemPowerStatus(&power) != FALSE;
    const int ac = known ? power.ACLineStatus : -1;
    if (ac != app.lastAC && app.lastAC != -1) {
        // A power-source transition may invalidate the graphics device.
        // Allow one fresh attempt after a previously reported playback error.
        if (app.fault) { app.fault = false; app.policyStatus.clear(); }
    }
    app.lastAC = ac;
    if (app.active.empty() || app.fault) { releasePlayer(); return; }
    const bool onBattery = !known || ac != 1;
    const bool saver = known && power.SystemStatusFlag != 0;
    const auto reason = powerPolicy(app.locked, app.displayOff, app.suspended, onBattery, saver, app.allowBattery);
    const bool allowed = reason == PauseReason::None;
    if (!allowed) {
        switch (reason) {
        case PauseReason::Locked: policyMessage(L"Paused: Windows session locked."); break;
        case PauseReason::DisplayOff: policyMessage(L"Paused: display is off."); break;
        case PauseReason::Suspended: policyMessage(L"Paused: Windows is sleeping."); break;
        case PauseReason::Battery: policyMessage(L"Paused: battery animation is disabled."); break;
        case PauseReason::Saver: policyMessage(L"Paused: Windows Battery Saver is enabled."); break;
        default: break;
        }
    }
    if (!allowed) {
        if (app.player || app.wallpaper) releasePlayer();
        return;
    }
    const bool covered = desktopCovered();
    policyMessage(covered ? L"Paused: another window covers the desktop." :
        (onBattery ? L"Battery playback enabled (uses extra power)." : L"Playback enabled on AC power."));
    if (app.player && IsWindow(app.wallpaper) && IsWindow(app.worker)) {
        app.player->setPaused(covered);
        if (covered) KillTimer(app.window, FrameTimer);
        else if (!app.frameTimerRunning && !app.player->timed()) SetTimer(app.window, FrameTimer, 16, nullptr);
        app.frameTimerRunning = !covered;
        return;
    }
    if (covered) return;
    releasePlayer();
    app.worker = desktopWorker();
    RECT screen{};
    GetClientRect(app.worker, &screen);
    if (screen.right <= 0 || screen.bottom <= 0) throw std::runtime_error("Desktop has no drawable area");
    app.wallpaper = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"LiveItUpWallpaper", L"",
        WS_CHILD | WS_CLIPSIBLINGS, 0, 0, screen.right, screen.bottom,
        app.worker, nullptr, app.instance, nullptr);
    if (!app.wallpaper) throw std::runtime_error("Could not create wallpaper window");
    app.player = std::make_unique<Playback>(app.renderer,app.rotation);
    app.player->open(app.wallpaper, app.active.wstring());
    if(!app.player->timed()) SetTimer(app.window, FrameTimer, 16, nullptr);
    app.frameTimerRunning = true;
}
void failed(const std::exception& e) {
    app.fault = true;
    releasePlayer();
    status(L"Playback stopped: " + media::wide(e.what()));
    if (!IsWindowVisible(app.window)) {
        ShowWindow(app.window, SW_SHOW);
        SetForegroundWindow(app.window);
    }
}

void startJob(std::wstring url, fs::path local = {}) {
    if (app.busy) throw std::runtime_error("A download is already running");
    const auto path = newPath();
    app.cancel = false;
    app.jobError.clear();
    app.busy = true;
    SetWindowLongPtrW(app.bar,GWL_STYLE,GetWindowLongPtrW(app.bar,GWL_STYLE)|PBS_MARQUEE);
    SendMessageW(app.bar, PBM_SETPOS, 0, 0);
    SendMessageW(app.bar, PBM_SETMARQUEE, TRUE, 40);
    status(local.empty() ? L"Finding video on Pinterest..." : L"Importing local video...");
    for (int id : {Download, Import, Remove}) EnableWindow(GetDlgItem(app.window,id), FALSE);
    try {
        app.job = std::thread([url = std::move(url), local = std::move(local), path] {
            try {
                auto progress = [](unsigned n){ PostMessageW(app.window, Progress, n, 0); };
                if (local.empty()) media::download(url, path, app.cancel, progress);
                else {
                    const auto size = fs::file_size(local);
                    if (size > media::maxVideo || !media::validMp4(local))
                        throw std::runtime_error("Use an MP4 smaller than 100 MB");
                    const fs::path temp(path.wstring()+L".part");
                    try {
                        std::ifstream in(local, std::ios::binary);
                        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
                        if (!in || !out) throw std::runtime_error("Cannot open file");
                        char buffer[32768];
                        unsigned long long copied=0;
                        while (in && !app.cancel) {
                            in.read(buffer,sizeof(buffer));
                            auto n=in.gcount();
                            if (n<=0) break;
                            copied+=n;
                            if (copied > media::maxVideo) throw std::runtime_error("File exceeds limit");
                            out.write(buffer,n);
                            if (!out) throw std::runtime_error("Disk write failed");
                            progress(static_cast<unsigned>(std::min(99ull,copied*100/size)));
                        }
                        out.close();
                        if (app.cancel || !out || copied!=size || !media::validMp4(temp))
                            throw std::runtime_error(app.cancel ? "Cancelled" : "Incomplete import");
                        media::compress(temp);
                        fs::rename(temp,path);
                        progress(100);
                    } catch (...) {
                        std::error_code ec; fs::remove(temp,ec); throw;
                    }
                }
            } catch (const std::exception& e) { app.jobError = media::wide(e.what()); }
            PostMessageW(app.window, Complete, 0, 0);
        });
    } catch (...) {
        app.busy = false;
        for (int id : {Download, Import, Remove}) EnableWindow(GetDlgItem(app.window,id), TRUE);
        SendMessageW(app.bar, PBM_SETMARQUEE, FALSE, 0);
        throw;
    }
}
void importFile() {
    wchar_t path[32768]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize=sizeof(ofn); ofn.hwndOwner=app.window;
    ofn.lpstrFilter=L"MP4 video (*.mp4)\0*.mp4\0\0";
    ofn.lpstrFile=path; ofn.nMaxFile=ARRAYSIZE(path);
    ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) startJob(L"",path);
}
void stop() {
    releasePlayer();
    app.active.clear(); app.fault=false;
    save(L"Active",L"");
    refresh();
    status(L"Live wallpaper stopped. Original Windows wallpaper restored.");
}
void command(int id) {
    switch (id) {
    case InspectDell: processes::review(app.window, processes::Group::Dell, false); break;
    case CleanDell: processes::requestDellCleanup(app.window); break;
    case InspectChatGPT: processes::review(app.window, processes::Group::ChatGPT, false); break;
    case CleanChatGPT: processes::review(app.window, processes::Group::ChatGPT, true); break;
    case InspectClaude: processes::review(app.window, processes::Group::Claude, false); break;
    case CleanClaude: processes::review(app.window, processes::Group::Claude, true); break;
    case Startup: {
        const bool enabled = !processes::startupEnabled();
        processes::setStartup(enabled);
        CheckMenuItem(GetMenu(app.window),Startup,MF_BYCOMMAND | (enabled?MF_CHECKED:MF_UNCHECKED));
        status(enabled ? L"LiveItUp will start in the tray when you sign in." : L"Launch at sign-in disabled.");
        break;
    }
    case Download: {
        wchar_t url[4096]{};
        GetWindowTextW(app.edit,url,ARRAYSIZE(url));
        media::address(url);
        startJob(url);
        break;
    }
    case Import: importFile(); break;
    case Apply: {
        auto p=selection();
        releasePlayer();
        app.active=p; app.rotation=rotationOf(p); app.fault=false;
        save(L"Active",p.filename().wstring());
        refresh(p);
        status(L"Selected. Animation runs only on an eligible visible desktop.");
        if (app.tray) ShowWindow(app.window,SW_HIDE);
        else ShowWindow(app.window,SW_MINIMIZE);
        try { policy(); } catch (const std::exception& e) { failed(e); }
        break;
    }
    case Rotate: {
        auto p=selection();
        const auto r=(rotationOf(p)+1)%4;
        setRotation(p,r);
        if (p==app.active) app.rotation=r;
        refresh(p);
        status(L"Rotation saved. Apply to see it on the desktop.");
        break;
    }
    case Remove: {
        auto p=selection();
        if (MessageBoxW(app.window,L"Delete this downloaded video?",L"LiveItUp",MB_YESNO|MB_ICONQUESTION)!=IDYES) break;
        if (p==app.active) stop();
        if (!fs::remove(p)) throw std::runtime_error("File was not removed");
        fs::remove(cache::pathFor(p));
        WritePrivateProfileStringW(L"Rotation",p.filename().c_str(),nullptr,app.settings.c_str());
        refresh();
        status(L"Wallpaper deleted.");
        break;
    }
    case Stop:
        if (app.busy) { app.cancel=true; status(L"Cancelling download..."); }
        else stop();
        break;
    case Battery:
        app.allowBattery=SendMessageW(app.battery,BM_GETCHECK,0,0)==BST_CHECKED;
        app.policyStatus.clear();
        app.fault=false;
        save(L"Battery",app.allowBattery?L"1":L"0");
        status(app.allowBattery ? L"Battery animation enabled. It consumes additional power." : L"Battery saver mode enabled.");
        policy();
        break;
    }
}
bool trayIcon(DWORD action) {
    NOTIFYICONDATAW ni{};
    ni.cbSize=sizeof(ni); ni.hWnd=app.window; ni.uID=1;
    ni.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP;
    ni.uCallbackMessage=Tray;
    ni.hIcon=LoadIconW(app.instance, MAKEINTRESOURCEW(101));
    wcscpy_s(ni.szTip,L"LiveItUp - open wallpaper library");
    return Shell_NotifyIconW(action,&ni)!=FALSE;
}
void showLibrary() { ShowWindow(app.window,SW_SHOW); SetForegroundWindow(app.window); }
void quit() {
    app.cancel=true;
    if (app.job.joinable()) app.job.join();
    releasePlayer();
    trayIcon(NIM_DELETE);
    if (app.power) UnregisterPowerSettingNotification(app.power);
    if (app.saverPower) UnregisterPowerSettingNotification(app.saverPower);
    if (app.acPower) UnregisterPowerSettingNotification(app.acPower);
    WTSUnRegisterSessionNotification(app.window);
    DestroyWindow(app.window);
}
HWND control(const wchar_t* cls,const wchar_t* text,DWORD style,int id,int x,int y,int w,int h,DWORD ex=0) {
    auto hwnd=CreateWindowExW(ex,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,
        app.window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),app.instance,nullptr);
    SendMessageW(hwnd,WM_SETFONT,reinterpret_cast<WPARAM>(app.font),TRUE);
    return hwnd;
}
HMENU processMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,InspectDell,L"Inspect Dell agents...");
    AppendMenuW(menu,MF_STRING,CleanDell,L"Stop Dell utilities... (administrator)");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,InspectChatGPT,L"Inspect ChatGPT desktop...");
    AppendMenuW(menu,MF_STRING,CleanChatGPT,L"Close ChatGPT desktop...");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,InspectClaude,L"Inspect Claude desktop...");
    AppendMenuW(menu,MF_STRING,CleanClaude,L"Close Claude desktop...");
    return menu;
}
HMENU mainMenu() {
    HMENU root = CreateMenu();
    HMENU settings = CreatePopupMenu();
    AppendMenuW(settings,MF_STRING | (processes::startupEnabled()?MF_CHECKED:MF_UNCHECKED),Startup,L"Launch at startup");
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(processMenu()),L"&Processes");
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(settings),L"&Settings");
    return root;
}
void makeControls() {
    app.font=static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    control(L"STATIC",L"LiveItUp  /  Wallpaper library",0,0,16,14,580,22);
    control(L"STATIC",L"Public Pinterest pin or direct MP4 link",0,0,16,46,600,18);
    app.edit=control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Link,16,68,470,27,WS_EX_CLIENTEDGE);
    SendMessageW(app.edit,EM_SETLIMITTEXT,4095,0);
    control(L"BUTTON",L"Download",WS_TABSTOP,Download,494,68,114,27);
    app.bar=control(PROGRESS_CLASSW,L"",PBS_MARQUEE,ProgressBar,16,103,592,13);
    app.total=control(L"STATIC",L"",0,Total,16,128,592,20);
    app.list=control(L"LISTBOX",L"",WS_TABSTOP|WS_VSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,
        Library,16,150,592,150,WS_EX_CLIENTEDGE);
    control(L"BUTTON",L"Set wallpaper",WS_TABSTOP,Apply,16,310,116,30);
    control(L"BUTTON",L"Rotate 90 deg",WS_TABSTOP,Rotate,140,310,116,30);
    control(L"BUTTON",L"Import MP4",WS_TABSTOP,Import,264,310,108,30);
    control(L"BUTTON",L"Delete",WS_TABSTOP,Remove,380,310,88,30);
    control(L"BUTTON",L"Stop / Cancel",WS_TABSTOP,Stop,476,310,132,30);
    app.battery=control(L"BUTTON",L"Animate on battery, even with Battery Saver (uses extra power)",WS_TABSTOP|BS_AUTOCHECKBOX,
        Battery,16,352,590,24);
    SendMessageW(app.battery,BM_SETCHECK,app.allowBattery?BST_CHECKED:BST_UNCHECKED,0);
    app.status=control(L"STATIC",L"Ready. Closing this window keeps LiveItUp in the tray.",
        SS_LEFT,Status,16,382,592,48);
    refresh(app.active);
}
LRESULT CALLBACK wallProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_ERASEBKGND) return 1;
    if (msg==WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd,msg,w,l);
}
LRESULT CALLBACK windowProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    try {
        if (msg==app.taskbar && app.taskbar) { app.tray=trayIcon(NIM_ADD); releasePlayer(); return 0; }
        switch(msg) {
        case WM_COMMAND: command(LOWORD(w)); return 0;
        case WM_TIMER:
            try {
                if (w==PolicyTimer) policy();
                else if (w==FrameTimer && app.player && app.player->draw(app.rotation) && !IsWindowVisible(app.wallpaper))
                    ShowWindow(app.wallpaper,SW_SHOWNOACTIVATE);
            } catch (const std::exception& e) { failed(e); }
            return 0;
        case Progress:
            SendMessageW(app.bar,PBM_SETMARQUEE,FALSE,0);
            SetWindowLongPtrW(app.bar,GWL_STYLE,GetWindowLongPtrW(app.bar,GWL_STYLE)&~PBS_MARQUEE);
            SendMessageW(app.bar,PBM_SETPOS,w,0);
            status(L"Downloading / importing: "+std::to_wstring(w)+L"%");
            return 0;
        case Complete:
            if (app.job.joinable()) app.job.join();
            app.busy=false;
            SendMessageW(app.bar,PBM_SETMARQUEE,FALSE,0);
            SetWindowLongPtrW(app.bar,GWL_STYLE,GetWindowLongPtrW(app.bar,GWL_STYLE)&~PBS_MARQUEE);
            SendMessageW(app.bar,PBM_SETPOS,app.jobError.empty()?100:0,0);
            for (int id : {Download,Import,Remove}) EnableWindow(GetDlgItem(hwnd,id),TRUE);
            refresh();
            status(app.jobError.empty()?L"Video saved. Select it and set wallpaper.":app.jobError);
            return 0;
        case Tray:
            if (l==WM_LBUTTONUP || l==WM_LBUTTONDBLCLK) showLibrary();
            if (l==WM_RBUTTONUP || l==WM_CONTEXTMENU) {
                POINT p{}; GetCursorPos(&p);
                HMENU menu=CreatePopupMenu();
                AppendMenuW(menu,MF_STRING,1,L"Open library");
                AppendMenuW(menu,MF_STRING,2,L"Stop wallpaper");
                AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(processMenu()),L"Processes");
                AppendMenuW(menu,MF_STRING | (processes::startupEnabled()?MF_CHECKED:MF_UNCHECKED),Startup,L"Launch at startup");
                AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
                AppendMenuW(menu,MF_STRING,3,L"Exit");
                SetForegroundWindow(hwnd);
                int choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,hwnd,nullptr);
                DestroyMenu(menu);
                PostMessageW(hwnd,WM_NULL,0,0);
                if(choice==1) showLibrary();
                if(choice==2) stop();
                if(choice==3) quit();
                if(choice>=InspectDell && choice<=Startup) command(choice);
            }
            return 0;
        case WM_WTSSESSION_CHANGE:
            if(w==WTS_SESSION_LOCK) {app.locked=true; releasePlayer();}
            if(w==WTS_SESSION_UNLOCK) app.locked=false;
            return 0;
        case WM_POWERBROADCAST:
            if(w==PBT_APMSUSPEND) {app.suspended=true; releasePlayer();}
            if(w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND) app.suspended=false;
            if(w==PBT_POWERSETTINGCHANGE && l) {
                auto p=reinterpret_cast<POWERBROADCAST_SETTING*>(l);
                if(p->PowerSetting==GUID_CONSOLE_DISPLAY_STATE && p->DataLength>=sizeof(DWORD)) {
                    DWORD state{}; memcpy(&state,p->Data,sizeof(state));
                    app.displayOff=state==0;
                }
            }
            try { policy(); } catch (const std::exception& e) { failed(e); }
            return TRUE;
        case WM_DISPLAYCHANGE: releasePlayer(); return 0;
        case WM_CLOSE: if(app.tray) ShowWindow(hwnd,SW_HIDE); else quit(); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        }
    } catch (const std::exception& e) { status(media::wide(e.what())); }
    return DefWindowProcW(hwnd,msg,w,l);
}

int selfTest() {
    try {
        const auto urls=media::candidates(R"({"url":"https:\/\/v1.pinimg.com\/videos\/a.mp4","bad":"https://pinimg.com.evil.test/b.mp4","dup":"https://v1.pinimg.com/videos/a.mp4","hls":"https://v1.pinimg.com/a.m3u8"})");
        if(urls.size()!=1 || urls[0]!=L"https://v1.pinimg.com/videos/a.mp4") return 1;
        if(media::isMp4(media::address(L"https://www.pinterest.com/pin/123/"))) return 2;
        if(!media::isMp4(media::address(L"https://v1.pinimg.com/a.mp4?x=1"))) return 3;
        try { media::address(L"https://pinterest.com.evil.test/pin/123"); return 4; } catch(const std::runtime_error&) {}
        try { media::address(L"http://v1.pinimg.com/a.mp4"); return 5; } catch(const std::runtime_error&) {}
        try { media::address(L"https://v1.pinimg.com:444/a.mp4"); return 6; } catch(const std::runtime_error&) {}
        return 0;
    } catch(...) { return 7; }
}

int benchmark(HINSTANCE instance,const std::wstring& mode,const std::wstring& path,unsigned rotation,const fs::path& logPath, unsigned warmup, unsigned seconds, bool profile, bool observe) {
    std::ofstream log(logPath,std::ios::trunc);
    if(!log)return 20;
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 21;
    HWND window{};
    int rc=0;
    try {
        SetProcessDPIAware();
        WNDCLASSW wc{};
        wc.hInstance=instance;wc.lpfnWndProc=DefWindowProcW;wc.lpszClassName=L"LiveItUpBenchmark";
        if(!RegisterClassW(&wc))throw std::runtime_error("Benchmark class registration failed");
        const int width=GetSystemMetrics(SM_CXSCREEN),height=GetSystemMetrics(SM_CYSCREEN);
        window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"LiveItUp benchmark",
            WS_POPUP,0,0,width,height,nullptr,nullptr,instance,nullptr);
        if(!window)throw std::runtime_error("Benchmark window creation failed");
        ShowWindow(window,SW_SHOWNOACTIVATE);
        SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        using Clock=std::chrono::steady_clock;
        if (profile) memory_profile::output = &log;
        memory_profile::stage("window_and_com");
        Renderer renderer = Renderer::Gpu;
        if(mode==L"rgb")renderer=Renderer::Rgb;
        else if(mode==L"planar")renderer=Renderer::Planar;
        else if(mode==L"dxva")renderer=Renderer::Dxva;
        else if(mode==L"lean")renderer=Renderer::Lean;
        else if(mode==L"delta")renderer=Renderer::Delta;
        auto player=std::make_unique<Playback>(renderer,rotation);
        FrameWait timer;
        player->open(window,path);
        memory_profile::stage("renderer_open");
        bool firstFrame = true;
        const auto start=Clock::now();
        auto measure=start+std::chrono::seconds(warmup);
        const auto finish=measure+std::chrono::seconds(seconds);
        uint64_t frames=0,ws=0,priv=0,samples=0,peak=0;
        FILETIME a{},b{},k{},u{};
        auto cpuTime=[&](){
            GetProcessTimes(GetCurrentProcess(),&a,&b,&k,&u);
            ULARGE_INTEGER x{},y{};x.LowPart=k.dwLowDateTime;x.HighPart=k.dwHighDateTime;
            y.LowPart=u.dwLowDateTime;y.HighPart=u.dwHighDateTime;return x.QuadPart+y.QuadPart;
        };
        auto fileTime=[](){
            FILETIME time{};GetSystemTimeAsFileTime(&time);
            ULARGE_INTEGER n{};n.LowPart=time.dwLowDateTime;n.HighPart=time.dwHighDateTime;
            return n.QuadPart;
        };
        uint64_t measureTime{},cpu0=0; bool measuring=false;
        int64_t loops0=-1, dropped0=-1, lastLoop=-1;
        std::vector<double> seams;
        auto sampleAt=measure;
        std::unique_ptr<ScreenProbe> observer;
        std::vector<double> gaps;
        Clock::time_point last{};
        while(Clock::now()<finish){
            MSG msg{};
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){if(msg.message==WM_QUIT)throw std::runtime_error("Benchmark cancelled");TranslateMessage(&msg);DispatchMessageW(&msg);}
            const auto now=Clock::now();
            if(!measuring&&now>=measure){measureTime=fileTime();cpu0=cpuTime();measuring=true;loops0=lastLoop=player->loops();dropped0=player->dropped(); if(observe)observer=std::make_unique<ScreenProbe>(window);}
            const bool drew=player->draw(rotation);
            if(drew && firstFrame){memory_profile::stage("first_present"); firstFrame=false;}
            if(drew&&measuring){
                const auto t=Clock::now();
                const auto loop=player->loops();
                if(frames){
                    const auto gap=std::chrono::duration<double,std::milli>(t-last).count();
                    gaps.push_back(gap);if(loop>lastLoop && lastLoop>=0)seams.push_back(gap);
                }
                last=t;lastLoop=loop;++frames;
            }
            if(measuring&&now>=sampleAt){
                PROCESS_MEMORY_COUNTERS_EX m{};m.cb=sizeof(m);
                if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m))){
                    ws+=m.WorkingSetSize;priv+=m.PrivateUsage;peak=std::max<uint64_t>(peak,m.WorkingSetSize);++samples;
                }
                sampleAt=now+std::chrono::milliseconds(500);
            }
            if(player->timed())player->wait(timer);
            else MsgWaitForMultipleObjects(0,nullptr,FALSE,8,QS_ALLINPUT);
        }
        const auto endTime=fileTime();
        const double elapsed=std::chrono::duration<double>(Clock::now()-measure).count();
        const double cpu=double(cpuTime()-cpu0)/10000000.0/elapsed*100.0;
        std::sort(gaps.begin(),gaps.end());
        SYSTEM_POWER_STATUS power{};GetSystemPowerStatus(&power);
        log<<"mode="<<std::string(mode.begin(),mode.end())<<"\nframes="<<frames<<"\nseconds="<<elapsed
           <<"\nfps="<<frames/elapsed<<"\nmean_working_mib="<<(samples?double(ws)/samples/1048576:0)
           <<"\npeak_sampled_working_mib="<<double(peak)/1048576<<"\nmean_private_mib="<<(samples?double(priv)/samples/1048576:0)
           <<"\ncpu_one_core_percent="<<cpu<<"\np95_frame_gap_ms="<<(gaps.empty()?0:gaps[std::min(gaps.size()-1,gaps.size()*95/100)])
           <<"\np99_frame_gap_ms="<<(gaps.empty()?0:gaps[std::min(gaps.size()-1,gaps.size()*99/100)])
           <<"\nmax_frame_gap_ms="<<(gaps.empty()?0:gaps.back())<<"\nac="<<int(power.ACLineStatus)<<"\n";
        log<<"measure_start_filetime="<<measureTime<<"\nmeasure_end_filetime="<<endTime<<'\n';
        const int64_t dropped=player->dropped();
        if(loops0>=0)log<<"loops="<<(player->loops()-loops0)<<'\n';
        if(dropped0>=0 && dropped>=dropped0)log<<"reported_drops="<<(dropped-dropped0)<<'\n';
        for(const auto gap:seams)log<<"loop_gap_ms="<<gap<<'\n';
        if(observer) observer->write(log);
        memory_profile::stage("steady");
        memory_profile::residentPages();
        player.reset();
        memory_profile::stage("released");
    }catch(const std::exception& error){log<<"error="<<error.what()<<"\n";rc=22;}
    memory_profile::output=nullptr;
    if(window)DestroyWindow(window);
    CoUninitialize();
    return rc;
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    int argc{};
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 2 && (wcscmp(argv[1],L"--benchmark")==0 || wcscmp(argv[1],L"--profile")==0 || wcscmp(argv[1],L"--observe")==0)) {
            if(argc!=6 && argc!=8){LocalFree(argv);return 23;}
            const bool profile=wcscmp(argv[1],L"--profile")==0;
            const bool observe=wcscmp(argv[1],L"--observe")==0;
            unsigned warmup=3, seconds=12;
            if(argc==8){
                auto duration=[](const wchar_t* s, unsigned& value){
                    if(!*s || wcsspn(s,L"0123456789")!=wcslen(s))return false;
                    const auto n=wcstoul(s,nullptr,10);
                    if(n<1 || n>1800)return false;
                    value=static_cast<unsigned>(n);return true;
                };
                if(!duration(argv[6],warmup)||!duration(argv[7],seconds)){LocalFree(argv);return 23;}
            }
            const std::wstring mode(argv[2]), path(argv[3]), angle(argv[4]), log(argv[5]);
            LocalFree(argv);
            if(mode!=L"gpu" && mode!=L"dxva" && mode!=L"lean" && mode!=L"delta" && mode!=L"planar" && mode!=L"rgb")return 23;
            if(angle.size()!=1||angle[0]<L'0'||angle[0]>L'3')return 23;
            return benchmark(instance,mode,path,static_cast<unsigned>(angle[0]-L'0'),log,warmup,seconds,profile,observe);
        }
        if (argc == 2) {
            const std::wstring flag(argv[1]);
            if(flag==L"--test-rgb"){LocalFree(argv);return rgbblocks::selfTest()?0:24;}
            if (flag == L"--self-test" || flag == L"--version") {
                LocalFree(argv);
                if (flag == L"--version") return 0;
                const int mediaResult = selfTest();
                return mediaResult ? mediaResult : processes::selfTest();
            }
            if (flag == L"--dell-cleanup") { LocalFree(argv); return processes::elevatedDellCleanup(); }
            app.startupLaunch = flag == L"--startup";
            if(flag==L"--lean")app.renderer=Renderer::Lean;
            if(flag==L"--cache")app.renderer=Renderer::Cache;
            if(flag==L"--dxva")app.renderer=Renderer::Dxva;
            if(flag==L"--planar")app.renderer=Renderer::Planar;
            if(flag==L"--rgb")app.renderer=Renderer::Rgb;
        }
        if (argc==4 && (wcscmp(argv[1],L"--prepare-delta")==0 || wcscmp(argv[1],L"--prepare-rgb")==0)) {
            const bool rgbMode=wcscmp(argv[1],L"--prepare-rgb")==0;
            const fs::path source(argv[2]);
            const std::wstring angle(argv[3]);
            LocalFree(argv);
            if(angle.size()!=1||angle[0]<L'0'||angle[0]>L'3')return 23;
            if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 8;
            SetProcessDPIAware();
            int code=0;
            try {(rgbMode ? rgb::prepare : delta::prepare)(source,static_cast<unsigned>(angle[0]-L'0'),
                GetSystemMetrics(SM_CXSCREEN),GetSystemMetrics(SM_CYSCREEN));}
            catch(const std::exception& error){
                std::ofstream log(source.wstring()+(rgbMode?L".rgb-error.txt":L".delta-error.txt"),std::ios::trunc);
                log<<error.what()<<'\n';code=9;
            }
            CoUninitialize();return code;
        }
        if (argc == 3 && wcscmp(argv[1],L"--prepare-planar")==0) {
            const fs::path source(argv[2]);LocalFree(argv);
            if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 8;
            int code=0;
            try{planar::prepare(source);}
            catch(const std::exception& e){std::ofstream(source.wstring()+L".planar-error.txt")<<e.what()<<'\n';code=9;}
            CoUninitialize();return code;
        }
        if (argc == 3 && wcscmp(argv[1], L"--prepare-cache") == 0) {
            const fs::path source(argv[2]);
            LocalFree(argv);
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 8;
            int code = 0;
            try { cache::prepare(source); }
            catch (const std::exception& error) {
                std::ofstream log(source.wstring() + L".cache-error.txt", std::ios::trunc);
                log << error.what() << '\n';
                code = 9;
            }
            CoUninitialize();
            return code;
        }
        LocalFree(argv);
    }
    HANDLE mutex=CreateMutexW(nullptr,TRUE,L"Local\\LiveItUp.SingleInstance");
    if(!mutex) return 1;
    if(GetLastError()==ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        auto existing=FindWindowW(L"LiveItUpMain",nullptr);
        if(existing){ShowWindow(existing,SW_SHOW);SetForegroundWindow(existing);}
        return 0;
    }
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) {CloseHandle(mutex);return 1;}
    int result=0;
    try {
        SetProcessDPIAware();
        app.instance=instance;
        wchar_t exe[32768]{};
        DWORD length=GetModuleFileNameW(nullptr,exe,ARRAYSIZE(exe));
        if(!length || length>=ARRAYSIZE(exe)) throw std::runtime_error("Cannot locate executable");
        app.folder=fs::path(exe).parent_path()/L"Wallpapers";
        fs::create_directories(app.folder);
        app.settings=app.folder/L"settings.ini";
        for(const auto& p:fs::directory_iterator(app.folder))
            if(p.is_regular_file() && !p.is_symlink() && p.path().extension()==L".part" &&
               p.path().filename().wstring().rfind(L"Wallpaper-",0)==0) {
                std::error_code ec; fs::remove(p.path(),ec);
            }
        auto saved=fs::path(setting(L"Active"));
        if(!saved.empty() && saved==saved.filename() && saved.extension()==L".mp4" &&
            fs::is_regular_file(app.folder/saved)) app.active=app.folder/saved;
        app.rotation=app.active.empty()?0:rotationOf(app.active);
        app.allowBattery=setting(L"Battery",L"0")==L"1";
        INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_PROGRESS_CLASS|ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&controls);
        WNDCLASSW wc{};
        wc.hInstance=instance; wc.lpfnWndProc=wallProc; wc.lpszClassName=L"LiveItUpWallpaper";
        wc.hbrBackground=static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        if(!RegisterClassW(&wc)) throw std::runtime_error("Cannot register wallpaper window");
        wc.lpfnWndProc=windowProc; wc.lpszClassName=L"LiveItUpMain";
        wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
        if(!RegisterClassW(&wc)) throw std::runtime_error("Cannot register app window");
        RECT bounds{0,0,624,440};
        const DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
        AdjustWindowRect(&bounds,style,TRUE);
        app.window=CreateWindowW(wc.lpszClassName,app.renderer==Renderer::Rgb ? L"LiveItUp - RGB experiment" : app.renderer==Renderer::Planar ? L"LiveItUp - planar experiment" : app.renderer==Renderer::Dxva ? L"LiveItUp - DXVA2 experiment" : app.renderer==Renderer::Cache ? L"LiveItUp - cache experiment" : app.renderer==Renderer::Lean ? L"LiveItUp - low-memory experiment" : L"LiveItUp",style,
            CW_USEDEFAULT,CW_USEDEFAULT,bounds.right-bounds.left,bounds.bottom-bounds.top,
            nullptr,mainMenu(),instance,nullptr);
        if(!app.window) throw std::runtime_error("Cannot open window");
        makeControls();
        app.taskbar=RegisterWindowMessageW(L"TaskbarCreated");
        app.tray=trayIcon(NIM_ADD);
        WTSRegisterSessionNotification(app.window,NOTIFY_FOR_THIS_SESSION);
        app.power=RegisterPowerSettingNotification(app.window,&GUID_CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_WINDOW_HANDLE);
        app.saverPower=RegisterPowerSettingNotification(app.window,&GUID_POWER_SAVING_STATUS,DEVICE_NOTIFY_WINDOW_HANDLE);
        app.acPower=RegisterPowerSettingNotification(app.window,&GUID_ACDC_POWER_SOURCE,DEVICE_NOTIFY_WINDOW_HANDLE);
        SetTimer(app.window,PolicyTimer,1000,nullptr);
        if (!app.startupLaunch || !app.tray) ShowWindow(app.window,SW_SHOW);
        MSG msg{};
        FrameWait timer;
        for(;;) {
            if(app.player && app.player->timed() && app.frameTimerRunning && !PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE)){
                try {
                    if(app.player->draw(app.rotation) && !IsWindowVisible(app.wallpaper))
                        ShowWindow(app.wallpaper,SW_SHOWNOACTIVATE);
                    app.player->wait(timer);
                } catch(const std::exception& e){failed(e);}
                continue;
            }
            if(GetMessageW(&msg,nullptr,0,0)<=0)break;
            if(!IsDialogMessageW(app.window,&msg)) {TranslateMessage(&msg);DispatchMessageW(&msg);}
        }
    } catch(const std::exception& e) {
        MessageBoxW(nullptr,media::wide(e.what()).c_str(),L"LiveItUp",MB_OK|MB_ICONERROR);
        result=1;
    }
    releasePlayer();
    CoUninitialize();
    CloseHandle(mutex);
    return result;
}
