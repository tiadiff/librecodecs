#include "pch.h"

#include "support/media.h"
#include "codecs/codec_table.h"
#include "codecs/video_decoder.h"
#include "common/guids.h"
#include "setup/registration.h"
#include "setup/support.h"

#include <bcrypt.h>
#include <gtest/gtest.h>
#include <mfreadwrite.h>
#include <psapi.h>
#include <shlwapi.h>

#include <cmath>
#include <fstream>

namespace lctest
{
namespace
{

HMODULE Library()
{
    static const HMODULE module = [] {
        const HMODULE loaded = LoadLibraryExW(LC_TEST_LIBRARY, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        THROW_LAST_ERROR_IF_NULL(loaded);
        return loaded;
    }();
    return module;
}

// For the same names as on a computer where LibreCodecs is installed.
void RegisterDecoder(const GUID& clsid, const GUID& category, lc::MediaKind kind, const wchar_t* name)
{
    static const std::vector<lc::Subtype> subtypes = lc::SubtypesToAdd();
    std::vector<MFT_REGISTER_TYPE_INFO> inputs;
    for (const GUID& subtype : lc::InputSubtypes(kind, subtypes))
    {
        inputs.push_back({lc::MajorType(kind), subtype});
    }
    THROW_IF_FAILED(MFTRegisterLocal(GetFactory(clsid).get(), category, name, MFT_ENUM_FLAG_SYNCMFT,
                                     static_cast<UINT32>(inputs.size()), inputs.data(), 0, nullptr));
}

// Another copy of the library in this process, such as an installed one, or nothing.
std::filesystem::path OtherCopy()
{
    const std::filesystem::path tested = LC_TEST_LIBRARY;
    std::vector<HMODULE> modules(4096);
    DWORD size = 0;
    const auto bytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
    if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), bytes, &size))
    {
        return {};
    }
    modules.resize(std::min<size_t>(modules.size(), size / sizeof(HMODULE)));
    for (const HMODULE module : modules)
    {
        wchar_t name[MAX_PATH] = {};
        if (GetModuleFileNameW(module, name, ARRAYSIZE(name)) == 0)
        {
            continue;
        }
        const std::filesystem::path path = name;
        std::error_code error;
        if (_wcsicmp(path.filename().c_str(), tested.filename().c_str()) == 0 && !equivalent(path, tested, error))
        {
            return path;
        }
    }
    return {};
}

// Whoever asks Windows for a component by its identifier gets the installed one, with the same names as ours. A test
// that does so says nothing about the library it was built for, so it fails. Only the test for Store apps wants that.
class OneLibrary final : public ::testing::EmptyTestEventListener
{
    void OnTestEnd(const ::testing::TestInfo& test) override
    {
        if (m_isReported || std::string_view(test.test_suite_name()) == "StoreApp")
        {
            return;
        }
        if (const std::filesystem::path other = OtherCopy(); !other.empty())
        {
            m_isReported = true; // it stays loaded, and the tests that follow are not to blame
            ADD_FAILURE() << "this test has loaded " << other << " instead of the library under test";
        }
    }

    bool m_isReported = false;
};

// Media Foundation runs for the whole life of the test program.
class Environment final : public ::testing::Environment
{
public:
    void SetUp() override
    {
        THROW_IF_FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        THROW_IF_FAILED(MFStartup(MF_VERSION));
        HideInstalledLibrary(true);
        // The last listener hears of the end of a test first, so that the result is printed with what it finds.
        ::testing::UnitTest::GetInstance()->listeners().Append(new OneLibrary);
        RegisterDecoder(lc::CLSID_VideoDecoder, MFT_CATEGORY_VIDEO_DECODER, lc::MediaKind::Video,
                        L"LibreCodecs (test)");
        RegisterDecoder(lc::CLSID_AudioDecoder, MFT_CATEGORY_AUDIO_DECODER, lc::MediaKind::Audio,
                        L"LibreCodecs (test)");
    }

    void TearDown() override
    {
        MFTUnregisterLocal(nullptr);
        MFShutdown();
        CoUninitialize();
    }
};

const auto* const g_environment = ::testing::AddGlobalTestEnvironment(new Environment);

