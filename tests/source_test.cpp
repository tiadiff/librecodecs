// The media source: descriptions, seeking, the order of events, and files that are not in order.

#include "pch.h"

#include "codecs/codec_table.h"
#include "codecs/stream_format.h"
#include "common/input_stream.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <shlwapi.h>

namespace lctest
{
namespace
{

constexpr LONGLONG kSecond = 10'000'000;
constexpr auto kFirstVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr auto kFirstAudio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

wil::com_ptr<IMFMediaSource> OpenSource(const std::string& name)
{
    wil::com_ptr<IMFMediaSource> source;
    const auto path = MediaPath(name);
    THROW_IF_FAILED(OpenWithOurSource(OpenFile(path).get(), path.c_str(), &source));
    return source;
}

MediaEventType TypeOf(IMFMediaEvent* event)
{
    MediaEventType type = MEUnknown;
    THROW_IF_FAILED(event->GetType(&type));
    HRESULT status = S_OK;
    THROW_IF_FAILED(event->GetStatus(&status));
    THROW_IF_FAILED(status);
    return type;
}

template <typename T>
wil::com_ptr<T> ObjectOf(IMFMediaEvent* event)
{
    wil::unique_prop_variant value;
    THROW_IF_FAILED(event->GetValue(&value));
    THROW_HR_IF(E_UNEXPECTED, value.vt != VT_UNKNOWN || !value.punkVal);
    return wil::com_query<T>(value.punkVal);
}

LONGLONG TimeOf(IMFSample* sample)
{
    LONGLONG time = 0;
    THROW_IF_FAILED(sample->GetSampleTime(&time));
    return time;
}

// Plays the video stream of a source the way a player does.
class Session
{
public:
    explicit Session(const std::string& name) : source(OpenSource(name))
    {
        THROW_IF_FAILED(source->CreatePresentationDescriptor(&m_presentation));
        DWORD count = 0;
        THROW_IF_FAILED(m_presentation->GetStreamDescriptorCount(&count));
        for (DWORD i = 0; i < count; ++i)
        {
            BOOL selected = FALSE;
            wil::com_ptr<IMFStreamDescriptor> descriptor;
            THROW_IF_FAILED(m_presentation->GetStreamDescriptorByIndex(i, &selected, &descriptor));
            wil::com_ptr<IMFMediaTypeHandler> handler;
            THROW_IF_FAILED(descriptor->GetMediaTypeHandler(&handler));
            GUID major{};
            THROW_IF_FAILED(handler->GetMajorType(&major));
            THROW_IF_FAILED(major == MFMediaType_Video ? m_presentation->SelectStream(i)
                                                       : m_presentation->DeselectStream(i));
        }
    }
    ~Session() { source->Shutdown(); }

    HRESULT Start(std::optional<LONGLONG> position)
    {
        wil::unique_prop_variant start;
        if (position)
        {
            THROW_IF_FAILED(InitPropVariantFromInt64(*position, &start));
        }
        return source->Start(m_presentation.get(), &GUID_NULL, &start);
    }

    // Starts, and checks what the source and the stream say about it.
    void StartAndWait(std::optional<LONGLONG> position, MediaEventType sourceEvent, MediaEventType streamEvent)
    {
        THROW_IF_FAILED(Start(position));
        const auto event = NextEvent(source.get());
        EXPECT_EQ(TypeOf(event.get()), stream ? MEUpdatedStream : MENewStream);
        stream = ObjectOf<IMFMediaStream>(event.get());
        EXPECT_EQ(TypeOf(NextEvent(source.get()).get()), sourceEvent);
        EXPECT_EQ(TypeOf(NextEvent(stream.get()).get()), streamEvent);
    }

    wil::com_ptr<IMFSample> NextSample()
    {
        THROW_IF_FAILED(stream->RequestSample(nullptr));
        const auto event = NextEvent(stream.get());
        EXPECT_EQ(TypeOf(event.get()), MEMediaSample);
        return ObjectOf<IMFSample>(event.get());
    }

