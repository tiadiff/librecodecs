#pragma once

// Helpers shared by the tests: Media Foundation with the decoders of librecodecs.dll registered for this
// process only, and simple ways to read files through it.

#include "common/ffmpeg.h"

#include <mfreadwrite.h>

#include <filesystem>
#include <functional>

namespace lctest
{

std::filesystem::path MediaPath(const std::string& name);
std::vector<uint8_t> ReadFile(const std::filesystem::path& path);
std::string Md5(std::span<const uint8_t> data);

// The checksums in the .framemd5 file next to a sample.
std::vector<std::string> ReadChecksums(const std::string& name);

// Creates a component of librecodecs.dll without looking at the registry.
wil::com_ptr<IUnknown> CreateComponent(const GUID& clsid);

template <typename T>
wil::com_ptr<T> CreateComponent(const GUID& clsid)
{
    return CreateComponent(clsid).query<T>();
}

// What Windows asks a library for when somebody wants one of its components.
wil::com_ptr<IClassFactory> GetFactory(const GUID& clsid);

// Opens a file with the media source of LibreCodecs, or asks whether it would come to the rescue of Windows. Most
// players allow everybody to open a file, whatever its name is, and others do not.
HRESULT OpenWithOurSource(IMFByteStream* stream, const wchar_t* url, IMFMediaSource** source, bool onlyRescue = false,
                          bool isNameFree = false);
wil::com_ptr<IMFByteStream> OpenFile(const std::filesystem::path& path);
wil::com_ptr<IMFByteStream> StreamFromMemory(std::span<const uint8_t> data);

// The same data from something that says more or less about what it can do, like the network.
wil::com_ptr<IMFByteStream> ChangeCapabilities(IMFByteStream* stream, DWORD added, DWORD removed = 0);

// Hides an installed LibreCodecs from this process, or shows it again. It has the same names and identifiers as the
// library under test, and Windows takes it for some files although the other one is registered as well.
void HideInstalledLibrary(bool hide);

// Whether LibreCodecs takes a file from Windows.
bool IsTaken(std::span<const uint8_t> file, const wchar_t* url, bool isNameFree = false);

// A film from a DVD with nothing at its end, so that it is long enough for Windows.
std::vector<uint8_t> ReadLongDvd(const std::string& name);

// The same with nothing before its first subtitle.
std::vector<uint8_t> ReadSilentDvd(const std::string& name);

// Waits for the next event of a media source or one of its streams. Throws after 30 seconds.
wil::com_ptr<IMFMediaEvent> NextEvent(IMFMediaEventGenerator* generator);

// A device for GPU decoding, or null on a computer without one. A low feature level makes it as limited as an old one.
wil::com_ptr<IMFDXGIDeviceManager> CreateDeviceManager(D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0);

wil::com_ptr<IMFDXGIDeviceManager> CreateDeviceManager(ID3D11Device* device);

// Every graphics card of the computer, and the one that Windows imitates if that is wanted. Only real ones know video.
std::vector<wil::com_ptr<ID3D11Device>> GraphicsCards(bool withImitation = false);

// Whether the device can hold pictures of a format.
bool SupportsTextures(IMFDXGIDeviceManager* manager, const GUID& subtype);

struct ReaderOptions
{
    bool ourSource = false;
    IMFDXGIDeviceManager* deviceManager = nullptr;
};
wil::com_ptr<IMFSourceReader> OpenReader(const std::filesystem::path& path, const ReaderOptions& options = {});

wil::com_ptr<IMFMediaType> MakeType(const GUID& major, const GUID& subtype);

struct Picture
{
    LONGLONG time = 0;
    LONGLONG duration = 0;
    std::vector<uint8_t> data; // without padding between the rows
    bool fromGpu = false;
};

struct Video
{
    GUID subtype{};
    UINT32 width = 0;
    UINT32 height = 0;
    wil::com_ptr<IMFMediaType> type; // of the last picture
    std::vector<Picture> pictures;
};

// Decodes the first video stream to the given format.
Video DecodeVideo(IMFSourceReader* reader, const GUID& subtype);

struct Sound
{
    UINT32 sampleRate = 0;
    UINT32 channels = 0;
    UINT32 channelMask = 0;
    LONGLONG start = 0;
    LONGLONG end = 0;
    std::vector<float> samples; // interleaved
};

// Decodes the first audio stream to 32-bit float.
Sound DecodeAudio(IMFSourceReader* reader);

// Whether everything a type says is also true for a later one, which may say more.
bool IsStillRight(IMFMediaType* before, IMFMediaType* now);

// Feeds a decoder by hand, the way the media pipeline does, and collects what comes out.
class TransformRunner
{
public:
    // Selects the first output type with the given subtype and number of channels, if they matter.
    TransformRunner(wil::com_ptr<IMFTransform> transform, IMFMediaType* inputType,
                    const GUID& outputSubtype = GUID_NULL, UINT32 channels = 0);

    // Passes a sample on after collecting what is still waiting.
    void Send(IMFSample* sample);
    void Drain();
    void Flush();

    IMFTransform* Transform() const noexcept { return m_transform.get(); }
    std::vector<wil::com_ptr<IMFSample>> samples;
    int announcements = 0; // how often the decoder has asked to select a type again
    int formatChanges = 0; // how often the one before was wrong

private:
    void SelectOutputType();
    void Collect();

    wil::com_ptr<IMFTransform> m_transform;
    wil::com_ptr<IMFMediaType> m_outputType;
    GUID m_outputSubtype;
    UINT32 m_channels;
};

// The compressed samples of a stream, and their type.
struct CompressedStream
{
    wil::com_ptr<IMFMediaType> type;
    std::vector<wil::com_ptr<IMFSample>> samples;
};
CompressedStream ReadCompressed(IMFSourceReader* reader, DWORD stream);

// Shows the pictures of a film as they come from our decoder. Those of a graphics card are still there. For a player
// that is late, a share of those that no other refers to is left out.
void ForEachFrame(const CompressedStream& stream, ID3D11Device* device,
                  const std::function<void(const AVFrame&)>& visit, double leftOut = 0);
void ForEachFrame(const std::filesystem::path& path, ID3D11Device* device,
                  const std::function<void(const AVFrame&)>& visit);

std::vector<uint8_t> Contents(IMFSample* sample);
wil::com_ptr<IMFSample> MakeSample(std::span<const uint8_t> data);

// Brings an uncompressed picture to the layout of NV12, so that different ones can be compared. RGB is
// converted with the matrix for HD video. In an interlaced picture, each field has its own rows of chroma.
std::vector<uint8_t> ToNv12(IMFMediaType* type, std::span<const uint8_t> data, bool interlaced = false);

// The numbers of one component of a picture in system memory, wherever its layout has them.
std::vector<uint16_t> NumbersOf(const AVFrame& frame, int component);

// Peak signal-to-noise ratio of 8-bit data, in decibels; 100 for identical data.
double Psnr(std::span<const uint8_t> first, std::span<const uint8_t> second);

} // namespace lctest
