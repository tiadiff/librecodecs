#pragma once

// Writes DjVu files, in the same way as src/image/djvu_layers.cpp reads them.

#include "image/djvu_bits.h"

#include <array>
#include <deque>
#include <string>
#include <vector>

namespace lctest
{

// Writes answers so that lc::AnswerReader finds them.
class AnswerWriter
{
public:
    using Memory = lc::AnswerReader::Memory;

    void Write(bool answer, Memory& memory);
    void Write(bool answer);
    void WriteInPhoto(bool answer);
    std::string Finish() const;

private:
    void Decide(bool isAbove, uint32_t border);

    std::vector<bool> m_bits = std::vector<bool>(16); // the smallest number that leads to all answers
    uint32_t m_begin = 0;
};

std::string PackDjvuText(const std::string& text);

// A shape is written like {"##.", ".##"}.
using Rows = std::vector<std::string>;

class InkWriter
{
public:
    // Of a list of shapes for several pages, both are 0. The last number says how many shapes come from such a list.
    InkWriter(int width, int height, int common = 0);

    // A new shape, beside the last one or in a new line. It gets the next number.
    void Add(const Rows& shape, int left, int top, bool isOnPage = true);
    // One that looks nearly like another one
    void AddChanged(int other, const Rows& before, const Rows& shape, int left, int top);
    void AddSame(int number, const Rows& shape, int left, int top, bool isInLine = false);
    // Something that is no letter
    void AddOther(const Rows& shape, int left, int top);
    std::string Finish();

private:
    struct Question
    {
        AnswerWriter::Memory memory = 0;
        uint32_t yes = 0;
        uint32_t no = 0;
    };

    void WriteNumber(size_t kind, int number, int smallest, int largest);
    void WriteShape(const Rows& shape);
    void Place(const Rows& shape, int left, int top, bool isInLine);

    int m_width;
    int m_height;
    int m_shapes; // that others can use again
    AnswerWriter m_answers;
    std::array<uint32_t, 16> m_first{};
    std::deque<Question> m_questions;
    AnswerWriter::Memory m_isRefined = 0;
    AnswerWriter::Memory m_isNewLine = 0;
    std::array<AnswerWriter::Memory, 1024> m_direct{};
    std::array<AnswerWriter::Memory, 2048> m_changed{};
    int m_lineLeft = 0;
    int m_lineBottom = 0;
    int m_right = 0;
    int m_bottom = 0;
};

// A photo that has one colour in every block of 32 x 32 pixels. They are written like 0xrrggbb, from the left to the
// right and from the bottom to the top.
std::string MakeScannedPhoto(int width, int height, const std::vector<uint32_t>& colors);

// A piece with its name
std::string MakePiece(const std::string& name, const std::string& content);
// What stands at the beginning of a page. The turn is 1 if there is none.
std::string MakePageInfo(int width, int height, char turn = 1);

} // namespace lctest