    wil::com_ptr<IMFMediaSource> source;
    wil::com_ptr<IMFMediaStream> stream;

private:
    wil::com_ptr<IMFPresentationDescriptor> m_presentation;
};

// --- Description ---------------------------------------------------------------------------------------------------

struct ContainerCase
{
    const char* file;
    DWORD streams;
    double seconds; // 0 when the format does not tell
    bool canSeek;
};

const ContainerCase kContainers[] = {
    {"movie-flv.flv", 2, 1.0, true},       {"movie-hevc-eac3.mkv", 2, 1.0, true},
    {"movie-av1-opus.webm", 2, 1.0, true}, {"movie-mpeg2-ac3.ts", 2, 1.0, true},
    {"hevc-main.mp4", 1, 1.0, true},       {"dnxhr-hq.mxf", 1, 0.2, true},
    {"theora.ogv", 1, 0.33, true},         {"rv20.rm", 1, 1.0, true},
    {"huffyuv.avi", 1, 0.13, true},        {"mpeg2.mpg", 1, 1.0, true},
    {"av1-main.ivf", 1, 1.0, true},        {"hevc-main.hevc", 1, 0, false},
    {"dts-51.dts", 1, 1.0, true},          {"vorbis.ogg", 1, 1.0, true},
    {"wavpack.wv", 1, 1.0, true},          {"mpeg2-422.mxf", 1, 0.5, true},
};

class ContainerFile : public ::testing::TestWithParam<ContainerCase>
{
};

TEST_P(ContainerFile, IsDescribed)
{
    const ContainerCase& test = GetParam();
    const auto source = OpenSource(test.file);
    wil::com_ptr<IMFPresentationDescriptor> presentation;
    ASSERT_HRESULT_SUCCEEDED(source->CreatePresentationDescriptor(&presentation));
    DWORD streams = 0;
    ASSERT_HRESULT_SUCCEEDED(presentation->GetStreamDescriptorCount(&streams));
    EXPECT_EQ(streams, test.streams);
    UINT64 duration = 0;
    presentation->GetUINT64(MF_PD_DURATION, &duration);
    EXPECT_NEAR(static_cast<double>(duration) / kSecond, test.seconds, 0.07);
    DWORD characteristics = 0;
    ASSERT_HRESULT_SUCCEEDED(source->GetCharacteristics(&characteristics));
    EXPECT_EQ((characteristics & MFMEDIASOURCE_CAN_SEEK) != 0, test.canSeek);
    EXPECT_TRUE(characteristics & MFMEDIASOURCE_CAN_PAUSE);
    ASSERT_HRESULT_SUCCEEDED(source->Shutdown());
}

INSTANTIATE_TEST_SUITE_P(Media, ContainerFile, ::testing::ValuesIn(kContainers), [](const auto& info) {
    std::string name = info.param.file;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return name;
});

// --- Playback ------------------------------------------------------------------------------------------------------

TEST(MediaSource, DeliversEveryFrame)
{
    Session session("hevc-main.mkv");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    std::vector<LONGLONG> times;
    std::vector<LONGLONG> keyFrames;
    for (int i = 0; i < 30; ++i)
    {
        const auto sample = session.NextSample();
        times.push_back(TimeOf(sample.get()));
        if (MFGetAttributeUINT32(sample.get(), MFSampleExtension_CleanPoint, 0))
        {
            keyFrames.push_back(times.back());
        }
    }
    EXPECT_EQ(keyFrames, (std::vector<LONGLONG>{0, kSecond / 2}));
    // They come in the order for decoding, but every time is there once.
    std::ranges::sort(times);
    for (int i = 0; i < 30; ++i)
    {
        EXPECT_NEAR(static_cast<double>(times[i]), i * kSecond / 30.0, 10'000) << "frame " << i;
    }
    ASSERT_HRESULT_SUCCEEDED(session.stream->RequestSample(nullptr));
    EXPECT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEEndOfStream);
    EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), MEEndOfPresentation);
    EXPECT_EQ(session.stream->RequestSample(nullptr), MF_E_END_OF_STREAM);

    // Playing it again starts from the beginning.
    session.StartAndWait(0, MESourceSeeked, MEStreamSeeked);
    EXPECT_EQ(TimeOf(session.NextSample().get()), 0);
}

TEST(MediaSource, ReturnsTheTokenOfTheRequest)
{
    Session session("sorenson.flv");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    wil::com_ptr<IMFAttributes> token;
    ASSERT_HRESULT_SUCCEEDED(MFCreateAttributes(&token, 0));
    ASSERT_HRESULT_SUCCEEDED(session.stream->RequestSample(token.get()));
    const auto sample = ObjectOf<IMFSample>(NextEvent(session.stream.get()).get());
    wil::com_ptr<IMFAttributes> returned;
    ASSERT_HRESULT_SUCCEEDED(sample->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&returned)));
    EXPECT_EQ(returned.get(), token.get());
}

