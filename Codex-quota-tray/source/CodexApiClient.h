#pragma once
// CodexApiClient.h
// 通过 OpenAI 官方公开 API 获取“账号信息”，并为“容量信息”预留可替换扩展点。
//
// 重要事实（务必先读）：
//  - 账号登录方式：Codex 可用 (A) ChatGPT 账号 或 (B) OpenAI API Key 登录。
//    本客户端只针对 (B) API Key + 官方公开 REST API，不读取任何私密 token，
//    不逆向、不抓包、不访问未公开的 ChatGPT 后端。
//  - Key 是否有效：调用 GET /v1/models，200=有效，401=无效/过期，403=无权限。
//  - 账号/组织/项目：标准 API Key 没有 “whoami” 公开端点，无法反查 email/accountId；
//    organization / project 只能由调用方通过配置提供（并作为请求头发送）。
//    更丰富的组织信息需要 Admin Key + Administration API（此处留作可选扩展）。
//  - 容量信息（5h/7d 剩余与重置时间）：截至目前【没有】官方公开 API 返回这些值。
//    它们属于 ChatGPT 计划用量，仅在 Codex CLI /status 与 IDE 状态栏展示，
//    数据源为 ChatGPT 后端（需 ChatGPT 会话 token）。因此 FetchQuotaInfo 目前
//    返回 false，并以 TODO 形式封装为可替换接口，绝不伪造数据。

#include <chrono>
#include <string>

#include "CodexQuotaProvider.h"   // 复用工程既有的 CodexQuotaInfo / CodexQuotaWindowInfo

// 账号基础信息。email / accountId 在标准 API Key 下无法获取，保持为空（见头部说明）。
struct CodexAccountInfo {
    std::string accountId;        // 标准 Key 无公开端点可得 -> 通常为空
    std::string email;            // 同上 -> 通常为空
    std::string organizationId;   // 来自配置（回显）
    std::string projectId;        // 来自配置（回显）
};

// 客户端配置。Token 等敏感信息一律从配置文件读取，禁止硬编码。
struct CodexApiClientConfig {
    std::wstring apiBase = L"https://api.openai.com";  // API 根地址
    std::wstring apiKey;            // Bearer Token（从配置读取，不硬编码）
    std::wstring organizationId;    // 可选：作为 OpenAI-Organization 头
    std::wstring projectId;         // 可选：作为 OpenAI-Project 头
    int          timeoutSeconds = 10;

    // ---- Admin Usage API 参数（GET /v1/organization/usage/completions 与 /costs）----
    // 全部来自配置，不硬编码。官方公开、已文档化，需 Admin Key。
    int          lookbackDays   = 1;       // 回溯天数（决定 start_time）
    std::string  bucketWidth    = "1d";    // completions: 1m/1h/1d；costs: 仅 1d
    std::string  groupBy;                  // 可选 group_by（如 "model,project_id"）
    int          limit          = 7;       // 返回桶数上限
    bool         fetchCompletions = true;  // 是否查询 usage/completions
    bool         fetchCosts       = true;  // 是否查询 costs

    // 未来若出现官方容量端点，可把其 URL 与字段路径放入配置（现留空）。
    std::wstring quotaUrl;                    // 例如 apiBase + L"/v1/..."（当前无官方端点）
    std::string  fiveHourRemainingJsonPath;  // 解析路径（占位）
    std::string  fiveHourResetTimeJsonPath;
    std::string  sevenDayRemainingJsonPath;
    std::string  sevenDayResetTimeJsonPath;
};

class CodexApiClient {
public:
    explicit CodexApiClient(CodexApiClientConfig cfg) : cfg_(std::move(cfg)) {}

    // 验证 API Key 并返回可获取的账号基础信息。
    // 成功返回 true；失败填充 outError（区分 401/403/超时/网络/其他）返回 false。
    bool FetchAccountInfo(CodexAccountInfo& outInfo, std::string& outError);

    // 获取 5h/7d 容量信息。
    // 【当前无官方公开 API】：始终返回 false 并给出说明；不伪造数据。
    // 若将来官方发布端点，只需实现内部 HTTP 调用 + ParseQuotaResponse。
    bool FetchQuotaInfo(CodexQuotaInfo& outInfo, std::string& outError);

    // 获取 API 用量/花费汇总（官方 Admin Usage API）。
    //   - GET /v1/organization/usage/completions  —— token 用量（可选）
    //   - GET /v1/organization/costs              —— 花费（可选）
    // 这是账户 API 用量/花费，**不是** ChatGPT/Codex 订阅额度。
    // 部分成功也返回 true（如 costs 无权限则 hasCost=false 并在 note 说明）；
    // 仅当鉴权失败或全部失败时返回 false（outError 已填）。
    bool FetchUsageSummary(CodexUsageSummary& outInfo, std::string& outError);

private:
    // WinHTTP GET：带 Bearer 与可选 org/project 头。
    // 成功把响应体写入 body、HTTP 状态码写入 statusCode 并返回 true；
    // 传输层失败（DNS/连接/超时等）填充 err 返回 false。
    bool HttpGet(const std::wstring& url, std::string& body, long& statusCode, std::string& err);

    // 容量响应解析占位：官方端点确定后在此按配置路径解析（当前未使用）。
    bool ParseQuotaResponse(const std::string& body, CodexQuotaInfo& outInfo, std::string& outError);

    CodexApiClientConfig cfg_;
};
