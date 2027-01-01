#include "pch.h"

#include "common/tags.h"

namespace lc
{
namespace
{

constexpr std::string_view kSpace = " \t\r\n";

} // namespace

std::string_view NextTag(std::string_view& text) noexcept
{
    for (size_t begin = text.find('<'); begin != text.npos; begin = text.find('<'))
    {
        text.remove_prefix(begin + 1);
        const std::string_view tag = text.substr(0, text.find('>'));
        text.remove_prefix(tag.size());
        if (!tag.empty())
        {
            return tag;
        }
    }
    text = {};
    return {};
}

std::string_view NameOf(std::string_view tag) noexcept
{
    const std::string_view whole = tag.substr(0, tag.find_first_of(" \t\r\n/"));
    return whole.substr(whole.find(':') + 1);
}

std::string_view AttributeOf(std::string_view tag, std::string_view name) noexcept
{
    for (size_t place = tag.find(name); place != tag.npos; place = tag.find(name, place + 1))
    {
        const size_t sign = tag.find_first_not_of(kSpace, place + name.size());
        const size_t quote = tag.find_first_not_of(kSpace, sign + 1);
        const bool isWhole = place > 0 && kSpace.find(tag[place - 1]) != kSpace.npos;
        if (isWhole && quote != tag.npos && tag[sign] == '=' && (tag[quote] == '"' || tag[quote] == '\''))
        {
            const std::string_view value = tag.substr(quote + 1);
            return value.substr(0, value.find(tag[quote]));
        }
    }
    return {};
}

std::vector<std::string_view> TagsOf(std::string_view text, std::string_view name)
{
    std::vector<std::string_view> tags;
    for (std::string_view tag = NextTag(text); !tag.empty(); tag = NextTag(text))
    {
        if (NameOf(tag) == name)
        {
            tags.push_back(tag);
        }
    }
    return tags;
}

} // namespace lc
