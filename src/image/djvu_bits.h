#pragma once

// How everything in a DjVu file is packed: books and documents that somebody has scanned. The format was published by
// Lizardtech in 2005 ("DjVu Reference"), and the numbers of the chapters here are those of that description.

#include <cstdint>
#include <span>
#include <vector>

namespace lc
{

// Reads answers to questions: yes or no. The more often a question has had the same answer before, the less space that
// takes, also less than a bit. Behind the end, nothing makes sense any more, but everything still has an answer.
class AnswerReader
{
public:
    explicit AnswerReader(std::span<const uint8_t> data) noexcept;

    // What is known about a question, which is 0 at first
    using Memory = uint8_t;

    bool Read(Memory& memory) noexcept;
    // For questions with which nobody knows anything before
    bool Read() noexcept;
    // The same in photos, where "no" is a bit more common
    bool ReadInPhoto() noexcept;

    bool IsBehindEnd() const noexcept;

private:
    void ReadMore() noexcept;
    bool Decide(uint32_t border) noexcept;

    std::span<const uint8_t> m_data;
    size_t m_place = 0; // in bits
    uint32_t m_begin = 0;
    uint32_t m_code = 0;
};

// 12: what is known about a question, and how that changes. Odd numbers stand for "yes".
struct Knowledge
{
    uint16_t share;  // of all possibilities, for the answer that is less probable
    uint16_t border; // from where on the expected answer makes it more probable
    uint8_t expected;
    uint8_t surprise; // what comes after these answers
};
const Knowledge& KnowledgeOf(AnswerReader::Memory memory) noexcept;

// Lists and texts. Of a damaged one, what comes before the damage.
std::vector<uint8_t> UnpackDjvuText(std::span<const uint8_t> data);

} // namespace lc