TEST(MediaSource, PausesAndContinues)
{
    Session session("sorenson.flv");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    session.NextSample();
    const auto second = session.NextSample();
    ASSERT_HRESULT_SUCCEEDED(session.source->Pause());
    EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), MESourcePaused);
    EXPECT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEStreamPaused);
    EXPECT_EQ(session.source->Pause(), MF_E_INVALID_STATE_TRANSITION);

    // A request made during the pause is answered afterwards.
    ASSERT_HRESULT_SUCCEEDED(session.stream->RequestSample(nullptr));
    session.StartAndWait(std::nullopt, MESourceStarted, MEStreamStarted);
    const auto third = ObjectOf<IMFSample>(NextEvent(session.stream.get()).get());
    EXPECT_NEAR(static_cast<double>(TimeOf(third.get()) - TimeOf(second.get())), kSecond / 30.0, 10'000);
    EXPECT_EQ(MFGetAttributeUINT32(third.get(), MFSampleExtension_Discontinuity, 0), 0u);
}

TEST(MediaSource, TakesCallsWithoutWaitingForTheEvents)
{
    Session session("hevc-main.mkv");
    EXPECT_EQ(session.source->Pause(), MF_E_INVALID_STATE_TRANSITION);
    ASSERT_HRESULT_SUCCEEDED(session.Start(0));
    ASSERT_HRESULT_SUCCEEDED(session.source->Pause());
    ASSERT_HRESULT_SUCCEEDED(session.Start(std::nullopt));
    ASSERT_HRESULT_SUCCEEDED(session.source->Stop());
    for (const MediaEventType expected :
         {MENewStream, MESourceStarted, MESourcePaused, MEUpdatedStream, MESourceStarted, MESourceStopped})
    {
        EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), expected);
    }
}

TEST(MediaSource, SeeksToTheKeyFrameBefore)
{
    // Key frames are at 0.0 and 0.5 seconds.
    Session session("hevc-main.mkv");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    session.NextSample();
    session.StartAndWait(kSecond * 8 / 10, MESourceSeeked, MEStreamSeeked);
    const auto sample = session.NextSample();
    EXPECT_NEAR(static_cast<double>(TimeOf(sample.get())), 0.5 * kSecond, 20'000);
    EXPECT_EQ(MFGetAttributeUINT32(sample.get(), MFSampleExtension_Discontinuity, 0), 1u);
    session.StartAndWait(kSecond * 2 / 10, MESourceSeeked, MEStreamSeeked);
    EXPECT_EQ(TimeOf(session.NextSample().get()), 0);
}

TEST(MediaSource, StartsAgainAfterStop)
{
    Session session("hevc-main.mkv");
    session.StartAndWait(kSecond * 8 / 10, MESourceStarted, MEStreamStarted);
    EXPECT_NEAR(static_cast<double>(TimeOf(session.NextSample().get())), 0.5 * kSecond, 20'000);
    ASSERT_HRESULT_SUCCEEDED(session.source->Stop());
    EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), MESourceStopped);
    EXPECT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEStreamStopped);

    // A request that comes too late is no error, and is not answered after the start either.
    wil::com_ptr<IMFAttributes> token;
    ASSERT_HRESULT_SUCCEEDED(MFCreateAttributes(&token, 0));
    EXPECT_HRESULT_SUCCEEDED(session.stream->RequestSample(token.get()));
    session.StartAndWait(std::nullopt, MESourceStarted, MEStreamStarted);
    const auto sample = session.NextSample();
    EXPECT_EQ(TimeOf(sample.get()), 0);
    wil::com_ptr<IUnknown> returned;
    EXPECT_EQ(sample->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&returned)), MF_E_ATTRIBUTENOTFOUND);
}

