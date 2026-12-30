// The media source: descriptions, seeking, the order of events, and files that are not in order.

#include "pch.h"

#include "codecs/codec_table.h"
#include "codecs/stream_format.h"
#include "common/input_stream.h"
#include "setup/containers.h"
#include "source/demuxer.h"
#include "source/media_source.h"
#include "source/rescue.h"
#include "source/stream_type.h"
#include "subtitles/subtitle_feed.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <shlwapi.h>

extern "C"
{
#include <libavutil/crc.h>
}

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
    {"movie-flv.flv", 2, 1.0, true},
    {"movie-hevc-eac3.mkv", 2, 1.0, true},
    {"movie-amv.amv", 2, 1.0, true},
    {"movie-av1-opus.webm", 2, 1.0, true},
    {"movie-mpeg2-ac3.ts", 2, 1.0, true},
    {"movie.swf", 2, 1.0, true},
    {"movie.wtv", 2, 1.0, true},
    {"hevc-main.mp4", 1, 1.0, true},
    {"dnxhr-hq.mxf", 1, 0.2, true},
    {"theora.ogv", 1, 0.33, true},
    {"rv20.rm", 1, 1.0, true},
    {"huffyuv.avi", 1, 0.13, true},
    {"mpeg2.mpg", 1, 1.0, true},
    {"av1-main.ivf", 1, 1.0, true},
    {"av2-main.ivf", 1, 1.0, true},
    {"av2-main10.mp4", 1, 1.0, true},
    {"av2-stereo.obu", 1, 1.2, true}, // it does not say how fast it is
    {"hevc-main.hevc", 1, 1.0, true},
    {"dts-51.dts", 1, 1.0, true},
    {"vorbis.ogg", 1, 1.0, true},
    {"wavpack.wv", 1, 1.0, true},
    {"mpeg2-422.mxf", 1, 0.5, true},
    {"asv2.avi", 1, 0.13, true},
    {"roq.roq", 1, 0.33, true},
    {"adx.adx", 1, 1.0, true},
    {"sbc.sbc", 1, 1.0, true},
    {"music.mod", 1, 0.96, true},
    {"music.vgz", 1, 1.0, true},
    {"recording.webm", 2, 1.0, true},
    {"recording.mp4", 2, 1.05, true},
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

// The source is far ahead of what is seen, so this happens whenever somebody pauses near the end of a film.
TEST(MediaSource, TellsTheEndAgainAfterAPause)
{
    Session session("dnxhr-hq.mxf");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    MediaEventType type = MEUnknown;
    for (int i = 0; i < 100 && type != MEEndOfStream; ++i)
    {
        ASSERT_HRESULT_SUCCEEDED(session.stream->RequestSample(nullptr));
        type = TypeOf(NextEvent(session.stream.get()).get());
    }
    ASSERT_EQ(type, MEEndOfStream);
    EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), MEEndOfPresentation);

    ASSERT_HRESULT_SUCCEEDED(session.source->Pause());
    EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), MESourcePaused);
    EXPECT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEStreamPaused);
    session.StartAndWait(std::nullopt, MESourceStarted, MEStreamStarted);
    EXPECT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEEndOfStream);
    EXPECT_EQ(TypeOf(NextEvent(session.source.get()).get()), MEEndOfPresentation);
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

TEST(MediaSource, AnswersRequestsMadeRightAfterTheStart)
{
    // The source has not even begun to jump when these come.
    Session session("hevc-main.mkv");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    const auto jump = [&](LONGLONG target, double expected) {
        ASSERT_HRESULT_SUCCEEDED(session.Start(target));
        ASSERT_HRESULT_SUCCEEDED(session.stream->RequestSample(nullptr));
        ASSERT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEStreamSeeked);
        const auto event = NextEvent(session.stream.get());
        ASSERT_EQ(TypeOf(event.get()), MEMediaSample);
        EXPECT_NEAR(static_cast<double>(TimeOf(ObjectOf<IMFSample>(event.get()).get())), expected, 20'000);
    };
    jump(kSecond * 8 / 10, 0.5 * kSecond);
    jump(kSecond * 2 / 10, 0);

    // The same at the end, where requests are refused otherwise.
    for (int i = 1; i < 30; ++i)
    {
        session.NextSample();
    }
    ASSERT_HRESULT_SUCCEEDED(session.stream->RequestSample(nullptr));
    ASSERT_EQ(TypeOf(NextEvent(session.stream.get()).get()), MEEndOfStream);
    EXPECT_EQ(session.stream->RequestSample(nullptr), MF_E_END_OF_STREAM);
    jump(kSecond * 8 / 10, 0.5 * kSecond);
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
                             "mpeg2.ts", "mpeg2.mpg", "movie-mpeg2-ac3.ts", "av1-main.ivf", "av2-main.ivf",
                             "av2-stereo.obu", "hevc-main.hevc", "recording.webm", "recording.mp4"})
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

// What comes first after a jump, or after opening the file.
std::vector<std::string> NextSamples(IMFSourceReader* reader, int count)
{
    std::vector<std::string> samples;
    for (int i = 0; i < count; ++i)
    {
        DWORD stream = 0;
        DWORD flags = 0;
        LONGLONG time = 0;
        wil::com_ptr<IMFSample> sample;
        THROW_IF_FAILED(
            reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &stream, &flags, &time, &sample));
        if (sample)
        {
            samples.push_back(std::to_string(stream) + " " + std::to_string(time) + " " + Md5(Contents(sample.get())));
        }
    }
    return samples;
}

TEST(MediaSource, JumpsToTheBeginningAndToTheEnd)
{
    // Every kind of container finds its way in another way, and some have no index at all.
    for (const char* name : {"movie-flv.flv",
                             "movie-hevc-eac3.mkv",
                             "movie-av1-opus.webm",
                             "movie-mpeg2-ac3.ts",
                             "aac-51-side.ts",
                             "mpeg2.mpg",
                             "mpeg2-422.mpg",
                             "mpeg2.ts",
                             "h264-422-10.ts",
                             "hevc-main.mp4",
                             "aac-51-side.mp4",
                             "png.mov",
                             "dnxhr-hq.mxf",
                             "mpeg2-422.mxf",
                             "theora.ogv",
                             "vorbis.ogg",
                             "rv20.rm",
                             "huffyuv.avi",
                             "av1-main.ivf",
                             "av2-main.ivf",
                             "av2-main10.mp4",
                             "av2-stereo.obu",
                             "dts-51.dts",
                             "wavpack.wv",
                             "flac-32.flac",
                             "aac-71.aac",
                             "movie-amv.amv",
                             "recording.webm",
                             "recording.mp4",
                             "hevc-main.hevc",
                             "asv2.avi",
                             "roq.roq",
                             "adx.adx",
                             "sbc.sbc",
                             "music.mod",
                             "music.nsf",
                             "music.vgz"})
    {
        SCOPED_TRACE(name);
        const auto reader = OpenReader(MediaPath(name), {.ourSource = true});
        wil::unique_prop_variant duration;
        ASSERT_HRESULT_SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                                  MF_PD_DURATION, &duration));
        const auto jump = [&](LONGLONG target) {
            wil::unique_prop_variant position;
            THROW_IF_FAILED(InitPropVariantFromInt64(target, &position));
            return reader->SetCurrentPosition(GUID_NULL, position);
        };
        const std::vector<std::string> beginning = NextSamples(reader.get(), 2);
        ASSERT_FALSE(beginning.empty());
        const auto end = static_cast<LONGLONG>(duration.uhVal.QuadPart);
        for (const LONGLONG target : {end, end / 2, LONGLONG{1}})
        {
            EXPECT_HRESULT_SUCCEEDED(jump(target)) << target;
            NextSamples(reader.get(), 1);
            ASSERT_HRESULT_SUCCEEDED(jump(0));
            EXPECT_EQ(NextSamples(reader.get(), 2), beginning) << "after " << target;
        }
    }
}

