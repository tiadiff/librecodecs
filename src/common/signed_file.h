#pragma once

// Takes a file out of the envelope of a digital signature (.p7m). In Italy, contracts, invoices, and everything that
// goes to an authority are signed in this way, so "contract.pdf.p7m" is a document that no program for PDF files opens.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace lc
{

// The first hundred bytes are enough.
bool IsSignedFile(std::span<const uint8_t> beginning) noexcept;

// What was signed. It can have several signatures, one around the other. Throws when there is nothing inside, because
// only the signature is there, or the content is encrypted.
std::vector<uint8_t> OpenSignedFile(std::span<const uint8_t> file);

// "contract.pdf" for "contract.pdf.p7m"
std::wstring NameWithoutSignature(std::wstring name);

} // namespace lc
