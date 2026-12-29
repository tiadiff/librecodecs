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

// The version that has registered it. Empty when there is none.
std::wstring RegisteredVersion(Scope scope);

// Puts the decoders and the media source on the lists of what the current user prefers. Store apps only accept what is
// there, and so do some components of Windows, among them the HEIF Image Extensions. The lists for all users are
// protected by Windows. What Windows opens or decodes itself stays with it, apart from formats where we come first.
// The scope is that of the registration: Store apps cannot load what is registered for one user, so the lists only name
// what is missing in Windows then. Otherwise the media player of Windows also offers to open the files of other
// formats.
void Approve(Scope scope, const std::vector<Subtype>& subtypes);

// Takes them off the lists again.
void WithdrawApproval();

// Whether an installation for all users has not been approved by the current user yet, or only in another version.
bool NeedsApproval();

// For a user who does not want it, although it stays there for the others.
void RefuseApproval();

// What is registered for these subtypes: the ones of a kind, and everything our own media source delivers.
std::vector<GUID> InputSubtypes(MediaKind kind, const std::vector<Subtype>& subtypes);

// The media subtypes they deliver.
std::span<const GUID> OutputSubtypes(MediaKind kind) noexcept;

} // namespace lc
