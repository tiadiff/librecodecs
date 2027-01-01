// Exercise the same COM interface twice: the DLL in the build tree, and the one Windows finds after an update.
// The latter check must run in a fresh process. The unit tests deliberately hide any installed copy.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <propsys.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "common/guids.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

namespace
{

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

void Check(HRESULT status)
{
    if (FAILED(status))
    {
        throw status;
    }
}

void Require(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "%s\n", description);
        throw E_FAIL;
    }
}

struct Picture
{
    LONG width;
    LONG height;
    std::vector<uint8_t> rgb;
};

Picture OnPaper(HBITMAP handle, WTS_ALPHATYPE alpha, UINT size)
{
    BITMAP bitmap{};
    Require(GetObjectW(handle, sizeof(bitmap), &bitmap) == sizeof(bitmap), "Not a bitmap");
    const auto width = bitmap.bmWidth;
    const auto height = bitmap.bmHeight;
    Require(width > 0 && height > 0 && static_cast<UINT>(std::max(width, height)) <= size, "Unexpected dimensions");

    // GetObject does not reliably tell which row came first. Ask for that order explicitly.
    BITMAPINFO target{};
    target.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    target.bmiHeader.biWidth = width;
    target.bmiHeader.biHeight = -height;
    target.bmiHeader.biPlanes = 1;
    target.bmiHeader.biBitCount = 32;
    target.bmiHeader.biCompression = BI_RGB;
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<uint8_t> pixels(count * 4);
    HDC dc = CreateCompatibleDC(nullptr);
    Require(dc != nullptr, "Cannot create a device context");
    const int rows = GetDIBits(dc, handle, 0, static_cast<UINT>(height), pixels.data(), &target, DIB_RGB_COLORS);
    DeleteDC(dc);
    Require(rows == height, "Missing rows");

    Picture picture{width, height, std::vector<uint8_t>(count * 3)};
    for (size_t i = 0; i < count; ++i)
    {
        const int white = alpha == WTSAT_ARGB ? 255 - pixels[4 * i + 3] : 0;
        for (size_t c = 0; c < 3; ++c)
        {
            picture.rgb[3 * i + c] = static_cast<uint8_t>(std::min(255, pixels[4 * i + 2 - c] + white));
        }
    }
    const auto [dark, light] = std::minmax_element(picture.rgb.begin(), picture.rgb.end());
    Require(*light - *dark > 8, "The thumbnail is empty");
    return picture;
}

Picture Read(IClassFactory& factory, const fs::path& file, UINT size, bool shouldOpen)
{
    ComPtr<IStream> stream;
    Check(SHCreateStreamOnFileEx(file.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr,
                                 &stream));
    ComPtr<IThumbnailProvider> provider;
    Check(factory.CreateInstance(nullptr, IID_PPV_ARGS(&provider)));
    ComPtr<IInitializeWithStream> init;
    Check(provider.As(&init));
    Check(init->Initialize(stream.Get(), STGM_READ));
    HBITMAP bitmap{};
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    const HRESULT status = provider->GetThumbnail(size, &bitmap, &alpha);
    const std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> release(bitmap, DeleteObject);
    if (!shouldOpen)
    {
        Require(!bitmap && (status == WINCODEC_ERR_COMPONENTNOTFOUND || status == WINCODEC_ERR_UNKNOWNIMAGEFORMAT ||
                            status == WTS_E_FAILEDEXTRACTION),
                "An ordinary XML file must not be an invoice");
        return {};
    }
    Check(status);
    Require(bitmap != nullptr, "Missing bitmap");
    return OnPaper(bitmap, alpha, size);
}

bool Same(const Picture& a, const Picture& b)
{
    if (a.width != b.width || a.height != b.height)
    {
        return false;
    }
    // Allow a little rounding at the edges of letters, but not shifted text or missing lines.
    size_t differences = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i)
    {
        if (a.rgb[i] != b.rgb[i])
        {
            if (std::abs(int{a.rgb[i]} - b.rgb[i]) > 12 || ++differences > a.rgb.size() / 1000)
            {
                return false;
            }
        }
    }
    return true;
}

