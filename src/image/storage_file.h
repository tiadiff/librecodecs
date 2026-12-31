#pragma once

// The storage of old Office documents, which is like a small disc with files in it. Many other programs use it as well.

#include "image/picture_reader.h"

#include <optional>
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
    const std::vector<std::wstring>& Folders() const noexcept { return m_folders; }
    bool Has(std::wstring_view name) const noexcept;
    // Empty if there is no such file.
    std::vector<uint8_t> Read(const std::wstring& name) const;
    // Nothing if there is no such folder.
    std::optional<StorageFile> Open(const std::wstring& folder) const;

private:
    StorageFile(wil::com_ptr<IStorage> storage, size_t size);

    void ReadNames();

    wil::com_ptr<IStorage> m_storage;
    std::vector<std::wstring> m_names;
    std::vector<std::wstring> m_folders;
    size_t m_size; // of all of it, so nothing in it is longer
};

} // namespace lc
