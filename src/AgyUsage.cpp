#include "AgyUsage.h"

#include "Json.h"
#include "TimeUtil.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <vector>

namespace agy {
namespace {

std::wstring GetEnvVar(const wchar_t* name)
{
    const DWORD needed = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0)
        return std::wstring();
    std::vector<wchar_t> buffer(needed);
    const DWORD written = ::GetEnvironmentVariableW(name, buffer.data(), needed);
    if (written == 0 || written >= needed)
        return std::wstring();
    return std::wstring(buffer.data(), written);
}

std::wstring Utf8ToWide(const std::string& utf8)
{
    if (utf8.empty())
        return std::wstring();
    const int needed = ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                             static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return std::wstring();
    std::wstring result(static_cast<size_t>(needed), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                          &result[0], needed);
    return result;
}

std::wstring ToLower(std::wstring text)
{
    for (wchar_t& c : text)
        c = static_cast<wchar_t>(::towlower(c));
    return text;
}

bool ContainsI(const std::wstring& haystack, const wchar_t* needle)
{
    return ToLower(haystack).find(ToLower(needle)) != std::wstring::npos;
}

bool ReadWholeFile(const std::wstring& path, std::string& out, time_t& out_mtime)
{
    out_mtime = 0;
    HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    FILETIME write_ft{};
    if (::GetFileTime(file, nullptr, nullptr, &write_ft))
    {
        ULARGE_INTEGER ui{};
        ui.LowPart = write_ft.dwLowDateTime;
        ui.HighPart = write_ft.dwHighDateTime;
        // FILETIME 纪元 1601-01-01 到 Unix 纪元 1970-01-01 相差 11644473600 秒
        constexpr unsigned long long kEpochDiff = 116444736000000000ULL;
        if (ui.QuadPart >= kEpochDiff)
            out_mtime = static_cast<time_t>((ui.QuadPart - kEpochDiff) / 10000000ULL);
    }

    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 1 * 1024 * 1024)
    {
        ::CloseHandle(file);
        return false;
    }

    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD total = 0;
    while (total < out.size())
    {
        DWORD chunk = 0;
        if (!::ReadFile(file, &out[total], static_cast<DWORD>(out.size() - total), &chunk, nullptr) ||
            chunk == 0)
        {
            ::CloseHandle(file);
            return false;
        }
        total += chunk;
    }
    ::CloseHandle(file);
    // 兼容带 UTF-8 BOM 的脚本输出
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF)
    {
        out.erase(0, 3);
    }
    return true;
}

bool TryDemoSnapshot(Snapshot& out)
{
    const std::wstring spec = GetEnvVar(L"AGY_USAGE_MONITOR_DEMO");
    if (spec.empty())
        return false;

    wchar_t* end = nullptr;
    const double five = ::wcstod(spec.c_str(), &end);
    if (end == spec.c_str())
        return false;
    while (end != nullptr && (*end == L',' || *end == L' '))
        ++end;
    const double seven = (end != nullptr && *end != L'\0') ? ::wcstod(end, nullptr) : five;

    const time_t now = ::time(nullptr);
    out = Snapshot{};
    out.has_data = true;
    out.file_found = true;
    out.updated_at = now;
    out.plan_tier = L"Pro";
    out.model = L"Gemini 4 Neon (High)";

    out.five_hour.present = true;
    out.five_hour.utilization = std::max(0.0, std::min(100.0, five));
    out.five_hour.resets_at = now + 7800;   // 2h10m
    out.five_hour_bucket_id = L"gemini-5h";

    out.seven_day.present = true;
    out.seven_day.utilization = std::max(0.0, std::min(100.0, seven));
    out.seven_day.resets_at = now + 4 * 86400 + 10800;   // 4d3h
    out.seven_day_bucket_id = L"gemini-weekly";

    Bucket b5;
    b5.id = L"gemini-5h";
    b5.has_fraction = true;
    b5.utilization = out.five_hour.utilization;
    b5.resets_at = out.five_hour.resets_at;
    b5.reset_in_seconds = 7800;
    out.buckets.push_back(b5);

    Bucket b7;
    b7.id = L"gemini-weekly";
    b7.has_fraction = true;
    b7.utilization = out.seven_day.utilization;
    b7.resets_at = out.seven_day.resets_at;
    b7.reset_in_seconds = 4 * 86400 + 10800;
    out.buckets.push_back(b7);

    Bucket credits;
    credits.id = L"ai-credits";
    credits.has_amount = true;
    credits.remaining_amount = 42.0;
    out.buckets.push_back(credits);

    return true;
}

