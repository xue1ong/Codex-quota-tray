// main.cpp
// Codex Quota Tray —— Windows 系统托盘小工具入口。
//
// 职责：
//   - 创建一个隐藏的消息窗口，承载托盘图标与消息循环。
//   - 托盘图标为“圆环进度图标”：圆环表示 5h 剩余容量，中心显示百分比数字，
//     低于阈值时用警告样式。图标运行时用 GDI+ 动态绘制（非固定图片）。
//   - 鼠标悬停托盘图标时，弹出自定义悬浮窗口（PopupWindow）显示 5h/7d 容量与
//     5h 重置倒计时；移开后隐藏。使用 NIN_POPUPOPEN/CLOSE 驱动。
//   - 数据拉取在工作线程执行（避免慢速 API 阻塞消息循环），完成后
//     通过 PostMessage(WM_FETCH_DONE) 把结果送回主线程更新 UI。
//   - 右键菜单：Refresh Now / Settings / Exit。

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "TrayIcon.h"
#include "AppConfig.h"
#include "CodexQuotaProvider.h"
#include "HoverPopupWindow.h"
#include "CodexJsonUtil.h"   // Utf8ToWide（用量模式 tip 拼接）

#pragma comment(lib, "gdiplus.lib")

using namespace std::chrono;

// 旧 SDK 可能未定义这两个 NIN_* 事件，做个兜底（值即 WM_USER+6 / +7）。
#ifndef NIN_POPUPOPEN
#define NIN_POPUPOPEN (WM_USER + 6)
#endif
#ifndef NIN_POPUPCLOSE
#define NIN_POPUPCLOSE (WM_USER + 7)
#endif

// ---- 常量：消息 / 菜单命令 ID / 定时器 ---------------------------------------
namespace {
    constexpr UINT WM_TRAY_CALLBACK = WM_APP + 1;  // 托盘事件回调消息
    constexpr UINT WM_FETCH_DONE   = WM_APP + 2;   // 工作线程回投：数据拉取完成
    constexpr UINT_PTR TIMER_TICK = 1;             // 1 秒心跳定时器
    constexpr UINT   TICK_INTERVAL_MS = 1000;
    constexpr UINT_PTR TIMER_POPUP_HIDE = 2;       // 离开图标后延迟判定是否隐藏悬浮窗
    constexpr UINT   POPUP_HIDE_DELAY_MS = 250;

    constexpr UINT ID_REFRESH = 40001;
    constexpr UINT ID_SETTINGS = 40002;
    constexpr UINT ID_EXIT = 40003;

    constexpr wchar_t kWindowClass[] = L"CodexQuotaTrayWndClass";
    constexpr wchar_t kAppName[] = L"Codex Quota Tray";

    // explorer 重启后广播的消息，用于重建托盘图标。
    UINT g_taskbarCreatedMsg = 0;
}

