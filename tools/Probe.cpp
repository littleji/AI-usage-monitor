/*
 * 命令行探针：不进 TrafficMonitor，直接跑一遍插件的取数与格式化逻辑。
 *
 *   Probe.exe             实际访问 Anthropic 接口，打印用量
 *   Probe.exe --agy       读取本地 Google agy 额度快照并打印
 *   Probe.exe --selftest  只跑离线解析与格式化的自检，不联网
 *
 * 注意：本程序只打印用量数值，绝不打印 access token。
 */
#include "../src/AgyUsage.h"
#include "../src/TimeUtil.h"
#include "../src/UsageApi.h"

#include <windows.h>

#include <cstdio>
#include <string>

namespace {

/** 用 WriteConsoleW 输出，避免控制台代码页导致的乱码 */
void PrintW(const std::wstring& text)
{
    HANDLE out = ::GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (out != INVALID_HANDLE_VALUE && ::GetConsoleMode(out, &mode))
    {
        DWORD written = 0;
        ::WriteConsoleW(out, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr);
        return;
    }
    // 被重定向到文件/管道时输出 UTF-8
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                             static_cast<int>(text.size()),
                                             nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
        return;
    std::string utf8(static_cast<size_t>(needed), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                          &utf8[0], needed, nullptr, nullptr);
    ::fwrite(utf8.data(), 1, utf8.size(), stdout);
}

void PrintLine(const std::wstring& text)
{
    PrintW(text + L"\n");
}

std::wstring FormatPeriod(const wchar_t* label, const usage::Period& period, time_t now)
{
    if (!period.present)
        return std::wstring(label) + L": N/A (接口未返回此窗口)";

    if (period.resets_at > 0 && now >= period.resets_at)
    {
        wchar_t prev[16]{};
        _snwprintf_s(prev, _TRUNCATE, L"%.0f%%", period.utilization);
        return std::wstring(label) + L": -- (已重置，等待刷新；上周期 " + prev +
               L"，重置于 " + timeutil::FormatResetAt(period.resets_at, now) + L")";
    }

    wchar_t percent[16]{};
    _snwprintf_s(percent, _TRUNCATE, L"%.0f%%", period.utilization);

    std::wstring line = std::wstring(label) + L": " + percent +
                        L" (" + timeutil::FormatTimeToReset(period.resets_at, now) + L")";
    if (period.resets_at != 0)
        line += L"   重置于 " + timeutil::FormatResetAt(period.resets_at, now);
    return line;
}

int Check(bool condition, const wchar_t* name)
{
    PrintLine(std::wstring(condition ? L"  [ok]   " : L"  [FAIL] ") + name);
    return condition ? 0 : 1;
}

/** 离线自检：解析与格式化，不联网 */
int SelfTest()
{
    int failures = 0;
    PrintLine(L"离线自检");

    // 1. 标准响应
    {
        const std::string json = R"({
            "five_hour": {"utilization": 21.0, "resets_at": "2026-08-17T12:00:00+00:00"},
            "seven_day": {"utilization": 47.5, "resets_at": "2026-08-20T00:00:00+00:00"},
            "seven_day_opus": {"utilization": 12.0, "resets_at": "2026-08-20T00:00:00+00:00"},
            "seven_day_sonnet": null,
            "iguana_necktie": null,
            "extra_usage": {"is_enabled": true, "monthly_limit": 20000, "used_credits": 6195.0, "utilization": 30.975}
        })";
        usage::Data data;
        failures += Check(usage::ParseUsageJson(json, data), L"解析标准响应");
        failures += Check(data.five_hour.present && data.five_hour.utilization == 21.0, L"five_hour 百分比");
        failures += Check(data.five_hour.resets_at != 0, L"five_hour 重置时间");
        failures += Check(data.seven_day.present && data.seven_day.utilization == 47.5, L"seven_day 百分比");
        failures += Check(data.seven_day_opus.present, L"seven_day_opus 存在");
        failures += Check(!data.seven_day_sonnet.present, L"seven_day_sonnet 为 null 时不置位");
        failures += Check(data.extra.present && data.extra.enabled, L"extra_usage 解析");
    }

    // 2. Enterprise 形态：标准字段全为 null
    {
        const std::string json = R"({
            "five_hour": null, "seven_day": null, "seven_day_opus": null,
            "extra_usage": {"is_enabled": true, "monthly_limit": 20000, "used_credits": 19411.0, "utilization": 97.055, "currency": "USD"}
        })";
        usage::Data data;
        failures += Check(usage::ParseUsageJson(json, data), L"解析 Enterprise 响应");
        failures += Check(!data.five_hour.present, L"Enterprise 下 five_hour 不置位");
        failures += Check(data.extra.utilization > 97.0, L"Enterprise 下 extra_usage 可用");
    }

    // 3. 畸形输入不应崩溃、必须返回失败
    {
        usage::Data data;
        failures += Check(!usage::ParseUsageJson("not json", data), L"拒绝非 JSON");
        failures += Check(!usage::ParseUsageJson("{\"a\":", data), L"拒绝截断的 JSON");
        failures += Check(usage::ParseUsageJson("{}", data), L"接受空对象");
    }

    // 4. 时间解析
    {
        // 2026-08-17T09:30:00Z 对应的 Unix 纪元秒
        const time_t kExpected = 1786959000;
        time_t epoch = 0;
        failures += Check(timeutil::Iso8601ToEpoch("2026-08-17T09:30:00+00:00", epoch) &&
                              epoch == kExpected,
                          L"ISO8601 带 +00:00 偏移");
        failures += Check(timeutil::Iso8601ToEpoch("2026-08-17T09:30:00Z", epoch) &&
                              epoch == kExpected,
                          L"ISO8601 带 Z");
        failures += Check(timeutil::Iso8601ToEpoch("2026-08-17T10:30:00+01:00", epoch) &&
                              epoch == kExpected,
                          L"ISO8601 带 +01:00 偏移");
        failures += Check(timeutil::Iso8601ToEpoch("2026-08-17T09:30:00.123456Z", epoch) &&
                              epoch == kExpected,
                          L"ISO8601 带小数秒");
        failures += Check(!timeutil::Iso8601ToEpoch("", epoch), L"拒绝空时间串");
        failures += Check(!timeutil::Iso8601ToEpoch("nonsense", epoch), L"拒绝无效时间串");
    }

    // 5. 剩余时间格式，对齐 cship 的 format_remaining_secs
    {
        failures += Check(timeutil::FormatRemaining(45 * 60) == L"45m", L"45m");
        failures += Check(timeutil::FormatRemaining(4 * 3600 + 12 * 60) == L"4h12m", L"4h12m");
        failures += Check(timeutil::FormatRemaining(3 * 86400 + 2 * 3600) == L"3d2h", L"3d2h");
        failures += Check(timeutil::FormatRemaining(0) == L"0m", L"0m");
        failures += Check(timeutil::FormatTimeToReset(0, 1000) == L"?", L"重置时间未知显示 ?");
        failures += Check(timeutil::FormatTimeToReset(500, 1000) == L"now", L"已过期显示 now");
        failures += Check(timeutil::FormatTimeToReset(1000 + 6600, 1000) == L"1h50m", L"1h50m");
    }

    // 6. Google agy 本地快照与 statusLine 原始负载解析
    {
        const std::string agy_json = R"json({
            "updated_at": 1786959000,
            "plan_tier": "Pro",
            "model": {"id": "gemini-4-neon-high", "display_name": "Gemini 4 Neon (High)"},
            "cost": {"total_usd": 0.4213, "estimated": false},
            "quota": {
                "gemini-5h": {"remaining_fraction": 0.72, "reset_time": "2026-08-17T12:00:00Z", "reset_in_seconds": 9000},
                "gemini-weekly": {"remaining_fraction": 0.9378, "reset_time": "2026-08-24T07:50:32Z", "reset_in_seconds": 560580},
                "claude-5h": {"remaining_fraction": 0.40, "reset_in_seconds": 7200},
                "ai-credits": {"remaining_amount": 42}
            }
        })json";
        agy::Snapshot snap;
        failures += Check(agy::ParseSnapshotJson(agy_json, agy::Config{}, snap), L"agy 解析标准 statusLine 负载");
        failures += Check(snap.has_data && snap.plan_tier == L"Pro", L"agy plan_tier 解析");
        failures += Check(snap.model == L"Gemini 4 Neon (High)", L"agy 嵌套 model.display_name 解析");
        failures += Check(snap.has_cost && snap.cost_usd > 0.42, L"agy 嵌套 cost.total_usd 解析");
        failures += Check(snap.five_hour.present && snap.five_hour_bucket_id == L"gemini-5h",
                          L"agy 活跃 Gemini 模型优先选 gemini-5h");
        failures += Check(snap.five_hour.utilization > 27.9 && snap.five_hour.utilization < 28.1,
                          L"agy remaining_fraction=0.72 -> utilization=28%");
        failures += Check(snap.seven_day.present && snap.seven_day_bucket_id == L"gemini-weekly",
                          L"agy 自动选出 gemini-weekly");
        failures += Check(snap.buckets.size() == 4, L"agy 保留全部 4 个原始桶含 ai-credits");

        // 显式指定桶名覆盖
        agy::Config custom_cfg;
        custom_cfg.five_hour_bucket = L"claude-5h";
        agy::Snapshot snap_custom;
        failures += Check(agy::ParseSnapshotJson(agy_json, custom_cfg, snap_custom) &&
                              snap_custom.five_hour_bucket_id == L"claude-5h" &&
                              snap_custom.five_hour.utilization > 59.9 &&
                              snap_custom.five_hour.utilization < 60.1 &&
                              snap_custom.five_hour.resets_at == 1786959000 + 7200,
                          L"agy 指定 five_hour_bucket + reset_in_seconds 兜底");

        // Free 账号仅周配额（无 5h）
        const std::string free_json = R"({
            "updated_at": 1786959000,
            "plan_tier": "Free",
            "quota": {
                "gemini-weekly": {"remaining_fraction": 0.5, "reset_in_seconds": 300000}
            }
        })";
        agy::Snapshot snap_free;
        failures += Check(agy::ParseSnapshotJson(free_json, agy::Config{}, snap_free) &&
                              !snap_free.five_hour.present &&
                              snap_free.seven_day.present &&
                              snap_free.seven_day.utilization == 50.0,
                          L"agy Free 账号仅周配额时 five_hour 不置位");

        // Claude 模型自动匹配 3p-* 桶，且 1970-01-01T00:00:00Z 视为无倒计时 (resets_at=0)
        const std::string tp_json = R"json({
            "updated_at": 1796113624,
            "plan_tier": "Google AI Pro",
            "model": "Claude Opus 5.5 (Medium)",
            "quota": {
                "3p-5h": {"remaining_fraction": 1.0, "reset_time": "1970-01-01T00:00:00Z", "reset_in_seconds": 0},
                "3p-weekly": {"remaining_fraction": 0.55, "reset_time": "2026-12-07T08:08:58Z", "reset_in_seconds": 517313},
                "gemini-5h": {"remaining_fraction": 0.90, "reset_time": "2026-12-01T11:07:56Z", "reset_in_seconds": 9651},
                "gemini-weekly": {"remaining_fraction": 0.97, "reset_time": "2026-12-08T06:07:56Z", "reset_in_seconds": 596451}
            }
        })json";
        agy::Snapshot snap_tp;
        failures += Check(agy::ParseSnapshotJson(tp_json, agy::Config{}, snap_tp) &&
                              snap_tp.five_hour_bucket_id == L"3p-5h" &&
                              snap_tp.five_hour.utilization == 0.0 &&
                              snap_tp.five_hour.resets_at == 0 &&
                              snap_tp.seven_day_bucket_id == L"3p-weekly",
                          L"agy Claude 模型优先选 3p-* 桶且 1970-01-01 重置时间归一化为 0");
    }

    PrintLine(L"");
    if (failures == 0)
    {
        PrintLine(L"自检全部通过。");
        return 0;
    }
    wchar_t buffer[64]{};
    _snwprintf_s(buffer, _TRUNCATE, L"自检失败 %d 项。", failures);
    PrintLine(buffer);
    return 1;
}

