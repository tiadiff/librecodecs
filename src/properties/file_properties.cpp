#include "pch.h"

#include "properties/file_properties.h"
#include "common/text.h"

#include <propkey.h>
#include <propvarutil.h>

#include <charconv>

namespace lc
{
namespace
{

// How something is written in a tag.
enum class Form
{
    Text,
    List,   // with semicolons between the entries
    Number, // perhaps followed by the last one, as in "3/12"
    Year,   // as the first part of a date
};

struct Tag
{
    const PROPERTYKEY* key;
    Form form;
    std::array<const char*, 3> names; // the one FFmpeg has for all formats, and others it passes on as they are
};

constexpr Tag kTags[] = {
    {&PKEY_Title, Form::Text, {"title"}},
    {&PKEY_Media_SubTitle, Form::Text, {"subtitle", "TIT3"}},
    {&PKEY_Comment, Form::Text, {"comment", "comments", "description"}},
    {&PKEY_Copyright, Form::Text, {"copyright"}},
    {&PKEY_Media_Year, Form::Year, {"date", "year"}},
    {&PKEY_Media_Publisher, Form::Text, {"publisher", "label"}},
    {&PKEY_Media_EncodedBy, Form::Text, {"encoded_by", "encodedby"}},
    {&PKEY_Video_Director, Form::List, {"director"}},
    {&PKEY_Music_Artist, Form::List, {"artist", "author", "performer"}},
    {&PKEY_Music_AlbumArtist, Form::Text, {"album_artist", "album artist", "albumartist"}},
    {&PKEY_Music_AlbumTitle, Form::Text, {"album"}},
    {&PKEY_Music_TrackNumber, Form::Number, {"track", "track number"}},
    {&PKEY_Music_PartOfSet, Form::Text, {"disc", "disk"}},
    {&PKEY_Music_Genre, Form::List, {"genre"}},
    {&PKEY_Music_Composer, Form::List, {"composer"}},
    {&PKEY_Music_Conductor, Form::List, {"conductor"}},
    {&PKEY_Music_BeatsPerMinute, Form::Text, {"bpm", "TBPM", "tempo"}},
    {&PKEY_Music_InitialKey, Form::Text, {"initialkey", "TKEY", "key signature"}},
    {&PKEY_Music_Mood, Form::Text, {"mood", "TMOO"}},
};

// Collects properties. What is not known is left out.
class PropertyList
{
public:
    PropertyList() { THROW_IF_FAILED(PSCreateMemoryPropertyStore(IID_PPV_ARGS(&m_store))); }

    void Add(const PROPERTYKEY& key, const PROPVARIANT& value) { THROW_IF_FAILED(m_store->SetValue(key, value)); }

    void AddNumber(const PROPERTYKEY& key, int64_t number)
    {
        wil::unique_prop_variant value;
        if (number > 0 && number <= UINT32_MAX)
        {
            THROW_IF_FAILED(InitPropVariantFromUInt32(static_cast<UINT32>(number), &value));
            Add(key, value);
        }
    }