// These files count their pictures. That is only the same as their length if a unit of time is as long as a picture.
TEST(Demuxer, KnowsHowLongIvfFilesTake)
{
    const auto durationOf = [](std::span<const uint8_t> file) {
        return lc::Demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.ivf").Duration();
    };
    const std::vector<uint8_t> original = ReadFile(MediaPath("av1-main.ivf"));
    EXPECT_EQ(durationOf(original), kSecond);

    // What FFmpeg makes of an MP4 file has 512 units per picture.
    constexpr uint32_t kUnits = 512;
    constexpr size_t kHeader = 32;
    std::vector<uint8_t> film = original;
    const auto change = [&]<typename T>(size_t place, T) {
        T number{};
        memcpy(&number, &film.at(place), sizeof(number));
        number *= kUnits;
        memcpy(&film[place], &number, sizeof(number));
    };
    change(16, uint32_t{});
    for (size_t place = kHeader; place + 12 <= film.size();)
    {
        uint32_t size = 0;
        memcpy(&size, &film[place], sizeof(size));
        change(place + sizeof(size), uint64_t{});
        place += 12 + size;
    }
    EXPECT_EQ(durationOf(film), kSecond);

    // Nobody has written the number after the last picture. Then they are counted.
    std::ranges::fill(std::span(film).subspan(24, 4), uint8_t{0xff});
    EXPECT_NEAR(static_cast<double>(durationOf(film)), kSecond, 0.05 * kSecond);
}

TEST(MediaSource, PlaysBareStreamsAgain)
{
    Session session("hevc-main.hevc");
    session.StartAndWait(0, MESourceStarted, MEStreamStarted);
    const auto first = Contents(session.NextSample().get());
    const auto second = Contents(session.NextSample().get());
    session.StartAndWait(0, MESourceSeeked, MEStreamSeeked);
    EXPECT_EQ(Contents(session.NextSample().get()), first);
    EXPECT_EQ(Contents(session.NextSample().get()), second);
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
    EXPECT_EQ(subtypeOf("aac-51-side.mp4", kFirstAudio), onlyOurs("aac"));
    EXPECT_EQ(subtypeOf("aac-51-side.ts", kFirstAudio), onlyOurs("aac"));
}

// H.264 without any loss has another number in its headers, and only few decoders know it.
TEST(MediaSource, KeepsLosslessVideo)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("h264.flv"));
    constexpr uint8_t kHigh = 100;
    constexpr uint8_t kHigh444 = 244;
    int changes = 0;
    for (size_t i = 1; i < 1000; ++i)
    {
        const bool isAfterStart = file[i - 1] == 1 || file[i - 1] == 0x67; // of the configuration, of the sequence
        if (isAfterStart && file[i] == kHigh)
        {
            file[i] = kHigh444;
            ++changes;
        }
    }
    ASSERT_EQ(changes, 2);
    wil::com_ptr<IMFMediaSource> source;
    ASSERT_HRESULT_SUCCEEDED(OpenWithOurSource(StreamFromMemory(file).get(), L"video.flv", &source));
    wil::com_ptr<IMFSourceReader> reader;
    ASSERT_HRESULT_SUCCEEDED(MFCreateSourceReaderFromMediaSource(source.get(), nullptr, &reader));
    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(reader->GetNativeMediaType(kFirstVideo, 0, &type));
    GUID subtype{};
    ASSERT_HRESULT_SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    EXPECT_EQ(subtype, lc::SubtypesOf(*lc::FindCodec("h264")).back().guid);
}

// After a jump, some pictures cannot be decoded, because they need one that was skipped. They have no time, or the
// decoder of Windows would give it to another one.
TEST(MediaSource, ForgetsTheTimesOfPicturesThatNeedOthers)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("mpeg2.mpg"));
    // Whether the first samples from a place on are shown before (<) or after (>) the first one, or have no time (-).
    const auto readFrom = [&](LONGLONG target) {
        wil::com_ptr<IMFMediaSource> source;
        THROW_IF_FAILED(OpenWithOurSource(StreamFromMemory(file).get(), L"film.mpg", &source));
        wil::com_ptr<IMFSourceReader> reader;
        THROW_IF_FAILED(MFCreateSourceReaderFromMediaSource(source.get(), nullptr, &reader));
        wil::unique_prop_variant position;
        THROW_IF_FAILED(InitPropVariantFromInt64(target, &position));
        THROW_IF_FAILED(reader->SetCurrentPosition(GUID_NULL, position));
        std::string times;
        std::optional<LONGLONG> first;
        while (times.size() < 6)
        {
            DWORD flags = 0;
            wil::com_ptr<IMFSample> sample;
            THROW_IF_FAILED(reader->ReadSample(kFirstVideo, 0, nullptr, &flags, nullptr, &sample));
            THROW_HR_IF_NULL(E_UNEXPECTED, sample);
            LONGLONG time = 0;
            const bool isKnown = SUCCEEDED(sample->GetSampleTime(&time));
            first = first.value_or(time);
            times += !isKnown ? '-' : time < *first ? '<' : '>';
        }
        source->Shutdown();
        return times;
    };
    EXPECT_EQ(readFrom(0), ">>>>>>") << "nothing was skipped";
    EXPECT_EQ(readFrom(kSecond * 6 / 10), ">-->>>");

    // If the file says that every group of pictures stands alone, all of them can be decoded.
    constexpr std::array<uint8_t, 4> kGroup = {0, 0, 1, 0xb8};
    auto group = std::search(file.begin(), file.end(), kGroup.begin(), kGroup.end());
    while (group != file.end())
    {
        group[7] |= 0x40;
        group = std::search(group + 1, file.end(), kGroup.begin(), kGroup.end());
    }
    EXPECT_EQ(readFrom(kSecond * 6 / 10), "><<>>>");
}

// Without a container nobody says when the pictures are to be seen. They just follow each other, in a stream that does
// not tell its rate 25 times in a second.
TEST(MediaSource, KnowsTheTimesInBareStreams)
{
    const auto reader = OpenReader(MediaPath("hevc-untimed.hevc"), {.ourSource = true});
    const Video video = DecodeVideo(reader.get(), MFVideoFormat_NV12);
    ASSERT_EQ(video.pictures.size(), 125u);
    for (size_t i = 0; i < video.pictures.size(); ++i)
    {
        ASSERT_NEAR(static_cast<double>(video.pictures[i].time), static_cast<double>(i) * kSecond / 25, 10'000) << i;
    }
}

// Pictures are not shown in the order in which they are decoded. A decoder that does not know how far that goes loses
// some of them in the beginning.
TEST(MediaSource, TellsHowManyPicturesWait)
{
    wil::com_ptr<IMFMediaType> type;
    const auto reader = OpenReader(MediaPath("h264.flv"), {.ourSource = true});
    ASSERT_HRESULT_SUCCEEDED(reader->GetNativeMediaType(kFirstVideo, 0, &type));
    const lc::StreamFormat format = lc::ReadStreamFormat(type.get());
    EXPECT_EQ(format.videoDelay, 2);
    const lc::CodecContextPtr context(avcodec_alloc_context3(nullptr));
    lc::ApplyStreamFormat(format, *context);
    EXPECT_EQ(context->has_b_frames, 2);
}

// The AAC decoder of Windows stops working with some arrangements of loudspeakers when it is told what it has to find
// out itself.
TEST(MediaSource, LetsWindowsFindTheLoudspeakersOfAac)
{
    wil::com_ptr<IMFMediaType> type;
    const auto reader = OpenReader(MediaPath("aac-51.flv"), {.ourSource = true});
    ASSERT_HRESULT_SUCCEEDED(reader->GetNativeMediaType(kFirstAudio, 0, &type));
    EXPECT_EQ(MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_NUM_CHANNELS, 0), 6u);
    EXPECT_EQ(type->GetItem(MF_MT_AUDIO_CHANNEL_MASK, nullptr), MF_E_ATTRIBUTENOTFOUND);
}

