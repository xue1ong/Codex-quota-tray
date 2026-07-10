#pragma once
// HoverPopupWindow.h
// 鼠标悬停在托盘图标上时显示的自定义悬浮窗口。
// 特性：不抢焦点（WS_EX_NOACTIVATE）、不进任务栏（WS_EX_TOOLWINDOW）、
//       置顶、圆角；按鼠标位置定位（底边中点对齐到鼠标），越界自动修正；
//       鼠标移开托盘图标和悬浮窗区域后自动隐藏。
// 显示内容：5h / 7d 剩余容量 + 5h 重置倒计时；某组数据无效时显示 Unknown。

#include <windows.h>
#include "CodexQuotaProvider.h"  // CodexQuotaInfo

class HoverPopupWindow {
public:
    HoverPopupWindow() = default;
    ~HoverPopupWindow();
    HoverPopupWindow(const HoverPopupWindow&) = delete;
    HoverPopupWindow& operator=(const HoverPopupWindow&) = delete;

    // 创建（隐藏）窗口。
    bool Create(HINSTANCE hInst);
    // 销毁窗口与资源。
    void Destroy();

    // 更新要显示的数据（可在可见时调用以刷新内容）。
    void SetData(const CodexQuotaInfo& info, bool haveData);

    // 依据“当前鼠标位置”显示：窗口底边中点对齐到鼠标位置，越界自动修正。
    // 内部使用 GetCursorPos()。不抢焦点。
    void ShowAtMousePosition();

    // 隐藏。
    void Hide();

    bool IsVisible() const;
    // 若当前可见，重绘（用于每秒刷新倒计时）。
    void RefreshIfVisible();

    // 给定屏幕坐标是否落在悬浮窗矩形内（用于外部判断是否需要隐藏）。
    bool ContainsPoint(POINT ptScreen) const;

private:
    static LRESULT CALLBACK WndProcThunk(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(HWND, UINT, WPARAM, LPARAM);
    void OnPaint();
    // 依据当前数据模式（配额 / 用量）调整窗口尺寸并重建圆角区域。
    void ApplySizeForMode();

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HFONT fontBody_ = nullptr;

    CodexQuotaInfo info_{};
    bool haveData_ = false;
    bool tracking_ = false;   // 是否已注册 WM_MOUSELEAVE 跟踪

    int width_ = 0;
    int height_ = 0;
    int dpi_ = 96;
};
