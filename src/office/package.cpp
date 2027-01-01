#include "pch.h"

#include "office/package.h"

#include <charconv>
#include <cmath>

namespace lc
{

using namespace std::string_view_literals;

// A name that begins in the folder of another one, and may go up
static std::string Resolve(std::string_view folder, std::string_view name)
{
    std::string path(name.starts_with('/') ? ""sv : folder);
    name.remove_prefix(name.starts_with('/') ? 1 : 0);
    while (!name.empty())
    {
        const std::string_view step = name.substr(0, name.find('/'));
        name.remove_prefix(std::min(step.size() + 1, name.size()));
        if (step == ".."sv)
        {
            path.resize(path.empty() ? 0 : path.rfind('/', path.size() - 2) + 1); // 0 if it was the first one
        }
        else if (step != "."sv)
        {
            path += step;
            path += name.empty() ? "" : "/";
        }
    }
    return path;
}

Part::Part(const ZipFile& archive, std::string name, size_t most) : m_name(std::move(name))
{
    const ZipFile::Entry* const entry = m_name.empty() ? nullptr : archive.Find(m_name);
    if (!entry)
    {
        return;
    }
    m_data = archive.Extract(*entry);
    if (!m_name.ends_with(".bin"sv))
    {
        m_root = Xml::Parse(Text(), most);
    }
    ReadRelations(archive);
}

std::string_view Part::Text() const noexcept
{
    return {reinterpret_cast<const char*>(m_data.data()), m_data.size()};
}

void Part::ReadRelations(const ZipFile& archive)
{
    const size_t folder = m_name.rfind('/') + 1; // 0 if there is none
    const ZipFile::Entry* const list =
        archive.Find(m_name.substr(0, folder) + "_rels/" + m_name.substr(folder) + ".rels");
    if (!list)
    {
        return;
    }
    const std::vector<uint8_t> data = archive.Extract(*list);
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(data.data()), data.size()});
    for (const Xml& relation : root.Items())
    {
        const bool isOutside = relation["TargetMode"] == "External"sv;
        const std::string target = isOutside ? "" : Resolve(m_name.substr(0, folder), relation["Target"]);
        m_relations.try_emplace(std::string(relation["Id"]), std::string(relation["Type"]), target);
    }
}

std::string Part::FindMain(const ZipFile& archive)
{
    constexpr std::string_view kMain = "/officeDocument";
    const ZipFile::Entry* const list = archive.Find("_rels/.rels");
    if (!list)
    {
        return {};
    }
    const std::vector<uint8_t> data = archive.Extract(*list);
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(data.data()), data.size()});
    const auto found =
        std::ranges::find_if(root.Items(), [&](const Xml& relation) { return relation["Type"].ends_with(kMain); });
    return found != root.Items().end() ? Resolve("", (*found)["Target"]) : std::string();
}

std::string Part::FileOf(const Xml& element) const
{
    for (const Xml::Attribute& attribute : element.Attributes())
    {
        const auto found = m_relations.find(attribute.value);
        if (found != m_relations.end())
        {
            return found->second.file;
        }
    }
    return {};
}

std::string Part::FileOfId(std::string_view id) const
{
    const auto found = m_relations.find(id);
    return found != m_relations.end() ? found->second.file : std::string();
}

std::vector<std::string> Part::FilesOfType(std::string_view type) const
{
    std::vector<std::string> files;
    for (const auto& [id, relation] : m_relations)
    {
        if (relation.type.ends_with(type))
        {
            files.push_back(relation.file);
        }
    }
    return files;
}

std::string Part::FileOfType(std::string_view type) const
{
    const std::vector<std::string> files = FilesOfType(type);
    return files.empty() ? std::string() : files[0];
}

float ToNumber(std::string_view text, float usual) noexcept
{
    float number = 0;
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

uint32_t ToColor(std::string_view text) noexcept
{
    text.remove_prefix(text.starts_with('#') ? 1 : 0);
    uint32_t color = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), color, 16);
    const bool isColor = text.size() == 6 && error == std::errc() && end == text.data() + text.size();
    return isColor ? color | 0xff000000 : 0;
}

} // namespace lc