// Windows opens these files itself. Only when it would fail with what is inside, ours takes them.
TEST(RescueHandler, TakesWhatWindowsCannotPlay)
{
    const std::pair<const char*, bool> files[] = {
        {"h264-422-10.mp4", true},
        {"hevc-422-10.mp4", true},
        {"ffv1.mkv", true},
        {"aac-71.mkv", true},
        {"mpeg2-422.mkv", true},
        {"mp2.mp4", true},
        {"mp3.mp4", false},
        {"hevc-main10-hdr.mp4", false},
        {"av1-main10.mp4", false},
        {"av2-main10.mp4", true},
        {"eac3-51.mp4", false},
        {"alac.m4a", false},
        {"alac.mp4", true}, // says more about its sound than Windows understands
        {"ac3.mov", true},
        {"prores-422hq.mov", false},
        {"dnxhr-hq.mov", false},
        {"movie-hevc-eac3.mkv", false},
        {"dts-51.mkv", false},
        {"pcm.mkv", false},
        {"movie-av1-opus.webm", false},
        {"h264.flv", false},
        {"aac-51-side.mp4", true},
        {"alac-51.mkv", true},
        {"flac.flac", false},
        {"flac-32.flac", true},
        {"h264-422-10.avi", true},
        {"h264.avi", true}, // it would show the pictures in the wrong order
        {"h264-no-b.avi", false},
        {"flac.avi", true},
        {"vc1.mkv", true}, // its headers are written in another way than Windows does it
        // It has no name for these, or does not know that they have this one.
        {"asv2.avi", true},
        {"dirac.mkv", true},
        {"snow.avi", true},
        {"zlib.avi", true},
        {"speedhq.mov", true},
        {"s302m.ts", true},
        {"gif.mov", true},
        {"targa.mov", true},
        {"yuyv.avi", true},
        {"movie.wtv", true}, // what it has for these is left over from another time
        // Nobody has finished them, so it would not know how long they are.
        {"recording.webm", true},
        {"recording.mp4", true},
        {"locked.mp4", false}, // but only it can ask for the key
        {"smc.mov", false},
        {"msrle.avi", false},
        {"msrle-palettes.avi", true}, // it would not say what the new colours are
        {"xvid.avi", false},
        // It could play these, but would not show their subtitles.
        {"subtitles.mp4", lc::SubtitleFeed::IsSupported()},
        {"subtitles.webm", lc::SubtitleFeed::IsSupported()},
        {"subtitles.m2ts", lc::SubtitleFeed::IsSupported()},
        {"broadcast.ts", lc::SubtitleFeed::IsSupported()},
        {"teletext.ts", lc::SubtitleFeed::IsSupported()},
        // The headers of broadcasts and DVDs are in the stream.
        {"h264-422-10.ts", true},
        {"aac-51-side.ts", true},
        {"bluray-pcm.m2ts", true},
        {"vc1.m2ts", true},
        {"truehd.m2ts", true},
        {"opus.ts", true},
        {"aac.m2ts", true}, // the file does not say what it is
        {"mpeg2-422.mpg", true},
        {"h264.mpg", true},
        {"aac-71.aac", true},
        {"mpeg2.ts", false},
        {"movie-mpeg2-ac3.ts", false},
        {"hevc-main.ts", false},
        // Too short for the source of Windows
        {"mpeg1.mpg", true},
        {"mpeg2.mpg", true},
        {"dvd-pcm.mpg", true},
        {"movie-mpeg1-mp2.mpg", true},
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

// A broadcast whose second stream is announced in another way, with a new type and what is said about it in addition.
// The table with that can be changed further before it gets its checksum.
std::vector<uint8_t> Announce(
    const std::vector<uint8_t>& broadcast, uint8_t type, const std::vector<uint8_t>& descriptors,
    const std::function<void(std::vector<uint8_t>&)>& change = [](auto&) {})
{
    constexpr size_t kPacketSize = 188;
    constexpr size_t kFirstStream = 12;
    std::vector<uint8_t> result;
    uint8_t count = 0;
    for (size_t start = 0; start + kPacketSize <= broadcast.size(); start += kPacketSize)
    {
        const auto packet = std::span(broadcast).subspan(start, kPacketSize);
        const bool isMap = (packet[1] & 0x5f) == 0x50 && packet[2] == 0; // the number FFmpeg gives it, and a beginning
        if (!isMap)
        {
            result.insert(result.end(), packet.begin(), packet.end());
            continue;
        }
        const auto before = packet.subspan(5);
        std::vector<uint8_t> table(before.begin(), before.begin() + kFirstStream + 5 + before[kFirstStream + 4]);
        const size_t second = table.size();
        table.insert(table.end(),
                     {type, before[second + 1], before[second + 2],
                      static_cast<uint8_t>(0xf0 | descriptors.size() >> 8), static_cast<uint8_t>(descriptors.size())});
        table.insert(table.end(), descriptors.begin(), descriptors.end());
        const size_t size = table.size() + 4 - 3; // what follows this number, together with the checksum
        table[1] = static_cast<uint8_t>(0xb0 | size >> 8);
        table[2] = static_cast<uint8_t>(size);
        change(table);
        const uint32_t checksum = av_crc(av_crc_get_table(AV_CRC_32_IEEE), UINT32_MAX, table.data(), table.size());
        for (int shift = 0; shift < 32; shift += 8)
        {
            table.push_back(static_cast<uint8_t>(checksum >> shift));
        }
        table.insert(table.begin(), 0); // it begins right here
        for (size_t written = 0; written < table.size(); written += kPacketSize - 4)
        {
            const uint8_t beginning = written == 0 ? 0x40 : 0;
            result.insert(result.end(), {0x47, static_cast<uint8_t>(beginning | 0x10), 0,
                                         static_cast<uint8_t>(0x10 | (count++ & 0x0f))});
            const auto part = std::span(table).subspan(written, std::min(kPacketSize - 4, table.size() - written));
            result.insert(result.end(), part.begin(), part.end());
            result.resize(result.size() + kPacketSize - 4 - part.size(), 0xff);
        }
    }
    return result;
}

// Those who do not see the pictures get a sound of their own, on which somebody describes them.
TEST(MediaSource, NamesTheSoundsOfBroadcasts)
{
    const std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const auto describe = [&](const std::vector<uint8_t>& descriptors) {
        const std::vector<uint8_t> file = Announce(broadcast, 0x81, descriptors);
        wil::com_ptr<IMFMediaSource> source;
        THROW_IF_FAILED(OpenWithOurSource(StreamFromMemory(file).get(), L"film.ts", &source));
        const auto shutDown = wil::scope_exit([&] { source->Shutdown(); });
        wil::com_ptr<IMFPresentationDescriptor> presentation;
        THROW_IF_FAILED(source->CreatePresentationDescriptor(&presentation));
        BOOL isSelected = FALSE;
        wil::com_ptr<IMFStreamDescriptor> sound;
        THROW_IF_FAILED(presentation->GetStreamDescriptorByIndex(1, &isSelected, &sound));
        EXPECT_TRUE(isSelected);
        const auto text = [&](const GUID& key) {
            wil::unique_cotaskmem_string value;
            UINT32 length = 0;
            return SUCCEEDED(sound->GetAllocatedString(key, &value, &length)) ? value.get() : std::wstring();
        };
        return std::pair(text(MF_SD_LANGUAGE), text(MF_SD_STREAM_NAME));
    };
    constexpr uint8_t kLanguage = 0x0a;
    const auto [language, name] = describe({kLanguage, 4, 'i', 't', 'a', 0});
    EXPECT_EQ(language, L"it");
    EXPECT_GT(name.size(), 2u);
    EXPECT_EQ(describe({kLanguage, 4, 'i', 't', 'a', 3}), std::pair(language, name + L" (AD)"));
    EXPECT_EQ(describe({kLanguage, 4, 'N', 'A', 'R', 0}), std::pair(std::wstring(), std::wstring(L"AD")));
    EXPECT_EQ(describe({}), std::pair(std::wstring(), std::wstring()));
}

// On Italian television, the one in English often comes first.
TEST(MediaSource, StartsWithTheRightSound)
{
    using Stream = lc::Demuxer::Stream;
    const auto sound = [](const wchar_t* language, bool isDefault = false, bool describesPictures = false) {
        return Stream{
            .kind = lc::MediaKind::Audio,
            .language = language,
            .isDefault = isDefault,
            .describesPictures = describesPictures,
        };
    };
    const auto choose = [](const std::vector<Stream>& streams, const std::vector<std::wstring>& languages) {
        return lc::DefaultStream(streams, lc::MediaKind::Audio, languages);
    };
    const Stream video{.kind = lc::MediaKind::Video};
    const std::vector<std::wstring> italian{L"it", L"en"};
    EXPECT_EQ(choose({video, sound(L"en"), sound(L"it")}, italian), 2u);
    EXPECT_EQ(choose({video, sound(L"en"), sound(L"it")}, {L"en"}), 1u);
    EXPECT_EQ(choose({video, sound(L"en"), sound(L"it-IT")}, italian), 2u);
    EXPECT_EQ(choose({video, sound(L"fr"), sound(L"en")}, italian), 2u) << "better than nothing";
    EXPECT_EQ(choose({video, sound(L"en"), sound(L"it")}, {L"de"}), 1u);
    EXPECT_EQ(choose({video, sound(L""), sound(L"")}, italian), 1u);
    EXPECT_EQ(choose({video, sound(L"en", true), sound(L"it")}, italian), 1u) << "the file knows it better";
    EXPECT_EQ(choose({video, sound(L"en", true), sound(L"it", true)}, italian), 2u) << "but not here";
    EXPECT_EQ(choose({video, sound(L"it", false, true), sound(L"it")}, italian), 2u);
    EXPECT_EQ(choose({video, sound(L"it", false, true)}, italian), 1u);
    EXPECT_EQ(choose({video}, italian), std::nullopt);
}

// The source of Windows only looks at streams that are announced as something it knows. In a short file it does not
// even look, but believes the announcement.
TEST(RescueHandler, KnowsWhatWindowsSeesInBroadcasts)
{
    struct Case
    {
        uint8_t type;
        std::vector<uint8_t> descriptors;
        bool isLong;
        bool isExpected;
    };
    // Something of 200 bytes that does not matter, so that the table is spread over two packets.
    std::vector<uint8_t> verbose(202, 0x55);
    verbose[0] = 0x80;
    verbose[1] = 200;
    verbose.insert(verbose.end(), {0x6a, 1, 0});
    const Case cases[] = {
        {0x81, {}, false, false},
        {0x81, {}, true, false},
        {0x06, {0x6a, 1, 0}, false, true}, // Dolby Digital in Europe
        {0x06, {0x6a, 1, 0}, true, false},
        {0x06, verbose, true, false},
        {0x06, {5, 4, 'A', 'C', '-', '3'}, true, true}, // this is not enough for Windows
        {0x06, {}, true, true},
    };
    const std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    for (const Case& test : cases)
    {
        std::vector<uint8_t> file = Announce(broadcast, test.type, test.descriptors);
        ASSERT_LT(file.size(), 256u * 1024);
        while (test.isLong && file.size() < 300 * 1024)
        {
            file.insert(file.end(), {0x47, 0x1f, 0xff, 0x10}); // a packet without contents
            file.resize(file.size() + 184, 0xff);
        }
        wil::com_ptr<IMFMediaSource> source;
        EXPECT_EQ(OpenWithOurSource(StreamFromMemory(file).get(), L"film.ts", &source, true),
                  test.isExpected ? S_OK : MF_E_UNSUPPORTED_BYTESTREAM_TYPE)
            << int{test.type} << " " << ::testing::PrintToString(test.descriptors)
            << (test.isLong ? " long" : " short");
        if (source)
        {
            EXPECT_HRESULT_SUCCEEDED(source->Shutdown());
        }
    }
}

// Windows takes all sound in private streams for Dolby Digital, whatever the announcement says.
TEST(RescueHandler, TakesBroadcastsWithPrivateAac)
{
    constexpr std::array<uint8_t, 4> kSound{0, 0, 1, 0xc0};
    std::vector<uint8_t> broadcast = ReadFile(MediaPath("aac.ts"));
    EXPECT_FALSE(IsTaken(broadcast, L"sound.ts"));
    for (auto packet = std::ranges::search(broadcast, kSound).begin(); packet != broadcast.end();
         packet = std::search(packet + 1, broadcast.end(), kSound.begin(), kSound.end()))
    {
        packet[3] = 0xbd;
    }
    EXPECT_TRUE(IsTaken(broadcast, L"sound.ts"));
}

// A packet of a broadcast with a table, which gets its checksum.
std::vector<uint8_t> MakeTable(int stream, std::vector<uint8_t> table)
{
    constexpr size_t kPacketSize = 188;
    const uint32_t checksum = av_crc(av_crc_get_table(AV_CRC_32_IEEE), UINT32_MAX, table.data(), table.size());
    for (int shift = 0; shift < 32; shift += 8)
    {
        table.push_back(static_cast<uint8_t>(checksum >> shift));
    }
    std::vector<uint8_t> packet{0x47, static_cast<uint8_t>(0x40 | stream >> 8), static_cast<uint8_t>(stream), 0x10, 0};
    packet.insert(packet.end(), table.begin(), table.end());
    packet.resize(kPacketSize, 0xff);
    return packet;
}

// Some receivers begin a recording with tables of their own, and Windows believes that this is over when those of the
// channel follow. Others begin a moment before the film, while there is only sound.
TEST(RescueHandler, TakesBroadcastsWhoseTablesChange)
{
    const std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts")); // program 1, table 0x1000
    const auto beginWith = [&](uint8_t program, uint8_t table, bool hasPictures) {
        std::vector<uint8_t> file =
            MakeTable(0, {0, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, program, static_cast<uint8_t>(0xe0 | table), 0});
        std::vector<uint8_t> streams{2, 0xb0, 18, 0, program, 0xc1, 0, 0, 0xe1, 0, 0xf0, 0, 0x81, 0xe1, 1, 0xf0, 0};
        if (hasPictures)
        {
            streams[2] += 5;
            streams.insert(streams.end(), {2, 0xe1, 0, 0xf0, 0});
        }
        const std::vector<uint8_t> map = MakeTable(table << 8, streams);
        file.insert(file.end(), map.begin(), map.end());
        file.insert(file.end(), broadcast.begin(), broadcast.end());
        return file;
    };
    EXPECT_FALSE(IsTaken(beginWith(1, 0x10, true), L"film.ts"));
    for (const std::vector<uint8_t>& file : {beginWith(7, 0x0f, true), beginWith(1, 0x10, false)})
    {
        EXPECT_TRUE(IsTaken(file, L"film.ts"));
        const lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.ts");
        ASSERT_EQ(demuxer.Streams().size(), 2u);
        EXPECT_TRUE(std::ranges::any_of(
            demuxer.Streams(), [](const lc::Demuxer::Stream& stream) { return stream.kind == lc::MediaKind::Video; }));
    }
}

// Windows looks for the first frame of the sound to find out what it is. When a recording begins with half of one, it
// can be wrong, and is silent then.
TEST(RescueHandler, TakesBroadcastsThatBeginInTheMiddleOfASound)
{
    constexpr std::array<uint8_t, 4> kSound{0, 0, 1, 0xc0};
    std::vector<uint8_t> file = ReadFile(MediaPath("two-programs.ts"));
    while (file.size() < 300 * 1024)
    {
        file.insert(file.end(), {0x47, 0x1f, 0xff, 0x10}); // a packet without contents
        file.resize(file.size() + 184, 0xff);
    }
    EXPECT_FALSE(IsTaken(file, L"film.ts"));
    const auto sound = std::ranges::search(file, kSound).begin();
    ASSERT_GT(file.end() - sound, 188);
    const auto frame = sound + 9 + sound[8];
    ASSERT_EQ(*frame, 0xff);
    *frame = 0;
    EXPECT_TRUE(IsTaken(file, L"film.ts"));
}

// Whoever makes a file that does not tell the truth can also make a checksum that is right.
TEST(RescueHandler, SurvivesWrongAnnouncements)
{
    std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    broadcast.resize(188 * 40);
    uint32_t random = 1;
    const auto next = [&random] {
        random = random * 1664525 + 1013904223;
        return random >> 8;
    };
    for (int variant = 0; variant < 1000; ++variant)
    {
        const std::vector<uint8_t> file =
            Announce(broadcast, 0x06, {0x0a, 4, 'i', 't', 'a', 0, 0x6a, 1, 0}, [&](auto& table) {
                for (int i = 0; i <= variant % 4; ++i)
                {
                    table[next() % table.size()] = static_cast<uint8_t>(next());
                }
            });
        wil::com_ptr<IMFMediaSource> source;
        if (SUCCEEDED(OpenWithOurSource(StreamFromMemory(file).get(), L"film.ts", &source, true)))
        {
            EXPECT_HRESULT_SUCCEEDED(source->Shutdown());
        }
    }
}

// When the times of all units in a file are to be shown, by stream.
std::array<std::vector<int64_t>, 2> ReadTimes(const std::vector<uint8_t>& file)
{
    lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.ts");
    demuxer.Select(0, true);
    demuxer.Select(1, true);
    std::array<std::vector<int64_t>, 2> times;
    while (const auto unit = demuxer.Read())
    {
        times.at(unit->stream).push_back(unit->packet->dts);
    }
    return times;
}

// Two recordings in one file, one simply after the other. Players would wait forever for the time to go on.
TEST(Demuxer, GoesOnWhenTimesStartOver)
{
    const std::vector<uint8_t> recording = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    std::vector<uint8_t> file = recording;
    file.insert(file.end(), recording.begin(), recording.end());
    const auto once = ReadTimes(recording);
    const auto twice = ReadTimes(file);
    std::array<int64_t, 2> shifts{};
    for (size_t stream = 0; stream < 2; ++stream)
    {
        const size_t count = once[stream].size();
        ASSERT_GT(count, 20u);
        ASSERT_EQ(twice[stream].size(), 2 * count);
        for (size_t i = 1; i < 2 * count; ++i)
        {
            ASSERT_GT(twice[stream][i], twice[stream][i - 1]) << "stream " << stream << ", unit " << i;
        }
        shifts[stream] = twice[stream].back() - once[stream].back();
        EXPECT_NEAR(static_cast<double>(shifts[stream]), 1.0 * kSecond, 0.1 * kSecond);
    }
    EXPECT_EQ(shifts[0], shifts[1]) << "sound and pictures do not fit together any more";
}

TEST(Demuxer, DoesNotBelieveASingleWrongTime)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const auto expected = ReadTimes(file);
    constexpr std::array<uint8_t, 4> kSound{0, 0, 1, 0xbd};
    constexpr std::array<uint8_t, 5> kZero{0x21, 0, 1, 0, 1};
    auto place = file.begin();
    for (int i = 0; i < 4; ++i)
    {
        place = std::search(place + 1, file.end(), kSound.begin(), kSound.end());
        ASSERT_NE(place, file.end());
    }
    std::ranges::copy(kZero, place + 9);
    const auto actual = ReadTimes(file);
    EXPECT_EQ(actual[0], expected[0]);
    ASSERT_EQ(actual[1].size(), expected[1].size());
    EXPECT_EQ(actual[1].back(), expected[1].back());
    for (size_t i = 0; i < actual[1].size(); ++i)
    {
        EXPECT_NEAR(static_cast<double>(actual[1][i]), static_cast<double>(expected[1][i]), 0.2 * kSecond) << i;
    }
}

// Windows opens such files when they are longer than 3 MiB, unless there are pictures in them that it does not know.
TEST(RescueHandler, LeavesLongFilesFromDvds)
{
    EXPECT_FALSE(IsTaken(ReadLongDvd("mpeg2.mpg"), L"film.mpg"));
    EXPECT_TRUE(IsTaken(ReadLongDvd("mpeg2-422.mpg"), L"film.mpg"));
}

// Some begin with a table that calls the sound private data. Windows does not look any further.
TEST(RescueHandler, TakesDvdsThatHideTheirSound)
{
    constexpr ptrdiff_t kPackHeader = 14;
    const std::vector<uint8_t> film = ReadLongDvd("dvd-pcm.mpg");
    EXPECT_FALSE(IsTaken(film, L"film.mpg"));
    for (const uint8_t type : {uint8_t{0x06}, uint8_t{0x81}})
    {
        std::vector<uint8_t> file = film;
        file.insert(file.begin() + kPackHeader,
                    {0, 0, 1, 0xbc, 0, 18, 0xe0, 0xff, 0, 0, 0, 8, 2, 0xe0, 0, 0, type, 0xbd, 0, 0, 0, 0, 0, 0});
        EXPECT_EQ(IsTaken(file, L"film.mpg"), type == 0x06) << int{type};
    }
}

// It would not show the subtitles, and the first one may come late. Broadcasts have others at the same place.
TEST(RescueHandler, TakesDvdsWithSubtitles)
{
    constexpr std::array<uint8_t, 4> kSubtitles{0, 0, 1, 0xbd};
    constexpr size_t kHeaderSize = 9; // and then its last byte says how much more there is
    std::vector<uint8_t> film = ReadSilentDvd("subtitles.vob");
    EXPECT_EQ(IsTaken(film, L"film.vob"), lc::SubtitleFeed::IsSupported());
    int changes = 0;
    for (std::span<uint8_t> rest = film; !rest.empty(); rest = rest.subspan(1))
    {
        const auto found = std::ranges::search(rest, kSubtitles);
        if (found.empty())
        {
            break;
        }
        rest = {found.begin(), rest.end()};
        const auto content = rest.subspan(kHeaderSize + rest[kHeaderSize - 1]);
        std::ranges::copy(std::array<uint8_t, 4>{0x20, 0x00, 0x0f, 0x10}, content.begin());
        ++changes;
    }
    EXPECT_GE(changes, 4);
    EXPECT_FALSE(IsTaken(film, L"film.vob"));
}

// Not every receiver writes down everything. Windows refuses recordings without the tables that say what is in them,
// and plays nothing of those without a clock.
TEST(RescueHandler, TakesBroadcastsThatSayTooLittle)
{
    constexpr size_t kPacketSize = 188;
    const std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    std::vector<uint8_t> withoutTables;
    std::vector<uint8_t> withoutClock = broadcast;
    for (size_t begin = 0; begin < broadcast.size(); begin += kPacketSize)
    {
        const auto packet = std::span(broadcast).subspan(begin, kPacketSize);
        const int stream = (packet[1] & 0x1f) << 8 | packet[2];
        if (stream == 0x100 || stream == 0x101)
        {
            withoutTables.insert(withoutTables.end(), packet.begin(), packet.end());
        }
        const bool hasExtraFields = (packet[3] & 0x20) != 0 && packet[4] > 0;
        withoutClock[begin + 5] &= hasExtraFields ? ~0x10 : 0xff;
    }
    EXPECT_FALSE(IsTaken(broadcast, L"film.ts"));
    for (const std::vector<uint8_t>& file : {withoutTables, withoutClock})
    {
        EXPECT_TRUE(IsTaken(file, L"film.ts"));
        lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.ts");
        EXPECT_EQ(demuxer.Streams().size(), 2u);
        EXPECT_NEAR(static_cast<double>(demuxer.Duration()), 1.0 * kSecond, 0.1 * kSecond);
    }
}

// The source of Windows only looks at the first 4 KiB to find out whether it knows this kind of file.
TEST(RescueHandler, TakesFilmsThatBeginWithSomethingElse)
{
    const std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const std::vector<uint8_t> film = ReadLongDvd("mpeg2.mpg");
    for (const auto& [length, isExpected] :
         {std::pair(0, false), std::pair(100, false), std::pair(2000, false), std::pair(4096, true)})
    {
        std::vector<uint8_t> file(static_cast<size_t>(length), 0x55);
        file.insert(file.end(), film.begin(), film.end());
        EXPECT_EQ(IsTaken(file, L"film.mpg"), isExpected) << length;
        file.resize(static_cast<size_t>(length));
        file.insert(file.end(), broadcast.begin(), broadcast.end());
        EXPECT_EQ(IsTaken(file, L"film.ts"), isExpected) << length;
    }
    std::vector<uint8_t> withParity;
    for (size_t begin = 0; begin < broadcast.size(); begin += 188)
    {
        withParity.insert(withParity.end(), broadcast.begin() + static_cast<ptrdiff_t>(begin),
                          broadcast.begin() + static_cast<ptrdiff_t>(begin + 188));
        withParity.resize(withParity.size() + 16);
    }
    EXPECT_TRUE(IsTaken(withParity, L"film.ts"));
}

// Whoever only asks for a name gets nothing for a film that was called something else. Others find the right one.
TEST(RescueHandler, TakesFilesWithTheWrongName)
{
    const std::vector<uint8_t> matroska = ReadFile(MediaPath("movie-hevc-eac3.mkv"));
    const std::vector<uint8_t> mp4 = ReadFile(MediaPath("hevc-main.mp4"));
    for (const std::wstring type : lc::RescuedTypes())
    {
        if (type.starts_with(L"."))
        {
            const bool isMatroska = type.starts_with(L".mk") || type == L".webm";
            const std::wstring name = L"C:\\My films\\1.5\\film" + type;
            EXPECT_TRUE(IsTaken(isMatroska ? mp4 : matroska, name.c_str())) << name;
            EXPECT_FALSE(IsTaken(isMatroska ? mp4 : matroska, name.c_str(), true)) << name;
        }
    }
    EXPECT_FALSE(IsTaken(matroska, L"FILM.MKV"));
    EXPECT_FALSE(IsTaken(mp4, L"file:///C:/film.mp4"));
    EXPECT_FALSE(IsTaken(mp4, nullptr));
}

// Most broadcasts have teletext, but not everything has subtitles.
TEST(RescueHandler, LeavesBroadcastsWithoutSubtitles)
{
    constexpr size_t kPacketSize = 188;
    constexpr uint8_t kNumberOfSubtitles = 6; // in teletext: a page that has none does not say it
    std::vector<uint8_t> file = ReadFile(MediaPath("teletext.ts"));
    int changes = 0;
    for (size_t start = 0; start + kPacketSize <= file.size(); start += kPacketSize)
    {
        const auto packet = std::span(file).subspan(start, kPacketSize);
        for (size_t i = 4; i + 46 <= packet.size(); ++i)
        {
            const bool isLine = packet[i] == 2 && packet[i + 1] == 0x2c && packet[i + 3] == 0xe4;
            const bool isHeader = isLine && packet[i + 4] == 0xf4 && packet[i + 5] == 0xa8; // of a page from 700 on
            if (isHeader)
            {
                packet[i + 6 + kNumberOfSubtitles - 1] = 0xa8; // a zero
                ++changes;
            }
        }
    }
    ASSERT_GT(changes, 5);
    EXPECT_FALSE(IsTaken(file, L"recording.ts"));
}

// Subtitles are not worth losing something else for.
TEST(RescueHandler, LeavesWhatOnlyWindowsMayKnow)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("subtitles.mp4"));
    constexpr std::string_view kDescription = "stsd";
    const auto description = std::search(file.begin(), file.end(), kDescription.begin(), kDescription.end());
    ASSERT_GT(file.end() - description, 20);
    std::ranges::copy(std::string_view("new1"), description + 16); // the format of the pictures
    wil::com_ptr<IMFMediaSource> source;
    EXPECT_EQ(OpenWithOurSource(StreamFromMemory(file).get(), L"video.mp4", &source, true),
              MF_E_UNSUPPORTED_BYTESTREAM_TYPE);
}

