#pragma once

// Adds LibreCodecs to Windows and removes it again.

#include "codecs/codec_table.h"

#include <filesystem>

namespace lc
{

enum class Scope
{
    CurrentUser, // needs no administrator
    AllUsers,
};

struct Registration
{
    std::filesystem::path library;   // librecodecs.dll, for programs of the architecture of this one
    std::filesystem::path library32; // the 32-bit version; may be empty
    std::vector<Subtype> subtypes;   // that the decoders take; those of our own media source are always among them
};

// Replaces an earlier registration in the same scope. Throws when the registry cannot be written.
void Register(Scope scope, const Registration& registration);

// Removes everything Register() has written. What other programs have written stays.
void Unregister(Scope scope);

// The library registered in a scope, if any.
std::optional<std::filesystem::path> RegisteredLibrary(Scope scope);

// Puts the decoders on the list of approved ones of the current user. Some components accept no others, among
// them the HEIF Image Extensions of Microsoft. The list for all users is protected by Windows. Formats Windows
// can decode itself, if not every stream, are left out.
void ApproveDecoders(const std::vector<Subtype>& subtypes);

// Takes them off the list again.
void WithdrawDecoders();

// What is registered for these subtypes: the ones of a kind, and everything our own media source delivers.
std::vector<GUID> InputSubtypes(MediaKind kind, const std::vector<Subtype>& subtypes);

// The media subtypes they deliver.
std::span<const GUID> OutputSubtypes(MediaKind kind) noexcept;

} // namespace lc
