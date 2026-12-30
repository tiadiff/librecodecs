#include "pch.h"

#include "image/illustrator_reader.h"

#include <cmath>
#include <functional>
#include <thread>

#include <roapi.h>
#include <shcore.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windows.data.pdf.h>
#include <windows.data.pdf.interop.h>
#include <windows.storage.streams.h>
#include <wrl/event.h>
#include <wrl/wrappers/corewrappers.h>

namespace lc
{
namespace
{

using ABI::Windows::Data::Pdf::IPdfDocument;
using ABI::Windows::Data::Pdf::IPdfDocumentStatics;
using ABI::Windows::Data::Pdf::IPdfPage;
using ABI::Windows::Data::Pdf::PdfDocument;
using ABI::Windows::Foundation::IAsyncOperation;
using ABI::Windows::Foundation::IAsyncOperationCompletedHandler;
using ABI::Windows::Storage::Streams::IRandomAccessStream;

// Programs ask from threads of any kind, and on some of these Windows would wait for itself.
void RunElsewhere(const std::function<void()>& work)
{
    std::exception_ptr problem;
    std::thread([&] {
        try
        {
            work();
        }
        catch (...)
        {
            problem = std::current_exception();
        }
    }).join();
    if (problem)
    {
        std::rethrow_exception(problem);
    }
}

template <typename Result>
void WaitFor(IAsyncOperation<Result*>& operation)
{
    constexpr DWORD kLongestWait = 60'000;
    const auto done = std::make_shared<wil::unique_event>(wil::EventOptions::ManualReset);
    const auto handler = Microsoft::WRL::Callback<IAsyncOperationCompletedHandler<Result*>>([done](auto*, auto) {
        done->SetEvent();
        return S_OK;
    });
    THROW_IF_NULL_ALLOC(handler);
    THROW_IF_FAILED(operation.put_Completed(handler.Get()));
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), !done->wait(kLongestWait));
}

// What a page looks like without paper: blue, green, red and opacity, with the colours as they look on black.
struct Drawing
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
};

// How much of a page can be seen, and how much of that is as good as white.
struct Coverage
{
    double all = 0;
    double white = 0;
};

Coverage Measure(const Drawing& drawing) noexcept
{
    constexpr int kVisible = 24;
    Coverage coverage;
    for (size_t i = 0; i < drawing.pixels.size(); i += 4)
    {
        const uint8_t* const pixel = &drawing.pixels[i];
        const int opacity = pixel[3];
        const bool isVisible = opacity > kVisible;
        coverage.all += isVisible ? 1 : 0;
        coverage.white += isVisible && 16 * std::min({pixel[0], pixel[1], pixel[2]}) >= 15 * opacity ? 1 : 0;
    }
    const double pixels = static_cast<double>(drawing.width) * drawing.height;
    return {coverage.all / pixels, coverage.white / pixels};
}

} // namespace

// A document that Windows has opened, and what it draws with.
class PdfDrawing
{
public:
    explicit PdfDrawing(std::span<const uint8_t> file)
    {
        THROW_IF_FAILED(CoIncrementMTAUsage(&m_usage));
        RunElsewhere([&] {
            Open(file);
            PrepareDrawing();
        });
    }

    UINT32 PageCount() const
    {
        UINT32 count = 0;
        THROW_IF_FAILED(m_document->get_PageCount(&count));
        return count;
    }