// Old QuickTime sound. The headers say what it is, so the sound of another file will do.
TEST(RescueHandler, TakesSoundOfOldQuickTimeFiles)
{
    const std::vector<uint8_t> file = ReadFile(MediaPath("alac.m4a"));
    for (const std::string_view name : {"QDM2", "QDMC", "ilbc", "ima4", "agsm", "Qclp", "alac"})
    {
        std::vector<uint8_t> changed = file;
        constexpr std::string_view kDescription = "stsd";
        const auto description = std::search(changed.begin(), changed.end(), kDescription.begin(), kDescription.end());
        ASSERT_GT(changed.end() - description, 20);
        std::ranges::copy(name, description + 16); // of its first entry
        const auto input = lc::InputStream::Create(StreamFromMemory(changed).get());
        EXPECT_EQ(lc::NeedsRescue(*input, L"sound.mov"), name != "alac") << name;
    }
}

void ReplaceAll(std::vector<uint8_t>& file, std::string_view from, std::string_view to)
{
    const auto next = [&](auto place) { return std::search(place, file.end(), from.begin(), from.end()); };
    for (auto place = next(file.begin()); place != file.end(); place = next(place + 1))
    {
        std::ranges::copy(to, place);
    }
}

// The name of the format of the first stream in an MP4 file.
std::vector<uint8_t> Rename(std::vector<uint8_t> file, std::string_view name)
{
    constexpr std::string_view kDescription = "stsd";
    const auto description = std::ranges::search(file, kDescription).begin();
    THROW_HR_IF(E_FAIL, file.end() - description < 100);
    std::ranges::copy(name, description + 16);
    return file;
}