/** 推断当前活跃模型所属的家族关键字（用于有多个 5h/weekly 桶时优先匹配） */
std::wstring ModelFamilyHint(const std::wstring& model)
{
    if (ContainsI(model, L"claude") || ContainsI(model, L"opus") || ContainsI(model, L"sonnet"))
        return L"claude";
    if (ContainsI(model, L"gpt"))
        return L"gpt";
    if (ContainsI(model, L"gemini") || ContainsI(model, L"orchestrator"))
        return L"gemini";
    return std::wstring();
}

bool LooksShortWindow(const Bucket& b, time_t base_time)
{
    if (ContainsI(b.id, L"5h") || ContainsI(b.id, L"five_hour") ||
        ContainsI(b.id, L"five-hour") || ContainsI(b.id, L"session") ||
        ContainsI(b.id, L"short"))
    {
        return true;
    }
    if (ContainsI(b.id, L"weekly") || ContainsI(b.id, L"week") ||
        ContainsI(b.id, L"7d") || ContainsI(b.id, L"seven_day") ||
        ContainsI(b.id, L"seven-day"))
    {
        return false;
    }
    // 名称没带周期标记时按剩余重置时长兜底：24 小时以内视作短周期窗口
    const long long span = (b.reset_in_seconds > 0)
                               ? static_cast<long long>(b.reset_in_seconds)
                               : (b.resets_at > base_time ? static_cast<long long>(b.resets_at - base_time) : 0);
    return span > 0 && span <= 86400;
}

bool LooksWeeklyWindow(const Bucket& b, time_t base_time)
{
    if (ContainsI(b.id, L"weekly") || ContainsI(b.id, L"week") ||
        ContainsI(b.id, L"7d") || ContainsI(b.id, L"seven_day") ||
        ContainsI(b.id, L"seven-day"))
    {
        return true;
    }
    if (ContainsI(b.id, L"5h") || ContainsI(b.id, L"five_hour") ||
        ContainsI(b.id, L"five-hour") || ContainsI(b.id, L"session") ||
        ContainsI(b.id, L"short"))
    {
        return false;
    }
    const long long span = (b.reset_in_seconds > 0)
                               ? static_cast<long long>(b.reset_in_seconds)
                               : (b.resets_at > base_time ? static_cast<long long>(b.resets_at - base_time) : 0);
    return span > 86400;
}

const Bucket* PickBucket(const std::vector<Bucket>& buckets,
                         const std::wstring& preferred_id,
                         const std::wstring& family_hint,
                         bool want_weekly,
                         time_t base_time)
{
    // 1. 用户在 ini 里明确指定了桶名：先精确匹配，再子串匹配
    if (!preferred_id.empty())
    {
        const std::wstring pref_lower = ToLower(preferred_id);
        for (const Bucket& b : buckets)
        {
            if (b.has_fraction && !b.disabled && ToLower(b.id) == pref_lower)
                return &b;
        }
        for (const Bucket& b : buckets)
        {
            if (b.has_fraction && !b.disabled && ToLower(b.id).find(pref_lower) != std::wstring::npos)
                return &b;
        }
    }

    // 2. 收集符合周期类别的候选桶
    std::vector<const Bucket*> candidates;
    for (const Bucket& b : buckets)
    {
        if (!b.has_fraction || b.disabled)
            continue;
        const bool match = want_weekly ? LooksWeeklyWindow(b, base_time)
                                       : LooksShortWindow(b, base_time);
        if (match)
            candidates.push_back(&b);
    }
    if (candidates.empty())
        return nullptr;

    // 3. 按优先级评分：匹配当前模型家族 > gemini 桶 > 利用率更高（更吃紧的配额更值得提示）
    //    agy 实际把 Claude/GPT 等第三方模型的额度归到 "3p-5h" / "3p-weekly" 桶，
    //    因此非 gemini 家族也视为匹配 "3p" 前缀的桶。
    //    已过重置时刻的桶按 0% 计分，避免昨天残留的高利用率干扰选桶。
    const bool third_party_family = !family_hint.empty() && family_hint != L"gemini";
    auto score = [&](const Bucket* b) -> int {
        int s = 0;
        if (!family_hint.empty() && ContainsI(b->id, family_hint.c_str()))
            s += 200;
        else if (third_party_family && ToLower(b->id).rfind(L"3p", 0) == 0)
            s += 200;
        if (ContainsI(b->id, L"gemini"))
            s += 100;
        const bool expired = (b->resets_at > 0 && base_time > 0 && base_time >= b->resets_at);
        s += expired ? 0 : static_cast<int>(b->utilization);
        return s;
    };

    const Bucket* best = candidates.front();
    int best_score = score(best);
    for (size_t i = 1; i < candidates.size(); ++i)
    {
        const int s = score(candidates[i]);
        if (s > best_score)
        {
            best = candidates[i];
            best_score = s;
        }
    }
    return best;
}

}   // namespace

