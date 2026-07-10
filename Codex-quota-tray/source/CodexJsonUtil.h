#pragma once
// CodexJsonUtil.h
// 公共小工具（header-only，inline）：
//   - UTF-8 <-> UTF-16 字符串转换（Win32 API 与 nlohmann::json 交界处使用）
//   - 按“点分路径”从 JSON 取值，例如 "data.quota.remainingPercent"
//   - 把 JSON 中的百分比与 ISO8601(UTC) 时间解析进 CodexQuotaInfo
// 这些逻辑被 API Provider 共用，集中在此避免重复。

#include <windows.h>
#include <string>
#include <cstdio>
#include <ctime>
#include <chrono>

#include "CodexQuotaProvider.h"          // CodexQuotaInfo
#include "third_party/nlohmann/json.hpp" // nlohmann::json

namespace codexutil {

// UTF-8 -> std::wstring
inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], len);
    return w;
}

// std::wstring -> UTF-8
inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], len, nullptr, nullptr);
    return s;
}

// 按点分路径定位 JSON 节点；找不到返回 nullptr。
inline const nlohmann::json* JsonByPath(const nlohmann::json& root, const std::string& dottedPath) {
    const nlohmann::json* cur = &root;
    size_t start = 0;
    while (start <= dottedPath.size()) {
        size_t dot = dottedPath.find('.', start);
        std::string key = dottedPath.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (!cur->is_object() || !cur->contains(key)) return nullptr;
        cur = &(*cur)[key];
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return cur;
}

// 解析形如 "2026-07-09T18:00:00Z" 的 ISO8601 UTC 时间（也容忍末尾无 'Z'）。
// 成功返回 true 并写入 out；失败返回 false。
inline bool ParseIso8601Utc(const std::string& s, std::chrono::system_clock::time_point& out) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    // 仅解析到秒；分数秒/时区偏移暂不支持（如需可在此扩展）。
    // 仅解析整数字段，sscanf_s 与 sscanf 签名一致（无缓冲区参数）。
    if (sscanf_s(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6)
        return false;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;

    std::tm tm = {};
    tm.tm_year = y - 1900;
    tm.tm_mon  = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min  = mi;
    tm.tm_sec  = se;

    // 输入按 UTC 解释：用 _mkgmtime（MSVC）避免本地时区偏移。
    time_t t = _mkgmtime(&tm);
    if (t == (time_t)-1) return false;
    out = std::chrono::system_clock::from_time_t(t);
    return true;
}

// 解析单个窗口（5h 或 7d）：按两个路径取剩余百分比与重置时间。
// 成功置 out.valid=true 并返回 true；任一步失败返回 false（out.valid 保持 false）。
inline bool ParseOneWindow(const nlohmann::json& root,
                           const std::string& remainingPercentPath,
                           const std::string& resetTimePath,
                           CodexQuotaWindowInfo& out) {
    const nlohmann::json* pctNode = JsonByPath(root, remainingPercentPath);
    const nlohmann::json* resetNode = JsonByPath(root, resetTimePath);
    if (!pctNode || !resetNode) return false;

    // remainingPercent：容忍数字或数字字符串。
    int percent = 0;
    try {
        if (pctNode->is_number())      percent = pctNode->get<int>();
        else if (pctNode->is_string()) percent = std::stoi(pctNode->get<std::string>());
        else return false;
    } catch (const std::exception&) {
        return false;
    }
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;

    if (!resetNode->is_string()) return false;
    std::chrono::system_clock::time_point tp;
    if (!ParseIso8601Utc(resetNode->get<std::string>(), tp)) return false;

    out.valid = true;
    out.remainingPercent = percent;
    out.resetTime = tp;
    return true;
}

// 从一段 JSON 文本中解析 5h / 7d 两个窗口。
// 两组独立解析：某组失败仅令该组 valid=false（调用方显示 Unknown），不影响另一组。
// 仅当 JSON 无法解析、或两组都失败时才返回 false。
inline bool ParseQuotaWindowsFromJsonText(const std::string& jsonText,
                                          const std::string& fiveHourPctPath,
                                          const std::string& fiveHourResetPath,
                                          const std::string& sevenDayPctPath,
                                          const std::string& sevenDayResetPath,
                                          CodexQuotaInfo& outInfo,
                                          std::string& outError) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(jsonText);
    } catch (const std::exception& e) {
        outError = std::string("JSON parse error: ") + e.what();
        return false;
    }

    ParseOneWindow(j, fiveHourPctPath, fiveHourResetPath, outInfo.fiveHour);
    ParseOneWindow(j, sevenDayPctPath, sevenDayResetPath, outInfo.sevenDay);

    if (!outInfo.fiveHour.valid && !outInfo.sevenDay.valid) {
        outError = "no valid quota fields found in JSON (check *JsonPath config)";
        return false;
    }
    outError.clear();
    return true;
}

// 把一个绝对时间点格式化为距现在的倒计时 "HH:mm:ss"（已过则 00:00:00）。
inline std::wstring FormatCountdown(std::chrono::system_clock::time_point tp) {
    using namespace std::chrono;
    long long remain = duration_cast<seconds>(tp - system_clock::now()).count();
    if (remain < 0) remain = 0;
    wchar_t b[32];
    swprintf_s(b, L"%02lld:%02lld:%02lld", remain / 3600, (remain % 3600) / 60, remain % 60);
    return b;
}

} // namespace codexutil

