#include "pch.h"

#include "common/log.h"

#include <TraceLoggingProvider.h>
#include <winmeta.h>

#include <cstdarg>
#include <cstdio>

// {01029A73-A491-414E-981E-FF53586D6282}
TRACELOGGING_DEFINE_PROVIDER(g_provider, "LibreCodecs",
                             (0x01029a73, 0xa491, 0x414e, 0x98, 0x1e, 0xff, 0x53, 0x58, 0x6d, 0x62, 0x82));

namespace lc
{

void StartLogging() noexcept
{
    TraceLoggingRegister(g_provider);
}

void StopLogging() noexcept
{
    TraceLoggingUnregister(g_provider);
}

void Log(LogLevel level, const char* format, ...) noexcept
{
    const bool traced = TraceLoggingProviderEnabled(g_provider, static_cast<UCHAR>(level), 0);
    const bool debugged = level <= LogLevel::Info && IsDebuggerPresent();
    if (!traced && !debugged)
    {
        return;
    }

    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);

    // The level of a TraceLogging event has to be a compile-time constant.
    switch (level)
    {
    case LogLevel::Error:
        TraceLoggingWrite(g_provider, "Message", TraceLoggingLevel(WINEVENT_LEVEL_ERROR), TraceLoggingString(text));
        break;
    case LogLevel::Warning:
        TraceLoggingWrite(g_provider, "Message", TraceLoggingLevel(WINEVENT_LEVEL_WARNING), TraceLoggingString(text));
        break;
    case LogLevel::Info:
        TraceLoggingWrite(g_provider, "Message", TraceLoggingLevel(WINEVENT_LEVEL_INFO), TraceLoggingString(text));
        break;
    case LogLevel::Verbose:
        TraceLoggingWrite(g_provider, "Message", TraceLoggingLevel(WINEVENT_LEVEL_VERBOSE), TraceLoggingString(text));
        break;
    }

    if (debugged)
    {
        OutputDebugStringA("LibreCodecs: ");
        OutputDebugStringA(text);
        OutputDebugStringA("\n");
    }
}

} // namespace lc
