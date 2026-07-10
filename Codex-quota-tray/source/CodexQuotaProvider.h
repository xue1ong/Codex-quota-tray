#pragma once
// CodexQuotaProvider.h
// 配额数据获取的抽象接口与两个实现：
//   - MockCodexQuotaProvider        ：假数据，用于跑通 UI/刷新逻辑。
//   - CodexApiQuotaProvider         ：官方 Codex API（WinHTTP）。
// 主程序只依赖 ICodexQuotaProvider，不关心数据来自哪里。

#include <chrono>
#include <string>
#include <memory>

#include "AppConfig.h"   // ApiConfig / AppConfig / ECodexQuotaSource

// 单个时间窗口（5h 或 7d）的配额信息。
struct CodexQuotaWindowInfo {
    bool valid = false;                                    // 该组数据是否有效（失败时显示 Unknown）
    int  remainingPercent = 0;                             // 剩余配额百分比 [0,100]
    std::chrono::system_clock::time_point resetTime{};     // 配额重置的绝对时间点
};

// OpenAI 官方 Admin Usage API 汇总结果（API 用量/花费，**不是**订阅额度）。
// 仅在 OfficialApiUsage 模式下填充；UI 会明确标注「API cost, not Codex quota」。
struct CodexUsageSummary {
    bool valid = false;                 // 是否成功取得任一有效数据
    long long inputTokens = 0;          // 汇总的文本输入 token（含缓存）
    long long outputTokens = 0;         // 汇总的文本输出 token
    long long cachedInputTokens = 0;    // 汇总的缓存输入 token
    long long numRequests = 0;          // 汇总的模型请求次数
    bool hasCost = false;               // 是否取得花费（costs 端点可能无权限/404）
    double costValue = 0.0;             // 汇总花费金额
    std::string costCurrency;           // 货币（小写 ISO-4217，如 "usd"）
    std::string rangeLabel;             // 时间范围说明（如 "last 1d"）
    std::string note;                   // 补充说明（如部分失败原因），可空
};

// 一次配额查询的结果：同时包含 5 小时窗口与 7 天窗口。
struct CodexQuotaInfo {
    CodexQuotaWindowInfo fiveHour;   // 5h 窗口（托盘图标基于此绘制）
    CodexQuotaWindowInfo sevenDay;   // 7d 窗口

    // 用量模式：为 true 时，UI 显示 API 用量/花费而非 5h/7d 订阅额度。
    // 此模式下 fiveHour/sevenDay 保持 valid=false（订阅额度无官方公开 API）。
    bool isUsageMode = false;
    CodexUsageSummary usage;
};

// 数据源接口。
class ICodexQuotaProvider {
public:
    virtual ~ICodexQuotaProvider() = default;
    // 成功填充 outInfo 返回 true；失败填充 outError（人类可读）返回 false。
    virtual bool Fetch(CodexQuotaInfo& outInfo, std::string& outError) = 0;
};

// ---------------------------------------------------------------------------
// Mock：不访问网络，返回可预测的假数据，用于验证托盘 UI 与刷新/倒计时逻辑。
// ---------------------------------------------------------------------------
class MockCodexQuotaProvider : public ICodexQuotaProvider {
public:
    bool Fetch(CodexQuotaInfo& outInfo, std::string& outError) override;
private:
    int fetchCount_ = 0;
};

// ---------------------------------------------------------------------------
// 官方 API：用 WinHTTP 发起 HTTPS GET，按配置的 JSON 路径解析结果。
// URL / Token / 超时 / 字段路径全部来自 ApiConfig（配置文件），不硬编码。
// 处理：请求失败 / 超时 / HTTP 非 2xx（含 401 Token 失效）/ JSON 解析失败。
// ---------------------------------------------------------------------------
class CodexApiQuotaProvider : public ICodexQuotaProvider {
public:
    explicit CodexApiQuotaProvider(ApiConfig cfg) : cfg_(std::move(cfg)) {}
    bool Fetch(CodexQuotaInfo& outInfo, std::string& outError) override;
private:
    ApiConfig cfg_;
};

// ---------------------------------------------------------------------------
// OfficialApiUsage：OpenAI 官方 Admin Usage API（api.openai.com）。
// 用 CodexApiClient 调用 /v1/organization/usage/completions 与 /v1/organization/costs，
// 汇总为 API 用量/花费填入 CodexQuotaInfo::usage 并置 isUsageMode=true。
// 显示的是「账户 API 用量/花费」，不是 ChatGPT/Codex 订阅额度（后者无官方公开 API）。
// Admin Key / org / project / 时间范围 / bucket_width / group_by 等全部来自配置。
// ---------------------------------------------------------------------------
class CodexUsageApiProvider : public ICodexQuotaProvider {
public:
    explicit CodexUsageApiProvider(UsageApiConfig cfg) : cfg_(std::move(cfg)) {}
    bool Fetch(CodexQuotaInfo& outInfo, std::string& outError) override;
private:
    UsageApiConfig cfg_;
};

// 工厂：依据配置的 quotaSource 创建对应 Provider。
// 主程序调用它拿到 ICodexQuotaProvider，无需知道具体类型。
std::unique_ptr<ICodexQuotaProvider> CreateQuotaProvider(const AppConfig& config);

