#include "pch.h"

#include "office/metafile.h"
#include "common/unpack.h"

#include <cmath>
#include <mutex>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <objidl.h>
#include <wincodec.h>

// Its headers want two macros that we do not have.
namespace Gdiplus
{
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

namespace lc
{
namespace
{

using unique_metafile = wil::unique_any<HENHMETAFILE, decltype(&DeleteEnhMetaFile), DeleteEnhMetaFile>;

constexpr uint32_t kPlaceable = 0x9ac6cdd7; // the old ones, with a header that says how large they are
constexpr size_t kPlaceableHeader = 22;

bool IsNew(std::span<const uint8_t> file) noexcept
{
    constexpr uint32_t kMark = 0x464d4520; // " EMF"
    return file.size() > 88 && AV_RL32(file.data()) == 1 && AV_RL32(&file[40]) == kMark;
}

bool IsOld(std::span<const uint8_t> file) noexcept
{
    // Whether it is on a disc or in memory, how long the header is, and the version of Windows
    return file.size() > 18 && (AV_RL16(file.data()) == 1 || AV_RL16(file.data()) == 2) && AV_RL16(&file[2]) == 9 &&
           (AV_RL16(&file[4]) == 0x300 || AV_RL16(&file[4]) == 0x100);
}

// The old ones are a list of what programs have asked for, with numbers of 16 bits. How large something becomes depends
// on where it is drawn, unless the first records say how large all of it is.
struct OldRecord
{
    enum Function : uint16_t
    {
        End = 0,
        SetMapMode = 0x103,
        SetWindowOrigin = 0x20b,
        SetWindowSize = 0x20c,
        SetViewportOrigin = 0x20d,
        SetViewportSize = 0x20e,
        Escape = 0x626,
    };
    Function function = End;
    std::span<const uint8_t> whole;
};

std::vector<OldRecord> ReadOldRecords(std::span<const uint8_t> file)
{
    constexpr size_t kHeader = 18;
    std::vector<OldRecord> records;
    for (size_t place = kHeader; place + 6 <= file.size();)
    {
        const size_t size = std::min(size_t{2} * AV_RL32(&file[place]), file.size() - place);
        const auto function = static_cast<OldRecord::Function>(AV_RL16(&file[place + 4]));
        if (size < 6 || function == OldRecord::End)
        {
            break;
        }
        records.push_back({function, file.subspan(place, size)});
        place += size;
    }
    return records;
}

void AddOldRecord(std::vector<uint8_t>& file, OldRecord::Function function, std::initializer_list<int> numbers)
{
    const auto add = [&](size_t number) {
        file.push_back(static_cast<uint8_t>(number));
        file.push_back(static_cast<uint8_t>(number >> 8));
    };
    add(3 + numbers.size());
    add(0);
    add(function);
    std::ranges::for_each(numbers, [&](int number) { add(static_cast<uint16_t>(number)); });
}

unique_metafile OpenOld(std::span<const uint8_t> file)
{
    const auto numberAt = [](std::span<const uint8_t> data, size_t place) {
        return static_cast<int>(static_cast<int16_t>(AV_RL16(&data[place])));
    };
    // From the left to the right and from the top to the bottom. Some go in the other direction.
    std::array<int, 4> frame{};
    int units = 0; // of an inch
    if (AV_RL32(file.data()) == kPlaceable)
    {
        frame = {numberAt(file, 6), numberAt(file, 8), numberAt(file, 10), numberAt(file, 12)};
        units = AV_RL16(&file[14]);
        file = file.subspan(kPlaceableHeader);
    }
    const std::vector<OldRecord> records = ReadOldRecords(file);
    if (frame[0] == frame[2] || frame[1] == frame[3])
    {
        // It is as large as its first window.
        const auto find = [&](OldRecord::Function function) {
            const auto found = std::ranges::find(records, function, &OldRecord::function);
            return found != records.end() && found->whole.size() >= 10
                       ? std::pair(numberAt(found->whole, 8), numberAt(found->whole, 6))
                       : std::pair(0, 0);
        };
        const auto [left, top] = find(OldRecord::SetWindowOrigin);
        const auto [width, height] = find(OldRecord::SetWindowSize);
        frame = {left, top, left + width, top + height};
        units = 0;
    }
    const int width = std::abs(frame[2] - frame[0]);
    const int height = std::abs(frame[3] - frame[1]);
    // In hundredths of a millimetre. Windows counts the pixels of the screen, so small ones would not be exact.
    constexpr double kUsual = 1440;
    constexpr double kExact = 25'000;
    const double unit = 2540 / (units > 0 ? units : kUsual);
    const double larger = std::max(kExact / (unit * std::max({width, height, 1})), 1.0);
    const auto toLength = [&](int length) {
        return static_cast<LONG>(std::clamp(std::round(length * unit * larger), 1.0, 1e8));
    };
    const METAFILEPICT size{.mm = MM_ANISOTROPIC, .xExt = toLength(width), .yExt = toLength(height)};
    const bool hasSize = width > 0 && height > 0;
    // Some have the same as a new one in front, in a remark that Windows only finds there.
    constexpr uint32_t kNewInside = 0x43464d57; // "WMFC"
    const bool hasNew = !records.empty() && records[0].function == OldRecord::Escape && records[0].whole.size() > 14 &&
                        AV_RL32(&records[0].whole[10]) == kNewInside;
    if (!hasSize || hasNew)
    {
        return unique_metafile(
            SetWinMetaFileBits(static_cast<UINT>(file.size()), file.data(), nullptr, hasSize ? &size : nullptr));
    }

    // What is said about the device was for another one.
    constexpr size_t kHeader = 18;
    std::vector<uint8_t> changed(file.begin(), file.begin() + kHeader);
    AddOldRecord(changed, OldRecord::SetMapMode, {MM_ANISOTROPIC});
    AddOldRecord(changed, OldRecord::SetWindowOrigin, {frame[1], frame[0]});
    AddOldRecord(changed, OldRecord::SetWindowSize, {frame[3] - frame[1], frame[2] - frame[0]});
    for (const OldRecord& record : records)
    {
        if (record.function != OldRecord::SetMapMode && record.function != OldRecord::SetViewportOrigin &&
            record.function != OldRecord::SetViewportSize)
        {
            changed.insert(changed.end(), record.whole.begin(), record.whole.end());
        }
    }
    AddOldRecord(changed, OldRecord::End, {});
    AV_WL32(&changed[6], static_cast<uint32_t>(changed.size() / 2));
    return unique_metafile(SetWinMetaFileBits(static_cast<UINT>(changed.size()), changed.data(), nullptr, &size));
}

unique_metafile Open(std::span<const uint8_t> file)
{
    if (!IsNew(file))
    {
        return OpenOld(file);
    }
    const size_t size = std::min<size_t>(AV_RL32(&file[48]), file.size()); // There can be something behind it.
    return unique_metafile(SetEnhMetaFileBits(static_cast<UINT>(size), file.data()));
}

// What the headers do not name: messages for the drivers of printers and other devices
constexpr DWORD kDrawEscape = 105;
constexpr DWORD kEscape = 106;
constexpr DWORD kNamedEscape = 110;

// Large pictures in it become smaller in a better way than most want. The last number is when it has to end.
int CALLBACK PlayRecord(HDC canvas, HANDLETABLE* handles, const ENHMETARECORD* record, int count, LPARAM end)
{
    switch (record->iType)
    {
    case kDrawEscape:
    case kEscape:
    case kNamedEscape:
    case EMR_SETSTRETCHBLTMODE:
        break;
    default:
        PlayEnhMetaFileRecord(canvas, handles, record, static_cast<UINT>(count));
        break;
    }
    return *reinterpret_cast<const ULONGLONG*>(end) > GetTickCount64() ? TRUE : FALSE;
}

// Newer programs can record it in a language that only GDI+ understands. Most add what older programs need, but not
// all.
struct NewLanguage
{
    // How much of the frame it uses. Some count the pixels of the frame like those of the screen, and all others as
    // Windows is set.
    double share = 1;
    bool isPlausible = false; // Some programs write other sizes, with which hardly anything can be seen.
};

std::optional<NewLanguage> FindNewLanguage(HENHMETAFILE drawing, const ENHMETAHEADER& header)
{
    constexpr uint32_t kMark = 0x2b464d45; // "EMF+"
    constexpr uint16_t kHeader = 0x4001;
    std::vector<uint8_t> data(GetEnhMetaFileBits(drawing, 0, nullptr));
    GetEnhMetaFileBits(drawing, static_cast<UINT>(data.size()), data.data());
    const size_t place = data.size() > 8 ? AV_RL32(&data[4]) : data.size(); // behind the header, which can be shorter
    if (data.size() < 40 || place > data.size() - 40 || AV_RL32(&data[place]) != EMR_GDICOMMENT ||
        AV_RL32(&data[place + 12]) != kMark || AV_RL16(&data[place + 16]) != kHeader)
    {
        return std::nullopt;
    }
    const double settings = AV_RL32(&data[place + 36]); // pixels of an inch
    const double screen = header.szlDevice.cx * 25.4 / std::max(header.szlMillimeters.cx, 1L);
    const double share = settings / screen;
    const auto fits = [&](LONG used, LONG frame) { return used * 2540 <= 1.02 * settings * frame; };
    const bool isPart =
        fits(header.rclBounds.right, header.rclFrame.right) && fits(header.rclBounds.bottom, header.rclFrame.bottom);
    return NewLanguage{.share = isPart && share > 0.1 && share < 1 ? share : 1,
                       .isPlausible = share > 0.5 && share < 2};
}

// GDI+ has a thread of its own, which it waits for at the end.
struct Interpreter
{
    std::mutex mutex;
    int sessions = 0;
    ULONG_PTR token = 0; // Nothing until somebody needs it.
};

Interpreter& TheInterpreter() noexcept
{
    static Interpreter interpreter;
    return interpreter;
}

bool BeginInterpreter()
{
    Interpreter& interpreter = TheInterpreter();
    const std::scoped_lock lock(interpreter.mutex);
    const Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (interpreter.token == 0 && Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok)
    {
        interpreter.token = token;
    }
    return interpreter.token != 0;
}

void PlayNew(HDC canvas, HENHMETAFILE drawing, const RECT& frame)
{
    const MetafileSession session;
    if (!BeginInterpreter())
    {
        return;
    }
    Gdiplus::Metafile metafile(drawing, FALSE);
    Gdiplus::Graphics graphics(canvas);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.DrawImage(&metafile,
                       Gdiplus::Rect(frame.left, frame.top, frame.right - frame.left, frame.bottom - frame.top));
}

class MetafileReader final : public PictureReader
{
public:
    MetafileReader(std::span<const uint8_t> file, bool isOnPaper) : m_drawing(Open(file)), m_isOnPaper(isOnPaper)
    {
        THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, m_drawing.get());
        ENHMETAHEADER header{};
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, GetEnhMetaFileHeader(m_drawing.get(), sizeof(header), &header) == 0);
        m_new = FindNewLanguage(m_drawing.get(), header);
        const auto lengthOf = [](LONG first, LONG last) { return static_cast<double>(last) - first; };
        double width = lengthOf(header.rclFrame.left, header.rclFrame.right);
        double height = lengthOf(header.rclFrame.top, header.rclFrame.bottom);
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(width > 0 && height > 0));
        // Of a page, only what is on it counts, which the header says in pixels of the screen.
        const double unitX = 100.0 * header.szlMillimeters.cx / std::max(header.szlDevice.cx, 1L);
        const double unitY = 100.0 * header.szlMillimeters.cy / std::max(header.szlDevice.cy, 1L);
        const double usedWidth = unitX * lengthOf(header.rclBounds.left, header.rclBounds.right);
        const double usedHeight = unitY * lengthOf(header.rclBounds.top, header.rclBounds.bottom);
        if (isOnPaper && usedWidth > 0 && usedHeight > 0)
        {
            m_wholeWidth = width / usedWidth;
            m_wholeHeight = height / usedHeight;
            m_left = (header.rclFrame.left - unitX * header.rclBounds.left) / usedWidth;
            m_top = (header.rclFrame.top - unitY * header.rclBounds.top) / usedHeight;
            width = usedWidth;
            height = usedHeight;
        }
        // In hundredths of a millimetre. They consist of shapes instead of pixels, so they can be larger than that.
        constexpr double kUnits = 2540;
        constexpr double kPixels = 96;
        constexpr double kSmallest = 1024;
        constexpr double kLargest = 4096;
        const double longer = std::max(width, height);
        const double scale = std::clamp(longer * kPixels / kUnits, kSmallest, kLargest) / longer;
        m_width = std::max(1, static_cast<int>(std::lround(width * scale)));
        m_height = std::max(1, static_cast<int>(std::lround(height * scale)));
    }