std::wstring GetConfigDir()
{
    std::wstring dir = GetEnvVar(L"AGY_CONFIG_DIR");
    if (dir.empty())
    {
        const std::wstring home = GetEnvVar(L"USERPROFILE");
        if (home.empty())
            return std::wstring();
        dir = home + L"\\.gemini\\antigravity-cli";
    }
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
        dir.pop_back();
    return dir;
}

std::wstring GetDefaultSnapshotPath()
{
    const std::wstring dir = GetConfigDir();
    if (dir.empty())
        return std::wstring();
    return dir + L"\\quota-snapshot.json";
}

std::wstring ResolveSnapshotPath(const Config& cfg)
{
    return cfg.snapshot_path.empty() ? GetDefaultSnapshotPath() : cfg.snapshot_path;
}

bool TryGetSnapshotFileStamp(const Config& cfg, unsigned long long& out_stamp)
{
    out_stamp = 0;
    if (!GetEnvVar(L"AGY_USAGE_MONITOR_DEMO").empty())
    {
        out_stamp = 1;
        return true;
    }

    const std::wstring path = ResolveSnapshotPath(cfg);
    if (path.empty())
        return false;

    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr))
        return false;

    ULARGE_INTEGER ft{};
    ft.LowPart = attr.ftLastWriteTime.dwLowDateTime;
    ft.HighPart = attr.ftLastWriteTime.dwHighDateTime;
    out_stamp = ft.QuadPart ^ (static_cast<unsigned long long>(attr.nFileSizeLow) << 1);
    return true;
}

