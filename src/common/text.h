#pragma once

// The texts in files, in the form that Windows wants.

#include <string>

namespace lc
{

// Most of them are UTF-8. Old programs used the code page of their computer, which is hopefully that of this one.
std::wstring ToWide(const char* text);

} // namespace lc
