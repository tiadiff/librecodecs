#include "pch.h"

#include "activity.h"
#include "codecs/codec_table.h"
#include "commands.h"
#include "setup/registration.h"

#include <mfreadwrite.h>
#include <wincodec.h>

#include <chrono>
#include <cstdio>

namespace lcctl
{
namespace
{

using lc::MediaKind;

std::wstring NameOf(MediaKind kind, const GUID& subtype)
{
    if (const lc::Subtype* known = lc::FindSubtype(kind, subtype))
    {
        const std::string_view name = known->codec->displayName;
        return {name.begin(), name.end()};
    }
    // Some sources decode on their own.
    if (const auto uncompressed = lc::OutputSubtypes(kind);
        std::ranges::find(uncompressed, subtype) != uncompressed.end())
    {
        return L"uncompressed";
    }
    wchar_t text[39];
    StringFromGUID2(subtype, text, ARRAYSIZE(text));
    return text;
}

std::wstring Describe(IMFMediaType* type)
{
    GUID major{};
    GUID subtype{};
    type->GetMajorType(&major);
    type->GetGUID(MF_MT_SUBTYPE, &subtype);
    wchar_t text[64] = {};
    if (major == MFMediaType_Video)
    {
        UINT32 width = 0;
        UINT32 height = 0;
        MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height);
        // The frames may have padding that is not meant to be seen.
        MFVideoArea visible{};
        if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&visible), sizeof(visible),
                                    nullptr)))
        {
            width = visible.Area.cx;
            height = visible.Area.cy;
        }
        swprintf_s(text, L", %ux%u", width, height);
        return L"video, " + NameOf(MediaKind::Video, subtype) + text;
    }
    if (major == MFMediaType_Audio)
    {
        swprintf_s(text, L", %u Hz, %u channels", MFGetAttributeUINT32(type, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0),
                   MFGetAttributeUINT32(type, MF_MT_AUDIO_NUM_CHANNELS, 0));
        return L"audio, " + NameOf(MediaKind::Audio, subtype) + text;
    }
    return L"other data";
}

wil::com_ptr<IMFDXGIDeviceManager> CreateDeviceManager()
{
    wil::com_ptr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, device.put(), nullptr, nullptr)))
    {
        return nullptr;
    }
    device.query<ID3D11Multithread>()->SetMultithreadProtected(TRUE);
    UINT token = 0;
    wil::com_ptr<IMFDXGIDeviceManager> manager;
    THROW_IF_FAILED(MFCreateDXGIDeviceManager(&token, &manager));
    THROW_IF_FAILED(manager->ResetDevice(device.get(), token));
    return manager;
}

// Asks for uncompressed data; the source reader then looks for a decoder like any application.
HRESULT SelectDecoder(IMFSourceReader* reader, DWORD stream, const GUID& major, bool p010)
{
    const std::vector<GUID> formats = major == MFMediaType_Video
                                          ? (p010 ? std::vector<GUID>{MFVideoFormat_P010}
                                                  : std::vector<GUID>{MFVideoFormat_NV12, MFVideoFormat_P010,
                                                                      MFVideoFormat_YUY2, MFVideoFormat_RGB32})
                                          : std::vector<GUID>{MFAudioFormat_Float, MFAudioFormat_PCM};
    HRESULT result = E_FAIL;
    for (const GUID& format : formats)
    {
        wil::com_ptr<IMFMediaType> wanted;
        THROW_IF_FAILED(MFCreateMediaType(&wanted));
        THROW_IF_FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, major));
        THROW_IF_FAILED(wanted->SetGUID(MF_MT_SUBTYPE, format));
        result = reader->SetCurrentMediaType(stream, nullptr, wanted.get());
        if (SUCCEEDED(result))
        {
            break;
        }
    }
    return result;
}

struct Decoded
{
    HRESULT result = S_OK;
    size_t samples = 0;
    bool onGpu = false;
    size_t textures = 0;
    LONGLONG length = 0; // of all samples together
    double seconds = 0;  // it has taken to decode them
};