class WaitForResult final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMFAsyncCallback>
{
public:
    IFACEMETHODIMP GetParameters(DWORD*, DWORD*) override { return E_NOTIMPL; }
    IFACEMETHODIMP Invoke(IMFAsyncResult* result) override
    {
        m_result = result;
        m_done.SetEvent();
        return S_OK;
    }
    // The result refers to this callback, so it must not stay here.
    wil::com_ptr<IMFAsyncResult> Wait() { return m_done.wait(30'000) ? std::move(m_result) : nullptr; }

private:
    wil::unique_event m_done{wil::EventOptions::ManualReset};
    wil::com_ptr<IMFAsyncResult> m_result;
};

class ChangedStream final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFByteStream>
{
public:
    ChangedStream(IMFByteStream* stream, DWORD added, DWORD removed)
        : m_stream(stream), m_added(added), m_removed(removed)
    {
    }

    IFACEMETHODIMP GetCapabilities(DWORD* capabilities) override
    {
        RETURN_IF_FAILED(m_stream->GetCapabilities(capabilities));
        *capabilities = (*capabilities | m_added) & ~m_removed;
        return S_OK;
    }
    IFACEMETHODIMP GetLength(QWORD* length) override { return m_stream->GetLength(length); }
    IFACEMETHODIMP SetLength(QWORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetCurrentPosition(QWORD* position) override { return m_stream->GetCurrentPosition(position); }
    IFACEMETHODIMP SetCurrentPosition(QWORD position) override
    {
        RETURN_HR_IF(E_FAIL, (m_removed & MFBYTESTREAM_IS_SEEKABLE) != 0);
        return m_stream->SetCurrentPosition(position);
    }
    IFACEMETHODIMP IsEndOfStream(BOOL* isEnd) override { return m_stream->IsEndOfStream(isEnd); }
    IFACEMETHODIMP Read(BYTE* data, ULONG size, ULONG* read) override { return m_stream->Read(data, size, read); }
    IFACEMETHODIMP BeginRead(BYTE*, ULONG, IMFAsyncCallback*, IUnknown*) override { return E_NOTIMPL; }
    IFACEMETHODIMP EndRead(IMFAsyncResult*, ULONG*) override { return E_NOTIMPL; }
    IFACEMETHODIMP Write(const BYTE*, ULONG, ULONG*) override { return E_NOTIMPL; }
    IFACEMETHODIMP BeginWrite(const BYTE*, ULONG, IMFAsyncCallback*, IUnknown*) override { return E_NOTIMPL; }
    IFACEMETHODIMP EndWrite(IMFAsyncResult*, ULONG*) override { return E_NOTIMPL; }
    IFACEMETHODIMP Seek(MFBYTESTREAM_SEEK_ORIGIN, LONGLONG, DWORD, QWORD*) override { return E_NOTIMPL; }
    IFACEMETHODIMP Flush() override { return S_OK; }
    IFACEMETHODIMP Close() override { return S_OK; }

private:
    const wil::com_ptr<IMFByteStream> m_stream;
    const DWORD m_added;
    const DWORD m_removed;
};

constexpr ptrdiff_t kPacketSizeOfDvds = 2048;

// Something that fills a DVD, and is at least that long.
std::vector<uint8_t> MakeEmptyPackets(size_t size)
{
    constexpr std::array<uint8_t, 6> kHeader{0, 0, 1, 0xbe, 0x07, 0xfa};
    std::vector<uint8_t> packets;
    while (packets.size() < size)
    {
        packets.insert(packets.end(), kHeader.begin(), kHeader.end());
        packets.resize(packets.size() + kPacketSizeOfDvds - kHeader.size(), 0xff);
    }
    return packets;
}

std::vector<uint8_t> CopyFromGpu(IMFMediaBuffer* buffer, IMFDXGIBuffer* dxgiBuffer, UINT32 width, UINT32 height,
                                 const GUID& subtype)
{
    wil::com_ptr<ID3D11Texture2D> texture;
    THROW_IF_FAILED(dxgiBuffer->GetResource(IID_PPV_ARGS(&texture)));
    UINT subresource = 0;
    THROW_IF_FAILED(dxgiBuffer->GetSubresourceIndex(&subresource));
    wil::com_ptr<ID3D11Device> device;
    texture->GetDevice(&device);
    wil::com_ptr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);

    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    description.ArraySize = 1;
    description.MipLevels = 1;
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.MiscFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    wil::com_ptr<ID3D11Texture2D> staging;
    THROW_IF_FAILED(device->CreateTexture2D(&description, nullptr, staging.put()));
    context->CopySubresourceRegion(staging.get(), 0, 0, 0, 0, texture.get(), subresource, nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    THROW_IF_FAILED(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
    const auto unmap = wil::scope_exit([&] { context->Unmap(staging.get(), 0); });

    LONG stride = 0;
    THROW_IF_FAILED(MFGetStrideForBitmapInfoHeader(subtype.Data1, width, &stride));
    const auto rowBytes = static_cast<size_t>(std::abs(stride));
    DWORD length = 0;
    THROW_IF_FAILED(buffer->GetCurrentLength(&length));
    const bool hasChromaPlane = subtype == MFVideoFormat_NV12 || subtype == MFVideoFormat_P010;
    const size_t rows = hasChromaPlane ? height + height / 2 : height;
    std::vector<uint8_t> data(rowBytes * rows);
    for (size_t row = 0; row < rows; ++row)
    {
        // The chroma plane follows after the rows of the texture, not of the picture.
        const size_t sourceRow = row < height ? row : description.Height + (row - height);
        memcpy(data.data() + row * rowBytes, static_cast<const uint8_t*>(mapped.pData) + sourceRow * mapped.RowPitch,
               rowBytes);
    }
    return data;
}

} // namespace

std::filesystem::path MediaPath(const std::string& name)
{
    return std::filesystem::path(LC_TEST_MEDIA) / name;
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    EXPECT_TRUE(stream) << "cannot read " << path;
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

std::string Md5(std::span<const uint8_t> data)
{
    UCHAR hash[16];
    THROW_IF_NTSTATUS_FAILED(BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(data.data()),
                                        static_cast<ULONG>(data.size()), hash, sizeof(hash)));
    std::string text;
    for (const UCHAR byte : hash)
    {
        char digits[3];
        sprintf_s(digits, "%02x", byte);
        text += digits;
    }
    return text;
}

std::vector<std::string> ReadChecksums(const std::string& name)
{
    std::ifstream stream(MediaPath(name + ".framemd5"));
    EXPECT_TRUE(stream) << "no checksums for " << name;
    std::vector<std::string> checksums;
    for (std::string line; std::getline(stream, line);)
    {
        if (!line.empty() && line[0] != '#')
        {
            checksums.push_back(line.substr(line.find_last_of(' ') + 1, 32));
        }
    }
    return checksums;
}

void HideInstalledLibrary(bool hide)
{
    wil::com_ptr<IMFPluginControl> control;
    THROW_IF_FAILED(MFGetPluginControl(&control));
    for (const GUID& clsid : {lc::CLSID_VideoDecoder, lc::CLSID_AudioDecoder})
    {
        THROW_IF_FAILED(control->SetDisabled(MF_Plugin_Type_MFT, clsid, hide));
    }
    for (const GUID& clsid : {lc::CLSID_ByteStreamHandler, lc::CLSID_RescueHandler})
    {
        THROW_IF_FAILED(control->SetDisabled(MF_Plugin_Type_MediaSource, clsid, hide));
    }
}

wil::com_ptr<IClassFactory> GetFactory(const GUID& clsid)
{
    const auto getClassObject =
        reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(Library(), "DllGetClassObject"));
    THROW_LAST_ERROR_IF_NULL(getClassObject);
    wil::com_ptr<IClassFactory> factory;
    THROW_IF_FAILED(getClassObject(clsid, IID_PPV_ARGS(&factory)));
    return factory;
}

wil::com_ptr<IUnknown> CreateComponent(const GUID& clsid)
{
    wil::com_ptr<IUnknown> component;
    THROW_IF_FAILED(GetFactory(clsid)->CreateInstance(nullptr, IID_PPV_ARGS(&component)));
    return component;
}

HRESULT OpenWithOurSource(IMFByteStream* stream, const wchar_t* url, IMFMediaSource** source, bool onlyRescue,
                          bool isNameFree)
{
    const DWORD flags = MF_RESOLUTION_MEDIASOURCE |
                        (isNameFree ? MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE : 0);
    const auto handler =
        CreateComponent<IMFByteStreamHandler>(onlyRescue ? lc::CLSID_RescueHandler : lc::CLSID_ByteStreamHandler);
    const auto callback = Microsoft::WRL::Make<WaitForResult>();
    RETURN_IF_FAILED(handler->BeginCreateObject(stream, url, flags, nullptr, nullptr, callback.Get(), nullptr));
    const wil::com_ptr<IMFAsyncResult> result = callback->Wait();
    RETURN_HR_IF_NULL(HRESULT_FROM_WIN32(ERROR_TIMEOUT), result);
    MF_OBJECT_TYPE type = MF_OBJECT_INVALID;
    wil::com_ptr<IUnknown> object;
    const HRESULT status = handler->EndCreateObject(result.get(), &type, &object);
    if (FAILED(status))
    {
        return status;
    }
    RETURN_HR_IF(E_UNEXPECTED, type != MF_OBJECT_MEDIASOURCE);
    *source = object.query<IMFMediaSource>().detach();
    return S_OK;
}

bool IsTaken(std::span<const uint8_t> file, const wchar_t* url, bool isNameFree)
{
    wil::com_ptr<IMFMediaSource> source;
    const HRESULT result = OpenWithOurSource(StreamFromMemory(file).get(), url, &source, true, isNameFree);
    if (source)
    {
        EXPECT_HRESULT_SUCCEEDED(source->Shutdown());
    }
    return result == S_OK;
}

std::vector<uint8_t> ReadLongDvd(const std::string& name)
{
    std::vector<uint8_t> file = ReadFile(MediaPath(name));
    const std::vector<uint8_t> nothing = MakeEmptyPackets(3 * 1024 * 1024 - file.size());
    file.insert(file.end(), nothing.begin(), nothing.end());
    return file;
}

std::vector<uint8_t> ReadSilentDvd(const std::string& name)
{
    constexpr std::array<uint8_t, 4> kSubtitle{0, 0, 1, 0xbd};
    std::vector<uint8_t> file = ReadFile(MediaPath(name));
    const ptrdiff_t first = std::ranges::search(file, kSubtitle).begin() - file.begin();
    const std::vector<uint8_t> nothing = MakeEmptyPackets(4 * 1024 * 1024);
    file.insert(file.begin() + first - first % kPacketSizeOfDvds, nothing.begin(), nothing.end());
    return file;
}

wil::com_ptr<IMFMediaEvent> NextEvent(IMFMediaEventGenerator* generator)
{
    const auto callback = Microsoft::WRL::Make<WaitForResult>();
    THROW_IF_FAILED(generator->BeginGetEvent(callback.Get(), nullptr));
    const wil::com_ptr<IMFAsyncResult> result = callback->Wait();
    THROW_HR_IF_NULL(HRESULT_FROM_WIN32(ERROR_TIMEOUT), result);
    wil::com_ptr<IMFMediaEvent> event;
    THROW_IF_FAILED(generator->EndGetEvent(result.get(), &event));
    return event;
}

wil::com_ptr<IMFByteStream> OpenFile(const std::filesystem::path& path)
{
    wil::com_ptr<IMFByteStream> stream;
    THROW_IF_FAILED(
        MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, path.c_str(), &stream));
    return stream;
}

wil::com_ptr<IMFByteStream> StreamFromMemory(std::span<const uint8_t> data)
{
    wil::com_ptr<IStream> memory;
    memory.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    THROW_IF_NULL_ALLOC(memory);
    wil::com_ptr<IMFByteStream> stream;
    THROW_IF_FAILED(MFCreateMFByteStreamOnStream(memory.get(), &stream));
    return stream;
}

wil::com_ptr<IMFByteStream> ChangeCapabilities(IMFByteStream* stream, DWORD added, DWORD removed)
{
    return Microsoft::WRL::Make<ChangedStream>(stream, added, removed).Get();
}

wil::com_ptr<IMFDXGIDeviceManager> CreateDeviceManager(D3D_FEATURE_LEVEL level)
{
    wil::com_ptr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &level,
                                 1, D3D11_SDK_VERSION, device.put(), nullptr, nullptr)))
    {
        return nullptr;
    }
    return CreateDeviceManager(device.get());
}