    int Width() const noexcept override { return m_width; }
    int Height() const noexcept override { return m_height; }
    bool HasAlpha() const noexcept override { return !m_isOnPaper; }

    Picture Decode(int maxSize = 0) override
    {
        const int longer = std::max(m_width, m_height);
        return Draw(maxSize > 0 ? std::min(maxSize, longer) : longer);
    }

    Picture Draw(int size) const
    {
        const MetafileSession session;
        const double scale = static_cast<double>(size) / std::max(m_width, m_height);
        const auto toPixels = [&](int length) { return std::max(1, static_cast<int>(std::lround(length * scale))); };
        // It is drawn without soft edges. They come from making it smaller, but thin lines have to stay visible.
        const int finer = size <= 2048 ? 2 : 1;
        // It says nothing about opacity. What looks the same on white and on black paper is there, and everything else
        // is not.
        Picture picture = Draw(toPixels(m_width), toPixels(m_height), finer, 255);
        if (m_isOnPaper)
        {
            // An empty page would say less than the icon.
            const bool isEmpty = std::ranges::all_of(picture.pixels, [](uint8_t value) { return value == 255; });
            THROW_HR_IF(WINCODEC_ERR_BADIMAGE, isEmpty);
            return picture;
        }
        const Picture onBlack = Draw(picture.width, picture.height, finer, 0);
        picture.hasAlpha = true;
        for (size_t i = 0; i < picture.pixels.size(); i += 4)
        {
            const int opacity = 255 - std::max(picture.pixels[i + 1] - onBlack.pixels[i + 1], 0);
            for (size_t channel = 0; channel < 3; ++channel)
            {
                // The one on black paper is the colour multiplied by the opacity.
                picture.pixels[i + channel] =
                    static_cast<uint8_t>(opacity > 0 ? std::min(onBlack.pixels[i + channel] * 255 / opacity, 255) : 0);
            }
            picture.pixels[i + 3] = static_cast<uint8_t>(opacity);
        }
        return picture;
    }

private:
    Picture Draw(int width, int height, int finer, int paper) const
    {
        Picture picture{.width = finer * width, .height = finer * height};
        const BITMAPINFO format{.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                              .biWidth = picture.width,
                                              .biHeight = -picture.height,
                                              .biPlanes = 1,
                                              .biBitCount = 32}};
        const wil::unique_hdc canvas(CreateCompatibleDC(nullptr));
        THROW_LAST_ERROR_IF_NULL(canvas);
        void* pixels = nullptr;
        const wil::unique_hbitmap bitmap(CreateDIBSection(canvas.get(), &format, DIB_RGB_COLORS, &pixels, nullptr, 0));
        THROW_LAST_ERROR_IF_NULL(bitmap);
        const size_t bytes = size_t{4} * picture.width * picture.height;
        memset(pixels, paper, bytes);
        const auto before = wil::SelectObject(canvas.get(), bitmap.get());
        SetStretchBltMode(canvas.get(), HALFTONE);
        SetBrushOrgEx(canvas.get(), 0, 0, nullptr);
        const auto place = [](double share, int length) {
            constexpr double kFar = 100'000;
            return static_cast<LONG>(std::lround(std::clamp(share * length, -kFar, kFar)));
        };
        const auto placeAll = [&](double share) {
            return RECT{place(m_left, picture.width), place(m_top, picture.height),
                        place(m_left + m_wholeWidth / share, picture.width),
                        place(m_top + m_wholeHeight / share, picture.height)};
        };
        const auto* const first = static_cast<const uint8_t*>(pixels);
        const auto isEmpty = [&] {
            GdiFlush();
            return std::all_of(first, first + bytes, [&](uint8_t value) { return value == paper; });
        };
        const auto playNew = [&] { PlayNew(canvas.get(), m_drawing.get(), placeAll(m_new->share)); };
        const bool isNewFirst = m_new && m_new->isPlausible;
        if (isNewFirst)
        {
            playNew(); // Its edges are soft, and large areas take much less time.
        }
        if (!isNewFirst || isEmpty())
        {
            constexpr ULONGLONG kLongest = 3000; // Most of it is there, even if there is more than that.
            const ULONGLONG end = GetTickCount64() + kLongest;
            const RECT whole = placeAll(1);
            EnumEnhMetaFile(canvas.get(), m_drawing.get(), PlayRecord, const_cast<ULONGLONG*>(&end), &whole);
        }
        if (m_new && !isNewFirst && isEmpty())
        {
            playNew();
        }
        GdiFlush();
        picture.pixels.assign(first, first + bytes);
        return Shrink(picture, finer);
    }

    unique_metafile m_drawing;
    bool m_isOnPaper;
    int m_width = 0;
    int m_height = 0;
    // Where all of it is, in shares of what is shown
    double m_left = 0;
    double m_top = 0;
    double m_wholeWidth = 1;
    double m_wholeHeight = 1;
    std::optional<NewLanguage> m_new;
};

} // namespace