    const wil::com_ptr<IPropertyStore>& Store() const noexcept { return m_store; }

private:
    wil::com_ptr<IPropertyStore> m_store;
};

std::string_view Trim(std::string_view text) noexcept
{
    constexpr std::string_view kBlank = " \t\r\n";
    const size_t begin = text.find_first_not_of(kBlank);
    return begin != text.npos ? text.substr(begin, text.find_last_not_of(kBlank) - begin + 1) : std::string_view();
}

// The number at the beginning of a text, or zero.
int64_t NumberOf(std::string_view text) noexcept
{
    int64_t number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}

// The four digits in a date that look like a year, or zero.
int64_t YearOf(std::string_view date) noexcept
{
    constexpr size_t kLength = 4;
    const auto isDigit = [](char character) { return character >= '0' && character <= '9'; };
    const auto digits = std::ranges::search_n(date, kLength, true, {}, isDigit);
    return digits.empty() ? 0 : NumberOf(date.substr(static_cast<size_t>(digits.begin() - date.begin()), kLength));
}

void AddTag(PropertyList& properties, const Tag& tag, std::string_view text)
{
    if (tag.form == Form::Number || tag.form == Form::Year)
    {
        properties.AddNumber(*tag.key, tag.form == Form::Year ? YearOf(text) : NumberOf(text));
        return;
    }
    const std::wstring wide = ToWide(std::string(text).c_str());
    wil::unique_prop_variant value;
    THROW_IF_FAILED(tag.form == Form::List ? InitPropVariantFromStringAsVector(wide.c_str(), &value)
                                           : InitPropVariantFromString(wide.c_str(), &value));
    properties.Add(*tag.key, value);
}

// Most formats have tags for the whole file. In an Ogg file each stream has its own.
const AVDictionary* TagsOf(const AVFormatContext& file) noexcept
{
    const bool isOgg = std::string_view(file.iformat->name) == "ogg";
    return isOgg && file.nb_streams > 0 ? file.streams[0]->metadata : file.metadata;
}

void AddTags(PropertyList& properties, const AVDictionary* tags)
{
    for (const Tag& tag : kTags)
    {
        for (const char* name : tag.names)
        {
            const AVDictionaryEntry* entry = name ? av_dict_get(tags, name, nullptr, 0) : nullptr;
            if (const std::string_view text = Trim(entry ? entry->value : ""); !text.empty())
            {
                AddTag(properties, tag, text);
                break;
            }
        }
    }
}

// How many bits the streams of a file take per second. The picture that comes with some music does not count.
int64_t BitRateOf(const Demuxer& demuxer)
{
    const AVFormatContext& file = demuxer.Source();
    int64_t size = std::max<int64_t>(avio_size(file.pb), 0);
    for (const AVStream* stream : std::span(file.streams, file.nb_streams))
    {
        size -= stream->attached_pic.size;
    }
    return demuxer.Duration() > 0 ? av_rescale(size, 8 * kTicksPerSecond, demuxer.Duration()) : 0;
}

// How many one of them takes, or zero. What a file tells about that is often only what somebody has asked the encoder
// for, or the most that may come. For pictures, whose number varies a lot, it is better to see what the sounds leave.
int64_t BitRateOf(const Demuxer& demuxer, size_t stream, int64_t total)
{
    const auto& streams = demuxer.Streams();
    const auto told = [&](size_t index) { return demuxer.Source(index).codecpar->bit_rate; };
    int64_t rest = total;
    for (size_t i = 0; i < streams.size(); ++i)
    {
        if (i != stream)
        {
            rest = told(i) > 0 ? std::max<int64_t>(rest - told(i), 0) : 0;
        }
    }
    const int64_t own = total <= 0 || told(stream) <= total ? told(stream) : 0;
    const bool isUncompressed = av_get_exact_bits_per_sample(demuxer.Source(stream).codecpar->codec_id) > 0;
    const bool isRestBetter = streams[stream].kind == MediaKind::Video || (streams.size() == 1 && !isUncompressed);
    return rest > 0 && (isRestBetter || own <= 0) ? rest : own;
}

void AddFilm(PropertyList& properties, IMFMediaType* type)
{
    UINT32 width = 0;
    UINT32 height = 0;
    if (SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)))
    {
        properties.AddNumber(PKEY_Video_FrameWidth, width);
        properties.AddNumber(PKEY_Video_FrameHeight, height);
    }
    UINT32 frames = 0;
    UINT32 seconds = 0;
    if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &frames, &seconds)) && seconds > 0)
    {
        properties.AddNumber(PKEY_Video_FrameRate, av_rescale(frames, 1000, seconds));
    }
    UINT32 pixelWidth = 0;
    UINT32 pixelHeight = 0;
    if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, &pixelWidth, &pixelHeight)))
    {
        properties.AddNumber(PKEY_Video_HorizontalAspectRatio, pixelWidth);
        properties.AddNumber(PKEY_Video_VerticalAspectRatio, pixelHeight);
    }
    properties.AddNumber(PKEY_Video_Orientation, MFGetAttributeUINT32(type, MF_MT_VIDEO_ROTATION, 0));
}