int LiveFetch()
{
    PrintLine(L"凭据文件：" + usage::GetCredentialsPath());
    PrintLine(L"请求 https://api.anthropic.com/api/oauth/usage ...");
    PrintLine(L"");

    const usage::Result result = usage::Fetch(usage::ProviderConfig{});
    if (result.status != usage::Status::Ok)
    {
        PrintLine(L"取数失败：");
        PrintLine(result.message);
        return 1;
    }

    const time_t now = ::time(nullptr);
    PrintLine(FormatPeriod(L"5h    ", result.data.five_hour, now));
    PrintLine(FormatPeriod(L"7d    ", result.data.seven_day, now));
    PrintLine(FormatPeriod(L"7d Opus  ", result.data.seven_day_opus, now));
    PrintLine(FormatPeriod(L"7d Sonnet", result.data.seven_day_sonnet, now));

    if (result.data.extra.present)
    {
        wchar_t buffer[160]{};
        _snwprintf_s(buffer, _TRUNCATE,
                     L"额外用量: %s  %.1f%% ($%.0f / $%.0f)",
                     result.data.extra.enabled ? L"已开通" : L"未开通",
                     result.data.extra.utilization,
                     result.data.extra.used_credits,
                     result.data.extra.monthly_limit);
        PrintLine(buffer);
    }

    PrintLine(L"");
    PrintLine(L"任务栏上将显示：");
    wchar_t preview[128]{};
    _snwprintf_s(preview, _TRUNCATE, L"  5h  %.0f%% (%s)",
                 result.data.five_hour.utilization,
                 timeutil::FormatTimeToReset(result.data.five_hour.resets_at, now).c_str());
    PrintLine(preview);
    _snwprintf_s(preview, _TRUNCATE, L"  7d  %.0f%% (%s)",
                 result.data.seven_day.utilization,
                 timeutil::FormatTimeToReset(result.data.seven_day.resets_at, now).c_str());
    PrintLine(preview);
    return 0;
}

