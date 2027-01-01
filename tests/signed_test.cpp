// Files in the envelope of a digital signature (.p7m). The signature itself is left out here, because nobody looks at
// it.

#include "pch.h"

#include "common/signed_file.h"
#include "image/thumbnail_provider.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

constexpr uint32_t kRed = 0xff0000;

enum class Length
{
    Known,
    Long,    // written with more bytes than it needs
    Unknown, // There are two zeros at the end instead.
};

// Everything in an envelope has a kind and a length.
std::string MakeElement(uint8_t kind, const std::string& content, Length length = Length::Known)
{
    const size_t size = content.size();
    const auto byteOf = [&](int number) { return static_cast<char>(size >> 8 * number); };
    std::string head(1, static_cast<char>(kind));
    if (length == Length::Unknown)
    {
        return head + "\x80" + content + "\0\0"s;
    }
    if (length == Length::Long || size > 0xffff)
    {
        head += "\x84"s + byteOf(3) + byteOf(2) + byteOf(1) + byteOf(0);
    }
    else
    {
        head += size < 128 ? std::string(1, byteOf(0)) : "\x82"s + byteOf(1) + byteOf(0);
    }
    return head + content;
}

constexpr uint8_t kList = 0x30;
constexpr uint8_t kFirst = 0xa0;
constexpr uint8_t kLetters = 0x04;
constexpr uint8_t kPiecesOfLetters = 0x24;
const std::string kSignedKind = "\x06\x09\x2a\x86\x48\x86\xf7\x0d\x01\x07\x02";
const std::string kDataKind = "\x06\x09\x2a\x86\x48\x86\xf7\x0d\x01\x07\x01";

std::string MakeEnvelope(const std::string& letters, Length length = Length::Known)
{
    const std::string inside = kDataKind + (letters.empty() ? "" : MakeElement(kFirst, letters, length));
    const std::string all = MakeElement(0x02, "\1") + MakeElement(0x31, MakeElement(kList, "sha")) +
                            MakeElement(kList, inside, length) + MakeElement(0x31, "the signature");
    return MakeElement(kList, kSignedKind + MakeElement(kFirst, MakeElement(kList, all, length), length), length);
}

std::string Open(const std::string& file)
{
    const std::vector<uint8_t> content =
        lc::OpenSignedFile({reinterpret_cast<const uint8_t*>(file.data()), file.size()});
    return {content.begin(), content.end()};
}

bool IsSigned(const std::string& file)
{
    return lc::IsSignedFile({reinterpret_cast<const uint8_t*>(file.data()), std::min<size_t>(file.size(), 100)});
}

TEST(SignedFile, WhatWasSignedIsInside)
{
    const std::string content = "a contract" + std::string(70'000, '.');
    const std::string letters = MakeElement(kLetters, content);
    for (const Length length : {Length::Known, Length::Long, Length::Unknown})
    {
        EXPECT_TRUE(IsSigned(MakeEnvelope(letters, length)));
        EXPECT_EQ(Open(MakeEnvelope(letters, length)), content);
        // In many pieces, some of which have pieces again
        const std::string pieces =
            MakeElement(kPiecesOfLetters,
                        MakeElement(kLetters, content.substr(0, 5)) +
                            MakeElement(kPiecesOfLetters, MakeElement(kLetters, content.substr(5, 1000)), length) +
                            MakeElement(kLetters, content.substr(1005)),
                        length);
        EXPECT_EQ(Open(MakeEnvelope(pieces, length)), content);
    }
}

TEST(SignedFile, SomeAreWrittenWithLetters)
{
    const std::string envelope = MakeEnvelope(MakeElement(kLetters, "a contract"));
    std::string text = EncodeBase64(envelope);
    text.insert(40, "\r\n");
    for (const std::string& file : {text, "-----BEGIN PKCS7-----\n" + text + "\n-----END PKCS7-----\n",
                                    "-----BEGIN CMS-----\r\n" + text + "\r\n-----END CMS-----\r\n"})
    {
        EXPECT_TRUE(IsSigned(file));
        EXPECT_EQ(Open(file), "a contract");
    }
}

TEST(SignedFile, SeveralPeopleCanSign)
{
    const std::string once = MakeEnvelope(MakeElement(kLetters, "a contract"));
    const std::string twice = MakeEnvelope(MakeElement(kLetters, once), Length::Unknown);
    EXPECT_EQ(Open(MakeEnvelope(MakeElement(kLetters, twice))), "a contract");
    EXPECT_EQ(lc::NameWithoutSignature(L"contract.pdf.p7m"), L"contract.pdf");
    EXPECT_EQ(lc::NameWithoutSignature(L"contract.pdf.P7M.p7m"), L"contract.pdf");
    EXPECT_EQ(lc::NameWithoutSignature(L"contract.pdf"), L"contract.pdf");
}

TEST(SignedFile, WhatWasSignedHasAThumbnail)
{
    // A picture that Windows knows, and a file that nobody else knows
    for (const std::string& content : {MakePng(kRed), MakeArchive({{"preview.jpg", MakePng(kRed)}})})
    {
        const lc::Picture picture =
            lc::CreateThumbnail(ToStream(MakeEnvelope(MakeElement(kLetters, content))).get(), L"something.p7m", 256);
        EXPECT_EQ(picture.pixels, (std::vector<uint8_t>{0, 0, 255, 255}));
    }
}

TEST(SignedFile, SomeHaveNoSignature)
{
    const std::string envelope =
        MakeElement(kList, kDataKind + MakeElement(kFirst, MakeElement(kLetters, "a contract")));
    EXPECT_TRUE(IsSigned(envelope));
    EXPECT_EQ(Open(envelope), "a contract");
    // Letters without any format are written on paper.
    const lc::Picture page = lc::CreateThumbnail(ToStream(envelope).get(), L"contract.txt.p7m", 256);
    EXPECT_EQ(page.height, 256);
    EXPECT_NE(std::ranges::min(page.pixels), 255);
}

TEST(SignedFile, FilesMayBeDamaged)
{
    EXPECT_FALSE(IsSigned("0"));
    EXPECT_FALSE(IsSigned("a letter"));
    EXPECT_FALSE(IsSigned(MakePng(kRed)));
    EXPECT_THROW(Open(MakeEnvelope("")), wil::ResultException) << "There is only the signature.";
    const std::string file = MakeEnvelope(
        MakeElement(kPiecesOfLetters, MakeElement(kLetters, "a contract") + MakeElement(kLetters, "and more")),
        Length::Unknown);
    for (size_t i = 0; i < file.size(); ++i)
    {
        for (const int change : {0x01, 0x20, 0x80, 0xff})
        {
            std::string damaged = file;
            damaged[i] = static_cast<char>(damaged[i] ^ change);
            for (const std::string& each : {damaged, file.substr(0, i)})
            {
                try
                {
                    Open(each);
                }
                catch (const wil::ResultException&) // It only has to end.
                {
                }
            }
        }
    }
}

} // namespace
} // namespace lctest