wil::com_ptr<IMFDXGIDeviceManager> CreateDeviceManager(ID3D11Device* device)
{
    wil::com_query<ID3D11Multithread>(device)->SetMultithreadProtected(TRUE);
    UINT token = 0;
    wil::com_ptr<IMFDXGIDeviceManager> manager;
    THROW_IF_FAILED(MFCreateDXGIDeviceManager(&token, &manager));
    THROW_IF_FAILED(manager->ResetDevice(device, token));
    return manager;
}

std::vector<wil::com_ptr<ID3D11Device>> GraphicsCards(bool withImitation)
{
    std::vector<wil::com_ptr<ID3D11Device>> cards;
    wil::com_ptr<IDXGIFactory1> factory;
    THROW_IF_FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    wil::com_ptr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, adapter.put()) == S_OK; ++index)
    {
        DXGI_ADAPTER_DESC1 description{};
        THROW_IF_FAILED(adapter->GetDesc1(&description));
        const bool isImitation = (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        const UINT flags = isImitation ? 0 : D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
        wil::com_ptr<ID3D11Device> device;
        if ((withImitation || !isImitation) &&
            SUCCEEDED(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0,
                                        D3D11_SDK_VERSION, device.put(), nullptr, nullptr)))
        {
            cards.push_back(std::move(device));
        }
    }
    return cards;
}