Decoded DecodeAll(IMFSourceReader* reader, DWORD stream)
{
    THROW_IF_FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    THROW_IF_FAILED(reader->SetStreamSelection(stream, TRUE));
    // Back to the beginning after the stream before. The other way round, the MP4 source of Windows would
    // continue with whatever frame comes next, and everything up to the next key frame would be missing.
    PROPVARIANT position{};
    position.vt = VT_I8;
    LOG_IF_FAILED(reader->SetCurrentPosition(GUID_NULL, position));

    Decoded decoded;
    const auto start = std::chrono::steady_clock::now();
    for (;;)
    {
        DWORD flags = 0;
        LONGLONG time = 0;
        wil::com_ptr<IMFSample> sample;
        decoded.result = reader->ReadSample(stream, 0, nullptr, &flags, &time, &sample);
        if (FAILED(decoded.result) || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
        {
            break;
        }
        if (sample)
        {
            LONGLONG duration = 0;
            sample->GetSampleDuration(&duration);
            decoded.length += duration;
            ++decoded.samples;
            wil::com_ptr<IMFMediaBuffer> buffer;
            THROW_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
            decoded.onGpu = buffer.try_query<IMFDXGIBuffer>() != nullptr;
            decoded.textures += decoded.onGpu;
        }
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    decoded.seconds = std::max(elapsed.count(), 1e-6);
    return decoded;
}

const wchar_t* OutputOf(IMFSourceReader* reader, DWORD stream) noexcept
{
    wil::com_ptr<IMFMediaType> type;
    GUID subtype{};
    if (FAILED(reader->GetCurrentMediaType(stream, &type)) || FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
    {
        return L"unknown";
    }
    if (subtype == MFVideoFormat_NV12)
    {
        return L"NV12";
    }
    if (subtype == MFVideoFormat_P010)
    {
        return L"P010";
    }
    if (subtype == MFVideoFormat_YUY2)
    {
        return L"YUY2";
    }
    return subtype == MFVideoFormat_RGB32 ? L"RGB32" : L"other";
}

bool ProbeStream(IMFSourceReader* reader, DWORD stream, IMFMediaType* type, bool details, bool p010)
{
    GUID major{};
    THROW_IF_FAILED(type->GetMajorType(&major));
    const bool wantsP010 = p010 && major == MFMediaType_Video;
    constexpr const wchar_t* kNoP010 =
        L"  cannot request P010: 0x%08lX. The graphics card may not have it: try --cpu\n";
    if (const HRESULT result = SelectDecoder(reader, stream, major, p010); FAILED(result))
    {
        wprintf(wantsP010 ? kNoP010 : L"  no decoder: 0x%08lX\n", result);
        GUID subtype{};
        if (major == MFMediaType_Audio && SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) &&
            subtype == MFAudioFormat_Opus && MFGetAttributeUINT32(type, MF_MT_AUDIO_NUM_CHANNELS, 0) > 2)
        {
            UINT32 size = 0;
            const HRESULT header = type->GetBlobSize(MF_MT_USER_DATA, &size);
            if (header == MF_E_ATTRIBUTENOTFOUND || (SUCCEEDED(header) && size == 0))
            {
                wprintf(L"  The media source did not pass the OpusHead channel map to the decoder.\n"
                        L"  For Ogg, try copying the audio to Matroska (.mka) without re-encoding it.\n");
            }
        }
        return false;
    }
    const bool measure = details && major == MFMediaType_Video;
    const auto enginesBefore = measure ? ReadVideoEngines() : std::nullopt;
    const auto cpuBefore = measure ? CpuTime() : std::nullopt;
    const Decoded decoded = DecodeAll(reader, stream);
    const auto cpuAfter = measure ? CpuTime() : std::nullopt;
    if (wantsP010 && decoded.samples == 0 && decoded.result == MF_E_INVALIDMEDIATYPE)
    {
        // The reader only introduces the decoder to the graphics card now. The one in software of Windows Server 2022,
        // for example, has no textures with 10 bits.
        wprintf(kNoP010, decoded.result);
        return false;
    }
    if (FAILED(decoded.result) || decoded.samples == 0)
    {
        wprintf(L"  decoding failed after %zu samples: 0x%08lX\n", decoded.samples, decoded.result);
        return false;
    }
    if (major == MFMediaType_Video)
    {
        wprintf(L"  %zu frames in %.2f s: %.0f frames per second, delivered in %ls memory\n", decoded.samples,
                decoded.seconds, static_cast<double>(decoded.samples) / decoded.seconds,
                decoded.onGpu ? L"video" : L"system");
        if (details)
        {
            wprintf(L"  final output format: %ls\n", OutputOf(reader, stream));
            wprintf(L"  output frames: %zu video memory, %zu system memory\n", decoded.textures,
                    decoded.samples - decoded.textures);
            if (cpuBefore && cpuAfter && *cpuAfter > *cpuBefore)
            {
                const double milliseconds = static_cast<double>(*cpuAfter - *cpuBefore) / 10'000;
                wprintf(L"  CPU work: %.2f ms per frame (all threads)\n",
                        milliseconds / static_cast<double>(decoded.samples));
            }
            else
            {
                wprintf(L"  CPU work: unavailable or below timer resolution\n");
            }
            ShowVideoEngines(enginesBefore, ReadVideoEngines());
        }
    }
    else
    {
        const double length = static_cast<double>(decoded.length) / lc::kTicksPerSecond;
        wprintf(L"  %.2f s of sound in %.2f s: %.0f times as fast as playback\n", length, decoded.seconds,
                length / decoded.seconds);
    }
    return true;
}

// Pictures are opened by another part of Windows. Returns nothing when the file is none.
std::optional<bool> ProbePicture(const std::wstring& file)
{
    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    wil::com_ptr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                  &decoder)))
    {
        return std::nullopt;
    }
    const auto start = std::chrono::steady_clock::now();
    wil::com_ptr<IWICBitmapFrameDecode> frame;
    THROW_IF_FAILED(decoder->GetFrame(0, &frame));
    UINT width = 0;
    UINT height = 0;
    THROW_IF_FAILED(frame->GetSize(&width, &height));
    wil::com_ptr<IWICBitmapDecoderInfo> info;
    wchar_t name[128] = {};
    UINT length = 0;
    if (SUCCEEDED(decoder->GetDecoderInfo(&info)))
    {
        info->GetFriendlyName(ARRAYSIZE(name), name, &length);
    }
    wprintf(L"Picture, %ux%u, %ls\n", width, height, name);

    wil::com_ptr<IWICBitmapSource> pixels;
    THROW_IF_FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.get(), &pixels));
    const uint64_t size = uint64_t{4} * width * height;
    THROW_HR_IF(WINCODEC_ERR_IMAGESIZEOUTOFRANGE, size > UINT_MAX);
    std::vector<BYTE> buffer(static_cast<size_t>(size));
    if (const HRESULT result = pixels->CopyPixels(nullptr, 4 * width, static_cast<UINT>(size), buffer.data());
        FAILED(result))
    {
        wprintf(L"  decoding failed: 0x%08lX\n", result);
        return false;
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    wprintf(L"  decoded in %.2f s\n", elapsed.count());
    return true;
}

} // namespace

