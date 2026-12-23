#pragma once

// The decoders as a service for Store apps.
//
// Windows loads decoders into the process of a Store app only when they come from Microsoft. Everybody
// else may offer them through an app package (packaging/msix): Windows then starts the package's
// background task in a sandboxed process of its own and connects the media pipeline of the app to it.

#include <activation.h>

namespace lc
{

inline constexpr wchar_t kDecoderServiceClass[] = L"LibreCodecs.DecoderService";

// The names of the app services in the package manifest.
inline constexpr wchar_t kVideoServiceName[] = L"librecodecs.video";
inline constexpr wchar_t kAudioServiceName[] = L"librecodecs.audio";

HRESULT CreateDecoderServiceFactory(IActivationFactory** factory) noexcept;
bool DecoderServiceCanUnload() noexcept;

} // namespace lc