bool SupportsTextures(IMFDXGIDeviceManager* manager, const GUID& subtype)
{
    HANDLE handle = nullptr;
    THROW_IF_FAILED(manager->OpenDeviceHandle(&handle));
    const auto close = wil::scope_exit([&] { manager->CloseDeviceHandle(handle); });
    wil::com_ptr<ID3D11Device> device;
    THROW_IF_FAILED(manager->GetVideoService(handle, IID_PPV_ARGS(&device)));
    const D3D11_TEXTURE2D_DESC description{
        .Width = 64,
        .Height = 64,
        .MipLevels = 1,
        .ArraySize = 1,
        .Format = MFMapDX9FormatToDXGIFormat(subtype.Data1),
        .SampleDesc = {1, 0},
        .Usage = D3D11_USAGE_DEFAULT,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE,
    };
    wil::com_ptr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&description, nullptr, texture.put()));
}

wil::com_ptr<IMFSourceReader> OpenReader(const std::filesystem::path& path, const ReaderOptions& options)
{
    wil::com_ptr<IMFAttributes> attributes;
    THROW_IF_FAILED(MFCreateAttributes(&attributes, 2));
    if (options.deviceManager)
    {
        THROW_IF_FAILED(attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, options.deviceManager));
    }
    wil::com_ptr<IMFSourceReader> reader;
    if (options.ourSource)
    {
        wil::com_ptr<IMFMediaSource> source;
        THROW_IF_FAILED(OpenWithOurSource(OpenFile(path).get(), path.c_str(), &source));
        THROW_IF_FAILED(MFCreateSourceReaderFromMediaSource(source.get(), attributes.get(), &reader));
    }
    else
    {
        THROW_IF_FAILED(MFCreateSourceReaderFromURL(path.c_str(), attributes.get(), &reader));
    }
    return reader;
}

