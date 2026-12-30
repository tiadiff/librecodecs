#pragma once

// A file of a scene in the format USD, which iPhones use for things that somebody has scanned or wants to put into a
// room. The same can be written as a text, or in pieces with numbers. This makes one thing of both.

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lc
{

class UsdLayer
{
public:
    struct Property
    {
        std::string_view kind;           // of the values, as it is written
        std::string_view text;           // the values
        uint64_t value = 0;              // what they are and where, if there is no text
        std::string target;              // another thing or its property to which it leads
        std::vector<std::string> others; // more of them
        std::string_view order;          // to what every number belongs: a point, a corner, or a face
        bool hasValue = false;
        bool isFilm = false; // It changes with time, and this is the first value.
    };
    // What else belongs to a thing. Without a file, it is in this one, and without a path, it is all of the other one.
    struct Reference
    {
        std::string file;
        std::string path;
    };
    struct Thing
    {
        std::string path;
        std::string_view name;
        std::string_view kind; // Empty if it only is a place for others.
        bool isThere = true;   // It may only change something else, or be switched off.
        std::map<std::string_view, Property> properties;
        std::vector<Reference> references;
        std::vector<Thing> things;

        const Property* Find(std::string_view property) const;
    };

    virtual ~UsdLayer() = default;
    UsdLayer() = default;
    UsdLayer(const UsdLayer&) = delete;
    UsdLayer& operator=(const UsdLayer&) = delete;

    // The file has to stay as long as this is used. Null if it is something else. Throws when it is damaged.
    static std::unique_ptr<UsdLayer> Open(std::span<const uint8_t> file);

    // Everything in it, in a thing without a name
    const Thing& Root() const noexcept { return m_root; }
    const Thing* Find(std::string_view path) const;
    std::string_view Main() const noexcept { return m_main; } // the name of the thing that stands for all
    bool IsThirdUp() const noexcept { return m_isThirdUp; }
    // Files with things that also belong to this one
    const std::vector<std::string>& Others() const noexcept { return m_others; }

    // Empty if it is something else. What turns something has four numbers, and the last one is that for the angle.
    virtual std::vector<float> Numbers(const Property* property) const = 0;
    virtual std::vector<int32_t> Integers(const Property* property) const = 0;
    virtual std::vector<std::string> Words(const Property* property) const = 0;

protected:
    // Adds what else is known about a property. The first thing that somebody has said counts more.
    static void Add(Property& property, Property&& more);

    Thing m_root;
    std::string m_main;
    std::vector<std::string> m_others;
    bool m_isThirdUp = false;
};

} // namespace lc
