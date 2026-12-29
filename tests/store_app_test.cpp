// Whether Store apps can use an installed LibreCodecs. The test is disabled because it needs one:
// tests/installation.ps1 runs it.

#include "pch.h"

#include "support/media.h"
#include "support/player.h"

#include <appmodel.h>
#include <gtest/gtest.h>

namespace lctest
{
namespace
{

#ifdef _M_X64

LONG WINAPI InboxOnly(HANDLE, AppPolicyMediaFoundationCodecLoading* policy)
{
    *policy = AppPolicyMediaFoundationCodecLoading_InboxOnly;
    return ERROR_SUCCESS;
}

// Media Foundation asks Windows what this process may load. For a Store app, the answer is: what is part of Windows, or
// on the lists of the user. This gives the same answer to us, without a package that would have to be installed.
void ObeyTheRulesForStoreApps()
{
    const HMODULE module = GetModuleHandleW(L"kernelbase.dll");
    auto* function = reinterpret_cast<uint8_t*>(GetProcAddress(module, "AppPolicyGetMediaFoundationCodecLoading"));
    THROW_LAST_ERROR_IF_NULL(function);
    uint8_t jump[] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0}; // mov rax, <address>; jmp rax
    const auto target = &InboxOnly;
    memcpy(jump + 2, &target, sizeof(target));
    DWORD protection = 0;
    THROW_IF_WIN32_BOOL_FALSE(VirtualProtect(function, sizeof(jump), PAGE_EXECUTE_READWRITE, &protection));
    memcpy(function, jump, sizeof(jump));
    THROW_IF_WIN32_BOOL_FALSE(VirtualProtect(function, sizeof(jump), protection, &protection));
    FlushInstructionCache(GetCurrentProcess(), function, sizeof(jump));
}

TEST(StoreApp, DISABLED_PlaysWhatWindowsCannot)
{
    MFTUnregisterLocal(nullptr); // only what is installed counts
    HideInstalledLibrary(false);
    ObeyTheRulesForStoreApps();
    for (const char* name :
         {"hevc-main10-hdr.mp4", "av1-main.mp4", "av2-main10.mp4", "prores-422hq.mov", "sorenson.flv", "mpeg2-422.mxf",
          "h264-422-10.mp4", "h264-422-10.avi", "ffv1.mkv", "subtitles.mp4"})
    {
        const Playback playback = Play(MediaPath(name), false);
        EXPECT_HRESULT_SUCCEEDED(playback.result) << name;
        EXPECT_GT(playback.pictures, 1) << name;
    }
    // The decoder of Windows for Opus refuses surround sound, and the engine does not ask for another one.
    const Playback film = Play(MediaPath("movie-av1-opus.webm"), false);
    EXPECT_HRESULT_SUCCEEDED(film.result);
    EXPECT_TRUE(film.hasAudio);
}

#endif

} // namespace
} // namespace lctest
