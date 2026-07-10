# Codex Quota Tray

English | [中文](Doc/README_CN.md)

A Windows system-tray utility that displays Codex **remaining quota** and a **countdown to the next reset**. It supports both the **5-hour (5h)** and **7-day (7d)** quota windows.

Built with **Win32 / GDI+ / Shell / WinHTTP**, with no dependency on Qt, Electron, or .NET. The only third-party dependency is [nlohmann/json](https://github.com/nlohmann/json), a single-header library included in `source/third_party/`, used to parse configuration files and JSON returned by data sources.

## Features

### Tray Icon (Circular Progress Indicator)

- Drawn dynamically with **GDI+** at runtime rather than using a static image. The ring represents the **remaining 5h capacity** as a percentage, and the center displays the number (for example, `38`).
- Progress color: green under normal conditions, red when below the warning threshold (10% by default), and a gray `?` when no data is available or a request fails.
- The icon is automatically redrawn when the 5h percentage changes.

### Hover Popup

Hovering over the tray icon opens a custom popup window rather than the system tooltip. It displays:

```text
Codex Quota
Codex 5h Capacity: 38%
Codex 7d Capacity: 72%
5h Reset Time: 02:13:45
```

- The countdown updates **every second**.
- If either data group cannot be retrieved, its value is displayed as **Unknown**.
- The popup does **not** take focus (`WS_EX_NOACTIVATE`), does **not** appear in the taskbar (`WS_EX_TOOLWINDOW`), stays on top, and has rounded corners.
- **Positioning** (`HoverPopupWindow::ShowAtMousePosition()`): it uses `GetCursorPos()` to get the pointer position and aligns the window's bottom-center point with the pointer (`windowX = mouseX - width/2`, `windowY = mouseY - height`). Out-of-bounds positions are corrected: left/right overflow snaps to the respective screen edge, while top overflow places the window below the pointer.
- **Automatic hiding**: the popup hides only after the pointer leaves both the tray icon and the popup. Leaving the icon starts a delayed check through `NIN_POPUPCLOSE`; leaving the popup is detected by its own `WM_MOUSELEAVE` handler.

### Other Behavior

- Right-click menu: **Refresh Now** / **Settings** / **Exit**
- Scheduled refresh (60 seconds by default, configurable), plus manual refresh through *Refresh Now* or a double-click on the icon
- Data retrieval runs on a **worker thread**, so slow or timed-out APIs do not block the UI. Failures do **not** crash the app; the icon turns gray and the popup shows `Unknown`.
- The tray icon is recreated after Explorer restarts. The application enforces a single instance and releases all resources on exit.

## Data Sources (Configurable)

Data retrieval is abstracted behind the `ICodexQuotaProvider` interface. The application depends only on this interface and does **not** need to know where data originates:

```cpp
struct CodexQuotaWindowInfo {
    bool valid = false;                 // Whether this window is valid; failures show Unknown.
    int  remainingPercent = 0;
    std::chrono::system_clock::time_point resetTime;
};

struct CodexQuotaInfo {
    CodexQuotaWindowInfo fiveHour;      // 5h window; used by the tray icon.
    CodexQuotaWindowInfo sevenDay;      // 7d window.
};

class ICodexQuotaProvider {
public:
    virtual bool Fetch(CodexQuotaInfo& outInfo, std::string& outError) = 0;
    virtual ~ICodexQuotaProvider() = default;
};

enum class ECodexQuotaSource { Mock, OfficialApi, OfficialApiUsage };
```

| Provider | Description |
| --- | --- |
| `MockCodexQuotaProvider` | Mock data for testing the UI, refresh flow, and countdown logic. This is the default. |
| `CodexApiQuotaProvider` | A generic quota-API placeholder (`OfficialApi`). It issues a WinHTTP GET request and uses configured JSON paths to parse 5h/7d values. OpenAI does **not** currently provide a public Codex quota endpoint; this is only a configurable extension point. |
| `CodexUsageApiProvider` | The **OpenAI Admin Usage API** (`OfficialApiUsage`). It shows account **API usage and cost**, not ChatGPT/Codex subscription quota. |

The `CreateQuotaProvider(const AppConfig&)` factory creates the appropriate implementation based on the `quotaSource` setting. If configuration loading fails, the application automatically falls back to Mock. A failed data source never crashes the app: the tray icon becomes a gray `?`, and affected popup fields display **Unknown**.

## What Official Public APIs Can and Cannot Provide

The following facts were verified against OpenAI's official documentation before implementation:

- **Not available**: remaining Codex **5h / 7d quota** and reset times. These are **ChatGPT plan usage** values; there is no public, documented REST API for them. They are shown only in the Codex application's Usage panel and the Codex CLI `/status` command, with data from the ChatGPT backend that requires a ChatGPT session token. This project does **not** intercept traffic, read private ChatGPT web tokens, or call undocumented backends. It therefore does **not** provide real 5h/7d remaining quota and never disguises unrelated values as quota.
  - The `OfficialApi` source and `CodexApiClient::FetchQuotaInfo()` remain deliberately honest extension points. If OpenAI publishes an official endpoint in the future, set its URL and field paths in the configuration to enable it. The supporting code is already encapsulated, but it does not fabricate data today.
- **Available** through official, documented APIs with an **Admin Key**: account-level **API usage and cost**. The `OfficialApiUsage` data source uses these endpoints:
  - `GET /v1/organization/usage/completions`: API token usage (input, output, cached tokens, and request counts), bucketed by time.
  - `GET /v1/organization/costs`: API spending (`amount.value` and `amount.currency`), bucketed by day.

  This is **developer API usage/cost**, a completely separate system from ChatGPT/Codex **subscription quota**. In this mode, the UI explicitly labels the value as `API cost - not Codex quota`.

### Option A: Official Codex API (`CodexApiQuotaProvider`)

- The URL, token, timeout, and JSON paths for the 5h/7d fields all come from configuration; none are hard-coded.
- The token is sent using the `Authorization: Bearer <token>` header.
- Handles request failures, timeouts, non-2xx HTTP responses (including 401/403 token failures), and JSON parsing errors.
- There is currently no public, verifiable quota API. The complete request/parsing flow is already encapsulated; when an official endpoint is available, provide the real URL, token, and JSON paths in configuration. If the response shape differs, update the relevant `*JsonPath` values (dot paths such as `data.fiveHour.remainingPercent` are supported), usually without changing code.

### Option B: OpenAI Admin Usage API (`CodexUsageApiProvider`)

Displays account **API usage/cost**, **not** ChatGPT/Codex subscription quota.

- Uses two official, documented endpoints through `CodexApiClient::FetchUsageSummary`:
  - `GET {apiBase}/v1/organization/usage/completions`: aggregates `input_tokens`, `output_tokens`, `input_cached_tokens`, and `num_model_requests` across time buckets.
  - `GET {apiBase}/v1/organization/costs`: aggregates `results[].amount.value` across buckets and records `amount.currency`.
- Requires an **Admin API Key** sent as `Authorization: Bearer <adminKey>`. All of `apiBase`, `adminKey`, `organizationId`, `projectId`, `timeoutSeconds`, `lookbackDays`, `bucketWidth`, `groupBy`, `limit`, `fetchCompletions`, and `fetchCosts` come from configuration and are not hard-coded.
- The date range is controlled by `lookbackDays`: `start_time = today's UTC midnight - (lookbackDays - 1) days`; `end_time` is omitted, so it defaults to the current time. This covers the most recent `lookbackDays` calendar days.
- `bucketWidth`: completions supports `1m`, `1h`, and `1d`; the **costs endpoint supports only `1d`**, which the code enforces for cost requests.
- Authentication failures (HTTP 401) are reported explicitly as `admin key invalid/expired`. For partial success, if completions succeeds but costs is forbidden (403) or unavailable (404), the app still shows the retrieved token usage, displays `Unknown` for `Cost`, and records the reason in the internal `note`. The whole request fails only when every request fails or a 401 occurs.
- Tray icon: usage mode renders a **solid blue ring with `$` at its center**, intentionally distinct from the quota-mode progress arc to prevent it from being interpreted as a remaining percentage. The popup displays:

  ```text
  OpenAI API Usage
  API cost - not Codex quota
  Cost: 0.06 usd
  Tokens: 141201 in / 9756 out
  Requests: 470
  Range: last 1d
  ```

- **Pagination is not implemented**: results are constrained by the configured `limit` and do not follow `next_page`. Increase `lookbackDays` and `limit` for longer periods. Cross-page aggregation remains a TODO extension point.

## Project Structure

```text
Codex_quota_tray/
|- Codex_quota_tray.sln
|- README.md
`- Codex-quota-tray/
   |- Codex-quota-tray.vcxproj
   `- source/
      |- main.cpp                     Entry point, message loop, TrayApp orchestration, and GDI+ ring icon
      |- TrayIcon.h / .cpp            Shell_NotifyIcon wrapper
      |- HoverPopupWindow.h / .cpp    Custom hover popup (5h/7d + countdown, positioned at pointer)
      |- CodexQuotaProvider.h / .cpp  Interface, Mock, API (WinHTTP), and factory
      |- CodexJsonUtil.h              Shared UTF-8, JSON dot-path, ISO8601, and countdown helpers
      |- AppConfig.h / .cpp           JSON configuration read/write
      `- third_party/nlohmann/json.hpp Bundled single-header JSON library
```

## Build

**Requirements**: Visual Studio 2022 (v143 toolset) and the Windows 10/11 SDK.

- Open `Codex_quota_tray.sln`, select `x64` and `Debug` or `Release`, then press F7 to build.
- Output: `Codex-quota-tray/x64/<configuration>/Codex-quota-tray.exe`

Command-line build:

```bash
MSBuild Codex-quota-tray/Codex-quota-tray.vcxproj -p:Configuration=Release -p:Platform=x64
```

### Key Project Settings

| Item | Value |
| --- | --- |
| Character set | Use Unicode Character Set |
| Subsystem | Windows (`/SUBSYSTEM:WINDOWS`), entry point `wWinMain` |
| C++ standard | ISO C++17 (`/std:c++17`) |
| Linked libraries | `shell32.lib`, `winhttp.lib`, `gdiplus.lib`, `user32.lib`, `gdi32.lib` (the first three are explicitly linked with `#pragma comment`) |

> **Source encoding**: All `.cpp` and `.h` files must be saved as **UTF-8 with BOM**. On machines using the Chinese (GBK/936) code page, a missing BOM may cause MSVC to misread Chinese comments and fail to compile.

## Configuration

The configuration file is `%APPDATA%\CodexQuotaTray\config.json` and is generated automatically on first run. Full example:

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

| Field | Description |
| --- | --- |
| `quotaSource` | `Mock`, `OfficialApi`, or `OfficialApiUsage`. Unknown values fall back to `Mock`. |
| `refreshIntervalSeconds` | Refresh interval, from 5 to 3600 seconds. |
| `lowQuotaThreshold` | Low-quota warning threshold (%), from 0 to 100. Applies to the 5h window in quota mode only. |
| `officialApi.*` | Parameters for Option A, the placeholder extension point. `timeoutSeconds` ranges from 1 to 120. |
| `*RemainingJsonPath` / `*ResetTimeJsonPath` | Dot paths for the 5h/7d fields, for example `data.fiveHour.remainingPercent`. |
| `usageApi.apiBase` | API base URL; defaults to `https://api.openai.com`. |
| `usageApi.adminKey` | **Admin API Key** (Bearer token). Required in usage mode; an empty value prevents requests and displays `Unknown`. |
| `usageApi.organizationId` / `projectId` | Optional values sent as the `OpenAI-Organization` and `OpenAI-Project` request headers. |
| `usageApi.timeoutSeconds` | Request timeout, from 1 to 120 seconds. |
| `usageApi.lookbackDays` | Lookback period, from 1 to 180 days. Determines `start_time`. |
| `usageApi.bucketWidth` | `1m`, `1h`, or `1d`. Other values fall back to `1d`; cost requests always use `1d`. |
| `usageApi.groupBy` | Optional comma-separated `group_by` value, such as `model,project_id`. It does not affect aggregate totals. |
| `usageApi.limit` | Maximum number of returned buckets, from 1 to 180. |
| `usageApi.fetchCompletions` / `fetchCosts` | Whether to query the token-usage and cost endpoints respectively. |

> After making changes, choose **Refresh Now** from the right-click menu or restart the app. Refresh reloads the configuration and rebuilds the data source. **Settings** shows the current source/configuration and opens the file for direct editing.

### Security Notes

- **`usageApi.adminKey` is a high-privilege credential** that can read organization usage and spending. The configuration is stored in plain text at `%APPDATA%\CodexQuotaTray\config.json`; treat it as confidential:
  - **Never** commit or share this file. The repository contains no real keys.
  - Prefer a least-privilege key that can be revoked at any time, and revoke it in the OpenAI dashboard when it is no longer needed.
  - The file is stored in the current user's `%APPDATA%`; protect the machine account itself, for example with disk encryption and without sharing the account.
- The application sends HTTPS requests only to the configured `apiBase` (official `api.openai.com` by default). Keys are sent only in the standard `Authorization: Bearer` header. It does **not** intercept traffic, read private ChatGPT tokens, or access undocumented backends.

## Implementation Notes

- **Icon**: `CreateRingIcon()` in `main.cpp` uses antialiased GDI+ drawing to create the ring and center number, then returns an `HICON`. It redraws only when the 5h percentage, validity, or warning state changes.
- **Popup**: `HoverPopupWindow` is an independent top-level tool window with double-buffered custom painting. `ShowAtMousePosition()` positions it at the mouse pointer with overflow correction. The main application pushes data every second to repaint the countdown; it automatically hides only after the pointer has left both the icon and popup.
- **Asynchronous retrieval**: a worker thread fetches data and posts `WM_FETCH_DONE` to the UI thread when finished. `fetchInProgress_` prevents overlap. The worker thread retains a copied `shared_ptr` to `provider_`, so rebuilding the data source during refresh is safe.

## Connecting a Real Data Source Later

The official API path is already encapsulated. Change `quotaSource` in configuration to switch the default data source; no code change is required. If a real API returns a different schema, first adapt through the configured `*JsonPath` values. Modify `CodexApiQuotaProvider` only when its authentication method, pagination behavior, or other transport logic differs.
