#include "pch.h"

#include "activity.h"

#include <dxgi1_2.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <cstdio>

namespace lcctl
{

std::optional<uint64_t> CpuTime() noexcept
{
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
    {
        return std::nullopt;
    }
    const auto ticks = [](const FILETIME& time) { return (uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime; };
    return ticks(kernel) + ticks(user);
}

// Only video decode engines of this process count, not a copy, a colour conversion or a player in another window.
// On old drivers, restricted accounts and systems with no counters, decoding must work all the same.
VideoEngines ReadVideoEngines() noexcept
try
{
    PDH_HQUERY query = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
    {
        return std::nullopt;
    }
    const auto close = wil::scope_exit([&] { PdhCloseQuery(query); });
    PDH_HCOUNTER counter = nullptr;
    if (PdhAddEnglishCounterW(query, LR"(\GPU Engine(*)\Running Time)", 0, &counter) != ERROR_SUCCESS ||
        PdhCollectQueryData(query) != ERROR_SUCCESS)
    {
        return std::nullopt;
    }
    DWORD bytes = 0;
    DWORD count = 0;
    if (PdhGetRawCounterArrayW(counter, &bytes, &count, nullptr) != PDH_MORE_DATA || !bytes)
    {
        return std::nullopt;
    }
    std::vector<BYTE> data(bytes);
    auto* items = reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(data.data());
    if (PdhGetRawCounterArrayW(counter, &bytes, &count, items) != ERROR_SUCCESS)
    {
        return std::nullopt;
    }

    wil::com_ptr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    {
        return std::nullopt;
    }
    std::vector<VideoEngine> engines;
    for (UINT index = 0;; ++index)
    {
        wil::com_ptr<IDXGIAdapter1> card;
        const HRESULT result = factory->EnumAdapters1(index, &card);
        if (result == DXGI_ERROR_NOT_FOUND)
        {
            break;
        }
        DXGI_ADAPTER_DESC1 description{};
        if (FAILED(result) || FAILED(card->GetDesc1(&description)))
        {
            return std::nullopt;
        }
        if (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
        {
            continue;
        }
        wchar_t prefix[80]{};
        const LUID id = description.AdapterLuid;
        swprintf_s(prefix, L"pid_%lu_luid_0x%08lX_0x%08lX_", GetCurrentProcessId(), static_cast<DWORD>(id.HighPart),
                   id.LowPart);
        for (DWORD i = 0; i < count; ++i)
        {
            const auto& item = items[i];
            const auto& value = item.RawValue;
            if (item.szName && _wcsnicmp(item.szName, prefix, wcslen(prefix)) == 0 &&
                wcsstr(item.szName, L"_engtype_VideoDecode") && value.FirstValue >= 0 &&
                (value.CStatus == PDH_CSTATUS_VALID_DATA || value.CStatus == PDH_CSTATUS_NEW_DATA))
            {
                engines.push_back({item.szName, description.Description, static_cast<uint64_t>(value.FirstValue)});
            }
        }
    }
    return engines;
}
catch (...)
{
    return std::nullopt;
}

// One measurement per stream: an earlier stream in the same process may already have used the same engine.
void ShowVideoEngines(const VideoEngines& before, const VideoEngines& after)
{
    if (!before || !after || after->empty())
    {
        wprintf(L"  video decode counters: unavailable\n");
        return;
    }
    bool active = false;
    for (const VideoEngine& engine : *after)
    {
        const auto old = std::ranges::find(*before, engine.instance, &VideoEngine::instance);
        if (engine.ticks > (old == before->end() ? 0 : old->ticks))
        {
            wprintf(L"  video decode activity: %ls\n", engine.adapter.c_str());
            active = true;
        }
    }
    if (!active)
    {
        wprintf(L"  video decode counters: no activity observed\n");
    }
}

} // namespace lcctl
