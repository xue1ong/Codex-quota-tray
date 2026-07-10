// CodexApiClient.cpp
#include "CodexApiClient.h"

#include <windows.h>
#include <winhttp.h>
#include <string>
#include <chrono>
#include <ctime>

#include "CodexJsonUtil.h"  // Utf8ToWide / WideToUtf8 / ParseQuotaWindowsFromJsonText

#pragma comment(lib, "winhttp.lib")

using nlohmann::json;

namespace {
    // WinHTTP 句柄的轻量 RAII 包装。
    struct HInternet {
        HINTERNET h = nullptr;
        explicit HInternet(HINTERNET x = nullptr) : h(x) {}
        ~HInternet() { if (h) WinHttpCloseHandle(h); }
        HInternet(const HInternet&) = delete;
        HInternet& operator=(const HInternet&) = delete;
        operator HINTERNET() const { return h; }
        explicit operator bool() const { return h != nullptr; }
    };

    // 对查询参数值做百分号编码（仅保留 RFC3986 unreserved 字符）。
    std::string UrlEncode(const std::string& s) {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        out.reserve(s.size() * 3);
        for (unsigned char c : s) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
                out.push_back((char)c);
            } else {
                out.push_back('%');
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 0xF]);
            }
        }
        return out;
    }

    // 从 JSON 对象安全取整数（容忍整型/浮点，缺失或非数字返回 0）。
    long long GetLL(const json& j, const char* key) {
        if (j.contains(key)) {
            const json& v = j[key];
            if (v.is_number_integer()) return v.get<long long>();
            if (v.is_number_float())   return (long long)v.get<double>();
        }
        return 0;
    }

    // 解析 usage/completions 响应：累加 data[].results[] 的 token 与请求数。
    // 结构合法（含 data 数组）即返回 true（即便合计为 0）。
    bool ParseCompletionsUsage(const std::string& body, CodexUsageSummary& out) {
        try {
            json j = json::parse(body);
            if (!j.contains("data") || !j["data"].is_array()) return false;
            for (const auto& bucket : j["data"]) {
                if (!bucket.contains("results") || !bucket["results"].is_array()) continue;
                for (const auto& r : bucket["results"]) {
                    out.inputTokens       += GetLL(r, "input_tokens");
                    out.outputTokens      += GetLL(r, "output_tokens");
                    out.cachedInputTokens += GetLL(r, "input_cached_tokens");
                    out.numRequests       += GetLL(r, "num_model_requests");
                }
            }
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    // 解析 costs 响应：累加 data[].results[].amount.value，记录 currency。
    bool ParseCosts(const std::string& body, CodexUsageSummary& out) {
        try {
            json j = json::parse(body);
            if (!j.contains("data") || !j["data"].is_array()) return false;
            double sum = 0.0;
            std::string currency;
            for (const auto& bucket : j["data"]) {
                if (!bucket.contains("results") || !bucket["results"].is_array()) continue;
                for (const auto& r : bucket["results"]) {
                    if (r.contains("amount") && r["amount"].is_object()) {
                        const json& a = r["amount"];
                        if (a.contains("value") && a["value"].is_number())
                            sum += a["value"].get<double>();
                        if (currency.empty() && a.contains("currency") && a["currency"].is_string())
                            currency = a["currency"].get<std::string>();
                    }
                }
            }
            out.hasCost = true;
            out.costValue += sum;
            if (out.costCurrency.empty()) out.costCurrency = currency;
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }
}

bool CodexApiClient::HttpGet(const std::wstring& url, std::string& body,
                             long& statusCode, std::string& err) {
    body.clear();
    statusCode = 0;

    if (url.empty()) { err = "request url is empty"; return false; }

    // 1) 拆解 URL。
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[4096] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath  = path; uc.dwUrlPathLength  = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = "invalid url"; return false; }
    const bool https = (uc.nScheme == INTERNET_SCHEME_HTTPS);

    // 2) 会话/连接/请求。
    HInternet session(WinHttpOpen(L"CodexQuotaTray-ApiClient/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) { err = "WinHttpOpen failed"; return false; }

    const int ms = cfg_.timeoutSeconds * 1000;
    WinHttpSetTimeouts(session, ms, ms, ms, ms);

    HInternet connect(WinHttpConnect(session, host, uc.nPort, 0));
    if (!connect) { err = "WinHttpConnect failed"; return false; }

    std::wstring fullPath = path[0] ? path : L"/";
    HInternet request(WinHttpOpenRequest(connect, L"GET", fullPath.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        https ? WINHTTP_FLAG_SECURE : 0));
    if (!request) { err = "WinHttpOpenRequest failed"; return false; }

    // 3) 请求头：Accept + Bearer + 可选 org/project。Token 来自配置，不硬编码。
    std::wstring headers = L"Accept: application/json\r\n";
    if (!cfg_.apiKey.empty())
        headers += L"Authorization: Bearer " + cfg_.apiKey + L"\r\n";
    if (!cfg_.organizationId.empty())
        headers += L"OpenAI-Organization: " + cfg_.organizationId + L"\r\n";
    if (!cfg_.projectId.empty())
        headers += L"OpenAI-Project: " + cfg_.projectId + L"\r\n";
    WinHttpAddRequestHeaders(request, headers.c_str(), (DWORD)-1,
        WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    // 4) 发送/接收（区分超时）。
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        err = (GetLastError() == ERROR_WINHTTP_TIMEOUT) ? "request timeout"
                                                        : "WinHttpSendRequest failed";
        return false;
    }
    if (!WinHttpReceiveResponse(request, nullptr)) {
        err = (GetLastError() == ERROR_WINHTTP_TIMEOUT) ? "response timeout"
                                                        : "WinHttpReceiveResponse failed";
        return false;
    }

    // 5) 状态码。
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    statusCode = static_cast<long>(status);

    // 6) 读取响应体（无论状态码，便于上层记录错误详情）。
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request, &avail)) { err = "QueryDataAvailable failed"; return false; }
        if (avail == 0) break;
        std::string chunk(avail, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request, &chunk[0], avail, &read)) { err = "ReadData failed"; return false; }
        chunk.resize(read);
        body += chunk;
    }
    return true;
}