int Probe(Arguments arguments)
{
    const bool cpuOnly = TakeFlag(arguments, L"--cpu");
    const bool details = TakeFlag(arguments, L"--details");
    const bool p010 = TakeFlag(arguments, L"--p010");
    const std::wstring file(TakeValue(arguments, L"file"));
    ExpectNoMore(arguments);

    if (const auto picture = ProbePicture(file))
    {
        return *picture ? 0 : 1;
    }

    wil::com_ptr<IMFAttributes> attributes;
    THROW_IF_FAILED(MFCreateAttributes(&attributes, 1));
    if (const auto manager = cpuOnly ? nullptr : CreateDeviceManager())
    {
        THROW_IF_FAILED(attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, manager.get()));
    }
    wil::com_ptr<IMFSourceReader> reader;
    const HRESULT opened = MFCreateSourceReaderFromURL(file.c_str(), attributes.get(), &reader);
    if (FAILED(opened))
    {
        fwprintf(stderr, L"The file cannot be opened: 0x%08lX\n", opened);
        return 1;
    }

    bool success = true;
    for (DWORD stream = 0;; ++stream)
    {
        wil::com_ptr<IMFMediaType> type;
        const HRESULT result = reader->GetNativeMediaType(stream, 0, &type);
        if (result == MF_E_INVALIDSTREAMNUMBER)
        {
            if (stream == 0)
            {
                fwprintf(stderr, L"Windows opens this file itself, but has no name for what is in it.\n");
                success = false;
            }
            break;
        }
        THROW_IF_FAILED(result);
        wprintf(L"Stream %lu: %ls\n", stream, Describe(type.get()).c_str());
        GUID major{};
        THROW_IF_FAILED(type->GetMajorType(&major));
        if (major == MFMediaType_Video || major == MFMediaType_Audio)
        {
            success = ProbeStream(reader.get(), stream, type.get(), details, p010) && success;
        }
    }
    return success ? 0 : 1;
}

} // namespace lcctl
