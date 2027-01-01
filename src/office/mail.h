#pragma once

// Shows letters that somebody has taken out of a mailbox: those that every program for mail knows (.eml), and those of
// Outlook (.msg).

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

class StorageFile;

// Nothing in them says what they are, so it needs some lines that every letter has. The name of the file helps.
bool IsMail(std::span<const uint8_t> beginning, const wchar_t* name) noexcept;
std::unique_ptr<PictureReader> OpenMail(const std::vector<uint8_t>& file);

// Outlook stores letters, and also dates and people, like old documents of Office.
bool IsOutlookItem(const StorageFile& storage) noexcept;
std::unique_ptr<PictureReader> OpenOutlookItem(const StorageFile& storage);

} // namespace lc