// Windows hands on the names that it does not know. If nobody else knows that of the sound either, most players do not
// even show the pictures.
TEST(RescueHandler, TakesUnknownNames)
{
    const std::vector<uint8_t> sound = ReadFile(MediaPath("alac.m4a"));
    for (const std::string_view name : {"spex", "SPXN", "nmos", ".mp3", "sac3"})
    {
        const auto input = lc::InputStream::Create(StreamFromMemory(Rename(sound, name)).get());
        EXPECT_TRUE(lc::NeedsRescue(*input, L"sound.mov")) << name;
    }
    EXPECT_TRUE(IsTaken(Rename(sound, std::string_view("ms\0\x55", 4)), L"sound.mov"));
    for (const std::string_view name : {"sowt", "twos", "in24", "fl32", "ulaw", "alaw", "raw "})
    {
        EXPECT_FALSE(IsTaken(Rename(sound, name), L"sound.mov")) << name;
    }

    // The name of H.263 also stands for something that was only similar.
    std::vector<uint8_t> film = Rename(ReadFile(MediaPath("hevc-main.mp4")), "H263");
    EXPECT_FALSE(IsTaken(film, L"film.mp4"));
    const auto name = std::ranges::search(film, std::string_view("H263")).begin();
    std::ranges::copy(std::string_view("\x0dSorenson H263"), name + 46);
    EXPECT_TRUE(IsTaken(film, L"film.mp4"));

    // Cameras leave out the headers of these, because everybody should know them.
    const std::vector<uint8_t> fromCamera = Rename(ReadFile(MediaPath("hevc-main.mp4")), "ai55");
    EXPECT_TRUE(lc::NeedsRescue(*lc::InputStream::Create(StreamFromMemory(fromCamera).get()), L"film.mov"));

    std::vector<uint8_t> uncompressed = ReadFile(MediaPath("yuyv.avi"));
    EXPECT_TRUE(IsTaken(uncompressed, L"film.avi"));
    ReplaceAll(uncompressed, "YUYV", "YUY2");
    EXPECT_FALSE(IsTaken(uncompressed, L"film.avi"));
}

