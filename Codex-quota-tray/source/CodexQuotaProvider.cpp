// CodexQuotaProvider.cpp
#include "CodexQuotaProvider.h"

#include <windows.h>
#include <winhttp.h>
#include <chrono>
#include <string>

#include "CodexJsonUtil.h"   // Utf8ToWide / ParseQuotaFromJsonText 等
#include "CodexApiClient.h"  // CodexApiClient / CodexApiClientConfig（用量模式）

#pragma comment(lib, "winhttp.lib")

using namespace std::chrono;

// ===========================================================================
// MockCodexQuotaProvider
// ===========================================================================
bool MockCodexQuotaProvider::Fetch(CodexQuotaInfo& outInfo, std::string& outError) {
    const auto now = system_clock::now();

    // 5h 窗口：从 100% 起每次 -7% 循环，跌破阈值以观察“低配额告警”状态；
    // 重置时间 = 下一个整点，使倒计时自然递减。
    const int steps = 14;
    int idx = fetchCount_ % steps;
    ++fetchCount_;
    int p5 = 100 - idx * 7;
    if (p5 < 0) p5 = 0;
    outInfo.fiveHour.valid = true;
    outInfo.fiveHour.remainingPercent = p5;
    outInfo.fiveHour.resetTime = time_point_cast<hours>(now) + hours(1);

    // 7d 窗口：缓慢下降的较大值；重置时间 = 若干天后。
    int p7 = 100 - (fetchCount_ % 30);
    if (p7 < 0) p7 = 0;
    outInfo.sevenDay.valid = true;
    outInfo.sevenDay.remainingPercent = p7;
    outInfo.sevenDay.resetTime = time_point_cast<hours>(now) + hours(72);

    outError.clear();
    return true;
}

// ===========================================================================
// CodexApiQuotaProvider —— 官方 API（WinHTTP）
// ===========================================================================
namespace {
    // WinHTTP 句柄的轻量 RAII 包装。
    struct HInternet {
        HINTERNET h = nullptr;
        HInternet() = default;
        explicit HInternet(HINTERNET x) : h(x) {}
        ~HInternet() { if (h) WinHttpCloseHandle(h); }
        HInternet(const HInternet&) = delete;
        HInternet& operator=(const HInternet&) = delete;
        operator HINTERNET() const { return h; }
        explicit operator bool() const { return h != nullptr; }
    };

    // 发起一次 HTTPS/HTTP GET；成功把响应体写入 body 并返回 true。
    // 失败填充 err 返回 false（区分：URL 非法 / 连接 / 超时 / HTTP 非 2xx 等）。
    bool HttpGet(const std::wstring& url, const std::wstring& bearerToken,
                 int timeoutSeconds, std::string& body, std::string& err) {
        if (url.empty()) { err = "API url is empty (set officialApi.url in config)"; return false; }

        // 1) 拆解 URL。
        URL_COMPONENTS uc = {};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256] = {};
        wchar_t path[2048] = {};
        uc.lpszHostName = host;      uc.dwHostNameLength = ARRAYSIZE(host);
        uc.lpszUrlPath  = path;      uc.dwUrlPathLength  = ARRAYSIZE(path);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
            err = "invalid API url";
            return false;
        }
        const bool https = (uc.nScheme == INTERNET_SCHEME_HTTPS);

        // 2) 会话 / 连接 / 请求。
        HInternet session(WinHttpOpen(L"CodexQuotaTray/1.0",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session) { err = "WinHttpOpen failed"; return false; }

        // 超时（毫秒）。
        int ms = timeoutSeconds * 1000;
        WinHttpSetTimeouts(session, ms, ms, ms, ms);

        HInternet connect(WinHttpConnect(session, host, uc.nPort, 0));
        if (!connect) { err = "WinHttpConnect failed"; return false; }

        std::wstring fullPath = path[0] ? path : L"/";
        HInternet request(WinHttpOpenRequest(connect, L"GET", fullPath.c_str(),
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            https ? WINHTTP_FLAG_SECURE : 0));
        if (!request) { err = "WinHttpOpenRequest failed"; return false; }

        // 3) 请求头：Accept + 可选 Bearer Token。
        std::wstring headers = L"Accept: application/json\r\n";
        if (!bearerToken.empty()) {
            headers += L"Authorization: Bearer " + bearerToken + L"\r\n";
        }
        WinHttpAddRequestHeaders(request, headers.c_str(), (DWORD)-1,
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

        // 4) 发送并接收。
        if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            DWORD gle = GetLastError();
            err = (gle == ERROR_WINHTTP_TIMEOUT) ? "request timeout"
                                                 : "WinHttpSendRequest failed";
            return false;
        }
        if (!WinHttpReceiveResponse(request, nullptr)) {
            DWORD gle = GetLastError();
            err = (gle == ERROR_WINHTTP_TIMEOUT) ? "response timeout"
                                                 : "WinHttpReceiveResponse failed";
            return false;
        }

        // 5) HTTP 状态码。
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status == 401 || status == 403) {
            err = "auth failed (HTTP " + std::to_string(status) + "), token invalid/expired";
            return false;
        }
        if (status < 200 || status >= 300) {
            err = "HTTP error " + std::to_string(status);
            return false;
        }

        // 6) 读取响应体。
        body.clear();
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(request, &avail)) {
                err = "WinHttpQueryDataAvailable failed";
                return false;
            }
            if (avail == 0) break;
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, &chunk[0], avail, &read)) {
                err = "WinHttpReadData failed";
                return false;
            }
            chunk.resize(read);
            body += chunk;
        }
        return true;
    }
}