bool CodexApiClient::FetchAccountInfo(CodexAccountInfo& outInfo, std::string& outError) {
    outInfo = CodexAccountInfo{};

    if (cfg_.apiKey.empty()) {
        outError = "API key is empty (set it in config; never hardcode)";
        return false;
    }

    // 官方推荐的 Key 校验方式：GET /v1/models（免费、不消耗 token）。
    const std::wstring url = cfg_.apiBase + L"/v1/models";
    std::string body;
    long status = 0;
    if (!HttpGet(url, body, status, outError)) {
        return false;  // 传输层错误（超时/连接失败等），outError 已填
    }

    if (status == 401) { outError = "invalid or expired API key (HTTP 401)"; return false; }
    if (status == 403) { outError = "API key valid but lacks permission (HTTP 403)"; return false; }
    if (status < 200 || status >= 300) {
        outError = "HTTP error " + std::to_string(status);
        return false;
    }

    // Key 有效。可合法提供的信息：organization / project（由配置提供并回显）。
    // email / accountId：标准 API Key 无对应公开端点，保持为空。
    // 若需要更丰富的组织信息（成员/项目列表等），需 Admin Key + Administration API，
    // 例如 GET /v1/organization/projects（此处不实现，作为可选扩展 TODO）。
    outInfo.organizationId = codexutil::WideToUtf8(cfg_.organizationId);
    outInfo.projectId      = codexutil::WideToUtf8(cfg_.projectId);
    outInfo.email.clear();
    outInfo.accountId.clear();
    return true;
}

bool CodexApiClient::FetchQuotaInfo(CodexQuotaInfo& outInfo, std::string& outError) {
    // ---------------------------------------------------------------------
    // TODO(官方接口缺失)：
    // 截至目前，OpenAI 没有公开、文档化的 REST API 返回 Codex 的
    //   5h remaining / 7d remaining / 5h reset / 7d reset。
    // 这些数值属于 ChatGPT 计划用量，仅在 Codex CLI `/status` 与 IDE 状态栏展示，
    // 其数据源是 ChatGPT 后端（需 ChatGPT 会话 token）。通过该后端读取属于
    // “读取私密 token / 逆向”，本项目明确不采用，故此处不发起任何请求。
    //
    // 若将来 OpenAI 发布官方端点：
    //   1) 把端点 URL 与字段路径填入 CodexApiClientConfig（quotaUrl / *JsonPath）；
    //   2) 在此调用 HttpGet(cfg_.quotaUrl, ...) 拿到 body；
    //   3) 调用 ParseQuotaResponse(body, outInfo, outError) 解析。
    // ---------------------------------------------------------------------
    outInfo.fiveHour = CodexQuotaWindowInfo{};   // valid=false（未知）
    outInfo.sevenDay = CodexQuotaWindowInfo{};
    outInfo.fiveHour.remainingPercent = -1;      // 以 -1 明确表示“未知”
    outInfo.sevenDay.remainingPercent = -1;

    outError = "No official public API for Codex 5h/7d capacity. "
               "These are ChatGPT-plan limits shown by Codex CLI /status and are not "
               "available via the public OpenAI API. See CodexApiClient::FetchQuotaInfo TODO.";
    return false;
}