// Programs that did not finish their work left the place for the headers empty. FFmpeg finds them elsewhere.
TEST(RescueHandler, TakesFilmsWithoutHeaders)
{
    std::vector<uint8_t> film = ReadFile(MediaPath("hevc-main.mp4"));
    const auto needsRescue = [&] {
        return lc::NeedsRescue(*lc::InputStream::Create(StreamFromMemory(film).get()), L"film.mp4");
    };
    EXPECT_FALSE(needsRescue());
    ReplaceAll(film, "hvcC", "free");
    EXPECT_TRUE(needsRescue());
}

// The decoder of Windows knows the pictures of cameras, but not everything that is called JPEG.
TEST(RescueHandler, TakesUnusualJpeg)
{
    struct Case
    {
        uint8_t kind;
        int lines;
        std::vector<uint8_t> components;
        bool isExpected;
    };
    const Case cases[] = {
        {0xc0, 180, {1, 2, 3}, false},      {0xc1, 184, {0, 1, 2}, false}, {0xc0, 180, {1}, true}, // without colours
        {0xc2, 180, {1, 2, 3}, true},                                                              // progressive
        {0xc0, 180, {1, 2, 3, 4}, true},                                                           // for printers
        {0xc0, 180, {'R', 'G', 'B'}, true},                                                        // without conversion
        {0xc0, 90, {1, 2, 3}, true},                                                               // in two halves
    };
    std::vector<uint8_t> film = ReadFile(MediaPath("zlib.avi")); // 180 lines
    ReplaceAll(film, "ZLIB", "MJPG");
    const auto picture = std::ranges::search(film, std::string_view("movi00dc")).begin() + 12;
    ASSERT_GT(film.end() - picture, 1000);
    for (const Case& test : cases)
    {
        std::vector<uint8_t> header{0xff, 0xd8, 0xff, 0xfe, 0, 4, 0xff, 0xc2}; // with a comment
        header.insert(header.end(),
                      {0xff, test.kind, 0, static_cast<uint8_t>(8 + 3 * test.components.size()), 8, 0,
                       static_cast<uint8_t>(test.lines), 1, 64, static_cast<uint8_t>(test.components.size())});
        for (const uint8_t component : test.components)
        {
            header.insert(header.end(), {component, 0x11, 0});
        }
        std::ranges::copy(header, picture);
        EXPECT_EQ(IsTaken(film, L"film.avi"), test.isExpected) << ::testing::PrintToString(header);
    }
}

