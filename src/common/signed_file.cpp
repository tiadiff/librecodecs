#include "pch.h"

#include "common/signed_file.h"
#include "common/unpack.h"

#include <shlwapi.h>

namespace lc
{
namespace
{

using Bytes = std::span<const uint8_t>;

// The kind of an envelope is a chain of numbers. 1.2.840.113549.1.7.2 has something signed in it, and .1 is the same
// without a signature.
constexpr uint8_t kEnvelope[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07};
constexpr uint8_t kPlain = 1;
constexpr uint8_t kSigned = 2;
constexpr uint8_t kIsList = 0x20; // of a kind: there are other things inside
constexpr uint8_t kLetters = 0x04;

void Require(bool isRight)
{
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), !isRight);
}

// Everything in an envelope has a kind and a length, and the rest is inside of it.
struct Head
{
    uint8_t kind = 0;
    size_t length = 0;
    bool isOpen = false; // Nobody knew the length before. Two zeros are at the end.
};

class EnvelopeReader
{
public:
    explicit EnvelopeReader(Bytes file) noexcept : m_rest(file) {}

    std::vector<uint8_t> Read()
    {
        constexpr uint8_t kList = 0x30;
        constexpr uint8_t kFirst = 0xa0;
        Enter(kList);
        Require(m_rest.size() > sizeof(kEnvelope));
        const bool isPlain = m_rest[sizeof(kEnvelope)] == kPlain;
        Skip(); // what it is
        Enter(kFirst);
        if (!isPlain)
        {
            Enter(kList);
            Skip(); // the version
            Skip(); // how it was made shorter
            Enter(kList);
            Skip(); // what is inside
            Enter(kFirst);
        }
        std::vector<uint8_t> content;
        AddLetters(content, 0);
        return content;
    }

private:
    uint8_t Next()
    {
        Require(!m_rest.empty());
        const uint8_t byte = m_rest.front();
        m_rest = m_rest.subspan(1);
        return byte;
    }

    Head ReadHead()
    {
        Head head;
        head.kind = Next();
        const uint8_t first = Next();
        constexpr uint8_t kLonger = 0x80; // The length is a longer number.
        const int count = first >= kLonger ? first - kLonger : 0;
        head.isOpen = first == kLonger;
        head.length = first < kLonger ? first : 0;
        for (int i = 0; i < count; ++i)
        {
            Require(head.length < SIZE_MAX >> 8);
            head.length = head.length * 256 + Next();
        }
        return head;
    }

    void Enter(uint8_t kind) { Require(ReadHead().kind == kind); }

    bool IsAtEnd() const noexcept { return m_rest.size() < 2 || (m_rest[0] == 0 && m_rest[1] == 0); }

    void Skip(int depth = 0)
    {
        constexpr int kDeepest = 20;
        const Head head = ReadHead();
        Require(depth < kDeepest && (head.isOpen || head.length <= m_rest.size()));
        while (head.isOpen && !IsAtEnd())
        {
            Skip(depth + 1);
        }
        m_rest = m_rest.subspan(std::min(head.isOpen ? size_t{2} : head.length, m_rest.size()));
    }

    // They can be in one piece, or in many.
    void AddLetters(std::vector<uint8_t>& content, int depth)
    {
        constexpr int kDeepest = 5;
        const Head head = ReadHead();
        Require((head.kind & ~kIsList) == kLetters && depth < kDeepest);
        const size_t here = std::min(head.length, m_rest.size()); // An interrupted file still has a beginning.
        if ((head.kind & kIsList) == 0)
        {
            content.insert(content.end(), m_rest.begin(), m_rest.begin() + static_cast<ptrdiff_t>(here));
            m_rest = m_rest.subspan(here);
            return;
        }
        const size_t behind = head.isOpen ? 0 : m_rest.size() - here;
        while (m_rest.size() > behind && !IsAtEnd())
        {
            AddLetters(content, depth + 1);
        }
        m_rest = m_rest.subspan(head.isOpen ? std::min<size_t>(m_rest.size(), 2) : 0);
    }

    Bytes m_rest;
};

bool IsEnvelope(Bytes beginning) noexcept
{
    constexpr size_t kFarthest = 8; // behind the longest length
    const Bytes first = beginning.first(std::min(beginning.size(), kFarthest + sizeof(kEnvelope) + 1));
    const auto found = std::ranges::search(first, kEnvelope);
    return !found.empty() && first[0] == 0x30 && found.end() != first.end() &&
           (*found.end() == kPlain || *found.end() == kSigned);
}

// Some programs write the envelope with letters, with a line before and behind them, or without.
std::vector<uint8_t> FromLetters(Bytes file)
{
    const std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    const size_t begin = text.starts_with("-----") ? std::min(text.find('\n'), text.size()) : 0;
    return FromBase64(text.substr(begin, text.find("-----", begin + 1) - begin));
}

} // namespace

bool IsSignedFile(std::span<const uint8_t> beginning) noexcept
try
{
    constexpr size_t kEnough = 120;
    return IsEnvelope(beginning) || IsEnvelope(FromLetters(beginning.first(std::min(beginning.size(), kEnough))));
}
catch (...)
{
    LOG_CAUGHT_EXCEPTION();
    return false;
}

std::vector<uint8_t> OpenSignedFile(std::span<const uint8_t> file)
{
    constexpr int kMostSignatures = 10;
    std::vector<uint8_t> content(file.begin(), file.end());
    for (int i = 0; i < kMostSignatures && IsSignedFile(content); ++i)
    {
        const std::vector<uint8_t> letters = IsEnvelope(content) ? std::vector<uint8_t>() : FromLetters(content);
        content = EnvelopeReader(letters.empty() ? Bytes(content) : Bytes(letters)).Read();
        Require(!content.empty());
    }
    Require(!IsSignedFile(content));
    return content;
}

std::wstring NameWithoutSignature(std::wstring name)
{
    constexpr std::wstring_view kSignature = L".p7m";
    while (name.size() > kSignature.size() &&
           StrCmpICW(name.c_str() + name.size() - kSignature.size(), kSignature.data()) == 0)
    {
        name.resize(name.size() - kSignature.size());
    }
    return name;
}

} // namespace lc