bool CodexApiClient::ParseQuotaResponse(const std::string& body,
                                        CodexQuotaInfo& outInfo, std::string& outError) {
    // 官方端点确定后启用：按配置的字段路径解析 5h/7d 两组。
    return codexutil::ParseQuotaWindowsFromJsonText(
        body,
        cfg_.fiveHourRemainingJsonPath, cfg_.fiveHourResetTimeJsonPath,
        cfg_.sevenDayRemainingJsonPath, cfg_.sevenDayResetTimeJsonPath,
        outInfo, outError);
}

bool CodexApiClient::FetchUsageSummary(CodexUsageSummary& outInfo, std::string& outError) {
    outInfo = CodexUsageSummary{};

    if (cfg_.apiKey.empty()) {
        outError = "admin key is empty (set usageApi.adminKey in config; never hardcode)";
        return false;
    }
    if (!cfg_.fetchCompletions && !cfg_.fetchCosts) {
        outError = "both fetchCompletions and fetchCosts are disabled in config";
        return false;
    }

    // 计算 start_time（Unix 秒）：以 UTC 当天零点为基准回溯 lookbackDays-1 天，
    // 使其覆盖最近 lookbackDays 个自然日（含今天）。end_time 省略（默认到现在）。
    const long long nowSec = (long long)std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now());
    const long long dayMid = nowSec - (nowSec % 86400);
    long long startTime = dayMid - (long long)(cfg_.lookbackDays - 1) * 86400;
    if (startTime < 0) startTime = 0;

    outInfo.rangeLabel = "last " + std::to_string(cfg_.lookbackDays) + "d";

    bool anyOk = false;
    std::string note;

    // 统一处理一次 GET 的状态码；返回值：0=成功(2xx)，1=可继续的错误，2=致命(401,已填 outError)。
    auto classify = [&](const std::string& tag, bool ok, const std::string& err,
                        long status, const std::string& body,
                        bool (*parse)(const std::string&, CodexUsageSummary&)) -> int {
        if (!ok) { note += tag + ": " + err + "; "; return 1; }
        if (status == 401) {
            outError = "invalid or expired admin key (HTTP 401)";
            return 2;
        }
        if (status == 403) { note += tag + ": no permission (HTTP 403); "; return 1; }
        if (status < 200 || status >= 300) {
            note += tag + ": HTTP " + std::to_string(status) + "; ";
            return 1;
        }
        if (!parse(body, outInfo)) { note += tag + ": parse failed; "; return 1; }
        anyOk = true;
        return 0;
    };

    // ---- usage/completions（token 用量）----
    if (cfg_.fetchCompletions) {
        std::string q = "/v1/organization/usage/completions?start_time="
                      + std::to_string(startTime)
                      + "&bucket_width=" + UrlEncode(cfg_.bucketWidth)
                      + "&limit=" + std::to_string(cfg_.limit);
        if (!cfg_.groupBy.empty()) q += "&group_by=" + UrlEncode(cfg_.groupBy);

        std::string body, err; long status = 0;
        bool ok = HttpGet(cfg_.apiBase + codexutil::Utf8ToWide(q), body, status, err);
        if (classify("completions", ok, err, status, body, &ParseCompletionsUsage) == 2)
            return false;
    }

    // ---- costs（花费）----
    // costs 端点仅支持 bucket_width=1d（见 README/官方文档）。
    if (cfg_.fetchCosts) {
        std::string q = "/v1/organization/costs?start_time="
                      + std::to_string(startTime)
                      + "&bucket_width=1d&limit=" + std::to_string(cfg_.limit);

        std::string body, err; long status = 0;
        bool ok = HttpGet(cfg_.apiBase + codexutil::Utf8ToWide(q), body, status, err);
        if (classify("costs", ok, err, status, body, &ParseCosts) == 2)
            return false;
    }

    outInfo.note = note;
    if (!anyOk) {
        outError = note.empty() ? "no usage data returned" : note;
        return false;
    }
    outInfo.valid = true;
    return true;
}