wil::com_ptr<IMFMediaType> MakeType(const GUID& major, const GUID& subtype)
{
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(MFCreateMediaType(&type));
    THROW_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, major));
    THROW_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, subtype));
    return type;
}

Video DecodeVideo(IMFSourceReader* reader, const GUID& subtype)
{
    constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    THROW_IF_FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    THROW_IF_FAILED(reader->SetStreamSelection(kStream, TRUE));
    THROW_IF_FAILED(reader->SetCurrentMediaType(kStream, nullptr, MakeType(MFMediaType_Video, subtype).get()));

    Video video{.subtype = subtype};
    const auto updateType = [&] {
        THROW_IF_FAILED(reader->GetCurrentMediaType(kStream, &video.type));
        THROW_IF_FAILED(MFGetAttributeSize(video.type.get(), MF_MT_FRAME_SIZE, &video.width, &video.height));
    };
    updateType();
    for (;;)
    {
        DWORD flags = 0;
        LONGLONG time = 0;
        wil::com_ptr<IMFSample> sample;
        THROW_IF_FAILED(reader->ReadSample(kStream, 0, nullptr, &flags, &time, &sample));
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
        {
            updateType();
        }
        if (sample)
        {
            Picture picture{.time = time};
            sample->GetSampleDuration(&picture.duration);
            wil::com_ptr<IMFMediaBuffer> buffer;
            THROW_IF_FAILED(sample->GetBufferByIndex(0, &buffer));
            if (const auto dxgiBuffer = buffer.try_query<IMFDXGIBuffer>())
            {
                picture.fromGpu = true;
                picture.data = CopyFromGpu(buffer.get(), dxgiBuffer.get(), video.width, video.height, subtype);
            }
            else
            {
                BYTE* data = nullptr;
                DWORD length = 0;
                THROW_IF_FAILED(buffer->Lock(&data, nullptr, &length));
                picture.data.assign(data, data + length);
                THROW_IF_FAILED(buffer->Unlock());
            }
            video.pictures.push_back(std::move(picture));
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
        {
            return video;
        }
    }
}

void ForEachFrame(const std::filesystem::path& path, ID3D11Device* device,
                  const std::function<void(const AVFrame&)>& visit)
{
    constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ForEachFrame(ReadCompressed(OpenReader(path).get(), kStream), device, visit);
}

void ForEachFrame(const CompressedStream& stream, ID3D11Device* device,
                  const std::function<void(const AVFrame&)>& visit, double leftOut)
{
    lc::VideoDecoder decoder(lc::ReadStreamFormat(stream.type.get()));
    decoder.SetDevice(device);
    decoder.LeaveOut(leftOut);
    const auto visitAll = [&] {
        for (; const AVFrame* frame = decoder.Front(); decoder.Pop())
        {
            visit(*frame);
        }
    };
    for (const auto& sample : stream.samples)
    {
        decoder.Decode(sample.get());
        visitAll();
    }
    decoder.Drain();
    visitAll();
}

Sound DecodeAudio(IMFSourceReader* reader)
{
    constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    THROW_IF_FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    THROW_IF_FAILED(reader->SetStreamSelection(kStream, TRUE));
    THROW_IF_FAILED(
        reader->SetCurrentMediaType(kStream, nullptr, MakeType(MFMediaType_Audio, MFAudioFormat_Float).get()));

    Sound sound;
    const auto updateType = [&] {
        wil::com_ptr<IMFMediaType> type;
        THROW_IF_FAILED(reader->GetCurrentMediaType(kStream, &type));
        sound.sampleRate = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
        sound.channels = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
        sound.channelMask = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_CHANNEL_MASK, 0);
    };
    updateType();
    bool first = true;
    for (;;)
    {
        DWORD flags = 0;
        LONGLONG time = 0;
        wil::com_ptr<IMFSample> sample;
        THROW_IF_FAILED(reader->ReadSample(kStream, 0, nullptr, &flags, &time, &sample));
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
        {
            updateType();
        }
        if (sample)
        {
            LONGLONG duration = 0;
            sample->GetSampleDuration(&duration);
            sound.start = std::exchange(first, false) ? time : sound.start;
            sound.end = time + duration;
            wil::com_ptr<IMFMediaBuffer> buffer;
            THROW_IF_FAILED(sample->ConvertToContiguousBuffer(&buffer));
            BYTE* data = nullptr;
            DWORD length = 0;
            THROW_IF_FAILED(buffer->Lock(&data, nullptr, &length));
            const auto* values = reinterpret_cast<const float*>(data);
            sound.samples.insert(sound.samples.end(), values, values + length / sizeof(float));
            THROW_IF_FAILED(buffer->Unlock());
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
        {
            return sound;
        }
    }
}

bool IsStillRight(IMFMediaType* before, IMFMediaType* now)
{
    BOOL isRight = FALSE;
    THROW_IF_FAILED(before->Compare(now, MF_ATTRIBUTES_MATCH_OUR_ITEMS, &isRight));
    return isRight != FALSE;
}

TransformRunner::TransformRunner(wil::com_ptr<IMFTransform> transform, IMFMediaType* inputType,
                                 const GUID& outputSubtype, UINT32 channels)
    : m_transform(std::move(transform)), m_outputSubtype(outputSubtype), m_channels(channels)
{
    THROW_IF_FAILED(m_transform->SetInputType(0, inputType, 0));
    SelectOutputType();
    THROW_IF_FAILED(m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
    THROW_IF_FAILED(m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
}

void TransformRunner::SelectOutputType()
{
    for (DWORD index = 0;; ++index)
    {
        wil::com_ptr<IMFMediaType> type;
        THROW_IF_FAILED(m_transform->GetOutputAvailableType(0, index, &type));
        GUID subtype{};
        THROW_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        const UINT32 channels = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
        if ((m_outputSubtype == GUID_NULL || subtype == m_outputSubtype) && (m_channels == 0 || channels == m_channels))
        {
            THROW_IF_FAILED(m_transform->SetOutputType(0, type.get(), 0));
            m_outputType = std::move(type);
            return;
        }
    }
}

void TransformRunner::Collect()
{
    for (;;)
    {
        MFT_OUTPUT_DATA_BUFFER buffer{};
        DWORD status = 0;
        const HRESULT result = m_transform->ProcessOutput(0, 1, &buffer, &status);
        if (result == MF_E_TRANSFORM_NEED_MORE_INPUT)
        {
            return;
        }
        if (result == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            const wil::com_ptr<IMFMediaType> before = m_outputType;
            SelectOutputType();
            ++announcements;
            formatChanges += !IsStillRight(before.get(), m_outputType.get());
            continue;
        }
        THROW_IF_FAILED(result);
        samples.emplace_back().attach(buffer.pSample);
    }
}

void TransformRunner::Send(IMFSample* sample)
{
    THROW_IF_FAILED(m_transform->ProcessInput(0, sample, 0));
    Collect();
}

void TransformRunner::Drain()
{
    THROW_IF_FAILED(m_transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0));
    THROW_IF_FAILED(m_transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
    Collect();
}

void TransformRunner::Flush()
{
    THROW_IF_FAILED(m_transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0));
}

CompressedStream ReadCompressed(IMFSourceReader* reader, DWORD stream)
{
    CompressedStream result;
    THROW_IF_FAILED(reader->GetNativeMediaType(stream, 0, &result.type));
    THROW_IF_FAILED(reader->SetCurrentMediaType(stream, nullptr, result.type.get()));
    THROW_IF_FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    THROW_IF_FAILED(reader->SetStreamSelection(stream, TRUE));
    for (;;)
    {
        DWORD flags = 0;
        wil::com_ptr<IMFSample> sample;
        THROW_IF_FAILED(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample));
        if (sample)
        {
            result.samples.push_back(std::move(sample));
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
        {
            return result;
        }
    }
}

std::vector<uint8_t> Contents(IMFSample* sample)
{
    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(sample->ConvertToContiguousBuffer(&buffer));
    BYTE* data = nullptr;
    DWORD length = 0;
    THROW_IF_FAILED(buffer->Lock(&data, nullptr, &length));
    const auto unlock = wil::scope_exit([&] { buffer->Unlock(); });
    return {data, data + length};
}

wil::com_ptr<IMFSample> MakeSample(std::span<const uint8_t> data)
{
    const auto length = static_cast<DWORD>(data.size());
    wil::com_ptr<IMFMediaBuffer> buffer;
    THROW_IF_FAILED(MFCreateMemoryBuffer(length, &buffer));
    BYTE* target = nullptr;
    THROW_IF_FAILED(buffer->Lock(&target, nullptr, nullptr));
    std::ranges::copy(data, target);
    THROW_IF_FAILED(buffer->Unlock());
    THROW_IF_FAILED(buffer->SetCurrentLength(length));
    wil::com_ptr<IMFSample> sample;
    THROW_IF_FAILED(MFCreateSample(&sample));
    THROW_IF_FAILED(sample->AddBuffer(buffer.get()));
    return sample;
}

std::vector<uint8_t> ToNv12(IMFMediaType* type, std::span<const uint8_t> data, bool interlaced)
{
    GUID subtype{};
    UINT32 frameWidth = 0;
    UINT32 frameHeight = 0;
    THROW_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    THROW_IF_FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &frameWidth, &frameHeight));
    const size_t width = frameWidth;
    const size_t height = frameHeight;
    const auto high = [&](size_t word) { return data[2 * word + 1]; }; // the upper byte of a 16-bit value

    // Luma, then chroma for every pixel, as far as the layout has it.
    std::vector<uint8_t> luma(width * height);
    std::vector<uint8_t> blue(width * height);
    std::vector<uint8_t> red(width * height);
    for (size_t y = 0; y < height; ++y)
    {
        const size_t chromaRow = interlaced ? y / 4 * 2 + y % 2 : y / 2;
        for (size_t x = 0; x < width; ++x)
        {
            const size_t i = y * width + x;
            const size_t chroma = width * height + chromaRow * width + (x & ~size_t{1});
            const size_t planar = width * height + chromaRow * (width / 2) + x / 2;
            const size_t quarter = width * height / 4;
            const size_t packed = 2 * y * width + 2 * (x & ~size_t{1});
            if (subtype == MFVideoFormat_NV12)
            {
                luma[i] = data[i];
                blue[i] = data[chroma];
                red[i] = data[chroma + 1];
            }
            else if (subtype == MFVideoFormat_P010)
            {
                luma[i] = high(i);
                blue[i] = high(chroma);
                red[i] = high(chroma + 1);
            }
            else if (subtype == MFVideoFormat_IYUV || subtype == MFVideoFormat_I420 || subtype == MFVideoFormat_YV12)
            {
                const bool redFirst = subtype == MFVideoFormat_YV12;
                luma[i] = data[i];
                blue[i] = data[planar + (redFirst ? quarter : 0)];
                red[i] = data[planar + (redFirst ? 0 : quarter)];
            }
            else if (subtype == MFVideoFormat_YUY2)
            {
                luma[i] = data[2 * i];
                blue[i] = data[packed + 1];
                red[i] = data[packed + 3];
            }
            else if (subtype == MFVideoFormat_Y210)
            {
                luma[i] = high(2 * i);
                blue[i] = high(packed + 1);
                red[i] = high(packed + 3);
            }
            else if (subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32)
            {
                const double b = data[4 * i];
                const double g = data[4 * i + 1];
                const double r = data[4 * i + 2];
                const double y709 = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                luma[i] = static_cast<uint8_t>(std::lround(16 + y709 * 219 / 255));
                blue[i] = static_cast<uint8_t>(std::lround(128 + (b - y709) / 1.8556 * 224 / 255));
                red[i] = static_cast<uint8_t>(std::lround(128 + (r - y709) / 1.5748 * 224 / 255));
            }
            else
            {
                THROW_HR(E_NOTIMPL);
            }
        }
    }

    // The chroma of two pixels is where the left one is. If each has its own, the neighbours count as well.
    const bool isRgb = subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32;
    std::vector<uint8_t> result = luma;
    for (size_t row = 0; row < height / 2; ++row)
    {
        const size_t y = interlaced ? row / 2 * 4 + row % 2 : row * 2;
        const size_t next = interlaced ? 2 * width : width;
        for (size_t x = 0; x < width; x += 2)
        {
            const size_t i = y * width + x;
            const size_t left = isRgb && x > 0 ? i - 1 : i;
            const size_t right = isRgb ? i + 1 : i;
            for (const std::vector<uint8_t>* plane : {&blue, &red})
            {
                const auto across = [&](size_t offset) {
                    return (*plane)[left + offset] + 2 * (*plane)[i + offset] + (*plane)[right + offset];
                };
                result.push_back(static_cast<uint8_t>((across(0) + across(next) + 4) / 8));
            }
        }
    }
    return result;
}

