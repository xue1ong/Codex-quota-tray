// HoverPopupWindow.cpp
#include "HoverPopupWindow.h"

#include <string>
#include <chrono>

#include "CodexJsonUtil.h"  // Utf8ToWide（用量模式文本拼接）

namespace {
    constexpr wchar_t kPopupClass[] = L"CodexQuotaHoverPopupClass";

    // 颜色
    const COLORREF kBg     = RGB(32, 34, 37);
    const COLORREF kBorder = RGB(70, 74, 80);
    const COLORREF kTitle  = RGB(120, 190, 255);
    const COLORREF kText   = RGB(235, 235, 235);
    const COLORREF kMuted  = RGB(160, 160, 165);

    // 把绝对时间点格式化为距现在的倒计时 "HH:mm:ss"（已过则 00:00:00）。
    std::wstring Countdown(std::chrono::system_clock::time_point tp) {
        using namespace std::chrono;
        long long remain = duration_cast<seconds>(tp - system_clock::now()).count();
        if (remain < 0) remain = 0;
        wchar_t b[32];
        swprintf_s(b, L"%02lld:%02lld:%02lld", remain / 3600, (remain % 3600) / 60, remain % 60);
        return b;
    }
}

HoverPopupWindow::~HoverPopupWindow() {
    Destroy();
}

bool HoverPopupWindow::Create(HINSTANCE hInst) {
    hInst_ = hInst;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &HoverPopupWindow::WndProcThunk;
    wc.hInstance = hInst_;
    wc.lpszClassName = kPopupClass;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);  // 已注册则忽略错误

    // DPI 缩放（按主屏计算即可）。
    HDC screen = GetDC(nullptr);
    dpi_ = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    if (dpi_ <= 0) dpi_ = 96;
    const double scale = dpi_ / 96.0;

    width_  = static_cast<int>(236 * scale);
    height_ = static_cast<int>(120 * scale);

    auto makeFont = [&](int pt, bool bold) -> HFONT {
        return CreateFontW(-MulDiv(pt, dpi_, 72), 0, 0, 0,
            bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    fontTitle_ = makeFont(11, true);
    fontBody_  = makeFont(10, false);

    // 不抢焦点(WS_EX_NOACTIVATE) + 不进任务栏(WS_EX_TOOLWINDOW) + 置顶。
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kPopupClass, L"", WS_POPUP,
        0, 0, width_, height_,
        nullptr, nullptr, hInst_, this);
    if (!hwnd_) return false;

    const int r = static_cast<int>(10 * scale);
    HRGN rgn = CreateRoundRectRgn(0, 0, width_ + 1, height_ + 1, r, r);
    SetWindowRgn(hwnd_, rgn, FALSE);  // 系统接管 rgn 生命周期
    return true;
}

void HoverPopupWindow::Destroy() {
    if (hwnd_)      { DestroyWindow(hwnd_); hwnd_ = nullptr; }
    if (fontTitle_) { DeleteObject(fontTitle_); fontTitle_ = nullptr; }
    if (fontBody_)  { DeleteObject(fontBody_);  fontBody_ = nullptr; }
}

void HoverPopupWindow::SetData(const CodexQuotaInfo& info, bool haveData) {
    info_ = info;
    haveData_ = haveData;
    RefreshIfVisible();
}