void CheckFiles(IClassFactory& factory, const fs::path& folder, UINT size)
{
    constexpr std::wstring_view files[] = {
        L"track.gpx",    L"drawing.svg",     L"visit.ics",         L"contact.vcf", L"message.eml", L"paper.rtf",
        L"samples.xlsx", L"invoice.xml",     L"invoice.xml.p7m",   L"water.mol",   L"water.xyz",   L"colors.gpl",
        L"building.ifc", L"building.ifczip", L"flow.drawio",       L"holes.drl",   L"notes.mm",    L"waves.ipynb",
        L"notes.md",     L"map.geojson",     L"book.djvu",         L"brush.gbr",   L"layer.gbr",   L"copper.gtl",
        L"board.brd",    L"board.kicad_pcb", L"circuit.kicad_sch", L"circuit.sch"};
    std::map<std::wstring_view, Picture> pictures;
    for (const auto name : files)
    {
        try
        {
            pictures.emplace(name, Read(factory, folder / name, size, true));
        }
        catch (...)
        {
            std::fprintf(stderr, "Cannot show %ls at %u pixels\n", name.data(), size);
            throw;
        }
    }
    Read(factory, folder / L"other.xml", size, false);
    Require(Same(pictures.at(L"invoice.xml"), pictures.at(L"invoice.xml.p7m")), "The envelope changes the invoice");
    Require(Same(pictures.at(L"water.mol"), pictures.at(L"water.xyz")), "The formats of the molecule disagree");
    Require(Same(pictures.at(L"building.ifc"), pictures.at(L"building.ifczip")),
            "The compressed building looks different");
    Require(!Same(pictures.at(L"brush.gbr"), pictures.at(L"layer.gbr")), "A brush is not a circuit");
    if (size == 512)
    {
        const auto& page = pictures.at(L"book.djvu");
        Require(page.width == 384 && page.height == 512, "Wrong size of the scanned page");
        Require(std::count(page.rgb.begin(), page.rgb.begin() + 384 * 256 * 3, 0) == 8881 * 3 &&
                    std::count(page.rgb.begin(), page.rgb.end(), 0) == 15722 * 3,
                "Wrong ink or upside-down page");
    }
    std::printf("%zu bits, %u px: %zu thumbnails, ordinary XML correctly refused, pairs checked.\n", sizeof(void*) * 8,
                size, pictures.size());
}

void Verify(const fs::path& dll, const fs::path& samples, bool installed)
{
    ComPtr<IClassFactory> factory;
    if (installed)
    {
        Check(CoGetClassObject(lc::CLSID_ThumbnailProvider, CLSCTX_INPROC_SERVER, nullptr, IID_PPV_ARGS(&factory)));
    }
    else
    {
        const auto module =
            LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        Require(module != nullptr, "Cannot load the DLL under test");
        const auto get = std::bit_cast<decltype(&DllGetClassObject)>(GetProcAddress(module, "DllGetClassObject"));
        Require(get != nullptr, "No class factory");
        Check(get(lc::CLSID_ThumbnailProvider, IID_PPV_ARGS(&factory)));
    }
    Require(GetModuleHandleW(dll.c_str()) != nullptr, "The thumbnail provider did not come from the expected DLL");
    for (const UINT size : {128u, 512u})
    {
        CheckFiles(*factory.Get(), samples, size);
    }
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if ((argc != 3 && argc != 4) || (argc == 4 && std::wstring_view(argv[3]) != L"--installed"))
    {
        std::fprintf(stderr, "Usage: lc_preview_check <DLL> <samples> [--installed]\n");
        return 2;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION)))
    {
        return 3;
    }
    int result = 0;
    try
    {
        Verify(fs::absolute(argv[1]), fs::absolute(argv[2]), argc == 4);
    }
    catch (HRESULT status)
    {
        std::fprintf(stderr, "Failure: 0x%08lX\n", static_cast<unsigned long>(status));
        result = 1;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    MFShutdown();
    CoUninitialize();
    return result;
}
