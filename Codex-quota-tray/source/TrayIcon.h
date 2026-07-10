#pragma once
// TrayIcon.h
// 对 Shell_NotifyIcon 的薄封装：负责托盘图标的创建/更新/销毁，
// 以及在资源管理器（explorer.exe）重启后重新添加图标。

#include <windows.h>
#include <shellapi.h>
#include <string>

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    // 非拷贝（内部持有 NOTIFYICONDATA 与句柄）。
    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    // 创建托盘图标。
    //   hwnd        —— 接收托盘回调消息的窗口
    //   callbackMsg —— 托盘事件回调消息 ID（通常为 WM_APP+n）
    //   icon        —— 初始图标（本类不拥有该 HICON）
    //   tip         —— 初始 Tooltip 文本
    //   id          —— 同一窗口下多个图标的区分 ID
    bool Create(HWND hwnd, UINT callbackMsg, HICON icon,
                const std::wstring& tip, UINT id = 1);

    // 更新 Tooltip 文本（悬停时显示）。
    void SetTip(const std::wstring& tip);

    // 更换图标（例如正常/告警状态切换）。本类不拥有传入的 HICON。
    void SetIcon(HICON icon);

    // explorer 重启后重新注册图标（响应 "TaskbarCreated" 消息时调用）。
    void ReAdd();

    // 移除托盘图标（幂等）。
    void Destroy();

private:
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
};