bool IsMetafile(std::span<const uint8_t> file) noexcept
{
    return IsNew(file) || IsOld(file) || (file.size() > kPlaceableHeader + 18 && AV_RL32(file.data()) == kPlaceable);
}

MetafileSession::MetafileSession()
{
    Interpreter& interpreter = TheInterpreter();
    const std::scoped_lock lock(interpreter.mutex);
    ++interpreter.sessions;
}

MetafileSession::~MetafileSession()
{
    Interpreter& interpreter = TheInterpreter();
    const std::scoped_lock lock(interpreter.mutex);
    if (--interpreter.sessions == 0 && interpreter.token != 0)
    {
        Gdiplus::GdiplusShutdown(std::exchange(interpreter.token, 0));
    }
}

Picture DrawMetafile(std::span<const uint8_t> file, int size)
{
    return MetafileReader(file, false).Draw(size);
}

std::unique_ptr<PictureReader> OpenMetafile(std::span<const uint8_t> file, bool isOnPaper)
{
    constexpr size_t kLargest = 256 * 1024 * 1024;
    const std::vector<uint8_t> unpacked = Unpack(file, kLargest);
    file = IsPacked(file) ? unpacked : file;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !IsMetafile(file));
    return std::make_unique<MetafileReader>(file, isOnPaper);
}

} // namespace lc