TEST(MediaSource, SeekingGivesTheSamePictures)
{
    for (const char* name : {"hevc-main.mkv", "hevc-main.ts", "av1-main.mkv", "vp9-profile0.webm", "sorenson.flv",
                             "mpeg2.ts", "mpeg2.mpg", "movie-mpeg2-ac3.ts"})
    {
        const auto path = MediaPath(name);
        const Video whole = DecodeVideo(OpenReader(path, {.ourSource = true}).get(), MFVideoFormat_NV12);
        const auto reader = OpenReader(path, {.ourSource = true});
        wil::unique_prop_variant position;
        ASSERT_HRESULT_SUCCEEDED(InitPropVariantFromInt64(kSecond * 6 / 10, &position));
        ASSERT_HRESULT_SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, position));
        const Video part = DecodeVideo(reader.get(), MFVideoFormat_NV12);
        ASSERT_FALSE(part.pictures.empty()) << name;
        ASSERT_LT(part.pictures.size(), whole.pictures.size()) << name;
        EXPECT_LE(part.pictures.front().time, kSecond * 6 / 10) << name;

        const size_t skipped = whole.pictures.size() - part.pictures.size();
        for (size_t i = 0; i < part.pictures.size(); ++i)
        {
            ASSERT_NEAR(static_cast<double>(part.pictures[i].time),
                        static_cast<double>(whole.pictures[skipped + i].time), 10)
                << name << " picture " << i;
            ASSERT_EQ(part.pictures[i].data, whole.pictures[skipped + i].data) << name << " picture " << i;
        }
    }
}

TEST(MediaSource, KnowsTheOrientationOfPhones)
{
    // Windows opens MP4 files itself, so its source tells what the right answer is.
    const auto path = MediaPath("hevc-rotated.mp4");
    UINT32 rotation[2] = {};
    for (const bool ours : {false, true})
    {
        wil::com_ptr<IMFMediaType> type;
        const auto reader = OpenReader(path, {.ourSource = ours});
        ASSERT_HRESULT_SUCCEEDED(reader->GetNativeMediaType(kFirstVideo, 0, &type));
        rotation[ours] = MFGetAttributeUINT32(type.get(), MF_MT_VIDEO_ROTATION, 0);
    }
    EXPECT_NE(rotation[true], 0u);
    EXPECT_EQ(rotation[true], rotation[false]);
}

// The decoders of Windows are asked first. They accept such streams too, and fail when it is too late.
TEST(MediaSource, KeepsWhatOthersCannotDecode)
{
    const auto subtypeOf = [](const char* file, DWORD stream = kFirstVideo) {
        wil::com_ptr<IMFMediaType> type;
        THROW_IF_FAILED(OpenReader(MediaPath(file), {.ourSource = true})->GetNativeMediaType(stream, 0, &type));
        GUID subtype{};
        THROW_IF_FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
        return subtype;
    };
    const auto onlyOurs = [](const char* codec) { return lc::SubtypesOf(*lc::FindCodec(codec)).back().guid; };
    EXPECT_EQ(subtypeOf("h264.flv"), MFVideoFormat_H264);
    EXPECT_EQ(subtypeOf("h264-422-10.mxf"), onlyOurs("h264"));
    EXPECT_EQ(subtypeOf("mpeg2.mpg"), lc::PreferredSubtype(*lc::FindCodec("mpeg2")));
    EXPECT_EQ(subtypeOf("mpeg2-422.mxf"), onlyOurs("mpeg2"));
    EXPECT_EQ(subtypeOf("hevc-main10-hdr.mp4"), MFVideoFormat_HEVC);
    EXPECT_EQ(subtypeOf("hevc-422-10.mp4"), onlyOurs("hevc"));
    EXPECT_EQ(subtypeOf("aac-51.flv", kFirstAudio), MFAudioFormat_AAC);
    EXPECT_EQ(subtypeOf("aac-71.mkv", kFirstAudio), onlyOurs("aac"));
}