// ---------------------------------------------------------------------------
// 用 GDI+ 运行时绘制“圆环进度图标”：
//   - 圆环轨道（浅灰）+ 进度弧（按 percent），进度弧从正上方顺时针增长；
//   - 中心绘制百分比数字；
//   - valid=false 用灰色显示 "?"，warning=true 用警告色。
// 返回的 HICON 由调用方负责 DestroyIcon。
// ---------------------------------------------------------------------------
HICON CreateRingIcon(int percent, bool valid, bool warning, int size) {
    using namespace Gdiplus;

    Bitmap bmp(size, size, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.Clear(Color(0, 0, 0, 0));  // 透明背景

    const REAL penW = size * 0.14f;
    const REAL half = penW / 2 + 0.5f;
    RectF rc(half, half, size - penW - 1.0f, size - penW - 1.0f);

    // 轨道（半透明灰）。
    Pen track(Color(90, 150, 150, 150), penW);
    g.DrawEllipse(&track, rc);

    // 进度色：无效=灰，警告=红，正常=绿。
    Color accent = !valid ? Color(255, 150, 150, 150)
                 : warning ? Color(255, 224, 80, 80)
                           : Color(255, 64, 170, 90);

    int p = percent;
    if (p < 0) p = 0;
    if (p > 100) p = 100;

    if (valid && p > 0) {
        Pen arc(accent, penW);
        arc.SetStartCap(LineCapRound);
        arc.SetEndCap(LineCapRound);
        g.DrawArc(&arc, rc, -90.0f, 360.0f * p / 100.0f);  // 从 12 点方向顺时针
    }

    // 中心数字。
    std::wstring txt = valid ? std::to_wstring(p) : L"?";
    const REAL fs = (txt.size() >= 3) ? size * 0.34f : size * 0.46f;
    FontFamily ff(L"Segoe UI");
    Font font(&ff, fs, FontStyleBold, UnitPixel);
    SolidBrush br(accent);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    RectF box(0, 0, static_cast<REAL>(size), static_cast<REAL>(size));
    g.DrawString(txt.c_str(), -1, &font, box, &sf, &br);

    HICON hicon = nullptr;
    bmp.GetHICON(&hicon);
    return hicon;
}

// ---------------------------------------------------------------------------
// 用量模式（OfficialApiUsage）图标：绘制一个静态蓝色圆环 + 中心 "$"。
//   - 圆环是完整的（不表示百分比），刻意区别于配额模式的进度弧，避免被误读为剩余额度；
//   - valid=false（无数据/失败）时用灰色 "?"。
// 返回的 HICON 由调用方负责 DestroyIcon。
// ---------------------------------------------------------------------------
HICON CreateUsageIcon(bool valid, int size) {
    using namespace Gdiplus;

    Bitmap bmp(size, size, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.Clear(Color(0, 0, 0, 0));

    const REAL penW = size * 0.14f;
    const REAL half = penW / 2 + 0.5f;
    RectF rc(half, half, size - penW - 1.0f, size - penW - 1.0f);

    // 用量模式用蓝色以示区别；无数据时灰色。整环（非进度弧）。
    Color accent = valid ? Color(255, 90, 170, 255) : Color(255, 150, 150, 150);
    Pen ring(accent, penW);
    g.DrawEllipse(&ring, rc);

    std::wstring txt = valid ? L"$" : L"?";
    const REAL fs = size * 0.5f;
    FontFamily ff(L"Segoe UI");
    Font font(&ff, fs, FontStyleBold, UnitPixel);
    SolidBrush br(accent);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    RectF box(0, 0, static_cast<REAL>(size), static_cast<REAL>(size));
    g.DrawString(txt.c_str(), -1, &font, box, &sf, &br);

    HICON hicon = nullptr;
    bmp.GetHICON(&hicon);
    return hicon;
}

// 工作线程 -> 主线程 的传递载体。堆分配，指针经 LPARAM 传递，主线程接管并释放。
struct FetchResult {
    bool ok = false;
    CodexQuotaInfo info;
    std::string error;
};

// ---------------------------------------------------------------------------
// 应用主体：持有窗口、托盘、Provider、配置、悬浮窗与最近一次数据快照。
// ---------------------------------------------------------------------------
class TrayApp {
public:
    bool Init(HINSTANCE hInst);
    void Run();
    void Shutdown();

private:
    static LRESULT CALLBACK WndProcThunk(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(HWND, UINT, WPARAM, LPARAM);

    void OnTick();
    void FetchNow();
    void UpdateUi();
    void ShowContextMenu();
    void ShowSettings();
    void MaybeHidePopup();   // 离开图标后：若鼠标也不在悬浮窗上则隐藏

    std::wstring BuildShortTip() const;

private:
    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    TrayIcon tray_;
    AppConfig config_;
    HoverPopupWindow popup_;

    // shared_ptr：工作线程会拷贝一份持有，避免刷新期间重建 provider_ 造成悬垂。
    std::shared_ptr<ICodexQuotaProvider> provider_;
    std::atomic<bool> fetchInProgress_{ false };

    // GDI+ 与动态图标
    ULONG_PTR gdiToken_ = 0;
    int   iconSize_ = 32;
    HICON dynIcon_ = nullptr;
    // 已渲染图标的状态缓存，避免每秒重复生成。
    bool  renderedInit_ = false;
    int   renderedMode_ = -1;   // 0=配额圆环，1=用量 "$"（区分两种图标）
    int   renderedPct_ = -1;
    bool  renderedValid_ = false;
    bool  renderedWarn_ = false;

    // 最近一次数据快照
    CodexQuotaInfo lastInfo_{};
    std::string lastError_;
    bool haveData_ = false;

    int secondsUntilFetch_ = 0;
};

LRESULT CALLBACK TrayApp::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrayApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCT*>(lp);
        self = static_cast<TrayApp*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TrayApp*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wp, lp);
    return DefWindowProc(hwnd, msg, wp, lp);
}

bool TrayApp::Init(HINSTANCE hInst) {
    hInst_ = hInst;

    // GDI+ 初始化（绘制圆环图标所需）。
    Gdiplus::GdiplusStartupInput gi;
    Gdiplus::GdiplusStartup(&gdiToken_, &gi, nullptr);

    iconSize_ = GetSystemMetrics(SM_CXSMICON);
    if (iconSize_ < 32) iconSize_ = 32;   // 以 32 起画，Shell 会缩放到托盘尺寸，更清晰

    // 载入配置（失败会回退 Mock，仍可用）。
    std::string cfgErr;
    config_.Load(cfgErr);

    // 依据配置创建数据源。
    provider_ = CreateQuotaProvider(config_);

    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    // 注册窗口类并创建隐藏消息窗口。
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &TrayApp::WndProcThunk;
    wc.hInstance = hInst_;
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) return false;

    hwnd_ = CreateWindowExW(0, kWindowClass, kAppName, 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst_, this);
    if (!hwnd_) return false;

    // 初始图标：无数据（灰色 "?"）。
    dynIcon_ = CreateRingIcon(0, false, false, iconSize_);
    renderedInit_ = true; renderedPct_ = 0; renderedValid_ = false; renderedWarn_ = false;

    if (!tray_.Create(hwnd_, WM_TRAY_CALLBACK, dynIcon_, kAppName)) return false;

    // 创建悬浮窗（隐藏）。
    popup_.Create(hInst_);

    SetTimer(hwnd_, TIMER_TICK, TICK_INTERVAL_MS, nullptr);
    FetchNow();
    return true;
}

