#pragma once

// Reads the data of Minecraft, whose format is called NBT: numbers, texts and lists, all of which have a name.

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace lc
{

// One of them, which has to stay as long as this is used. What is not there is nothing, and so is everything in it.
class Tag
{
public:
    enum class Kind : uint8_t
    {
        Nothing,
        Byte,
        Short,
        Int,
        Long,
        Float,
        Double,
        Bytes,
        Text,
        List,
        Group,
        Ints,
        Longs,
    };

    // The outermost one. Throws when it is damaged. On phones and consoles, the lowest byte of a number is the first
    // one.
    static Tag Parse(std::span<const uint8_t> file, bool isLowestFirst = false);

    std::string_view Name() const noexcept { return m_name; }
    bool IsNothing() const noexcept { return m_kind == Kind::Nothing; }
    int64_t Number() const noexcept { return m_number; }
    std::string_view Text() const noexcept;
    // Everything in a list or a group
    const std::vector<Tag>& Items() const noexcept { return m_items; }
    const Tag& operator[](std::string_view name) const noexcept;
    const Tag& operator[](size_t index) const noexcept;
    // The numbers in a list of numbers
    size_t Count() const noexcept;
    int64_t NumberAt(size_t index) const noexcept;

private:
    class Parser;

    Kind m_kind = Kind::Nothing;
    bool m_isLowestFirst = false;
    std::string_view m_name;
    int64_t m_number = 0; // without what is behind the point
    std::span<const uint8_t> m_data;
    std::vector<Tag> m_items;
};

} // namespace lc
