# CodexQuotaTray

English | [中文](README.zh_CN.md)

A small Windows tray utility that shows the remaining Codex quota and reset time.

## Usage

1. Double-click `CodexQuotaTray.exe` to launch it.
2. The app keeps a tray icon and shows a persistent status label near the system tray area on the right side of the taskbar: `Remaining xx%  Reset HH:mm`.
3. The status refreshes automatically every 10 seconds.
4. The persistent status label uses white text, and its background color changes by remaining quota: 70-100 is `#31bd38`, 20-69 is `#bdae31`, and 0-19 is `#bd3131`.
5. Left-click the tray icon to show a tooltip with the current quota.
6. Double-click the tray icon or the persistent status label to open the details window.
7. Right-click the tray icon or the persistent status label to refresh, copy status, open the Codex data directory, enable or disable startup on login, or exit.

## Data Source

The utility reads the latest `rate_limits` record from `%USERPROFILE%\.codex\sessions\**\*.jsonl`, then calculates the remaining percentage from `used_percent`.

It does not call any cloud API. After Codex writes new local session records, the status refreshes within 10 seconds. If no data appears right after launch, use Codex once normally, then right-click and refresh.

## Requirements

The current version requires the .NET 9 Windows Desktop Runtime to be installed on the machine.
