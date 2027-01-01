#pragma once

// Finds the picture in a file of a medical device, such as an X-ray, a slice from a scanner or an ultrasound image. The
// format is called DICOM. Such a file is a long list of elements with numbers, and most of them are about the patient
// and the examination. We only look at those that say how the picture is stored and what it should look like.

#include "common/input_stream.h"

namespace lc
{

enum class DicomCoding : uint8_t
{
    Plain,
    Deflated, // one by one
    RunLengths,
    Jpeg,
    LosslessJpeg,
    JpegLs,
    Jpeg2000,
    JpegXl,
    Mpeg2,
    H264,
    Hevc,
};

// Says for each number, from the first one on, what it stands for.
struct DicomTable
{
    int first = 0;
    std::vector<uint16_t> entries;
    int bits = 16; // of an entry
};

struct DicomPicture
{
    DicomCoding coding = DicomCoding::Plain;
    bool isLittleEndian = true;
    int width = 0;
    int height = 0;
    int count = 1; // of pictures, such as the slices of a scan
    int channels = 1;
    std::string colors;    // how they are to be understood
    bool isPlanar = false; // first all of the red, and so on
    int allocatedBits = 16;
    int storedBits = 0;
    int highestBit = 0;
    bool isSigned = false;
    bool isReal = false;                      // floating-point numbers
    std::array<double, 2> pixelSize = {1, 1}; // down and across

    // From what is stored to what was measured, and from there to the brightness: with a straight line or with a table.
    double slope = 1;
    double intercept = 0;
    DicomTable meaning;
    std::optional<double> middle;
    double range = 0;
    DicomTable brightness;
    std::optional<int> padding; // stands for places outside of the picture
    std::array<DicomTable, 3> palette;
    std::vector<uint8_t> profile;

    // Two pixels share their colours.
    bool HasHalfColors() const noexcept { return colors == "YBR_FULL_422" || colors == "YBR_PARTIAL_422"; }
};

class DicomFile
{
public:
    // Throws if there is no picture.
    explicit DicomFile(std::unique_ptr<InputStream> input);

    const DicomPicture& Description() const noexcept { return m_picture; }

    // What is stored of one of the pictures, but not deflated any more. Of a film, it is always all of it.
    std::vector<uint8_t> Read(int number) const;

private:
    struct Element
    {
        uint32_t tag = 0;
        std::array<char, 2> kind{}; // of value, if the file says it
        uint32_t length = 0;
        int64_t place = 0; // of the value
    };

    struct Piece
    {
        int64_t place = 0;
        uint32_t size = 0;
    };

    void ReadHeader();
    void InflateRest();
    std::optional<Element> Next();
    void ReadElements(int64_t end, int depth, bool isUseful);
    void ReadSequence(const Element& element, int depth, bool isUseful);
    void Understand(const Element& element);
    void FindPieces(const Element& element);
    void Check();

    uint32_t Number(int bytes) const;
    std::vector<uint8_t> Bytes(const Element& element) const;
    std::string Text(const Element& element) const;
    std::vector<double> Numbers(const Element& element) const;
    int WholeNumber(const Element& element) const;
    DicomTable* TableOf(uint32_t tag) noexcept;
    void ReadTableForm(const Element& element, DicomTable& table) const;
    void ReadTable(const Element& element, DicomTable& table) const;
    std::vector<Piece> PiecesOf(int number) const;
    Piece PlainPiece(int number, int& firstBit) const;

    std::unique_ptr<InputStream> m_input;
    int64_t m_size = 0;
    bool m_isLittleEndian = true;
    bool m_hasKinds = true;
    DicomPicture m_picture;
    DicomTable* m_table = nullptr; // whose sequence is being read
    bool m_isFound = false;
    bool m_isSwapped = false; // the bytes of the picture, because it consists of numbers with two
    std::vector<Piece> m_pieces;
    std::vector<uint32_t> m_offsets; // of the pictures in the pieces, if the file says it
};

} // namespace lc
