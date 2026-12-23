#pragma once

// Diagnostics. The code runs inside other people's programs, so it never prints anything: messages go
// to Event Tracing for Windows, which costs next to nothing while nobody listens and also works in
// sandboxed processes. docs/troubleshooting.md explains how to record a trace.

namespace lc
{

enum class LogLevel : unsigned char
{
    Error = 2, // the values are those of TRACE_LEVEL_*
    Warning = 3,
    Info = 4,
    Verbose = 5,
};

void Log(LogLevel level, _Printf_format_string_ const char* format, ...) noexcept;

// Registers the event provider; called when the module is loaded and unloaded.
void StartLogging() noexcept;
void StopLogging() noexcept;

} // namespace lc
