#pragma once

// The storage of old Office documents, which is like a small disc with files in it. Many other programs use it as well.

#include "image/picture_reader.h"

#include <string>

namespace lc
{

class StorageFile
{
public:
    // Throws when it is something else.
    explicit StorageFile(std::span<const uint8_t> file);

    // Of everything at the top
    const std::vector<std::wstring>& Names() const noexcept { return m_names; }
    bool Has(std::wstring_view name) const noexcept;
    // Empty if there is no such file.
    std::vector<uint8_t> Read(const std::wstring& name) const;

private:
    wil::com_ptr<IStorage> m_storage;
    std::vector<std::wstring> m_names;
    size_t m_size;
};

} // namespace lc
