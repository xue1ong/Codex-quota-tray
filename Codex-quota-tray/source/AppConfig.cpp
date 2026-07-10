// AppConfig.cpp
#include "AppConfig.h"

#include <windows.h>
#include <shlobj.h>   // SHGetFolderPath
#include <fstream>
#include <sstream>
#include <string>

#include "CodexJsonUtil.h"                // Utf8ToWide / WideToUtf8
#include "third_party/nlohmann/json.hpp"  // nlohmann::json

#pragma comment(lib, "shell32.lib")

using nlohmann::json;

namespace {
    // 返回 %APPDATA%\CodexQuotaTray 目录，必要时创建。
    std::wstring GetConfigDir() {
        wchar_t appData[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
            std::wstring dir = std::wstring(appData) + L"\\CodexQuotaTray";
            CreateDirectoryW(dir.c_str(), nullptr);  // 已存在则忽略
            return dir;
        }
        return L".";
    }

    ECodexQuotaSource ParseSource(const std::string& s) {
        if (s == "OfficialApi")      return ECodexQuotaSource::OfficialApi;
        if (s == "OfficialApiUsage") return ECodexQuotaSource::OfficialApiUsage;
        return ECodexQuotaSource::Mock;  // 未知一律回退 Mock
    }

    const char* SourceToString(ECodexQuotaSource s) {
        switch (s) {
        case ECodexQuotaSource::OfficialApi:      return "OfficialApi";
        case ECodexQuotaSource::OfficialApiUsage: return "OfficialApiUsage";
        default:                                  return "Mock";
        }
    }

    // 从 UTF-8 JSON 文本读取整份文件内容。
    bool ReadFileUtf8(const std::wstring& path, std::string& out) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        std::ostringstream ss;
        ss << f.rdbuf();
        out = ss.str();
        // 去掉可能存在的 UTF-8 BOM
        if (out.size() >= 3 &&
            (unsigned char)out[0] == 0xEF &&
            (unsigned char)out[1] == 0xBB &&
            (unsigned char)out[2] == 0xBF) {
            out.erase(0, 3);
        }
        return true;
    }

    // 安全地从 JSON 对象取字符串（缺失/类型不符则返回默认值）。
    std::string GetStr(const json& j, const char* key, const std::string& def) {
        if (j.contains(key) && j[key].is_string()) return j[key].get<std::string>();
        return def;
    }
    int GetInt(const json& j, const char* key, int def) {
        if (j.contains(key) && j[key].is_number_integer()) return j[key].get<int>();
        return def;
    }
    bool GetBool(const json& j, const char* key, bool def) {
        if (j.contains(key) && j[key].is_boolean()) return j[key].get<bool>();
        return def;
    }
}

std::wstring AppConfig::GetConfigPath() {
    return GetConfigDir() + L"\\config.json";
}

const wchar_t* AppConfig::SourceToDisplay(ECodexQuotaSource s) {
    switch (s) {
    case ECodexQuotaSource::OfficialApi:      return L"OfficialApi";
    case ECodexQuotaSource::OfficialApiUsage: return L"OfficialApiUsage";
    default:                                  return L"Mock";
    }
}

