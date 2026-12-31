#pragma once

// Pieces of files that tests put together themselves, in the way that other programs write them.

#include <string>
#include <vector>

namespace lctest
{

wil::com_ptr<IStream> ToStream(const std::string& data);

// A number as most files store it, with the lowest byte first
template <typename Number>
std::string Bytes(Number number)
{
    return {reinterpret_cast<const char*>(&number), sizeof(number)};
}

// Compresses something with zlib, whose function deflateInit2 says what the bits mean.
std::string Pack(const std::string& data, int bits);

// One pixel, or a row of them. The colours are written like 0xrrggbb.
std::string MakePng(uint32_t color);
std::string MakePng(const std::vector<uint32_t>& colors);
// The same, with the opacity in front: 0xaarrggbb
std::string MakeSheerPng(const std::vector<uint32_t>& colors);
// Only one colour, which can change a bit
std::string MakeJpeg(uint32_t color, int width, int height);

std::string EncodeBase64(const std::string& data);

struct ArchivedFile
{
    std::string name;
    std::string content;
};

// Nothing is compressed. With large numbers, all of them are somewhere else.
std::string MakeArchive(const std::vector<ArchivedFile>& files, bool isLarge = false);

// In the way of tar, which only puts them one after the other
std::string MakeTar(const std::vector<ArchivedFile>& files);

// The storage of old Office documents, which is a file with other ones in it. One of them can be in a folder.
std::string MakeStorage(const std::vector<ArchivedFile>& files);

} // namespace lctest
