#include "pch.h"

#include "commands.h"
#include "schedule.h"
#include "setup/registration.h"
#include "setup/support.h"
#include "store_apps.h"

#include <cstdio>

namespace lcctl
{
namespace
{

using lc::MediaKind;

// What people ask for. All other formats are only shown on request.
constexpr std::string_view kCommonFormats[] = {
    "hevc",      "av1",   "vp9",    "vp8",   "vvc",      "mpeg2",   "mpeg1",  "h264",     "mpeg4",
    "msmpeg4v3", "h263",  "prores", "dnxhd", "cineform", "ffv1",    "theora", "flv1",     "vp6f",
    "rv40",      "mjpeg", "dv",     "ac3",   "eac3",     "truehd",  "dts",    "vorbis",   "opus",
    "flac",      "alac",  "aac",    "mp3",   "ape",      "wavpack", "tta",    "dsd_lsbf", "speex",
};

bool IsCommon(std::string_view id)
{
    return std::ranges::find(kCommonFormats, id) != std::ranges::end(kCommonFormats);
}

std::wstring ToText(const SYSTEMTIME& time)
{
    wchar_t date[64] = {};
    wchar_t clock[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &time, nullptr, date, ARRAYSIZE(date), nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &time, nullptr, clock, ARRAYSIZE(clock));
    return std::wstring(date) + L" " + clock;
}

std::wstring DescribeUpdates()
{
    const auto schedule = ReadUpdateSchedule();
    if (!schedule || !schedule->isActive)
    {
        return L"only with \"lcctl update\"";
    }
    if (!schedule->lastTime)
    {
        return L"automatic";
    }
    const std::wstring lastTime = ToText(*schedule->lastTime);
    if (schedule->lastResult == S_OK)
    {
        return L"automatic, last check " + lastTime;
    }
    return L"automatic, but the last check has failed, " + lastTime + L": " + DescribeError(schedule->lastResult);
}

void ShowInstallation()
{
    const auto user = lc::RegisteredLibrary(lc::Scope::CurrentUser);
    const auto machine = lc::RegisteredLibrary(lc::Scope::AllUsers);
    if (user)
    {
        wprintf(L"%-20ls %ls\n", L"Installed for you", user->c_str());
    }
    if (machine)
    {
        wprintf(L"%-20ls %ls\n", L"Installed for all", machine->c_str());
    }
    if (!user && !machine)
    {
        wprintf(L"%ls is not installed.\n", kProductName);
        return;
    }
    wprintf(L"%-20ls %ls\n", L"Store apps",
            !machine                  ? L"need an installation for all users"
            : AreStoreAppsSupported() ? L"supported"
                                      : L"not set up for you yet, run lcctl install");
    wprintf(L"%-20ls %ls\n", L"Updates", DescribeUpdates().c_str());
    wprintf(L"%-20ls %ls\n", L"HEIC and AVIF",
            HeifExtensionBlocksPictures() ? L"blocked by the HEIF Image Extensions of Microsoft" : L"supported");
    wprintf(L"%-20ls %ls\n", L"Other pictures",
            L"raw photos, JPEG XL, Photoshop, Illustrator, GIMP, SVG, DICOM, OpenEXR and many more");
}

void ShowFormats(MediaKind kind, bool all)
{
    wprintf(L"\n%-36ls %ls\n", kind == MediaKind::Video ? L"VIDEO" : L"AUDIO", L"DECODER");
    for (const lc::Codec& codec : lc::Codecs())
    {
        if (codec.kind == kind && (all || IsCommon(codec.id)))
        {
            const std::optional<lc::DecoderInfo> decoder = lc::FindActiveDecoder(codec);
            wprintf(L"%-36hs %ls\n", codec.displayName, decoder ? decoder->name.c_str() : L"-");
        }
    }
}

void ShowGpus()
{
    wprintf(L"\nGPU DECODING\n");
    for (const lc::GpuSupport& gpu : lc::QueryGpuSupport())
    {
        std::string formats;
        for (const std::string& format : gpu.formats)
        {
            formats += (formats.empty() ? "" : ", ") + format;
        }
        wprintf(L"%-36ls %hs\n", gpu.adapter.c_str(), formats.empty() ? "-" : formats.c_str());
    }
}

} // namespace

int ShowStatus(Arguments arguments)
{
    const bool all = TakeFlag(arguments, L"--all");
    ExpectNoMore(arguments);
    ShowInstallation();
    ShowFormats(MediaKind::Video, all);
    ShowFormats(MediaKind::Audio, all);
    if (!all)
    {
        wprintf(L"\nThese are the common formats; lcctl status --all shows all %zu.\n", lc::Codecs().size());
    }
    ShowGpus();
    return 0;
}

} // namespace lcctl
