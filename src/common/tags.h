#pragma once

// Finds tags in texts such as XML. Everything that is read this way was written by a program, so more than their names
// and attributes is not needed.

#include <string_view>
#include <vector>

namespace lc
{

// What stands between the next < and its >, which is taken away from the text. Empty at the end.
std::string_view NextTag(std::string_view& text) noexcept;

// The name of a tag, whatever stands in front of a colon.
std::string_view NameOf(std::string_view tag) noexcept;

// The value of an attribute. Empty if there is none.
std::string_view AttributeOf(std::string_view tag, std::string_view name) noexcept;

// All tags with this name.
std::vector<std::string_view> TagsOf(std::string_view text, std::string_view name);

} // namespace lc
