#include "pch.h"

#include "image/font_reader.h"

#include <algorithm>
#include <array>
#include <cmath>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <dwrite_3.h>
#include <wincodec.h>

namespace lc
{
namespace
{

constexpr uint32_t kFirstVersion = 0x774f4646;  // "wOFF"
constexpr uint32_t kSecondVersion = 0x774f4632; // "wOF2"

class FontReader final : public PictureReader
{
public:
    explicit FontReader(std::span<const uint8_t> file)
    {
        THROW_IF_FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                            reinterpret_cast<IUnknown**>(m_factory.put())));
        THROW_IF_FAILED(m_factory->CreateInMemoryFontFileLoader(&m_loader));
        THROW_IF_FAILED(m_factory->RegisterFontFileLoader(m_loader.get()));
        auto unregister = wil::scope_exit([&] { m_factory->UnregisterFontFileLoader(m_loader.get()); });

        const bool isFirst = AV_RB32(file.data()) == kFirstVersion;
        wil::com_ptr<IDWriteFontFileStream> unpacked;
        THROW_IF_FAILED(m_factory->UnpackFontFile(isFirst ? DWRITE_CONTAINER_TYPE_WOFF : DWRITE_CONTAINER_TYPE_WOFF2,
                                                  file.data(), static_cast<UINT32>(file.size()), &unpacked));
        UINT64 size = 0;
        THROW_IF_FAILED(unpacked->GetFileSize(&size));
        constexpr UINT64 kLargest = 256 * 1024 * 1024;
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), size > kLargest);
        const void* content = nullptr;
        void* context = nullptr;
        THROW_IF_FAILED(unpacked->ReadFileFragment(&content, 0, size, &context));
        const auto release = wil::scope_exit([&] { unpacked->ReleaseFileFragment(context); });

        wil::com_ptr<IDWriteFontFile> font;
        THROW_IF_FAILED(m_loader->CreateInMemoryFontFileReference(m_factory.get(), content, static_cast<UINT32>(size),
                                                                  nullptr, &font));
        BOOL isSupported = FALSE;
        DWRITE_FONT_FILE_TYPE fileType{};
        DWRITE_FONT_FACE_TYPE faceType{};
        UINT32 faces = 0;
        THROW_IF_FAILED(font->Analyze(&isSupported, &fileType, &faceType, &faces));
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isSupported || faces == 0);
        IDWriteFontFile* const files[] = {font.get()};
        wil::com_ptr<IDWriteFontFace> face;
        THROW_IF_FAILED(m_factory->CreateFontFace(faceType, 1, files, 0, DWRITE_FONT_SIMULATIONS_NONE, &face));
        m_face = face.query<IDWriteFontFace1>();
        ChooseLetters();
        unregister.release();
    }
    ~FontReader() override
    {
        m_face.reset();
        LOG_IF_FAILED(m_factory->UnregisterFontFileLoader(m_loader.get()));
    }
    FontReader(const FontReader&) = delete;
    FontReader& operator=(const FontReader&) = delete;

    int Width() const noexcept override { return kSize; }
    int Height() const noexcept override { return kSize; }
    bool HasAlpha() const noexcept override { return false; }

    Picture Decode(int maxSize) override
    {
        const int size = maxSize > 0 && maxSize < kSize ? maxSize : kSize;
        Picture picture{.width = size, .height = size};
        picture.pixels.assign(size_t{4} * size * size, 255);
        // Letters are a word, and small pictures get a square each.
        const int rows = m_isWord ? 1 : static_cast<int>(std::ceil(std::sqrt(static_cast<double>(m_letters.size()))));
        const size_t inRow = m_isWord ? m_letters.size() : static_cast<size_t>(rows);
        const float cell = 0.88f * static_cast<float>(size) / static_cast<float>(rows);
        const float margin = 0.06f * static_cast<float>(size);
        for (size_t i = 0; i < m_letters.size(); i += inRow)
        {
            const std::span<const UINT16> row = std::span(m_letters).subspan(i, std::min(inRow, m_letters.size() - i));
            for (size_t each = 0; each < (m_isWord ? 1 : row.size()); ++each)
            {
                const float left = margin + cell * static_cast<float>(each);
                const float top = margin + cell * static_cast<float>(i / inRow);
                Draw(picture, m_isWord ? row : row.subspan(each, 1), left, top, m_isWord ? cell : 0.86f * cell);
            }
        }
        return picture;
    }