// Windows does not see that the bytes of these numbers have the other order, and plays noise.
TEST(RescueHandler, TakesPcmOfOtherProcessors)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("pcm.mkv"));
    constexpr std::string_view kLittleEndian = "A_PCM/INT/LIT";
    const auto name = std::search(file.begin(), file.end(), kLittleEndian.begin(), kLittleEndian.end());
    ASSERT_NE(name, file.end());
    std::ranges::copy(std::string_view("BIG"), name + 10);
    wil::com_ptr<IMFMediaSource> source;
    EXPECT_EQ(OpenWithOurSource(StreamFromMemory(file).get(), L"sound.mkv", &source, true), S_OK);
    if (source)
    {
        EXPECT_HRESULT_SUCCEEDED(source->Shutdown());
    }
}

// Frames may be compressed in four ways. Windows only knows the first and the last.
TEST(RescueHandler, TakesUnusualCompression)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("pcm.mkv"));
    constexpr std::string_view kProgram = "Lavf"; // the name of the program is as good a place as any
    const auto name = std::search(file.begin(), file.end(), kProgram.begin(), kProgram.end());
    ASSERT_NE(name, file.end());
    for (const int way : {0, 1, 2, 3})
    {
        std::ranges::copy(std::array<uint8_t, 4>{0x42, 0x54, 0x81, static_cast<uint8_t>(way)}, name);
        EXPECT_EQ(IsTaken(file, L"sound.mkv"), way == 1 || way == 2) << way;
    }
    // The first files with AAC had longer names for it, such as A_AAC/MPEG4/LC/SBR.
    std::ranges::copy(std::string_view("A_AAC/"), name);
    EXPECT_TRUE(IsTaken(file, L"sound.mkv"));
}

// Phones write two kinds of recordings with the same name. Windows only knows the older one, in which everybody
// sounds as if he was calling.
TEST(RescueHandler, TakesTheBetterRecordingsOfPhones)
{
    const auto record = [](std::string_view name, uint8_t kind, size_t size) {
        constexpr int kFrames = 50; // in a second
        std::vector<uint8_t> file(name.begin(), name.end());
        for (int i = 0; i < kFrames; ++i)
        {
            file.push_back(kind);
            file.resize(file.size() + size, uint8_t{0x55});
        }
        return file;
    };
    EXPECT_TRUE(IsTaken(record("#!AMR-WB\n", 0x14, 32), L"voice.amr"));
    EXPECT_FALSE(IsTaken(record("#!AMR\n", 0x3c, 31), L"voice.amr"));
}

// The first bits of its header say which kind of AAC it is.
TEST(RescueHandler, KnowsWhichAacIsUnusual)
{
    const std::pair<std::vector<uint8_t>, bool> headers[] = {
        {{}, false},                       // ADTS, which has it in the stream
        {{0x11, 0xb0}, false},             // 5.1
        {{0x11, 0xb8}, true},              // 7.1
        {{0x11, 0xe0}, true},              // 7.1 again, with another arrangement
        {{0x11, 0x80}, true},              // one that the stream describes itself
        {{0x12, 0x10}, false},             // Low Complexity
        {{0x2b, 0x92, 0x08, 0x00}, false}, // with SBR
        {{0xeb, 0x8a, 0x08, 0x00}, false}, // with parametric stereo
        {{0xf9, 0x46, 0x41}, false},       // USAC
        {{0x0a, 0x10}, true},              // Main
        {{0x22, 0x10}, true},              // Long Term Prediction
        {{0x12, 0x14}, true},              // Low Complexity with frames of 960 samples
        {{0xba, 0x10}, true},              // Low Delay
        {{0xf8, 0xe8, 0x40}, true},        // Enhanced Low Delay
    };
    for (const auto& [header, isUnusual] : headers)
    {
        AVCodecParameters parameters{};
        parameters.extradata = const_cast<uint8_t*>(header.data());
        parameters.extradata_size = static_cast<int>(header.size());
        EXPECT_EQ(lc::IsUnusualAac(parameters), isUnusual) << ::testing::PrintToString(header);
    }
}

// Windows Media Center writes down how much of a recording is protected.
TEST(Lock, IsNoticed)
{
    const auto isLocked = [](const char* name, const char* value) {
        lc::FormatContextPtr context(avformat_alloc_context());
        av_dict_set(&context->metadata, name, value, 0);
        return lc::IsLocked(*context);
    };
    EXPECT_FALSE(isLocked("title", "100"));
    EXPECT_FALSE(isLocked("WM/WMRVContentProtectedPercent", "0"));
    EXPECT_TRUE(isLocked("WM/WMRVContentProtectedPercent", "100"));
    EXPECT_TRUE(isLocked("ASF_Protection_Type", "DRM"));
    EXPECT_TRUE(isLocked("encryption", "ASF Extended Content Encryption"));
}

// In a Flash file without a film there are only drawings, and FFmpeg would show those one after the other.
TEST(MediaSource, LeavesFlashWithoutFilms)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("movie.swf"));
    constexpr int kFilm = 60; // the kind of the piece that announces one
    int changes = 0;
    for (size_t i = 0; i + 2 <= file.size() && changes == 0; ++i)
    {
        const int piece = file[i] | file[i + 1] << 8;
        if (piece >> 6 == kFilm && (piece & 0x3f) == 10)
        {
            file[i + 1] = 0x01; // something else
            ++changes;
        }
    }
    ASSERT_EQ(changes, 1);
    wil::com_ptr<IMFMediaSource> source;
    EXPECT_EQ(OpenWithOurSource(StreamFromMemory(file).get(), L"drawings.swf", &source),
              MF_E_UNSUPPORTED_BYTESTREAM_TYPE);
}