    void ChoosePage(UINT32 index)
    {
        m_page.reset();
        THROW_IF_FAILED(m_document->GetPage(index, &m_page));
        THROW_IF_FAILED(m_page->get_Size(&m_size));
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(m_size.Width > 0 && m_size.Height > 0));
    }

    // Of the page, so that its longer side gets this length.
    SIZE SizeFor(float longer) const noexcept
    {
        const float scale = longer / LongerSide();
        return {std::max(1L, std::lround(m_size.Width * scale)), std::max(1L, std::lround(m_size.Height * scale))};
    }

    float LongerSide() const noexcept { return std::max(m_size.Width, m_size.Height); }

    Drawing Draw(const SIZE& size) const
    {
        Drawing drawing{.width = size.cx, .height = size.cy};
        RunElsewhere([&] {
            CD3D11_TEXTURE2D_DESC description(DXGI_FORMAT_B8G8R8A8_UNORM, static_cast<UINT>(size.cx),
                                              static_cast<UINT>(size.cy), 1, 1, D3D11_BIND_RENDER_TARGET);
            wil::com_ptr<ID3D11Texture2D> canvas;
            THROW_IF_FAILED(m_device->CreateTexture2D(&description, nullptr, &canvas));
            wil::com_ptr<ID3D11RenderTargetView> view;
            THROW_IF_FAILED(m_device->CreateRenderTargetView(canvas.get(), nullptr, &view));
            constexpr float kNothing[4] = {};
            m_context->ClearRenderTargetView(view.get(), kNothing);
            PDF_RENDER_PARAMS options{.DestinationWidth = description.Width,
                                      .DestinationHeight = description.Height,
                                      .IgnoreHighContrast = TRUE};
            THROW_IF_FAILED(
                m_renderer->RenderPageToSurface(m_page.get(), canvas.query<IDXGISurface>().get(), {}, &options));

            description.BindFlags = 0;
            description.Usage = D3D11_USAGE_STAGING;
            description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            wil::com_ptr<ID3D11Texture2D> copy;
            THROW_IF_FAILED(m_device->CreateTexture2D(&description, nullptr, &copy));
            m_context->CopyResource(copy.get(), canvas.get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            THROW_IF_FAILED(m_context->Map(copy.get(), 0, D3D11_MAP_READ, 0, &mapped));
            const auto unmap = wil::scope_exit([&] { m_context->Unmap(copy.get(), 0); });
            const size_t rowBytes = size_t{4} * description.Width;
            drawing.pixels.resize(rowBytes * description.Height);
            for (UINT y = 0; y < description.Height; ++y)
            {
                memcpy(&drawing.pixels[rowBytes * y],
                       static_cast<const uint8_t*>(mapped.pData) + size_t{mapped.RowPitch} * y, rowBytes);
            }
        });
        return drawing;
    }

private:
    void Open(std::span<const uint8_t> file)
    {
        wil::com_ptr<IStream> content;
        content.attach(SHCreateMemStream(file.data(), static_cast<UINT>(file.size())));
        THROW_IF_NULL_ALLOC(content);
        wil::com_ptr<IRandomAccessStream> stream;
        THROW_IF_FAILED(CreateRandomAccessStreamOverStream(content.get(), BSOS_DEFAULT, IID_PPV_ARGS(&stream)));
        const Microsoft::WRL::Wrappers::HStringReference name(RuntimeClass_Windows_Data_Pdf_PdfDocument);
        wil::com_ptr<IPdfDocumentStatics> documents;
        THROW_IF_FAILED(RoGetActivationFactory(name.Get(), IID_PPV_ARGS(&documents)));
        wil::com_ptr<IAsyncOperation<PdfDocument*>> opening;
        THROW_IF_FAILED(documents->LoadFromStreamAsync(stream.get(), &opening));
        WaitFor(*opening);
        THROW_IF_FAILED(opening->GetResults(&m_document));
    }

    // The processor is fast enough, and there are computers without a graphics card.
    void PrepareDrawing()
    {
        m_library.reset(LoadLibraryExW(L"Windows.Data.Pdf.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
        THROW_LAST_ERROR_IF_NULL(m_library);
        const auto create =
            reinterpret_cast<PFN_PDF_CREATE_RENDERER>(GetProcAddress(m_library.get(), "PdfCreateRenderer"));
        THROW_LAST_ERROR_IF_NULL(create);
        THROW_IF_FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                          nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr, &m_context));
        THROW_IF_FAILED(create(m_device.query<IDXGIDevice>().get(), &m_renderer));
    }

    wil::unique_mta_usage_cookie m_usage; // so that threads that nobody has prepared can use these components
    wil::unique_hmodule m_library;
    wil::com_ptr<ID3D11Device> m_device;
    wil::com_ptr<ID3D11DeviceContext> m_context;
    wil::com_ptr<IPdfRendererNative> m_renderer;
    wil::com_ptr<IPdfDocument> m_document;
    wil::com_ptr<IPdfPage> m_page;
    ABI::Windows::Foundation::Size m_size{};
};

IllustratorReader::IllustratorReader(std::unique_ptr<InputStream> input)
{
    constexpr std::string_view kProgram = "Illustrator";
    std::string beginning(16384, '\0');
    avio_seek(input->Context(), 0, SEEK_SET);
    const int length =
        avio_read(input->Context(), reinterpret_cast<uint8_t*>(beginning.data()), static_cast<int>(beginning.size()));
    beginning.resize(static_cast<size_t>(std::max(length, 0)));
    THROW_HR_IF(WINCODEC_ERR_UNKNOWNIMAGEFORMAT, beginning.find(kProgram) == beginning.npos);
    const PacketPtr file = ReadWhole(*input);
    m_drawing = std::make_unique<PdfDrawing>(std::span(file->data, static_cast<size_t>(file->size)));

    // A file can have many pages, and the first ones may be empty.
    constexpr float kEnoughToSee = 256;
    constexpr UINT32 kMostPages = 16;
    Coverage coverage;
    for (UINT32 i = 0; coverage.all <= 0 && i < std::min(kMostPages, m_drawing->PageCount()); ++i)
    {
        m_drawing->ChoosePage(i);
        coverage = Measure(m_drawing->Draw(m_drawing->SizeFor(kEnoughToSee)));
    }
    if (coverage.all <= 0)
    {
        m_drawing->ChoosePage(0);
    }

    // What is white was made for a dark background, and nobody could see it on paper.
    constexpr double kNearlyAll = 0.95;
    const bool isForDarkness = coverage.all < kNearlyAll && coverage.white > kNearlyAll * coverage.all;
    m_paper = isForDarkness ? 64 : 255;

    // It consists of shapes instead of pixels, so there is no size that has to be kept.
    constexpr float kSmallest = 2048;
    constexpr float kLargest = 4096;
    const SIZE size = m_drawing->SizeFor(std::clamp(2 * m_drawing->LongerSide(), kSmallest, kLargest));
    m_width = size.cx;
    m_height = size.cy;
}

IllustratorReader::~IllustratorReader() = default;

Picture IllustratorReader::Decode(int maxSize)
{
    const int longer = std::max(m_width, m_height);
    const bool isSmaller = maxSize > 0 && maxSize < longer;
    Drawing drawing =
        m_drawing->Draw(isSmaller ? m_drawing->SizeFor(static_cast<float>(maxSize)) : SIZE{m_width, m_height});
    for (size_t i = 0; i < drawing.pixels.size(); i += 4)
    {
        const int paper = m_paper * (255 - drawing.pixels[i + 3]) / 255;
        for (size_t channel = 0; channel < 3; ++channel)
        {
            uint8_t& color = drawing.pixels[i + channel];
            color = static_cast<uint8_t>(std::min(color + paper, 255));
        }
        drawing.pixels[i + 3] = 255;
    }
    return {.width = drawing.width, .height = drawing.height, .pixels = std::move(drawing.pixels)};
}

} // namespace lc
