#pragma once

// Draws electronic invoices. They are texts for computers, in which people hardly find anything: those of Italy
// (FatturaPA), and those of the rest of Europe in both of its formats (UBL and CII), which are known as Peppol,
// XRechnung, ZUGFeRD and Factur-X.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsInvoice(std::span<const uint8_t> beginning) noexcept;
// Throws when nothing in it says who wants money for what.
std::unique_ptr<PictureReader> OpenInvoice(const std::vector<uint8_t>& file);

} // namespace lc
