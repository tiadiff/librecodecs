#pragma once

// The text of STEP files (ISO 10303-21), which models of buildings have as well. It is a list of things with a number,
// a name, and values in brackets, such as #12=LINE('',#13,#14);. They refer to each other by their numbers.

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace lc::step
{

struct Thing
{
    uint32_t id = 0;
    std::string_view text; // without the number
};

// All of them, with increasing numbers. They are only valid as long as the text.
std::vector<Thing> ReadThings(std::string_view text);
// Nothing if there is none with this number
std::string_view FindThing(std::span<const Thing> things, uint32_t id) noexcept;

std::string_view Trim(std::string_view text) noexcept;
// What is between commas, but not between those in brackets or in a text
std::vector<std::string_view> Split(std::string_view text);
// The text in the first pair of brackets
std::string_view Inside(std::string_view text) noexcept;
std::string_view NameOf(std::string_view text) noexcept;
double ToNumber(std::string_view text) noexcept;
// The number of another thing. 0 if it is something else.
uint32_t ToId(std::string_view text) noexcept;
bool IsTrue(std::string_view text) noexcept;
// The values of something with this name. Some things have several names at the same time, each with values of its own.
std::vector<std::string_view> ValuesOf(std::string_view text, std::string_view name);

} // namespace lc::step