void HoverPopupWindow::ApplySizeForMode() {
    if (!hwnd_) return;
    const double scale = dpi_ / 96.0;
    int w, h;
    if (info_.isUsageMode) {
        // 用量模式内容更多（6 行），窗口更高更宽。
        w = static_cast<int>(288 * scale);
        h = static_cast<int>(158 * scale);
    } else {
        // 配额模式（4 行），沿用原尺寸。
        w = static_cast<int>(236 * scale);
        h = static_cast<int>(120 * scale);
    }
    if (w == width_ && h == height_) return;

    width_ = w; height_ = h;
    const int r = static_cast<int>(10 * scale);
    HRGN rgn = CreateRoundRectRgn(0, 0, width_ + 1, height_ + 1, r, r);
    SetWindowRgn(hwnd_, rgn, FALSE);  // 系统接管 rgn 生命周期
    SetWindowPos(hwnd_, nullptr, 0, 0, width_, height_,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void HoverPopupWindow::ShowAtMousePosition() {
    // 0) 依据当前数据模式调整窗口尺寸（用量模式更大）。
    ApplySizeForMode();

    // 1) 取当前鼠标屏幕坐标。
    POINT m;
    GetCursorPos(&m);

    // 2) 底边中点对齐到鼠标：windowX = mouseX - w/2, windowY = mouseY - h。
    int x = m.x - width_ / 2;
    int y = m.y - height_;

    // 3) 越界修正（使用鼠标所在显示器的工作区）。
    HMONITOR mon = MonitorFromPoint(m, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    if (GetMonitorInfo(mon, &mi)) {
        const RECT& wa = mi.rcWork;
        // 左/右超出：贴近对应边缘。
        if (x < wa.left)                 x = wa.left;
        if (x + width_ > wa.right)       x = wa.right - width_;
        // 顶部超出：改为显示在鼠标下方。
        if (y < wa.top)                  y = m.y;
        // 若下方也放不下（极小屏幕），再贴近底边。
        if (y + height_ > wa.bottom)     y = wa.bottom - height_;
        if (y < wa.top)                  y = wa.top;
    }

    // 4) 显示但不激活（不抢焦点）。
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void HoverPopupWindow::Hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

bool HoverPopupWindow::IsVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

void HoverPopupWindow::RefreshIfVisible() {
    if (IsVisible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

bool HoverPopupWindow::ContainsPoint(POINT ptScreen) const {
    if (!IsVisible()) return false;
    RECT rc;
    GetWindowRect(hwnd_, &rc);
    return PtInRect(&rc, ptScreen) != FALSE;
}

LRESULT CALLBACK HoverPopupWindow::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HoverPopupWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCT*>(lp);
        self = static_cast<HoverPopupWindow*>(cs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<HoverPopupWindow*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wp, lp);
    return DefWindowProc(hwnd, msg, wp, lp);
}

LRESULT HoverPopupWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;   // 永不抢焦点

    case WM_MOUSEMOVE:
        // 注册离开跟踪：鼠标进入悬浮窗后，一旦离开会收到 WM_MOUSELEAVE。
        if (!tracking_) {
            TRACKMOUSEEVENT tme = { sizeof(tme) };
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            tracking_ = true;
        }
        return 0;

    case WM_MOUSELEAVE:
        tracking_ = false;
        Hide();     // 离开悬浮窗区域 -> 隐藏
        return 0;

    case WM_PAINT:
        OnPaint();
        return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

void HoverPopupWindow::OnPaint() {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd_, &ps);

    RECT rc; GetClientRect(hwnd_, &rc);
    const double scale = dpi_ / 96.0;

    // 双缓冲，避免闪烁。
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(mem, bmp));

    // 背景 + 边框（圆角由窗口区域裁剪）。
    HBRUSH bg = CreateSolidBrush(kBg);
    FillRect(mem, &rc, bg);
    DeleteObject(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, kBorder);
    HPEN oldPen = static_cast<HPEN>(SelectObject(mem, pen));
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(mem, GetStockObject(NULL_BRUSH)));
    const int r = static_cast<int>(10 * scale);
    RoundRect(mem, 0, 0, rc.right, rc.bottom, r, r);
    SelectObject(mem, oldBr);
    SelectObject(mem, oldPen);
    DeleteObject(pen);

    SetBkMode(mem, TRANSPARENT);

    const int padX = static_cast<int>(14 * scale);
    int y = static_cast<int>(10 * scale);
    const int lineH = static_cast<int>(22 * scale);
    RECT line = { padX, y, rc.right - padX, y + lineH };

    auto drawLine = [&](const std::wstring& s, HFONT font, COLORREF color) {
        HFONT of = static_cast<HFONT>(SelectObject(mem, font));
        SetTextColor(mem, color);
        DrawTextW(mem, s.c_str(), -1, &line, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SelectObject(mem, of);
        line.top += lineH;
        line.bottom += lineH;
    };

    const bool has = haveData_;

    if (info_.isUsageMode) {
        // ---- 用量模式：显示 API 用量/花费，明确标注「非 Codex 订阅额度」----
        const auto& u = info_.usage;
        const bool ok = has && u.valid;

        drawLine(L"OpenAI API Usage", fontTitle_, kTitle);
        drawLine(L"API cost - not Codex quota", fontBody_, kMuted);

        std::wstring lc;
        if (ok && u.hasCost) {
            wchar_t b[80];
            swprintf_s(b, L"Cost: %.2f %s", u.costValue,
                       codexutil::Utf8ToWide(u.costCurrency).c_str());
            lc = b;
        } else {
            lc = L"Cost: Unknown";
        }
        drawLine(lc, fontBody_, (ok && u.hasCost) ? kText : kMuted);

        std::wstring lt = ok
            ? (L"Tokens: " + std::to_wstring(u.inputTokens) + L" in / "
               + std::to_wstring(u.outputTokens) + L" out")
            : std::wstring(L"Tokens: Unknown");
        drawLine(lt, fontBody_, ok ? kText : kMuted);

        std::wstring lq = ok
            ? (L"Requests: " + std::to_wstring(u.numRequests))
            : std::wstring(L"Requests: Unknown");
        drawLine(lq, fontBody_, ok ? kText : kMuted);

        std::wstring lr = L"Range: " +
            ((ok && !u.rangeLabel.empty()) ? codexutil::Utf8ToWide(u.rangeLabel)
                                           : std::wstring(L"Unknown"));
        drawLine(lr, fontBody_, kMuted);
    } else {
        // ---- 配额模式：5h / 7d 剩余容量 + 5h 重置倒计时 ----
        drawLine(L"Codex Quota", fontTitle_, kTitle);

        const auto& f5 = info_.fiveHour;
        const auto& d7 = info_.sevenDay;

        std::wstring l5 = L"Codex 5h Capacity: " +
            ((has && f5.valid) ? std::to_wstring(f5.remainingPercent) + L"%" : std::wstring(L"Unknown"));
        std::wstring l7 = L"Codex 7d Capacity: " +
            ((has && d7.valid) ? std::to_wstring(d7.remainingPercent) + L"%" : std::wstring(L"Unknown"));
        std::wstring lr = L"5h Reset Time: " +
            ((has && f5.valid) ? Countdown(f5.resetTime) : std::wstring(L"Unknown"));

        drawLine(l5, fontBody_, kText);
        drawLine(l7, fontBody_, kText);
        drawLine(lr, fontBody_, (has && f5.valid) ? kText : kMuted);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);

    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd_, &ps);
}