bool CodexApiQuotaProvider::Fetch(CodexQuotaInfo& outInfo, std::string& outError) {
    std::string body;
    if (!HttpGet(cfg_.url, cfg_.token, cfg_.timeoutSeconds, body, outError)) {
        return false;  // outError 已填
    }
    // 解析响应 JSON 的 5h / 7d 两组（字段路径来自配置）。
    return codexutil::ParseQuotaWindowsFromJsonText(
        body,
        cfg_.fiveHourRemainingJsonPath, cfg_.fiveHourResetTimeJsonPath,
        cfg_.sevenDayRemainingJsonPath, cfg_.sevenDayResetTimeJsonPath,
        outInfo, outError);
}

// ===========================================================================
// CodexUsageApiProvider —— OpenAI 官方 Admin Usage API（API 用量/花费）
// ===========================================================================
bool CodexUsageApiProvider::Fetch(CodexQuotaInfo& outInfo, std::string& outError) {
    // 用量模式：订阅额度（5h/7d）无官方公开 API，保持两组无效（UI 显示 N/A）。
    outInfo = CodexQuotaInfo{};
    outInfo.isUsageMode = true;

    if (cfg_.adminKey.empty()) {
        outError = "admin key is empty (set usageApi.adminKey in config; never hardcode)";
        return false;
    }

    // 由 UsageApiConfig 组装 CodexApiClientConfig（Token 等敏感项来自配置，不硬编码）。
    CodexApiClientConfig cc;
    cc.apiBase          = cfg_.apiBase.empty() ? L"https://api.openai.com" : cfg_.apiBase;
    cc.apiKey           = cfg_.adminKey;
    cc.organizationId   = cfg_.organizationId;
    cc.projectId        = cfg_.projectId;
    cc.timeoutSeconds   = cfg_.timeoutSeconds;
    cc.lookbackDays     = cfg_.lookbackDays;
    cc.bucketWidth      = cfg_.bucketWidth;
    cc.groupBy          = cfg_.groupBy;
    cc.limit            = cfg_.limit;
    cc.fetchCompletions = cfg_.fetchCompletions;
    cc.fetchCosts       = cfg_.fetchCosts;

    CodexApiClient client(cc);
    if (!client.FetchUsageSummary(outInfo.usage, outError)) {
        return false;  // outError 已填；outInfo.isUsageMode 仍为 true，UI 显示 Unknown/错误
    }
    outError.clear();
    return true;
}

// ===========================================================================
// 工厂
// ===========================================================================
std::unique_ptr<ICodexQuotaProvider> CreateQuotaProvider(const AppConfig& config) {
    switch (config.quotaSource) {
    case ECodexQuotaSource::OfficialApi:
        return std::make_unique<CodexApiQuotaProvider>(config.officialApi);
    case ECodexQuotaSource::OfficialApiUsage:
        return std::make_unique<CodexUsageApiProvider>(config.usageApi);
    case ECodexQuotaSource::Mock:
    default:
        return std::make_unique<MockCodexQuotaProvider>();
    }
}

