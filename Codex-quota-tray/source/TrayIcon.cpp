// TrayIcon.cpp
#include "TrayIcon.h"

#include <cstring>

#pragma comment(lib, "shell32.lib")

namespace {
    // 安全地把字符串拷贝进 NOTIFYICONDATA::szTip（固定长度数组）。
    void CopyTip(NOTIFYICONDATAW& nid, const std::wstring& tip) {
        // szTip 长度为 128，需保证以 NUL 结尾。
        wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    }
}

TrayIcon::~TrayIcon() {
    Destroy();
}

bool TrayIcon::Create(HWND hwnd, UINT callbackMsg, HICON icon,
                      const std::wstring& tip, UINT id) {
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd;
    nid_.uID = id;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = callbackMsg;
    nid_.hIcon = icon;
    CopyTip(nid_, tip);

    if (Shell_NotifyIconW(NIM_ADD, &nid_)) {
        added_ = true;
        // 使用较新的行为版本（可选，但推荐）。
        nid_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid_);
        return true;
    }
    return false;
}

void TrayIcon::SetTip(const std::wstring& tip) {
    if (!added_) return;
    nid_.uFlags = NIF_TIP;
    CopyTip(nid_, tip);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void TrayIcon::SetIcon(HICON icon) {
    if (!added_) return;
    nid_.uFlags = NIF_ICON;
    nid_.hIcon = icon;
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void TrayIcon::ReAdd() {
    // explorer 重启后原图标已丢失，重新添加。
    added_ = false;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    if (Shell_NotifyIconW(NIM_ADD, &nid_)) {
        added_ = true;
        nid_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid_);
    }
}

void TrayIcon::Destroy() {
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
}
