#include "UsageService.h"

#include <algorithm>
#include <cstring>

namespace usage {
namespace {

// 用量接口限流较紧，而任务栏上的倒计时是本地根据 resets_at 推算的、
// 每秒都会刷新，并不依赖请求频率。所以默认 5 分钟拉一次就足够，
// 百分比的滞后最多 5 分钟，却能大幅降低撞上 HTTP 429 的概率。
const int kMinRefreshInterval = 60;
const int kMaxRefreshInterval = 3600;

// 失败后的退避：第一次等 30 秒，逐次翻倍，最多 10 分钟。
const int kFirstRetryDelay = 30;
const int kMaxRetryDelay = 600;

/** 读取上次请求的时间戳（可能来自上一个进程）；没有记录时返回 0 */
time_t ReadLastFetchAt(const std::wstring& config_path)
{
    wchar_t buffer[32]{};
    const DWORD length = ::GetPrivateProfileStringW(L"general", L"last_fetch_at", L"0",
                                                     buffer, ARRAYSIZE(buffer), config_path.c_str());
    if (length == 0)
        return 0;
    return static_cast<time_t>(::_wtoi64(buffer));
}

void WriteLastFetchAt(const std::wstring& config_path, time_t value)
{
    wchar_t buffer[32]{};
    _snwprintf_s(buffer, _TRUNCATE, L"%lld", static_cast<long long>(value));
    ::WritePrivateProfileStringW(L"general", L"last_fetch_at", buffer, config_path.c_str());
}

}   // namespace

Service::Service()
{
    ::InitializeCriticalSection(&m_lock);
    m_stop_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_refresh_event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

Service::~Service()
{
    Stop();
    if (m_stop_event != nullptr)
        ::CloseHandle(m_stop_event);
    if (m_refresh_event != nullptr)
        ::CloseHandle(m_refresh_event);
    ::DeleteCriticalSection(&m_lock);
}

Service& Service::Instance()
{
    static Service instance;
    return instance;
}

void Service::LoadConfig(const std::wstring& config_dir)
{
    if (config_dir.empty())
        return;

    std::wstring path = config_dir;
    if (path.back() != L'\\' && path.back() != L'/')
        path += L'\\';
    path += L"ClaudeUsage.ini";

    const int interval = ::GetPrivateProfileIntW(L"general", L"refresh_interval",
                                                 GetRefreshInterval(), path.c_str());
    const int clamped = std::max(kMinRefreshInterval, std::min(kMaxRefreshInterval, interval));
    ::InterlockedExchange(&m_refresh_interval, clamped);

    // 把生效的配置写回，方便用户看到有哪些可调项
    wchar_t buffer[16]{};
    _snwprintf_s(buffer, _TRUNCATE, L"%d", clamped);
    ::WritePrivateProfileStringW(L"general", L"refresh_interval", buffer, path.c_str());

    // [provider] mode = auto|official|minimax|agy
    wchar_t mode_buf[32]{};
    ::GetPrivateProfileStringW(L"provider", L"mode", L"auto",
                                mode_buf, ARRAYSIZE(mode_buf), path.c_str());
    ProviderMode new_mode = ProviderMode::Auto;
    if (_wcsicmp(mode_buf, L"official") == 0) new_mode = ProviderMode::Official;
    else if (_wcsicmp(mode_buf, L"minimax") == 0) new_mode = ProviderMode::Minimax;
    else if (_wcsicmp(mode_buf, L"agy") == 0) new_mode = ProviderMode::Agy;
    ::WritePrivateProfileStringW(L"provider", L"mode", mode_buf, path.c_str());

    // [minimax] host = api.minimaxi.com（默认 www.minimaxi.com，抽不到 host 时兜底）
    //             token = <bearer>（留空时回退到 env var）
    wchar_t host_buf[256]{};
    ::GetPrivateProfileStringW(L"minimax", L"host", L"",
                                host_buf, ARRAYSIZE(host_buf), path.c_str());
    wchar_t token_buf[1024]{};
    ::GetPrivateProfileStringW(L"minimax", L"token", L"",
                                token_buf, ARRAYSIZE(token_buf), path.c_str());

    // [agy] snapshot_path / five_hour_bucket / seven_day_bucket（均留空走自动默认）
    wchar_t agy_path_buf[512]{};
    ::GetPrivateProfileStringW(L"agy", L"snapshot_path", L"",
                                agy_path_buf, ARRAYSIZE(agy_path_buf), path.c_str());
    wchar_t agy_5h_buf[128]{};
    ::GetPrivateProfileStringW(L"agy", L"five_hour_bucket", L"",
                                agy_5h_buf, ARRAYSIZE(agy_5h_buf), path.c_str());
    wchar_t agy_7d_buf[128]{};
    ::GetPrivateProfileStringW(L"agy", L"seven_day_bucket", L"",
                                agy_7d_buf, ARRAYSIZE(agy_7d_buf), path.c_str());

    {
        ::EnterCriticalSection(&m_lock);
        const bool mode_changed = (m_provider_cfg.mode != new_mode);
        m_config_path = path;
        m_provider_cfg.mode = new_mode;
        m_provider_cfg.minimax_host = host_buf;
        m_provider_cfg.minimax_token = token_buf;
        m_provider_cfg.agy_snapshot_path = agy_path_buf;
        m_provider_cfg.agy_five_hour_bucket = agy_5h_buf;
        m_provider_cfg.agy_seven_day_bucket = agy_7d_buf;
        if (mode_changed)
        {
            // 切换 provider 时清掉旧 provider 遗留的快照，避免新 provider 取数失败时继续展示旧源数据
            m_snapshot.has_data = false;
            m_snapshot.data = Data{};
            m_snapshot.last_error.clear();
            m_snapshot.base_url.clear();
        }
        ::LeaveCriticalSection(&m_lock);
    }
}

void Service::Start()
{
    if (::InterlockedCompareExchange(&m_started, 1, 0) != 0)
        return;   // 已经启动过
    if (m_stop_event == nullptr || m_refresh_event == nullptr)
        return;

    m_thread = ::CreateThread(nullptr, 0, &Service::ThreadProc, this, 0, nullptr);
    if (m_thread == nullptr)
        ::InterlockedExchange(&m_started, 0);
}

void Service::Stop()
{
    if (m_thread == nullptr)
        return;
    ::SetEvent(m_stop_event);
    ::WaitForSingleObject(m_thread, 10000);
    ::CloseHandle(m_thread);
    m_thread = nullptr;
    ::InterlockedExchange(&m_started, 0);
}

void Service::RequestRefresh()
{
    if (m_refresh_event != nullptr)
        ::SetEvent(m_refresh_event);
}

Snapshot Service::GetSnapshot() const
{
    ::EnterCriticalSection(&m_lock);
    Snapshot copy = m_snapshot;
    ::LeaveCriticalSection(&m_lock);
    return copy;
}

ProviderConfig Service::GetProviderConfig() const
{
    ::EnterCriticalSection(&m_lock);
    ProviderConfig copy = m_provider_cfg;
    ::LeaveCriticalSection(&m_lock);
    return copy;
}

std::wstring Service::GetConfigPath() const
{
    ::EnterCriticalSection(&m_lock);
    std::wstring copy = m_config_path;
    ::LeaveCriticalSection(&m_lock);
    return copy;
}

void Service::ReloadConfig()
{
    std::wstring dir = GetConfigPath();
    if (dir.empty())
        return;
    // 复用 LoadConfig 的读取逻辑——它已经把每个键写到 ini 里，
    // 但我们并不重新发现 config_dir，所以从 m_config_path 抽目录名传回去。
    while (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/')
        dir.pop_back();
    if (!dir.empty())
        dir.pop_back();
    LoadConfig(dir);
}

DWORD WINAPI Service::ThreadProc(LPVOID param)
{
    static_cast<Service*>(param)->Run();
    return 0;
}

int Service::FetchOnce()
{
    ::EnterCriticalSection(&m_lock);
    m_snapshot.fetching = true;
    ::LeaveCriticalSection(&m_lock);

    ProviderConfig cfg;
    {
        ::EnterCriticalSection(&m_lock);
        cfg = m_provider_cfg;
        ::LeaveCriticalSection(&m_lock);
    }

    Result result = Fetch(cfg);

    ::EnterCriticalSection(&m_lock);
    m_snapshot.fetching = false;
    m_snapshot.last_status = result.status;
    m_snapshot.base_url = result.base_url;
    if (result.status == Status::Ok)
    {
        m_snapshot.data = result.data;
        m_snapshot.has_data = true;
        m_snapshot.updated_at = ::time(nullptr);
        m_snapshot.last_error.clear();
    }
    else
    {
        // 保留上一次成功的数据继续显示，只在提示里说明当前取数失败
        m_snapshot.last_error = result.message;
    }
    ::LeaveCriticalSection(&m_lock);
    return result.retry_after;
}

void Service::Run()
{
    HANDLE wait_handles[2] = { m_stop_event, m_refresh_event };
    int retry_delay = kFirstRetryDelay;

    // 上一次请求可能发生在上一个进程里——频繁重启 TrafficMonitor，或者调试时反复跑
    // HostTest/Probe，都会让新进程一启动就立刻再发一次请求，几秒内就能连续撞上
    // HTTP 429。这里只在启动时补一次这个等待，把请求间隔的下限（kMinRefreshInterval）
    // 也套用到"进程刚启动"这个时刻上；跑起来之后的节奏仍由下面的 interval/退避控制。
    const std::wstring init_config_path = GetConfigPath();
    if (!init_config_path.empty() && GetProviderConfig().mode != ProviderMode::Agy)
    {
        const time_t last_fetch_at = ReadLastFetchAt(init_config_path);
        if (last_fetch_at > 0)
        {
            const time_t now = ::time(nullptr);
            const int elapsed = static_cast<int>(std::max<time_t>(0, now - last_fetch_at));
            const int wait_needed = kMinRefreshInterval - elapsed;
            if (wait_needed > 0)
            {
                const DWORD waited = ::WaitForSingleObject(m_stop_event,
                                                            static_cast<DWORD>(wait_needed) * 1000);
                if (waited == WAIT_OBJECT_0)
                    return;   // 等待期间收到停止信号，直接退出
            }
        }
    }

    for (;;)
    {
        const bool is_agy = (GetProviderConfig().mode == ProviderMode::Agy);
        const int retry_after = FetchOnce();
        const std::wstring cfg_path = GetConfigPath();
        if (!cfg_path.empty() && !is_agy)
            WriteLastFetchAt(cfg_path, ::time(nullptr));

        const int interval = is_agy ? 5 : GetRefreshInterval();
        int delay_seconds = interval;
        {
            ::EnterCriticalSection(&m_lock);
            const bool failed = (m_snapshot.last_status != Status::Ok);
            const bool third_party = (m_snapshot.last_status == Status::ThirdParty);
            ::LeaveCriticalSection(&m_lock);

            if (third_party)
            {
                // 三方模型场景：HTTP 调用已经在 Fetch() 里直接 return，不会真正
                // 出门。这里把下次重试拖到上限（1 小时），免得每 5 分钟白醒一次
                // 重新读环境变量。环境变量改了最多 1 小时后生效。
                delay_seconds = kMaxRefreshInterval;
            }
            else if (failed)
            {
                // 服务端明确给了 Retry-After 就照做（上限 1 天，防异常头导致毫秒溢出），否则用指数退避
                delay_seconds = (retry_after > 0)
                                    ? std::min(retry_after, 86400)
                                    : std::min(retry_delay, interval);
                retry_delay = std::min(retry_delay * 2, kMaxRetryDelay);
            }
            else
            {
                retry_delay = kFirstRetryDelay;
            }
        }

        const DWORD waited = ::WaitForMultipleObjects(2, wait_handles, FALSE,
                                                      static_cast<DWORD>(delay_seconds) * 1000);
        if (waited == WAIT_OBJECT_0)
            break;   // 收到停止信号
        // WAIT_OBJECT_0 + 1（手动刷新）和 WAIT_TIMEOUT 都直接进入下一轮取数
    }
}

}   // namespace usage