// Windows opens these files itself. Only when it would fail with what is inside, ours takes them.
TEST(RescueHandler, TakesWhatWindowsCannotPlay)
{
    const std::pair<const char*, bool> files[] = {
        {"h264-422-10.mp4", true},   {"hevc-422-10.mp4", true}, {"ffv1.mkv", true},
        {"aac-71.mkv", true},        {"mpeg2-422.mkv", true},   {"mpeg2.mpg", false},
        {"mp2.mp4", true},           {"mp3.mp4", false},        {"hevc-main10-hdr.mp4", false},
        {"av1-main10.mp4", false},   {"eac3-51.mp4", false},    {"alac.m4a", false},
        {"prores-422hq.mov", false}, {"dnxhr-hq.mov", false},   {"movie-hevc-eac3.mkv", false},
        {"dts-51.mkv", false},       {"pcm.mkv", false},        {"movie-av1-opus.webm", false},
        {"h264.flv", false},
    };
    for (const auto& [file, isExpected] : files)
    {
        const auto path = MediaPath(file);
        const auto stream = OpenFile(path);
        wil::com_ptr<IMFMediaSource> source;
        const HRESULT result = OpenWithOurSource(stream.get(), path.c_str(), &source, true);
        EXPECT_EQ(result, isExpected ? S_OK : MF_E_UNSUPPORTED_BYTESTREAM_TYPE) << file;
        if (source)
        {
            EXPECT_HRESULT_SUCCEEDED(source->Shutdown());
        }
        else
        {
            QWORD position = 1;
            EXPECT_HRESULT_SUCCEEDED(stream->GetCurrentPosition(&position));
            EXPECT_EQ(position, 0u) << file << " has to be as it was for the next one";
        }
    }
}

TEST(MediaSource, GoesAwayAfterShutdown)
{
    auto source = OpenSource("movie-flv.flv");
    wil::com_ptr<IMFPresentationDescriptor> presentation;
    ASSERT_HRESULT_SUCCEEDED(source->CreatePresentationDescriptor(&presentation));
    wil::unique_prop_variant start;
    ASSERT_HRESULT_SUCCEEDED(InitPropVariantFromInt64(0, &start));
    ASSERT_HRESULT_SUCCEEDED(source->Start(presentation.get(), &GUID_NULL, &start));
    auto stream = ObjectOf<IMFMediaStream>(NextEvent(source.get()).get());
    stream->RequestSample(nullptr);
    ASSERT_HRESULT_SUCCEEDED(source->Shutdown());

    DWORD characteristics = 0;
    wil::com_ptr<IMFMediaEvent> event;
    EXPECT_EQ(source->Shutdown(), MF_E_SHUTDOWN);
    EXPECT_EQ(source->GetCharacteristics(&characteristics), MF_E_SHUTDOWN);
    EXPECT_EQ(source->Start(presentation.get(), &GUID_NULL, &start), MF_E_SHUTDOWN);
    EXPECT_EQ(source->Stop(), MF_E_SHUTDOWN);
    EXPECT_EQ(source->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event), MF_E_SHUTDOWN);
    EXPECT_EQ(stream->RequestSample(nullptr), MF_E_SHUTDOWN);
    EXPECT_EQ(stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event), MF_E_SHUTDOWN);

    // Its queue may hold the last reference for a moment.
    stream.reset();
    IMFMediaSource* last = source.detach();
    last->AddRef();
    for (int i = 0; i < 100 && last->Release() > 1; ++i)
    {
        last->AddRef();
        Sleep(10);
    }
    EXPECT_EQ(last->Release(), 0u) << "the source is leaked";
}

// --- Bad files -----------------------------------------------------------------------------------------------------

TEST(MediaSource, RefusesOtherFiles)
{
    for (const char* name : {"generate.ps1", "hevc-main.mp4.framemd5"})
    {
        wil::com_ptr<IMFMediaSource> source;
        const auto path = MediaPath(name);
        EXPECT_EQ(OpenWithOurSource(OpenFile(path).get(), path.c_str(), &source), MF_E_UNSUPPORTED_BYTESTREAM_TYPE)
            << name;
    }
    wil::com_ptr<IMFMediaSource> source;
    EXPECT_HRESULT_FAILED(OpenWithOurSource(StreamFromMemory(std::array<uint8_t, 1>{}).get(), L"empty.flv", &source));
}

TEST(InputStream, EndsWhereTheDataEnds)
{
    const std::array<uint8_t, 100> data{1, 2, 3};
    wil::com_ptr<IStream> memory;
    memory.attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    const auto input = lc::InputStream::Create(memory.get());
    AVIOContext* context = input->Context();
    EXPECT_EQ(avio_r8(context), 1);
    for (const int64_t position : {int64_t{1} << 20, int64_t{1} << 32, (int64_t{1} << 40) + 1})
    {
        EXPECT_EQ(avio_seek(context, position, SEEK_SET), position);
        EXPECT_EQ(avio_r8(context), 0);
        EXPECT_TRUE(avio_feof(context));
    }
    EXPECT_EQ(avio_seek(context, 1, SEEK_SET), 1);
    EXPECT_EQ(avio_r8(context), 2);
    EXPECT_FALSE(avio_feof(context));
}

