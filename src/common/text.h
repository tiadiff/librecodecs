#pragma once

// The texts in files, in the form that Windows wants.

#include <string>
#include <string_view>

namespace lc
{

// Most of them are UTF-8. Old programs used the code page of their computer, which is hopefully that of this one.
std::wstring ToWide(const char* text);

std::string ToUtf8(std::wstring_view text);

} // namespace lc