bool ParseSnapshotJson(const std::string& json_text, const Config& cfg,
                       Snapshot& out, time_t fallback_updated_at)
{
    mjson::Value root;
    if (!mjson::Parse(json_text, root) || root.type != mjson::Value::T_OBJECT)
        return false;

    Snapshot parsed;
    parsed.file_found = true;

    double updated_raw = 0.0;
    if (root.GetNumber("updated_at", updated_raw) && updated_raw > 0.0)
        parsed.updated_at = static_cast<time_t>(updated_raw);
    else if (fallback_updated_at > 0)
        parsed.updated_at = fallback_updated_at;
    else
        parsed.updated_at = ::time(nullptr);

    std::string text;
    if (root.GetString("plan_tier", text))
        parsed.plan_tier = Utf8ToWide(text);
    if (root.GetString("version", text))
        parsed.version = Utf8ToWide(text);

    // model 既支持简化字符串，也兼容原始 statusLine 的 {"display_name":"...","id":"..."}
    if (root.GetString("model", text))
    {
        parsed.model = Utf8ToWide(text);
    }
    else if (const mjson::Value* model_obj = root.FindObject("model"))
    {
        if (model_obj->GetString("display_name", text) && !text.empty())
            parsed.model = Utf8ToWide(text);
        else if (model_obj->GetString("id", text) && !text.empty())
            parsed.model = Utf8ToWide(text);
    }

    double cost_val = 0.0;
    if (root.GetNumber("cost_usd", cost_val))
    {
        parsed.has_cost = true;
        parsed.cost_usd = cost_val;
    }
    else if (const mjson::Value* cost_obj = root.FindObject("cost"))
    {
        if (cost_obj->GetNumber("total_usd", cost_val))
        {
            parsed.has_cost = true;
            parsed.cost_usd = cost_val;
        }
    }

    const mjson::Value* quota = root.FindObject("quota");
    if (quota != nullptr)
    {
        for (const auto& kv : quota->object)
        {
            if (kv.second.type != mjson::Value::T_OBJECT)
                continue;

            const mjson::Value& node = kv.second;
            Bucket bucket;
            bucket.id = Utf8ToWide(kv.first);
            node.GetBool("disabled", bucket.disabled);

            double frac = 0.0;
            if (node.GetNumber("remaining_fraction", frac))
            {
                bucket.has_fraction = true;
                // 官方 statusLine 约定 remaining_fraction 为 0.0~1.0；
                // 若有脚本直接写百分比（如 85.0），做一层宽容归一化。
                const double norm = (frac > 1.0 && frac <= 100.0) ? (frac / 100.0) : frac;
                const double clamped = std::max(0.0, std::min(1.0, norm));
                bucket.utilization = (1.0 - clamped) * 100.0;
            }

            double amount = 0.0;
            if (node.GetNumber("remaining_amount", amount))
            {
                bucket.has_amount = true;
                bucket.remaining_amount = amount;
            }

            double reset_secs = 0.0;
            if (node.GetNumber("reset_in_seconds", reset_secs) && reset_secs > 0.0)
                bucket.reset_in_seconds = static_cast<int>(reset_secs);

            std::string reset_time_str;
            if (node.GetString("reset_time", reset_time_str) && !reset_time_str.empty())
            {
                time_t epoch = 0;
                if (timeutil::Iso8601ToEpoch(reset_time_str, epoch) && epoch > 0)
                    bucket.resets_at = epoch;
            }
            if (bucket.resets_at == 0 && bucket.reset_in_seconds > 0)
            {
                bucket.resets_at = parsed.updated_at + static_cast<time_t>(bucket.reset_in_seconds);
            }

            if (bucket.has_fraction || bucket.has_amount)
                parsed.buckets.push_back(std::move(bucket));
        }
    }

    const std::wstring family = ModelFamilyHint(parsed.model);
    if (const Bucket* b5 = PickBucket(parsed.buckets, cfg.five_hour_bucket, family, false, parsed.updated_at))
    {
        parsed.five_hour.present = true;
        parsed.five_hour.utilization = b5->utilization;
        parsed.five_hour.resets_at = b5->resets_at;
        parsed.five_hour_bucket_id = b5->id;
    }
    if (const Bucket* b7 = PickBucket(parsed.buckets, cfg.seven_day_bucket, family, true, parsed.updated_at))
    {
        parsed.seven_day.present = true;
        parsed.seven_day.utilization = b7->utilization;
        parsed.seven_day.resets_at = b7->resets_at;
        parsed.seven_day_bucket_id = b7->id;
    }

    // 如果两个周期都没有按名称/时长命中的桶，但确实存在带 remaining_fraction 的桶，
    // 兜底把利用率最高的那一条放到 five_hour，避免任务栏白白显示 N/A。
    if (!parsed.five_hour.present && !parsed.seven_day.present)
    {
        const Bucket* fallback = nullptr;
        for (const Bucket& b : parsed.buckets)
        {
            if (!b.has_fraction || b.disabled)
                continue;
            if (fallback == nullptr || b.utilization > fallback->utilization)
                fallback = &b;
        }
        if (fallback != nullptr)
        {
            parsed.five_hour.present = true;
            parsed.five_hour.utilization = fallback->utilization;
            parsed.five_hour.resets_at = fallback->resets_at;
            parsed.five_hour_bucket_id = fallback->id;
        }
    }

    parsed.has_data = !parsed.buckets.empty();
    out = std::move(parsed);
    return true;
}

Snapshot LoadSnapshot(const Config& cfg)
{
    Snapshot snap;
    if (TryDemoSnapshot(snap))
        return snap;

    const std::wstring path = ResolveSnapshotPath(cfg);
    if (path.empty())
    {
        snap.error = L"无法确定用户主目录，找不到 agy 额度快照";
        return snap;
    }

    std::string json_text;
    time_t mtime = 0;
    if (!ReadWholeFile(path, json_text, mtime))
    {
        snap.file_found = false;
        snap.error = L"未找到 agy 额度快照：" + path +
                     L"\n请先配置 agy statusLine（.\\build.ps1 -Install <目录> -SetupAgy）并启动一次 agy";
        return snap;
    }

    if (!ParseSnapshotJson(json_text, cfg, snap, mtime))
    {
        snap.file_found = true;
        snap.error = L"agy 额度快照解析失败：" + path;
        return snap;
    }

    if (!snap.has_data)
    {
        snap.error = L"agy 快照里暂未包含 quota 字段，请在 agy 中发一条消息或执行 /usage 后重试";
    }
    return snap;
}

usage::Result ToUsageResult(const Snapshot& snap)
{
    usage::Result res;
    if (!snap.file_found)
    {
        res.status = usage::Status::NoCredentials;
        res.message = snap.error;
        return res;
    }
    if (!snap.has_data)
    {
        res.status = usage::Status::ParseError;
        res.message = snap.error;
        return res;
    }

    res.status = usage::Status::Ok;
    res.data.five_hour = snap.five_hour;
    res.data.seven_day = snap.seven_day;
    return res;
}

}   // namespace agy