// The programs of Apple put a table without entries before the data, which FFmpeg 9.1 took for an error.
TEST(MediaSource, OpensSoundsMadeByApple)
{
    constexpr int kPackets = 100;
    constexpr int kPacketSize = 34;
    constexpr int kFrames = kPackets * 64 - 10; // the last packet is not full
    std::vector<uint8_t> file;
    const auto addName = [&](std::string_view name) { file.insert(file.end(), name.begin(), name.end()); };
    const auto addNumber = [&](uint64_t value, int bytes) {
        for (int i = bytes - 1; i >= 0; --i)
        {
            file.push_back(static_cast<uint8_t>(value >> (8 * i)));
        }
    };
    addName("caff");
    addNumber(0x00010000, 4);
    addName("desc");
    addNumber(32, 8);
    addNumber(std::bit_cast<uint64_t>(44100.0), 8);
    addName("ima4");
    addNumber(0, 4);
    addNumber(kPacketSize, 4);
    addNumber(64, 4); // frames in a packet
    addNumber(1, 4);  // channels
    addNumber(0, 4);
    addName("pakt");
    addNumber(24, 8);
    addNumber(0, 8); // no entries
    addNumber(kFrames, 8);
    addNumber(0, 4);
    addNumber(10, 4); // frames missing in the last packet
    addName("data");
    addNumber(4 + kPackets * kPacketSize, 8);
    addNumber(0, 4);
    file.resize(file.size() + kPackets * kPacketSize);

    wil::com_ptr<IMFMediaSource> source;
    ASSERT_HRESULT_SUCCEEDED(OpenWithOurSource(StreamFromMemory(file).get(), L"sound.caf", &source));
    wil::com_ptr<IMFPresentationDescriptor> presentation;
    ASSERT_HRESULT_SUCCEEDED(source->CreatePresentationDescriptor(&presentation));
    UINT64 duration = 0;
    ASSERT_HRESULT_SUCCEEDED(presentation->GetUINT64(MF_PD_DURATION, &duration));
    EXPECT_NEAR(static_cast<double>(duration) / kSecond, kFrames / 44100.0, 0.001);
    EXPECT_HRESULT_SUCCEEDED(source->Shutdown());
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

// FFmpeg tells by the time between them whether the pictures of these cameras are complete.
TEST(StreamFormat, SaysHowFastCamerasAre)
{
    lc::StreamFormat format;
    format.codec = lc::FindCodec("mjpeg");
    format.frameRate = {3, 1};
    for (const auto& [name, expected] :
         {std::pair(MKTAG('M', 'S', 'C', '2'), 3), std::pair(MKTAG('M', 'J', 'P', 'G'), 10'000'000)})
    {
        format.codecTag = name;
        const lc::CodecContextPtr context(avcodec_alloc_context3(nullptr));
        lc::ApplyStreamFormat(format, *context);
        EXPECT_EQ(context->pkt_timebase.num, 1);
        EXPECT_EQ(context->pkt_timebase.den, expected);
    }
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

// Some functions of the C runtime end the process if they get something impossible, like strftime() a month that does
// not exist. The film is one of Magic Lantern: blocks with a name, their length and a time.
TEST(MediaSource, SurvivesImpossibleDates)
{
    constexpr uint16_t kWidth = 32;
    constexpr uint16_t kHeight = 16;
    std::vector<uint8_t> file;
    const auto write = [&file](std::integral auto... numbers) {
        const auto one = [&file](auto number) {
            const auto bytes = std::bit_cast<std::array<uint8_t, sizeof(number)>>(number);
            file.insert(file.end(), bytes.begin(), bytes.end());
        };
        (one(numbers), ...);
    };
    const auto begin = [&](std::string_view name, uint32_t size) {
        file.insert(file.end(), name.begin(), name.end());
        write(size);
    };
    const auto skip = [&file](size_t count) { file.resize(file.size() + count); };

    begin("MLVI", 52);
    file.insert(file.end(), {'v', '2', '.', '0', 0, 0, 0, 0});
    skip(16);
    write(uint16_t{1}, uint16_t{0}, 1u, 0u, 25u, 1u); // raw pictures, no sound, how many, how many in a second
    begin("RAWI", 180);
    skip(8);
    write(kWidth, kHeight, 1u);
    skip(20);
    write(16u, 0u, 0xffffu); // bits, black, white
    skip(40);
    write(0x02010100u); // where the colours are
    skip(80);
    begin("RTCI", 36);
    skip(8);
    for (int i = 0; i < 10; ++i) // from the seconds to the year, and the days of the week and of the year
    {
        write(uint16_t{54321});
    }
    constexpr uint32_t kPictureSize = 2 * kWidth * kHeight;
    begin("VIDF", 32 + kPictureSize);
    skip(24 + kPictureSize);

    wil::com_ptr<IMFMediaSource> source;
    ASSERT_HRESULT_SUCCEEDED(OpenWithOurSource(StreamFromMemory(file).get(), L"film.mlv", &source));
    wil::com_ptr<IMFSourceReader> reader;
    ASSERT_HRESULT_SUCCEEDED(MFCreateSourceReaderFromMediaSource(source.get(), nullptr, &reader));
    EXPECT_EQ(DecodeVideo(reader.get(), MFVideoFormat_NV12).pictures.size(), 1u);
    source->Shutdown();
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
    wil::com_ptr<IMFMediaType> video;
    const bool hasVideo = SUCCEEDED(reader->GetNativeMediaType(kFirstVideo, 0, &video));
    try
    {
        hasVideo ? void(DecodeVideo(reader.get(), MFVideoFormat_NV12)) : void(DecodeAudio(reader.get()));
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

INSTANTIATE_TEST_SUITE_P(
    Media, DamagedFile,
    ::testing::Values("hevc-main.mp4", "hevc-main.mkv", "hevc-main.ts", "av1-main.mkv", "vp9-profile0.webm", "vp8.webm",
                      "mpeg2.ts", "mpeg2.mpg", "prores-422hq.mov", "dnxhr-hq.mxf", "ffv1.mkv", "theora.ogv",
                      "sorenson.flv", "h264.flv", "xvid.avi", "utvideo-rgb.avi", "cinepak.avi", "rv20.rm",
                      "movie-hevc-eac3.mkv", "movie-flv.flv", "mpeg2-422.mxf", "h264-422-10.mxf",
                      "prores-interlaced.mov", "qtrle.mov", "smc.mov", "dv.mov", "h264-422-10.ts", "aac-51-side.ts",
                      "aac-71.aac", "flac-32.flac", "vc1.m2ts", "truehd.m2ts", "movie-mpeg2-ac3.ts",
                      "movie-mpeg1-mp2.mpg", "subtitles.m2ts", "asv2.avi", "dirac.mkv", "snow.avi", "zlib.avi",
                      "jpegls.avi", "flashsv.flv", "speedhq.mov", "roq.roq", "adx.adx", "sbc.sbc", "mlp.mlp",
                      "s302m.ts", "recording.webm", "recording.mp4", "locked.mp4", "music.mod", "music.nsf",
                      "music.vgz", "hevc-main.hevc", "msrle-palettes.avi", "movie.swf", "movie.wtv", "gif.mov",
                      "targa.mov", "movie.avi", "movie.rm", "movie.wmv", "late.mkv", "pcm.mov", "dvd-pcm.mpg",
                      "av2-main.ivf", "av2-main10.mp4", "av2-stereo.obu"),
    [](const auto& info) {
        std::string name = info.param;
        std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
        return name;
    });

} // namespace
} // namespace lctest
