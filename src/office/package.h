#pragma once

// The documents of Word, Excel and PowerPoint are archives with many texts, each of which has a list of the others that
// it uses.

#include "common/xml.h"
#include "image/zip_file.h"

#include <map>

namespace lc
{

class Part
{
public:
    // It is empty if it is not there. After so many elements, all others are left out. Some are no texts (.bin), and
    // have no elements.
    Part(const ZipFile& archive, std::string name, size_t most = SIZE_MAX);
    Part(const Part&) = delete;
    Part(Part&&) = default;
    Part& operator=(const Part&) = delete;
    Part& operator=(Part&&) = default;

    // Of the whole document, such as "/officeDocument"
    static std::string FindMain(const ZipFile& archive);

    const Xml& Root() const noexcept { return m_root; }
    std::string_view Text() const noexcept;
    std::span<const uint8_t> Data() const noexcept { return m_data; }
    const std::string& Name() const noexcept { return m_name; }

    // The name of the file that an attribute of this element means. Empty if there is none.
    std::string FileOf(const Xml& element) const;
    std::string FileOfId(std::string_view id) const;
    // The first one of its kind, and all of them
    std::string FileOfType(std::string_view type) const;
    std::vector<std::string> FilesOfType(std::string_view type) const;

private:
    struct Relation
    {
        std::string type;
        std::string file;
    };

    void ReadRelations(const ZipFile& archive);

    std::string m_name;
    std::vector<uint8_t> m_data;
    Xml m_root;
    std::map<std::string, Relation, std::less<>> m_relations;
};

// Numbers in attributes, which may have a unit such as "12pt"
float ToNumber(std::string_view text, float usual = 0) noexcept;
// Written like RRGGBB. 0 if it is something else, and with full opacity otherwise.
uint32_t ToColor(std::string_view text) noexcept;

} // namespace lc