// DSD has one bit per sample, and FFmpeg counts the bytes.
bool IsDsd(AVCodecID codec) noexcept
{
    constexpr AVCodecID kDsd[] = {AV_CODEC_ID_DSD_LSBF, AV_CODEC_ID_DSD_MSBF, AV_CODEC_ID_DSD_LSBF_PLANAR,
                                  AV_CODEC_ID_DSD_MSBF_PLANAR, AV_CODEC_ID_DST};
    return std::ranges::find(kDsd, codec) != std::end(kDsd);
}

// How many bits a sample has. That only means something when all of them are kept.
int SampleSizeOf(const AVCodecParameters& sound) noexcept
{
    if (IsDsd(sound.codec_id))
    {
        return 1;
    }
    const AVCodecDescriptor* codec = avcodec_descriptor_get(sound.codec_id);
    if (!codec || (codec->props & AV_CODEC_PROP_LOSSLESS) == 0)
    {
        return 0;
    }
    return sound.bits_per_raw_sample > 0 ? sound.bits_per_raw_sample : sound.bits_per_coded_sample;
}

void AddSound(PropertyList& properties, const AVCodecParameters& sound)
{
    properties.AddNumber(PKEY_Audio_SampleRate, int64_t{sound.sample_rate} * (IsDsd(sound.codec_id) ? 8 : 1));
    properties.AddNumber(PKEY_Audio_ChannelCount, sound.ch_layout.nb_channels);
    properties.AddNumber(PKEY_Audio_SampleSize, SampleSizeOf(sound));
}

} // namespace

wil::com_ptr<IPropertyStore> DescribeFile(const Demuxer& demuxer)
{
    PropertyList properties;
    AddTags(properties, TagsOf(demuxer.Source()));
    wil::unique_prop_variant value;
    if (demuxer.Duration() > 0)
    {
        THROW_IF_FAILED(InitPropVariantFromUInt64(static_cast<ULONGLONG>(demuxer.Duration()), &value));
        properties.Add(PKEY_Media_Duration, value);
    }
    THROW_IF_FAILED(InitPropVariantFromBoolean(FALSE, value.reset_and_addressof()));
    properties.Add(PKEY_DRM_IsProtected, value); // or it would not have been possible to open it

    if (demuxer.HasOnlyNotes())
    {
        return properties.Store();
    }
    const auto& streams = demuxer.Streams();
    const int64_t total = BitRateOf(demuxer);
    if (const auto film = std::ranges::find(streams, MediaKind::Video, &Demuxer::Stream::kind); film != streams.end())
    {
        AddFilm(properties, film->type.get());
        properties.AddNumber(PKEY_Video_EncodingBitrate,
                             BitRateOf(demuxer, static_cast<size_t>(film - streams.begin()), total));
        properties.AddNumber(PKEY_Video_TotalBitrate, total);
    }
    if (const auto sound = std::ranges::find(streams, MediaKind::Audio, &Demuxer::Stream::kind); sound != streams.end())
    {
        const auto index = static_cast<size_t>(sound - streams.begin());
        AddSound(properties, *demuxer.Source(index).codecpar);
        properties.AddNumber(PKEY_Audio_EncodingBitrate, BitRateOf(demuxer, index, total));
    }
    return properties.Store();
}

wil::com_ptr<IPropertyStore> ReadFileProperties(IStream* stream)
{
    STATSTG status{};
    wil::unique_cotaskmem_string name;
    if (SUCCEEDED(stream->Stat(&status, STATFLAG_DEFAULT)))
    {
        name.reset(status.pwcsName);
    }
    return DescribeFile(Demuxer(InputStream::Create(stream), name.get(), Demuxer::Purpose::Inspection));
}

} // namespace lc