int LiveFetchAgy()
{
    const agy::Config cfg;
    PrintLine(L"AGY 快照文件：" + agy::ResolveSnapshotPath(cfg));
    PrintLine(L"");

    const agy::Snapshot snap = agy::LoadSnapshot(cfg);
    if (!snap.has_data)
    {
        PrintLine(L"读取失败：");
        PrintLine(snap.error);
        return 1;
    }

    const time_t now = ::time(nullptr);
    if (!snap.plan_tier.empty())
        PrintLine(L"订阅等级: " + snap.plan_tier);
    if (!snap.model.empty())
        PrintLine(L"最近模型: " + snap.model);
    PrintLine(FormatPeriod(L"AGY 5h", snap.five_hour, now));
    PrintLine(FormatPeriod(L"AGY 7d", snap.seven_day, now));
    PrintLine(L"");
    PrintLine(L"全部配额桶：");
    for (const agy::Bucket& b : snap.buckets)
    {
        std::wstring line = L"  " + b.id + L": ";
        if (b.has_fraction)
        {
            if (b.resets_at > 0 && now >= b.resets_at)
            {
                wchar_t pct[32]{};
                _snwprintf_s(pct, _TRUNCATE, L"已重置，等待刷新（上周期 %.1f%%）", b.utilization);
                line += pct;
            }
            else
            {
                wchar_t pct[32]{};
                _snwprintf_s(pct, _TRUNCATE, L"已用 %.1f%%", b.utilization);
                line += pct;
                if (b.resets_at != 0)
                    line += L" (" + timeutil::FormatTimeToReset(b.resets_at, now) + L")";
            }
        }
        if (b.has_amount)
        {
            if (b.has_fraction)
                line += L" · ";
            wchar_t amt[32]{};
            _snwprintf_s(amt, _TRUNCATE, L"剩余 %.0f", b.remaining_amount);
            line += amt;
        }
        PrintLine(line);
    }
    return 0;
}

}   // namespace

int wmain(int argc, wchar_t* argv[])
{
    if (argc > 1 && (std::wstring(argv[1]) == L"--selftest" || std::wstring(argv[1]) == L"-s"))
        return SelfTest();
    if (argc > 1 && std::wstring(argv[1]) == L"--agy")
        return LiveFetchAgy();
    return LiveFetch();
}
