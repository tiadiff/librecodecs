#include "pch.h"

#include "image/storage_file.h"

#include <objbase.h>
#include <wincodec.h>

namespace lc
{

StorageFile::StorageFile(std::span<const uint8_t> file) : m_size(file.size())
{
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, file.size()));
    THROW_LAST_ERROR_IF_NULL(memory);
    {
        const wil::unique_hglobal_locked locked(memory.get());
        THROW_LAST_ERROR_IF_NULL(locked);
        memcpy(locked.get(), file.data(), file.size());
    }
    wil::com_ptr<ILockBytes> bytes;
    THROW_IF_FAILED(CreateILockBytesOnHGlobal(memory.get(), TRUE, &bytes));
    memory.release(); // It belongs to the others now.
    THROW_IF_FAILED(
        StgOpenStorageOnILockBytes(bytes.get(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &m_storage));
    ReadNames();
}

StorageFile::StorageFile(wil::com_ptr<IStorage> storage, size_t size) : m_storage(std::move(storage)), m_size(size)
{
    ReadNames();
}

void StorageFile::ReadNames()
{
    wil::com_ptr<IEnumSTATSTG> all;
    THROW_IF_FAILED(m_storage->EnumElements(0, nullptr, 0, &all));
    constexpr size_t kMost = 10'000;
    STATSTG each{};
    for (size_t i = 0; i < kMost && all->Next(1, &each, nullptr) == S_OK; ++i)
    {
        const wil::unique_cotaskmem_string name(each.pwcsName);
        if (each.type == STGTY_STREAM || each.type == STGTY_STORAGE)
        {
            (each.type == STGTY_STREAM ? m_names : m_folders).emplace_back(name.get());
        }
        each = {};
    }
}

std::optional<StorageFile> StorageFile::Open(const std::wstring& folder) const
{
    if (std::ranges::find(m_folders, folder) == m_folders.end())
    {
        return std::nullopt;
    }
    wil::com_ptr<IStorage> storage;
    THROW_IF_FAILED(
        m_storage->OpenStorage(folder.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &storage));
    return StorageFile(std::move(storage), m_size);
}

bool StorageFile::Has(std::wstring_view name) const noexcept
{
    // Capital letters make no difference there.
    return std::ranges::any_of(m_names, [&](const std::wstring& each) {
        return CompareStringOrdinal(each.data(), static_cast<int>(each.size()), name.data(),
                                    static_cast<int>(name.size()), TRUE) == CSTR_EQUAL;
    });
}

std::vector<uint8_t> StorageFile::Read(const std::wstring& name) const
{
    if (!Has(name))
    {
        return {};
    }
    wil::com_ptr<IStream> stream;
    THROW_IF_FAILED(m_storage->OpenStream(name.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream));
    STATSTG status{};
    THROW_IF_FAILED(stream->Stat(&status, STATFLAG_NONAME));
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, status.cbSize.QuadPart > m_size);
    std::vector<uint8_t> content(static_cast<size_t>(status.cbSize.QuadPart));
    ULONG length = 0;
    THROW_IF_FAILED(stream->Read(content.data(), static_cast<ULONG>(content.size()), &length));
    content.resize(length);
    return content;
}

} // namespace lc