// What a QuickTime file says about its colours, cut off at every place.
TEST(SampleEntry, MayEndAnywhere)
{
    const std::vector<uint8_t> file = ReadFile(MediaPath("smc.mov"));
    constexpr std::string_view kName = "stsd";
    const auto name = std::search(file.begin(), file.end(), kName.begin(), kName.end());
    ASSERT_NE(name, file.end());
    const auto start = static_cast<size_t>(name - file.begin()) - 4;
    const size_t size = size_t{file[start + 2]} << 8 | file[start + 3];
    const auto description = std::span(file).subspan(start, size);
    const auto entry = lc::FindSampleEntry(description, 0);
    ASSERT_GT(entry.size(), 2000u);
    EXPECT_TRUE(lc::FindSampleEntry(description, 1).empty()) << "there is only one";
    for (size_t length = 0; length <= entry.size(); ++length)
    {
        const std::vector<uint8_t> part(entry.begin(), entry.begin() + static_cast<ptrdiff_t>(length));
        EXPECT_TRUE(lc::FindSampleEntry(part, 0).size() <= length);
        const lc::QuickTimeColors colors = lc::ReadQuickTimeColors(part, AV_CODEC_ID_SMC);
        EXPECT_EQ(colors.palette.size(), length < 86 ? 0u : 256u) << length;
    }
}

class DamagedFile : public ::testing::TestWithParam<const char*>
{
};

// Decodes whatever can be decoded. The only thing expected is that the process is still there afterwards.
void PlayDamaged(std::span<const uint8_t> data, const wchar_t* name)
{
    wil::com_ptr<IMFMediaSource> source;
    if (SUCCEEDED(OpenWithOurSource(StreamFromMemory(data).get(), name, &source, true)))
    {
        std::exchange(source, nullptr)->Shutdown();
    }
    if (FAILED(OpenWithOurSource(StreamFromMemory(data).get(), name, &source)))
    {
        return;
    }
    wil::com_ptr<IMFSourceReader> reader;
    ASSERT_HRESULT_SUCCEEDED(MFCreateSourceReaderFromMediaSource(source.get(), nullptr, &reader));
    try
    {
        DecodeVideo(reader.get(), MFVideoFormat_NV12);
    }
    catch (const wil::ResultException&)
    {
    }
    source->Shutdown();
}

TEST_P(DamagedFile, DoesNoHarm)
{
    const std::vector<uint8_t> original = ReadFile(MediaPath(GetParam()));
    const std::wstring name = MediaPath(GetParam()).filename();
    for (const size_t part : {1, 2, 5, 7, 9})
    {
        PlayDamaged(std::span(original).first(original.size() * part / 10), name.c_str());
    }
    // The same damage on every run, so that a failure can be repeated.
    uint32_t random = 1;
    const auto next = [&random] {
        random = random * 1664525 + 1013904223;
        return random >> 8;
    };
    for (int variant = 0; variant < 12; ++variant)
    {
        std::vector<uint8_t> damaged = original;
        for (int i = 0; i < 1 << (variant % 6); ++i)
        {
            damaged[next() % damaged.size()] ^= static_cast<uint8_t>(1 + next() % 255);
        }
        PlayDamaged(damaged, name.c_str());
    }
}

INSTANTIATE_TEST_SUITE_P(Media, DamagedFile,
                         ::testing::Values("hevc-main.mp4", "hevc-main.mkv", "hevc-main.ts", "av1-main.mkv",
                                           "vp9-profile0.webm", "vp8.webm", "mpeg2.ts", "mpeg2.mpg", "prores-422hq.mov",
                                           "dnxhr-hq.mxf", "ffv1.mkv", "theora.ogv", "sorenson.flv", "h264.flv",
                                           "xvid.avi", "utvideo-rgb.avi", "cinepak.avi", "rv20.rm",
                                           "movie-hevc-eac3.mkv", "movie-flv.flv", "mpeg2-422.mxf", "h264-422-10.mxf",
                                           "prores-interlaced.mov", "qtrle.mov", "smc.mov", "dv.mov"),
                         [](const auto& info) {
                             std::string name = info.param;
                             std::ranges::replace_if(
                                 name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
                             return name;
                         });

} // namespace
} // namespace lctest
