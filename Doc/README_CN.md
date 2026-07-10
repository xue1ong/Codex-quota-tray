# Codex Quota Tray

[English](../README.md) | 中文

一个 Windows 系统托盘小工具，用来显示 Codex 的**剩余配额**与**距离下次重置的倒计时**，同时支持 **5 小时 (5h)** 与 **7 天 (7d)** 两个额度窗口。

以 **Win32 / GDI+ / Shell / WinHTTP** 实现，不依赖 Qt、Electron、.NET。唯一的第三方依赖是 [nlohmann/json](https://github.com/nlohmann/json)（单头文件，已随源码内置于 `source/third_party/`），用于解析配置文件与数据源返回的 JSON。

## 功能

### 托盘图标（圆环进度图标）

- 运行时用 **GDI+ 动态绘制**（非固定图片）：圆环表示 **5h 剩余容量**百分比，圆环中心显示数字（如 `38`）。
- 进度色：🟢 正常 / 🔴 低于阈值（默认 10%）时切换为**警告样式** / ⚪ 无数据或获取失败时显示灰色 `?`。
- 图标随 5h 百分比变化自动重绘。

### 鼠标悬停悬浮窗

鼠标移到托盘图标上时，弹出一个自定义悬浮窗口（不是系统 Tooltip），显示：

```text
Codex Quota
Codex 5h Capacity: 38%
Codex 7d Capacity: 72%
5h Reset Time: 02:13:45
```

- 倒计时**每秒更新**。
- 某一组数据获取失败时，对应位置显示 **Unknown**。
- 悬浮窗**不抢焦点**（`WS_EX_NOACTIVATE`）、**不出现在任务栏**（`WS_EX_TOOLWINDOW`）、置顶、圆角。
- **定位规则**（`HoverPopupWindow::ShowAtMousePosition()`）：用 `GetCursorPos()` 取鼠标屏幕坐标，把窗口**底边中点对齐到鼠标**（`windowX = mouseX - width/2`，`windowY = mouseY - height`）；越界自动修正——左/右超出贴近对应边缘，顶部超出改为显示在鼠标下方。
- **自动隐藏**：鼠标移开托盘图标**且**离开悬浮窗区域后才隐藏（离开图标由 `NIN_POPUPCLOSE` 触发延迟判定，离开悬浮窗由其自身 `WM_MOUSELEAVE` 触发）。

### 其他

- 右键菜单：**Refresh Now** / **Settings** / **Exit**
- 定时自动刷新（默认 60 秒，可配置），支持手动刷新（右键 *Refresh Now* 或双击图标）
- 数据拉取在**工作线程**执行，慢速/超时 API 不阻塞 UI；获取失败时程序**不会崩溃**（图标灰色、悬浮窗显示 Unknown）
- explorer 重启后自动重建托盘图标；单实例运行；退出时清理全部资源

## 数据来源（配置切换）

数据获取被抽象为统一接口 `ICodexQuotaProvider`，主程序只依赖它，**不关心数据来自哪里**：

```cpp
struct CodexQuotaWindowInfo {
    bool valid = false;                 // 该组是否有效（失败显示 Unknown）
    int  remainingPercent = 0;
    std::chrono::system_clock::time_point resetTime;
};

struct CodexQuotaInfo {
    CodexQuotaWindowInfo fiveHour;      // 5h 窗口（托盘图标基于此）
    CodexQuotaWindowInfo sevenDay;      // 7d 窗口
};

class ICodexQuotaProvider {
public:
    virtual bool Fetch(CodexQuotaInfo& outInfo, std::string& outError) = 0;
    virtual ~ICodexQuotaProvider() = default;
};

enum class ECodexQuotaSource { Mock, OfficialApi, OfficialApiUsage };
```

| Provider | 说明 |
| --- | --- |
| `MockCodexQuotaProvider` | 假数据，调试 UI / 刷新 / 倒计时逻辑（默认） |
| `CodexApiQuotaProvider` | 通用「配额 API」占位（`OfficialApi`）：WinHTTP GET，按配置 JSON 路径解析 5h/7d。⚠️ 官方**没有**公开的 Codex 配额端点，此项仅为可配置的扩展点 |
| `CodexUsageApiProvider` | **OpenAI 官方 Admin Usage API**（`OfficialApiUsage`）：显示账户 **API 用量 / 花费**——**不是** ChatGPT/Codex 订阅额度 |

工厂 `CreateQuotaProvider(const AppConfig&)` 依据配置里的 `quotaSource` 创建对应实现。**配置读取失败时自动回退到 Mock。** 任一数据源获取失败都不会崩溃：托盘图标转灰显示 `?`，悬浮窗对应项显示 **Unknown**。

## ⚠️ 官方公开 API 能拿到什么 / 不能拿到什么

在写代码前已核对 OpenAI 官方文档，事实如下：

- **拿不到**：Codex 的 **5h / 7d 剩余额度与重置时间**。这些属于 **ChatGPT 套餐用量**，官方**没有**公开、文档化的 REST API；它们只在 Codex 应用内 Usage 面板与 Codex CLI `/status` 中显示，数据来自 ChatGPT 后端（需 ChatGPT 会话 token）。本项目**不**抓包、**不**读取 ChatGPT 网页私有 token、**不**调用未公开后端，因此**不提供**真实的 5h/7d 剩余额度，也**绝不**把别的数字伪装成剩余额度。
  - `OfficialApi` 数据源与 `CodexApiClient::FetchQuotaInfo()` 因此保持为**诚实的扩展点**：若将来官方发布端点，把 URL/字段路径填入配置即可启用，代码已封装好，但当前不会伪造数据。
- **拿得到**（官方公开、已文档化，需 **Admin Key**）：账户的 **API 用量与花费**，即 `OfficialApiUsage` 数据源使用的两个端点：
  - `GET /v1/organization/usage/completions` —— API token 用量（输入/输出/缓存 token、请求数），按时间分桶
  - `GET /v1/organization/costs` —— API 花费（`amount.value` + `amount.currency`，按日分桶）

  再次强调：这是**开发者 API 的用量/花费**，与 ChatGPT/Codex **订阅额度是两套完全不同的东西**。UI 中该模式明确标注 `API cost - not Codex quota`。

### 方式 A：官方 Codex API (`CodexApiQuotaProvider`)

- URL、Token、超时、5h/7d 各字段路径全部来自配置文件，**不硬编码**。
- Token 以 `Authorization: Bearer <token>` 头发送。
- 处理请求失败、超时、HTTP 非 2xx（含 401/403 Token 失效）、JSON 解析失败等情况。
- ⚠️ 官方尚无公开、可验证的配额 API。代码已封装好完整请求/解析流程，接入时只需把真实 URL / Token / 字段路径填入配置；若返回结构不同，调整各 `*JsonPath`（支持点分路径，如 `data.fiveHour.remainingPercent`）即可，通常无需改代码。

### 方式 B：OpenAI 官方 Admin Usage API (`CodexUsageApiProvider`)

显示账户的 **API 用量 / 花费**（**不是** ChatGPT/Codex 订阅额度）。

- 使用官方公开、已文档化的两个端点（`CodexApiClient::FetchUsageSummary`）：
  - `GET {apiBase}/v1/organization/usage/completions` —— 汇总各时间桶的 `input_tokens` / `output_tokens` / `input_cached_tokens` / `num_model_requests`
  - `GET {apiBase}/v1/organization/costs` —— 汇总各桶 `results[].amount.value`，记录 `amount.currency`
- **需要 Admin API Key**（`Authorization: Bearer <adminKey>`）。`apiBase` / `adminKey` / `organizationId` / `projectId` / `timeoutSeconds` / `lookbackDays` / `bucketWidth` / `groupBy` / `limit` / `fetchCompletions` / `fetchCosts` **全部来自配置文件，不硬编码**。
- 时间范围由 `lookbackDays` 决定：`start_time = 今日 UTC 零点 − (lookbackDays−1) 天`，`end_time` 省略（默认到现在），覆盖最近 `lookbackDays` 个自然日。
- `bucketWidth`：completions 支持 `1m` / `1h` / `1d`；**costs 端点仅支持 `1d`**（代码对 costs 强制 `1d`）。
- 鉴权失败（HTTP 401）→ 明确报「admin key invalid/expired」。**部分成功容错**：若 completions 成功但 costs 无权限（403）或 404，仍显示已取得的 token 用量，`Cost` 显示 `Unknown` 并在内部 `note` 记录原因；仅当全部失败或 401 时整体判失败。
- 托盘图标：用量模式画**蓝色整环 + 中心 `$`**（刻意区别于配额模式的进度弧，避免被误读为「剩余百分比」）。悬浮窗显示：

  ```text
  OpenAI API Usage
  API cost - not Codex quota
  Cost: 0.06 usd
  Tokens: 141201 in / 9756 out
  Requests: 470
  Range: last 1d
  ```

- **未实现分页**：结果受配置 `limit` 约束（未跟随 `next_page`）；如需更长区间可增大 `lookbackDays` 与 `limit`。跨页汇总留作 TODO 扩展点。

## 工程结构

```
Codex_quota_tray/
├─ Codex_quota_tray.sln
├─ README.md
└─ Codex-quota-tray/
   ├─ Codex-quota-tray.vcxproj
   └─ source/
      ├─ main.cpp                     入口 / 消息循环 / TrayApp 编排 / GDI+ 圆环图标
      ├─ TrayIcon.h / .cpp            Shell_NotifyIcon 封装
      ├─ HoverPopupWindow.h / .cpp    自定义悬停悬浮窗（5h/7d + 倒计时，按鼠标定位）
      ├─ CodexQuotaProvider.h / .cpp  接口 + Mock + Api(WinHTTP) + 工厂
      ├─ CodexJsonUtil.h              公共工具：UTF-8 转换 / JSON 点分路径 / ISO8601 / 倒计时
      ├─ AppConfig.h / .cpp           JSON 配置读写
      └─ third_party/nlohmann/json.hpp  内置 JSON 库（单头文件）
```

## 构建

**要求**：Visual Studio 2022（v143 工具集）、Windows 10/11 SDK。

- 打开 `Codex_quota_tray.sln`，选择 `x64` + `Debug`/`Release`，按 F7 生成。
- 产物：`Codex-quota-tray/x64/<配置>/Codex-quota-tray.exe`

命令行构建：

```bash
MSBuild Codex-quota-tray/Codex-quota-tray.vcxproj -p:Configuration=Release -p:Platform=x64
```

### 关键工程设置

| 项 | 值 |
| --- | --- |
| 字符集 | 使用 Unicode 字符集 |
| 子系统 | 窗口 (`/SUBSYSTEM:WINDOWS`)，入口 `wWinMain` |
| C++ 标准 | ISO C++17 (`/std:c++17`) |
| 链接库 | `shell32.lib`、`winhttp.lib`、`gdiplus.lib`、`user32.lib`、`gdi32.lib`（前三者已用 `#pragma comment` 显式链接） |

> **源文件编码**：所有 `.cpp/.h` 需保存为 **UTF-8 with BOM**。在中文（GBK/936）代码页的机器上，无 BOM 会导致 MSVC 误读中文注释而编译失败。

## 配置

配置文件位于 `%APPDATA%\CodexQuotaTray\config.json`，首次运行自动生成。完整示例：

```json
{
  "quotaSource": "OfficialApiUsage",
  "refreshIntervalSeconds": 60,
  "lowQuotaThreshold": 10,

  "officialApi": {
    "url": "https://example.com/codex/quota",
    "token": "YOUR_TOKEN_HERE",
    "timeoutSeconds": 10,
    "fiveHourRemainingJsonPath": "fiveHour.remainingPercent",
    "fiveHourResetTimeJsonPath": "fiveHour.resetTime",
    "sevenDayRemainingJsonPath": "sevenDay.remainingPercent",
    "sevenDayResetTimeJsonPath": "sevenDay.resetTime"
  },

  "usageApi": {
    "apiBase": "https://api.openai.com",
    "adminKey": "YOUR_ADMIN_KEY_HERE",
    "organizationId": "",
    "projectId": "",
    "timeoutSeconds": 15,
    "lookbackDays": 1,
    "bucketWidth": "1d",
    "groupBy": "",
    "limit": 7,
    "fetchCompletions": true,
    "fetchCosts": true
  }
}
```

| 字段 | 说明 |
| --- | --- |
| `quotaSource` | `Mock` / `OfficialApi` / `OfficialApiUsage`，未知值回退 `Mock` |
| `refreshIntervalSeconds` | 刷新间隔，范围 5–3600 |
| `lowQuotaThreshold` | 低配额告警阈值（%），范围 0–100，作用于 5h（仅配额模式） |
| `officialApi.*` | 方式 A 参数（占位扩展点，`timeoutSeconds` 范围 1–120） |
| `*RemainingJsonPath` / `*ResetTimeJsonPath` | 5h/7d 各自的字段点分路径，如 `data.fiveHour.remainingPercent` |
| `usageApi.apiBase` | API 根地址，默认 `https://api.openai.com` |
| `usageApi.adminKey` | **Admin API Key**（Bearer）。用量模式必填；空值时不请求、显示 Unknown |
| `usageApi.organizationId` / `projectId` | 可选，分别作为 `OpenAI-Organization` / `OpenAI-Project` 请求头 |
| `usageApi.timeoutSeconds` | 请求超时，范围 1–120 |
| `usageApi.lookbackDays` | 统计回溯天数，范围 1–180（决定 `start_time`） |
| `usageApi.bucketWidth` | `1m` / `1h` / `1d`（其它值回退 `1d`；costs 端点始终 `1d`） |
| `usageApi.groupBy` | 可选 `group_by`，逗号分隔，如 `model,project_id`（不影响汇总合计） |
| `usageApi.limit` | 返回桶数上限，范围 1–180 |
| `usageApi.fetchCompletions` / `fetchCosts` | 是否分别查询 token 用量 / 花费端点 |

> 修改后通过右键菜单 **Refresh Now** 或重启生效（Refresh 会重新读配置并重建数据源）。右键 **Settings** 可查看当前数据源/配置并直接打开该文件编辑。

### 🔒 安全注意事项

- **`usageApi.adminKey` 是高权限凭据**（Admin Key 可读取组织用量/花费）。配置文件以**明文**保存在 `%APPDATA%\CodexQuotaTray\config.json`，请当作机密对待：
  - **切勿**提交到 Git 或分享该文件；本仓库不包含任何真实 Key。
  - 优先使用**权限最小**、可随时吊销的 Key；不再使用时到 OpenAI 后台**撤销**。
  - 该文件位于当前用户的 `%APPDATA%`，请确保机器账户本身安全（磁盘加密 / 不共享账户）。
- 程序**只**向配置的 `apiBase`（默认官方 `api.openai.com`）发起 HTTPS 请求，Key 仅通过标准 `Authorization: Bearer` 头发送；**不**抓包、**不**读取 ChatGPT 私有 token、**不**访问未公开后端。

## 实现要点

- **图标**：`main.cpp` 的 `CreateRingIcon()` 用 GDI+ 抗锯齿绘制圆环 + 中心数字，输出 `HICON`；仅当 5h 百分比/有效性/告警态变化时才重绘。
- **悬浮窗**：`HoverPopupWindow` 为独立顶层工具窗，双缓冲自绘；`ShowAtMousePosition()` 按鼠标位置定位（底边中点对齐、越界修正）；主程序每秒推送数据触发重绘以更新倒计时；离开图标+悬浮窗后自动隐藏。
- **异步拉取**：数据拉取在工作线程执行，完成后 `PostMessage(WM_FETCH_DONE)` 回投主线程更新 UI；`fetchInProgress_` 保证不重叠；工作线程持有 `provider_` 的 `shared_ptr` 拷贝，刷新时重建数据源也安全。

## 后续接入真实数据

官方 API 路径已封装。切换默认数据源只需改配置的 `quotaSource`，无需改代码。若真实 API 的响应结构与默认字段名不同，优先通过配置的各 `*JsonPath` 适配；仅当鉴权方式或分页等逻辑不同才需修改 `CodexApiQuotaProvider`。