std::vector<uint16_t> NumbersOf(const AVFrame& frame, int component)
{
    const AVPixFmtDescriptor& layout = *av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
    const int width = AV_CEIL_RSHIFT(frame.width, component == 0 ? 0 : layout.log2_chroma_w);
    const int height = AV_CEIL_RSHIFT(frame.height, component == 0 ? 0 : layout.log2_chroma_h);
    std::vector<uint16_t> numbers(static_cast<size_t>(width) * static_cast<size_t>(height));
    const uint8_t* planes[] = {frame.data[0], frame.data[1], frame.data[2], frame.data[3]};
    for (int y = 0; y < height; ++y)
    {
        uint16_t* const row = numbers.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
        av_read_image_line2(row, planes, frame.linesize, &layout, 0, y, component, width, 0, sizeof(uint16_t));
    }
    return numbers;
}

double Psnr(std::span<const uint8_t> first, std::span<const uint8_t> second)
{
    if (first.size() != second.size() || first.empty())
    {
        return 0;
    }
    double error = 0;
    for (size_t i = 0; i < first.size(); ++i)
    {
        const double difference = static_cast<double>(first[i]) - second[i];
        error += difference * difference;
    }
    return error == 0 ? 100.0 : 10.0 * std::log10(255.0 * 255.0 * static_cast<double>(first.size()) / error);
}

} // namespace lctest