void TrayApp::Run() {
    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

void TrayApp::Shutdown() {
    if (hwnd_) KillTimer(hwnd_, TIMER_TICK);
    popup_.Destroy();
    tray_.Destroy();
    if (dynIcon_) { DestroyIcon(dynIcon_); dynIcon_ = nullptr; }
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
    UnregisterClassW(kWindowClass, hInst_);
    if (gdiToken_) { Gdiplus::GdiplusShutdown(gdiToken_); gdiToken_ = 0; }
}

LRESULT TrayApp::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // explorer 重启：重建托盘图标。
    if (msg == g_taskbarCreatedMsg && g_taskbarCreatedMsg != 0) {
        tray_.ReAdd();
        UpdateUi();
        return 0;
    }

    switch (msg) {
    case WM_TRAY_CALLBACK: {
        const UINT event = LOWORD(lp);  // NOTIFYICON_VERSION_4：事件在 LOWORD(lp)
        switch (event) {
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowContextMenu();
            break;
        case WM_LBUTTONDBLCLK:
            FetchNow();  // 双击左键 = 立即刷新
            break;
        case NIN_POPUPOPEN: {
            // 悬停：按当前鼠标位置显示自定义悬浮窗（底边中点对齐鼠标）。
            KillTimer(hwnd_, TIMER_POPUP_HIDE);  // 取消可能待触发的隐藏
            popup_.SetData(lastInfo_, haveData_);
            popup_.ShowAtMousePosition();
            break;
        }
        case NIN_POPUPCLOSE:
            // 离开图标：延迟判定——若鼠标已移到悬浮窗上则保留，否则隐藏。
            SetTimer(hwnd_, TIMER_POPUP_HIDE, POPUP_HIDE_DELAY_MS, nullptr);
            break;
        }
        return 0;
    }

    case WM_FETCH_DONE: {
        std::unique_ptr<FetchResult> r(reinterpret_cast<FetchResult*>(lp));
        if (r && r->ok) {
            lastInfo_ = r->info;
            lastError_.clear();
            haveData_ = true;
        } else {
            lastError_ = (r && !r->error.empty()) ? r->error : "fetch failed";
            haveData_ = false;
        }
        fetchInProgress_ = false;
        UpdateUi();
        return 0;
    }

    case WM_TIMER:
        if (wp == TIMER_TICK) OnTick();
        else if (wp == TIMER_POPUP_HIDE) MaybeHidePopup();
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_REFRESH: {
            // 手动刷新前重载配置并重建数据源（quotaSource 可能已改）。
            std::string cfgErr;
            config_.Load(cfgErr);
            provider_ = CreateQuotaProvider(config_);
            FetchNow();
            return 0;
        }
        case ID_SETTINGS:
            ShowSettings();
            return 0;
        case ID_EXIT:
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

void TrayApp::OnTick() {
    if (--secondsUntilFetch_ <= 0) {
        FetchNow();       // 到点自动拉取（异步）
    } else {
        UpdateUi();       // 刷新倒计时（含悬浮窗），图标仅在百分比变化时重画
    }
}

void TrayApp::MaybeHidePopup() {
    KillTimer(hwnd_, TIMER_POPUP_HIDE);
    if (!popup_.IsVisible()) return;
    // 鼠标已移到悬浮窗上则保留（其自身 WM_MOUSELEAVE 会在离开时隐藏）；否则隐藏。
    POINT p;
    GetCursorPos(&p);
    if (!popup_.ContainsPoint(p)) popup_.Hide();
}

void TrayApp::FetchNow() {
    // 无论是否真正发起，都重置下一次自动拉取的倒计时。
    secondsUntilFetch_ = config_.refreshIntervalSeconds;

    // 已有一次拉取在进行 -> 跳过，避免重叠。
    if (fetchInProgress_.exchange(true)) return;

    auto prov = provider_;   // 拷贝 shared_ptr 供工作线程持有
    HWND hwnd = hwnd_;
    std::thread([prov, hwnd]() {
        FetchResult* r = new FetchResult();
        if (prov) r->ok = prov->Fetch(r->info, r->error);
        else      r->error = "no provider";
        if (!PostMessageW(hwnd, WM_FETCH_DONE, 0, reinterpret_cast<LPARAM>(r))) {
            delete r;  // 窗口已销毁，避免泄漏
        }
    }).detach();
}

void TrayApp::UpdateUi() {
    // 用量模式（OfficialApiUsage）：托盘显示 "$" 图标，不显示百分比。
    if (haveData_ && lastInfo_.isUsageMode) {
        const bool uvalid = lastInfo_.usage.valid;
        if (!renderedInit_ || renderedMode_ != 1 || uvalid != renderedValid_) {
            HICON ni = CreateUsageIcon(uvalid, iconSize_);
            tray_.SetIcon(ni);
            if (dynIcon_) DestroyIcon(dynIcon_);
            dynIcon_ = ni;
            renderedInit_ = true; renderedMode_ = 1;
            renderedValid_ = uvalid; renderedPct_ = -1; renderedWarn_ = false;
        }
    } else {
        // 配额模式（含无数据/失败）：托盘图标基于 5h 窗口的圆环进度。
        const auto& w = lastInfo_.fiveHour;
        const bool valid = haveData_ && !lastInfo_.isUsageMode && w.valid;
        const int  pct = valid ? w.remainingPercent : 0;
        const bool warn = valid && pct < config_.lowQuotaThreshold;

        // 仅当渲染状态变化时才重画图标（避免每秒重复生成）。
        if (!renderedInit_ || renderedMode_ != 0 ||
            pct != renderedPct_ || valid != renderedValid_ || warn != renderedWarn_) {
            HICON ni = CreateRingIcon(pct, valid, warn, iconSize_);
            tray_.SetIcon(ni);
            if (dynIcon_) DestroyIcon(dynIcon_);
            dynIcon_ = ni;
            renderedInit_ = true; renderedMode_ = 0;
            renderedPct_ = pct; renderedValid_ = valid; renderedWarn_ = warn;
        }
    }

    // 简短 tip（标准 tooltip 已禁用，改用自定义悬浮窗；此 tip 供辅助功能读取）。
    tray_.SetTip(BuildShortTip());

    // 把最新数据推给悬浮窗；若其可见则会重绘（倒计时每秒更新即源于此）。
    popup_.SetData(lastInfo_, haveData_);
}

std::wstring TrayApp::BuildShortTip() const {
    if (!haveData_) {
        std::wstring s = L"Codex: no data";
        if (!lastError_.empty()) {
            s += L" (";
            s += codexutil::Utf8ToWide(lastError_);
            s += L")";
        }
        return s;
    }

    // 用量模式：显示 API 用量/花费（明确非订阅额度）。
    if (lastInfo_.isUsageMode) {
        const auto& u = lastInfo_.usage;
        if (!u.valid) return L"OpenAI API usage: Unknown";
        std::wstring s = L"OpenAI API usage";
        if (u.hasCost) {
            wchar_t b[80];
            swprintf_s(b, L": %.2f %s", u.costValue,
                       codexutil::Utf8ToWide(u.costCurrency).c_str());
            s += b;
        }
        if (!u.rangeLabel.empty())
            s += L" (" + codexutil::Utf8ToWide(u.rangeLabel) + L")";
        return s;
    }

    const auto& w = lastInfo_.fiveHour;
    if (w.valid)
        return L"Codex 5h: " + std::to_wstring(w.remainingPercent) + L"%";
    return L"Codex 5h: Unknown";
}

void TrayApp::ShowContextMenu() {
    POINT pt;
    GetCursorPos(&pt);

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_REFRESH, L"Refresh Now");
    AppendMenuW(menu, MF_STRING, ID_SETTINGS, L"Settings");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Exit");

    // 让菜单点击外部能正常消失（微软已知要求）。
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
        pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessage(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void TrayApp::ShowSettings() {
    const std::wstring path = AppConfig::GetConfigPath();

    wchar_t msg[640];
    swprintf_s(msg,
        L"Data source: %s\n"
        L"Refresh interval: %d s\n"
        L"Low-quota threshold: %d%%\n\n"
        L"Config file:\n%s\n\n"
        L"Open the config file for editing?\n"
        L"(Changes apply after \"Refresh Now\" or restart.)",
        AppConfig::SourceToDisplay(config_.quotaSource),
        config_.refreshIntervalSeconds,
        config_.lowQuotaThreshold,
        path.c_str());

    if (MessageBoxW(hwnd_, msg, L"Codex Quota Tray - Settings",
                    MB_YESNO | MB_ICONINFORMATION) == IDYES) {
        ShellExecuteW(hwnd_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// ---------------------------------------------------------------------------
// 程序入口（Windows 子系统）。
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    // 单实例保护：避免出现多个托盘图标。
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"CodexQuotaTray_SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }

    TrayApp app;
    if (!app.Init(hInstance)) {
        MessageBoxW(nullptr, L"Failed to initialize Codex Quota Tray.",
                    kAppName, MB_ICONERROR);
        app.Shutdown();
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    app.Run();
    app.Shutdown();

    if (mutex) CloseHandle(mutex);
    return 0;
}
