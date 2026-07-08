# CodexQuotaTray

[English](README.en.md) | Chinese

Windows 托盘小工具，用于显示 Codex 的剩余额度和重置时间。

## 使用

1. 双击 `CodexQuotaTray.exe` 启动。
2. 程序会保留托盘图标，同时在任务栏右下角托盘区左侧显示一条常驻状态：`剩余 xx%  重置 HH:mm`。
3. 状态每 10 秒自动刷新一次。
4. 常驻状态条使用白色字体，背景颜色按剩余容量变化：70~100 为 #31bd38，20~69 为 #bdae31，0~19 为 #bd3131。
5. 左键单击托盘图标：弹出当前容量提示。
6. 双击托盘图标或常驻状态条：打开详情窗口。
7. 右键托盘图标或常驻状态条：刷新、复制状态、打开 Codex 数据目录、设置/取消开机自启、退出。

## 数据来源

工具读取 `%USERPROFILE%\.codex\sessions\**\*.jsonl` 中最新的 `rate_limits` 记录，并按 `used_percent` 计算剩余百分比。

它不调用云端 API；Codex 产生新的本地 session 记录后，状态会在 10 秒内刷新。刚启动但没有数据显示时，先正常使用一次 Codex，再右键刷新。

## 运行要求

当前版本依赖本机已安装的 .NET 9 Windows Desktop Runtime。你的电脑上已经有这个运行时。
