#pragma once

// Reads the files of GIMP, which are called XCF. They hold the layers of a picture, and how to put them together, but
// not what comes out of that. GIMP says itself that nobody else should have to read them.

#include "common/input_stream.h"

namespace lc
{

enum class XcfColors : uint8_t
{
    Rgb,
    Grey,
    Palette,
};

// How the numbers of all pixels are stored.
struct XcfPrecision
{
    int bytes = 1;
    bool isReal = false;   // floating-point numbers
    bool isLinear = false; // as much as there is light, instead of what screens get
};

// A rectangle, which is divided into tiles.
struct XcfPixels
{
    int width = 0;
    int height = 0;
    int bytes = 0;               // of a pixel
    std::vector<uint64_t> tiles; // their places in the file, row by row
};

struct XcfLayer
{
    int left = 0;
    int top = 0;
    XcfPixels pixels;
    bool hasOpacity = false; // for every pixel
    std::optional<XcfPixels> mask;
    float opacity = 1;
    bool isVisible = true;
    // How it is put on what is below it. If the file does not say something, it is 0.
    int mode = 0;
    int blendSpace = 0;
    int compositeSpace = 0;
    int compositeMode = 0;

    bool isGroup = false;
    std::vector<XcfLayer> members; // the lowest first
};

class XcfFile
{
public:
    // Throws if this is no such file. The data has to stay where it is.
    explicit XcfFile(std::span<const uint8_t> data);

    int Width() const noexcept { return m_width; }
    int Height() const noexcept { return m_height; }
    XcfColors Colors() const noexcept { return m_colors; }
    const XcfPrecision& Precision() const noexcept { return m_precision; }
    const std::vector<uint8_t>& Palette() const noexcept { return m_palette; } // 256 colours with three bytes
    const std::vector<uint8_t>& Profile() const noexcept { return m_profile; }
    const std::vector<XcfLayer>& Layers() const noexcept { return m_layers; } // the lowest first

    // A part of a layer or of a mask, row by row. What is missing in a damaged file is 0.
    std::vector<uint8_t> Read(const XcfPixels& pixels, const RECT& part) const;

private:
    class Cursor;

    struct Item
    {
        XcfLayer layer;
        std::vector<uint32_t> path; // through the groups, where 0 is the uppermost one
        bool isFloating = false;    // something that is being moved
    };

    void ReadPrecision(uint32_t number);
    void ReadProperties(Cursor& cursor);
    void ReadParasites(Cursor cursor);
    Item ReadLayer(uint64_t place) const;
    void ReadProperties(Cursor& cursor, Item& item) const;
    XcfPixels FindPixels(uint64_t place, int width, int height, int channels) const;
    std::vector<uint8_t> ReadTile(const XcfPixels& pixels, int column, int row) const;
    static std::vector<XcfLayer> Sort(std::vector<Item>& items, const std::vector<uint32_t>& group);

    const std::span<const uint8_t> m_data;
    int m_version = 0;
    int m_width = 0;
    int m_height = 0;
    XcfColors m_colors = XcfColors::Rgb;
    XcfPrecision m_precision;
    int m_compression = 0;
    std::vector<uint8_t> m_palette;
    std::vector<uint8_t> m_profile;
    std::vector<XcfLayer> m_layers;
};

} // namespace lc
