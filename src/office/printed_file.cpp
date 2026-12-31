#include "pch.h"

#include "office/printed_file.h"
#include "image/zip_file.h"

#include <cmath>

#include <shlwapi.h>
#include <wincodec.h>
#include <xpsobjectmodel_1.h>
#include <xpsrassvc.h>

namespace lc
{
namespace
{

constexpr float kUnits = 96; // of an inch
// What the headers call CLSID_XPSRASTERIZER_FACTORY, but no library has it.
constexpr CLSID kRasterizer = {0x503e79bf, 0x1d09, 0x4764, {0x9d, 0x72, 0x1e, 0xb0, 0xc6, 0x59, 0x67, 0xc6}};

class PrintedFileReader final : public PictureReader
{
public:
    explicit PrintedFileReader(std::span<const uint8_t> file)
    {
        wil::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(file.data(), static_cast<UINT>(file.size())));
        THROW_IF_NULL_ALLOC(stream);
        // Nothing is read before somebody asks for it.
        const auto factory = wil::CoCreateInstance<IXpsOMObjectFactory1>(__uuidof(XpsOMObjectFactory));
        wil::com_ptr<IXpsOMPackage1> package;
        THROW_IF_FAILED(factory->CreatePackageFromStream1(stream.get(), FALSE, &package));
        wil::com_ptr<IXpsOMDocumentSequence> sequence;
        wil::com_ptr<IXpsOMDocumentCollection> documents;
        wil::com_ptr<IXpsOMDocument> document;
        wil::com_ptr<IXpsOMPageReferenceCollection> pages;
        wil::com_ptr<IXpsOMPageReference> page;
        THROW_IF_FAILED(package->GetDocumentSequence(&sequence));
        THROW_IF_FAILED(sequence->GetDocuments(&documents));
        THROW_IF_FAILED(documents->GetAt(0, &document));
        THROW_IF_FAILED(document->GetPageReferences(&pages));
        THROW_IF_FAILED(pages->GetAt(0, &page));
        THROW_IF_FAILED(page->GetPage(&m_page));
        XPS_SIZE size{};
        THROW_IF_FAILED(m_page->GetPageDimensions(&size));
        constexpr float kLongest = 20'000;
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE,
                    !(size.width >= 1 && size.height >= 1 && size.width <= kLongest && size.height <= kLongest));
        constexpr float kSmallest = 2048;
        constexpr float kLargest = 4096;
        const float longer = std::max(size.width, size.height);
        const float scale = std::clamp(2 * longer, kSmallest, kLargest) / longer;
        m_pageWidth = size.width;
        m_width = std::max(1, static_cast<int>(std::lround(size.width * scale)));
        m_height = std::max(1, static_cast<int>(std::lround(size.height * scale)));
    }

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return false; }

    Picture Decode(int maxSize = 0) override
    {
        const int longer = std::max(m_width, m_height);
        const float share =
            maxSize > 0 && maxSize < longer ? static_cast<float>(maxSize) / static_cast<float>(longer) : 1;
        const auto toPixels = [&](int length) {
            return std::max(1, static_cast<int>(std::lround(static_cast<float>(length) * share)));
        };
        // Very small letters look better when they were larger before.
        constexpr int kReadable = 1024;
        const int finer = share < 1 ? std::max(1, kReadable / maxSize) : 1;
        Picture picture{.width = finer * toPixels(m_width), .height = finer * toPixels(m_height)};
        const auto factory = wil::CoCreateInstance<IXpsRasterizationFactory>(kRasterizer);
        wil::com_ptr<IXpsRasterizer> rasterizer;
        const float resolution = kUnits * static_cast<float>(picture.width) / m_pageWidth;
        THROW_IF_FAILED(factory->CreateRasterizer(m_page.get(), resolution, XPSRAS_RENDERING_MODE_ANTIALIASED,
                                                  XPSRAS_RENDERING_MODE_ANTIALIASED, &rasterizer));
        wil::com_ptr<IWICBitmap> bitmap;
        THROW_IF_FAILED(rasterizer->RasterizeRect(0, 0, picture.width, picture.height, nullptr, &bitmap));
        WICPixelFormatGUID format{};
        THROW_IF_FAILED(bitmap->GetPixelFormat(&format));
        THROW_HR_IF(E_UNEXPECTED, format != GUID_WICPixelFormat32bppPBGRA);
        picture.pixels.resize(size_t{4} * picture.width * picture.height);
        THROW_IF_FAILED(bitmap->CopyPixels(nullptr, static_cast<UINT>(4 * picture.width),
                                           static_cast<UINT>(picture.pixels.size()), picture.pixels.data()));
        // The paper is white. The colours are already multiplied by their opacity.
        for (size_t i = 0; i < picture.pixels.size(); i += 4)
        {
            const int paper = 255 - picture.pixels[i + 3];
            for (size_t channel = 0; channel < 3; ++channel)
            {
                picture.pixels[i + channel] = static_cast<uint8_t>(std::min(picture.pixels[i + channel] + paper, 255));
            }
            picture.pixels[i + 3] = 255;
        }
        return Shrink(picture, finer);
    }

private:
    wil::com_ptr<IXpsOMPage> m_page;
    float m_pageWidth = 0;
    int m_width = 0;
    int m_height = 0;
};

} // namespace

bool IsPrintedFile(const ZipFile& archive) noexcept
{
    return std::ranges::any_of(archive.Entries(), [](const ZipFile::Entry& entry) {
        return entry.name.ends_with(".fdseq") || entry.name.ends_with(".fdseq/[0].piece");
    });
}

std::unique_ptr<PictureReader> OpenPrintedFile(std::span<const uint8_t> file)
{
    return std::make_unique<PrintedFileReader>(file);
}

} // namespace lc
