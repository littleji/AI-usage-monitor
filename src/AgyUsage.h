/*
 * Google Antigravity CLI (agy) 本地额度快照的读取与解析。
 *
 * 数据来源：agy 官方的 statusLine 机制（~/.gemini/antigravity-cli/settings.json）。
 * 每次 agy 会话状态变化时，官方 CLI 会把包含 quota / agent_state / plan_tier /
 * model / cost 的 JSON 通过 stdin 喂给 statusLine 命令。本仓库的
 * claude-hook-status.exe（AgyStatusLine 模式）把其中的额度部分原子写入：
 *   <AGY_CONFIG_DIR 或 %USERPROFILE%\.gemini\antigravity-cli>\quota-snapshot.json
 *
 * 插件只读这份本地快照文件，不逆向私有接口、不读私密凭据、不产生额外网络请求。
 * 即使 agy 终端已关闭，任务栏仍继续展示最近一次快照并按 reset_time 本地倒计时。
 */
#pragma once

#include "UsageApi.h"

#include <ctime>
#include <string>
#include <vector>

namespace agy {

/** agy quota 字典里的单个配额桶 */
struct Bucket
{
    std::wstring id;                  /**< 原始桶名，如 "gemini-5h"、"gemini-weekly"、"ai-credits" */
    bool has_fraction{ false };       /**< 是否有 remaining_fraction */
    double utilization{ 0.0 };        /**< 已消耗百分比 0~100（由 1 - remaining_fraction 换算） */
    bool has_amount{ false };         /**< 是否有 remaining_amount（如 AI Credits 余量） */
    double remaining_amount{ 0.0 };
    time_t resets_at{ 0 };            /**< 重置的 Unix 纪元秒；0 表示未知 */
    int reset_in_seconds{ 0 };        /**< 原始 reset_in_seconds（用于窗口时长推断） */
    bool disabled{ false };
};

struct Config
{
    /** 快照文件路径；留空则用 <AGY_CONFIG_DIR 或 ~/.gemini/antigravity-cli>\quota-snapshot.json */
    std::wstring snapshot_path;
    /** 指定 5h 显示项优先使用的桶名（精确或子串匹配）；留空自动挑选 */
    std::wstring five_hour_bucket;
    /** 指定 7d 显示项优先使用的桶名（精确或子串匹配）；留空自动挑选 */
    std::wstring seven_day_bucket;
};

struct Snapshot
{
    bool has_data{ false };           /**< 是否至少解析出有效额度信息 */
    bool file_found{ false };         /**< 快照文件是否存在（演示模式也为 true） */
    time_t updated_at{ 0 };           /**< 快照写入的本地时间戳 */

    std::wstring plan_tier;           /**< 订阅等级，如 "Pro" / "Ultra" / "Free" */
    std::wstring model;               /**< 最近活跃会话使用的模型名 */
    std::wstring version;             /**< agy CLI 版本 */
    bool has_cost{ false };
    double cost_usd{ 0.0 };

    usage::Period five_hour;          /**< 映射到 5h 显示项的短周期窗口 */
    usage::Period seven_day;          /**< 映射到 7d 显示项的周周期窗口 */
    std::wstring five_hour_bucket_id; /**< 选中作为 5h 的桶名 */
    std::wstring seven_day_bucket_id; /**< 选中作为 7d 的桶名 */

    std::vector<Bucket> buckets;      /**< 全部原始配额桶，用于鼠标提示完整展示 */
    std::wstring error;               /**< 读取或解析失败时的中文说明 */
};

/** agy 配置目录：<AGY_CONFIG_DIR 或 %USERPROFILE%\.gemini\antigravity-cli> */
std::wstring GetConfigDir();

/** 默认额度快照文件路径 */
std::wstring GetDefaultSnapshotPath();

/** 生效的快照路径（优先 cfg.snapshot_path，空则回退默认路径） */
std::wstring ResolveSnapshotPath(const Config& cfg);

/**
 * 快速检查快照文件的修改时间+大小签名（只调一次 GetFileAttributesExW），
 * 便于 UI 线程每秒轮询时在文件未变化的情况下跳过磁盘读取与 JSON 解析。
 * 文件不存在时返回 false 且 out_stamp=0。
 */
bool TryGetSnapshotFileStamp(const Config& cfg, unsigned long long& out_stamp);

/** 读取并解析本地 agy 额度快照（支持 AGY_USAGE_MONITOR_DEMO="72,35" 演示模式） */
Snapshot LoadSnapshot(const Config& cfg = Config{});

/** 供单元测试 / 探针使用：解析一段 agy quota-snapshot 或原始 statusLine JSON */
bool ParseSnapshotJson(const std::string& json_text, const Config& cfg,
                       Snapshot& out, time_t fallback_updated_at = 0);

/** 把 agy::Snapshot 转成通用的 usage::Result（供 ProviderMode::Agy 复用） */
usage::Result ToUsageResult(const Snapshot& snap);

}   // namespace agy