bool AppConfig::Load(std::string& outError) {
    outError.clear();

    // 先把成员重置为安全默认（Mock），确保任何失败路径下对象都可用。
    *this = AppConfig{};

    const std::wstring path = GetConfigPath();

    std::string text;
    if (!ReadFileUtf8(path, text)) {
        // 文件不存在：写出默认配置并使用 Mock。
        Save();
        return true;
    }

    json j;
    try {
        j = json::parse(text);
    } catch (const std::exception& e) {
        outError = std::string("config.json parse error: ") + e.what();
        return false;  // 回退 Mock（成员已是默认）
    }

    // 顶层字段
    quotaSource            = ParseSource(GetStr(j, "quotaSource", "Mock"));
    refreshIntervalSeconds = GetInt(j, "refreshIntervalSeconds", 60);
    lowQuotaThreshold      = GetInt(j, "lowQuotaThreshold", 10);

    // officialApi 分组
    if (j.contains("officialApi") && j["officialApi"].is_object()) {
        const json& a = j["officialApi"];
        officialApi.url            = codexutil::Utf8ToWide(GetStr(a, "url", ""));
        officialApi.token          = codexutil::Utf8ToWide(GetStr(a, "token", ""));
        officialApi.timeoutSeconds = GetInt(a, "timeoutSeconds", 10);
        officialApi.fiveHourRemainingJsonPath = GetStr(a, "fiveHourRemainingJsonPath", "fiveHour.remainingPercent");
        officialApi.fiveHourResetTimeJsonPath = GetStr(a, "fiveHourResetTimeJsonPath", "fiveHour.resetTime");
        officialApi.sevenDayRemainingJsonPath = GetStr(a, "sevenDayRemainingJsonPath", "sevenDay.remainingPercent");
        officialApi.sevenDayResetTimeJsonPath = GetStr(a, "sevenDayResetTimeJsonPath", "sevenDay.resetTime");
    }

    // usageApi 分组（OpenAI 官方 Admin Usage API）
    if (j.contains("usageApi") && j["usageApi"].is_object()) {
        const json& u = j["usageApi"];
        usageApi.apiBase         = codexutil::Utf8ToWide(GetStr(u, "apiBase", "https://api.openai.com"));
        usageApi.adminKey        = codexutil::Utf8ToWide(GetStr(u, "adminKey", ""));
        usageApi.organizationId  = codexutil::Utf8ToWide(GetStr(u, "organizationId", ""));
        usageApi.projectId       = codexutil::Utf8ToWide(GetStr(u, "projectId", ""));
        usageApi.timeoutSeconds  = GetInt(u, "timeoutSeconds", 15);
        usageApi.lookbackDays    = GetInt(u, "lookbackDays", 1);
        usageApi.bucketWidth     = GetStr(u, "bucketWidth", "1d");
        usageApi.groupBy         = GetStr(u, "groupBy", "");
        usageApi.limit           = GetInt(u, "limit", 7);
        usageApi.fetchCompletions = GetBool(u, "fetchCompletions", true);
        usageApi.fetchCosts       = GetBool(u, "fetchCosts", true);
    }

    // 数值范围校验
    if (refreshIntervalSeconds < 5)    refreshIntervalSeconds = 5;
    if (refreshIntervalSeconds > 3600) refreshIntervalSeconds = 3600;
    if (lowQuotaThreshold < 0)   lowQuotaThreshold = 0;
    if (lowQuotaThreshold > 100) lowQuotaThreshold = 100;
    if (officialApi.timeoutSeconds < 1)   officialApi.timeoutSeconds = 1;
    if (officialApi.timeoutSeconds > 120) officialApi.timeoutSeconds = 120;
    if (usageApi.timeoutSeconds < 1)   usageApi.timeoutSeconds = 1;
    if (usageApi.timeoutSeconds > 120) usageApi.timeoutSeconds = 120;
    if (usageApi.lookbackDays < 1)   usageApi.lookbackDays = 1;
    if (usageApi.lookbackDays > 180) usageApi.lookbackDays = 180;
    if (usageApi.limit < 1)   usageApi.limit = 1;
    if (usageApi.limit > 180) usageApi.limit = 180;
    // bucketWidth 仅接受 1m/1h/1d，其它一律回退 1d（costs 端点只支持 1d）。
    if (usageApi.bucketWidth != "1m" && usageApi.bucketWidth != "1h" && usageApi.bucketWidth != "1d")
        usageApi.bucketWidth = "1d";

    return true;
}

void AppConfig::Save() const {
    json j;
    j["quotaSource"]            = SourceToString(quotaSource);
    j["refreshIntervalSeconds"] = refreshIntervalSeconds;
    j["lowQuotaThreshold"]      = lowQuotaThreshold;

    j["officialApi"] = {
        {"url",            codexutil::WideToUtf8(officialApi.url)},
        {"token",          codexutil::WideToUtf8(officialApi.token)},
        {"timeoutSeconds", officialApi.timeoutSeconds},
        {"fiveHourRemainingJsonPath", officialApi.fiveHourRemainingJsonPath},
        {"fiveHourResetTimeJsonPath", officialApi.fiveHourResetTimeJsonPath},
        {"sevenDayRemainingJsonPath", officialApi.sevenDayRemainingJsonPath},
        {"sevenDayResetTimeJsonPath", officialApi.sevenDayResetTimeJsonPath},
    };

    j["usageApi"] = {
        {"apiBase",          codexutil::WideToUtf8(usageApi.apiBase)},
        {"adminKey",         codexutil::WideToUtf8(usageApi.adminKey)},
        {"organizationId",   codexutil::WideToUtf8(usageApi.organizationId)},
        {"projectId",        codexutil::WideToUtf8(usageApi.projectId)},
        {"timeoutSeconds",   usageApi.timeoutSeconds},
        {"lookbackDays",     usageApi.lookbackDays},
        {"bucketWidth",      usageApi.bucketWidth},
        {"groupBy",          usageApi.groupBy},
        {"limit",            usageApi.limit},
        {"fetchCompletions", usageApi.fetchCompletions},
        {"fetchCosts",       usageApi.fetchCosts},
    };

    const std::wstring path = GetConfigPath();
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (f) {
        const std::string out = j.dump(2);  // 缩进 2 空格，便于人工编辑
        f.write(out.data(), (std::streamsize)out.size());
    }
}