private:
    static constexpr int kSize = 1024;

    void ChooseLetters()
    {
        // Each of them shows other parts of a font. Windows takes the same ones.
        constexpr std::array<UINT32, 3> kWord = {'A', 'b', 'g'};
        m_letters.resize(kWord.size());
        THROW_IF_FAILED(m_face->GetGlyphIndicesW(kWord.data(), static_cast<UINT32>(kWord.size()), m_letters.data()));
        m_isWord = std::ranges::find(m_letters, UINT16{0}) == m_letters.end();
        if (m_isWord)
        {
            return;
        }
        // Another script, or small pictures
        UINT32 count = 0;
        m_face->GetUnicodeRanges(0, nullptr, &count);
        std::vector<DWRITE_UNICODE_RANGE> ranges(count);
        THROW_IF_FAILED(m_face->GetUnicodeRanges(count, ranges.data(), &count));
        std::vector<UINT32> letters;
        constexpr size_t kMost = 100'000;
        constexpr UINT32 kFirst = 0xa1; // What is before is in every font.
        for (const DWRITE_UNICODE_RANGE& range : ranges)
        {
            for (UINT32 letter = std::max(range.first, kFirst); letter <= range.last && letters.size() < kMost;
                 ++letter)
            {
                const bool isSpace = (letter >= 0x2000 && letter <= 0x206f) || letter == 0x3000 || letter == 0xfeff;
                if (!isSpace)
                {
                    letters.push_back(letter);
                }
            }
        }
        std::vector<UINT16> all(letters.size());
        THROW_IF_FAILED(m_face->GetGlyphIndicesW(letters.data(), static_cast<UINT32>(letters.size()), all.data()));
        std::erase(all, UINT16{0});
        if (all.empty())
        {
            // It has no names for them.
            all.resize(std::max<UINT16>(m_face->GetGlyphCount(), 1) - 1);
            std::ranges::generate(all, [number = UINT16{0}]() mutable { return ++number; });
        }
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, all.empty());
        constexpr size_t kPictures = 9;
        m_letters.clear();
        for (size_t i = 0; i < std::min(kPictures, all.size()); ++i)
        {
            m_letters.push_back(all[i * all.size() / std::min(kPictures, all.size())]);
        }
    }

    // As large as possible, and in the middle of the square
    void Draw(Picture& picture, std::span<const UINT16> letters, float left, float top, float size)
    {
        constexpr DWRITE_TEXTURE_TYPE kKind = DWRITE_TEXTURE_ALIASED_1x1; // it is called that, but has soft edges
        DWRITE_FONT_METRICS font{};
        m_face->GetMetrics(&font);
        std::vector<DWRITE_GLYPH_METRICS> metrics(letters.size());
        THROW_IF_FAILED(
            m_face->GetDesignGlyphMetrics(letters.data(), static_cast<UINT32>(letters.size()), metrics.data(), FALSE));
        const float unit = 1.0f / static_cast<float>(std::max<UINT16>(font.designUnitsPerEm, 1));
        const auto analyze = [&](float em, float x, float y, RECT& area) {
            std::vector<float> advances;
            std::ranges::transform(metrics, std::back_inserter(advances), [&](const DWRITE_GLYPH_METRICS& each) {
                return em * unit * static_cast<float>(each.advanceWidth);
            });
            const DWRITE_GLYPH_RUN run{.fontFace = m_face.get(),
                                       .fontEmSize = em,
                                       .glyphCount = static_cast<UINT32>(letters.size()),
                                       .glyphIndices = letters.data(),
                                       .glyphAdvances = advances.data()};
            wil::com_ptr<IDWriteGlyphRunAnalysis> analysis;
            THROW_IF_FAILED(m_factory->CreateGlyphRunAnalysis(
                &run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, DWRITE_MEASURING_MODE_NATURAL,
                DWRITE_GRID_FIT_MODE_DISABLED, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, x, y, &analysis));
            THROW_IF_FAILED(analysis->GetAlphaTextureBounds(kKind, &area));
            return analysis;
        };
        constexpr float kTry = 100;
        RECT area{};
        analyze(kTry, 0, 0, area);
        const auto wide = static_cast<float>(area.right - area.left);
        const auto high = static_cast<float>(area.bottom - area.top);
        if (wide <= 0 || high <= 0)
        {
            return;
        }
        const float share = size / std::max(wide, high);
        const auto middle = [&](LONG first, LONG last) { return share * static_cast<float>(first + last) / 2; };
        const auto analysis = analyze(kTry * share, left + size / 2 - middle(area.left, area.right),
                                      top + size / 2 - middle(area.top, area.bottom), area);
        const ptrdiff_t width = ptrdiff_t{area.right} - area.left;
        const ptrdiff_t height = ptrdiff_t{area.bottom} - area.top;
        constexpr ptrdiff_t kLongest = 8192;
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, width > kLongest || height > kLongest);
        if (width <= 0 || height <= 0)
        {
            return;
        }
        std::vector<uint8_t> opacity(static_cast<size_t>(width * height));
        THROW_IF_FAILED(
            analysis->CreateAlphaTexture(kKind, &area, opacity.data(), static_cast<UINT32>(opacity.size())));
        for (LONG y = std::max(area.top, 0L); y < std::min<LONG>(area.bottom, picture.height); ++y)
        {
            for (LONG x = std::max(area.left, 0L); x < std::min<LONG>(area.right, picture.width); ++x)
            {
                constexpr int kInk = 28;
                const int covered = opacity[static_cast<size_t>((y - area.top) * width + x - area.left)];
                uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
                for (int channel = 0; channel < 3; ++channel)
                {
                    pixel[channel] = static_cast<uint8_t>(pixel[channel] + (kInk - pixel[channel]) * covered / 255);
                }
            }
        }
    }

    wil::com_ptr<IDWriteFactory5> m_factory;
    wil::com_ptr<IDWriteInMemoryFontFileLoader> m_loader;
    wil::com_ptr<IDWriteFontFace1> m_face;
    std::vector<UINT16> m_letters; // their numbers in the font
    bool m_isWord = false;
};

} // namespace

bool IsWebFont(std::span<const uint8_t> beginning) noexcept
{
    const uint32_t kind = beginning.size() > 4 ? AV_RB32(beginning.data()) : 0;
    return kind == kFirstVersion || kind == kSecondVersion;
}

std::unique_ptr<PictureReader> OpenWebFont(std::span<const uint8_t> file)
{
    return std::make_unique<FontReader>(file);
}

} // namespace lc
