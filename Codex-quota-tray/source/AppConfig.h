#pragma once
// AppConfig.h
// 应用配置：数据源选择、刷新间隔、低配额阈值，以及 API 数据源参数。
// 使用 JSON 文件持久化到 %APPDATA%\CodexQuotaTray\config.json。

#include <string>

// 数据源类型。
enum class ECodexQuotaSource {
    Mock,             // 假数据（调试 UI）
    OfficialApi,      // 通用「官方 Codex 配额 API」占位（官方尚无公开端点，见 README）
    OfficialApiUsage  // OpenAI 官方 Admin Usage API：显示 API 用量/花费（非订阅额度）
};

// 官方 API 数据源参数（均来自配置文件，不硬编码）。
// 5h / 7d 各有一组字段路径（点分路径，如 "fiveHour.remainingPercent"）。
struct ApiConfig {
    std::wstring url;                            // 完整请求 URL（https://...）
    std::wstring token;                          // 鉴权 Token（作为 Bearer 发送，可空）
    int          timeoutSeconds = 10;            // 请求超时（秒）
    std::string  fiveHourRemainingJsonPath = "fiveHour.remainingPercent";
    std::string  fiveHourResetTimeJsonPath = "fiveHour.resetTime";
    std::string  sevenDayRemainingJsonPath = "sevenDay.remainingPercent";
    std::string  sevenDayResetTimeJsonPath = "sevenDay.resetTime";
};

// OpenAI 官方 Admin Usage API 参数（均来自配置文件，不硬编码）。
//   端点（官方公开、已文档化，需 Admin Key）：
//     GET /v1/organization/usage/completions   —— API token 用量（按时间分桶）
//     GET /v1/organization/costs               —— API 花费（amount.value / currency）
//   显示的是「账户 API 用量/花费」，不是 ChatGPT/Codex 订阅额度（官方无该公开 API）。
struct UsageApiConfig {
    std::wstring apiBase = L"https://api.openai.com";  // API 根地址（可改，默认官方）
    std::wstring adminKey;             // Admin API Key（Bearer，从配置读取，禁止硬编码）
    std::wstring organizationId;       // 可选：作为 OpenAI-Organization 头
    std::wstring projectId;            // 可选：作为 OpenAI-Project 头
    int          timeoutSeconds = 15;  // 请求超时（秒），范围 1–120
    int          lookbackDays   = 1;   // 统计回溯天数，范围 1–180（决定 start_time）
    std::string  bucketWidth    = "1d";// 分桶宽度：completions 支持 1m/1h/1d；costs 仅 1d
    std::string  groupBy;              // 可选：group_by（如 "model" 或 "model,project_id"）
    int          limit          = 7;   // 返回桶数上限，范围 1–180
    bool         fetchCompletions = true;  // 是否查询 usage/completions（token 用量）
    bool         fetchCosts       = true;  // 是否查询 costs（花费）
};

// 全局配置。
struct AppConfig {
    ECodexQuotaSource quotaSource = ECodexQuotaSource::Mock;
    int refreshIntervalSeconds = 60;             // 刷新间隔（秒），范围 5–3600
    int lowQuotaThreshold = 10;                  // 低配额告警阈值（%），范围 0–100
    ApiConfig officialApi;
    UsageApiConfig usageApi;

    // 从磁盘加载配置。
    //   - 文件不存在：写出一份默认配置（quotaSource=Mock），返回 true。
    //   - 解析失败/字段非法：保持安全默认值（回退到 Mock），填充 outError，返回 false。
    //   - 成功：返回 true。
    // 无论返回值如何，调用方都可安全使用本对象（始终处于可用状态）。
    bool Load(std::string& outError);

    // 写出当前配置（含所有分组），供用户手动编辑。
    void Save() const;

    // 配置文件完整路径（%APPDATA%\CodexQuotaTray\config.json）。
    static std::wstring GetConfigPath();

    // 数据源枚举 <-> 字符串（用于 JSON 读写）。
    static const wchar_t* SourceToDisplay(ECodexQuotaSource s);
};


