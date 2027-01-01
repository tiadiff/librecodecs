#include "pch.h"

#include "chemistry/formula.h"
#include "chemistry/molecule.h"
#include "chemistry/molecule_file.h"
#include "image/model_reader.h"

#include <charconv>
#include <cmath>
#include <map>
#include <set>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using step::Vector;

constexpr std::string_view kSpaces = " \t\r";
constexpr size_t kMostAtoms = 2'000'000;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view Trim(std::string_view text) noexcept
{
    text.remove_prefix(std::min(text.find_first_not_of(kSpaces), text.size()));
    return text.substr(0, text.find_last_not_of(kSpaces) + 1);
}

double ToNumber(std::string_view text, double usual = 0) noexcept
{
    text = Trim(text);
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    double number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::abs(number) < 1e6 ? number : usual;
}

int ToInteger(std::string_view text) noexcept
{
    return static_cast<int>(ToNumber(text));
}

// What is in these columns, counted from 0
std::string_view Columns(std::string_view line, size_t begin, size_t count) noexcept
{
    return begin < line.size() ? line.substr(begin, count) : std::string_view();
}

std::string_view TakeLine(std::string_view& text) noexcept
{
    const std::string_view line = text.substr(0, text.find('\n'));
    text.remove_prefix(std::min(line.size() + 1, text.size()));
    return line.substr(0, line.find_last_not_of('\r') + 1);
}

std::vector<std::string_view> Words(std::string_view line)
{
    std::vector<std::string_view> words;
    while (!(line = Trim(line)).empty())
    {
        words.push_back(line.substr(0, line.find_first_of(kSpaces)));
        line.remove_prefix(words.back().size());
    }
    return words;
}

// "CL" and "Cl2+" are chlorine.
std::string ToSign(std::string_view text)
{
    std::string sign;
    for (const char letter : text)
    {
        if (!isalpha(static_cast<unsigned char>(letter)) || sign.size() == 2)
        {
            break;
        }
        sign += static_cast<char>(sign.empty() ? toupper(static_cast<unsigned char>(letter))
                                               : tolower(static_cast<unsigned char>(letter)));
    }
    return sign;
}

void AddAtom(Molecule& molecule, Atom atom)
{
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), molecule.atoms.size() >= kMostAtoms);
    molecule.atoms.push_back(std::move(atom));
}

void AddBond(Molecule& molecule, int first, int second, int order, int depth = 0)
{
    const auto count = static_cast<int>(molecule.atoms.size());
    if (first >= 1 && first <= count && second >= 1 && second <= count && first != second)
    {
        molecule.bonds.push_back({static_cast<size_t>(first) - 1, static_cast<size_t>(second) - 1, order, depth});
    }
}

// --- Drawings -------------------------------------------------------------------------------------------------------

// The format of MDL. The fourth line says how many atoms and bonds there are.
Molecule ReadMol(std::string_view text)
{
    Molecule molecule;
    for (int i = 0; i < 3; ++i)
    {
        TakeLine(text);
    }
    const std::string_view counts = TakeLine(text);
    if (counts.find("V3000"sv) == counts.npos)
    {
        const int atoms = ToInteger(counts.substr(0, 3));
        const int bonds = ToInteger(Columns(counts, 3, 3));
        for (int i = 0; i < atoms && !text.empty(); ++i)
        {
            const std::string_view line = TakeLine(text);
            constexpr std::array<int, 8> kCharges = {0, 3, 2, 1, 0, -1, -2, -3};
            const int charge = ToInteger(Columns(line, 36, 3));
            AddAtom(molecule,
                    {{ToNumber(Columns(line, 0, 10)), ToNumber(Columns(line, 10, 10)), ToNumber(Columns(line, 20, 10))},
                     ToSign(Trim(Columns(line, 31, 3))),
                     charge >= 0 && charge < 8 ? kCharges[static_cast<size_t>(charge)] : 0});
        }
        for (int i = 0; i < bonds && !text.empty(); ++i)
        {
            const std::string_view line = TakeLine(text);
            const int depth = ToInteger(Columns(line, 9, 3));
            AddBond(molecule, ToInteger(Columns(line, 0, 3)), ToInteger(Columns(line, 3, 3)),
                    ToInteger(Columns(line, 6, 3)),
                    depth == 1   ? 1
                    : depth == 6 ? -1
                                 : 0);
        }
        // Charges can also come at the end: how many, and then always the number of an atom and its charge.
        for (std::string_view line = TakeLine(text);
             !text.empty() && !line.starts_with("M  END"sv) && !line.starts_with("$$$$"sv); line = TakeLine(text))
        {
            const std::vector<std::string_view> words =
                line.starts_with("M  CHG"sv) ? Words(line.substr(6)) : std::vector<std::string_view>();
            for (size_t i = 1; i + 1 < words.size(); i += 2)
            {
                const auto index = static_cast<size_t>(std::max(ToInteger(words[i]), 0));
                if (index >= 1 && index <= molecule.atoms.size())
                {
                    molecule.atoms[index - 1].charge = std::clamp(ToInteger(words[i + 1]), -9, 9);
                }
            }
        }
        return molecule;
    }
    enum class Part : uint8_t
    {
        Other,
        Atoms,
        Bonds,
    };
    Part part = Part::Other;
    std::map<int, int> numbers; // Atoms can have any.
    while (!text.empty())
    {
        const std::string_view line = TakeLine(text);
        if (line.starts_with("M  END"sv) || line.starts_with("$$$$"sv))
        {
            break;
        }
        if (!line.starts_with("M  V30"sv))
        {
            continue;
        }
        const std::vector<std::string_view> words = Words(line.substr(6));
        if (words.size() > 1 && (words[0] == "BEGIN"sv || words[0] == "END"sv))
        {
            part = words[0] == "END"sv    ? Part::Other
                   : words[1] == "ATOM"sv ? Part::Atoms
                   : words[1] == "BOND"sv ? Part::Bonds
                                          : Part::Other;
            continue;
        }
        const auto detail = [&](std::string_view name) {
            const auto found =
                std::ranges::find_if(words, [&](std::string_view word) { return word.starts_with(name); });
            return found != words.end() ? ToInteger(found->substr(name.size())) : 0;
        };
        if (part == Part::Atoms && words.size() > 4)
        {
            AddAtom(molecule, {{ToNumber(words[2]), ToNumber(words[3]), ToNumber(words[4])},
                               ToSign(words[1]),
                               std::clamp(detail("CHG="), -9, 9)});
            numbers.insert_or_assign(ToInteger(words[0]), static_cast<int>(molecule.atoms.size()));
        }
        else if (part == Part::Bonds && words.size() > 3)
        {
            const int depth = detail("CFG=");
            AddBond(molecule, numbers[ToInteger(words[2])], numbers[ToInteger(words[3])], ToInteger(words[1]),
                    depth == 1   ? 1
                    : depth == 3 ? -1
                                 : 0);
        }
    }
    return molecule;
}

// The format of Tripos
Molecule ReadMol2(std::string_view text)
{
    Molecule molecule;
    std::string_view part;
    std::map<int, int> numbers;
    int count = 0;
    while (!text.empty())
    {
        const std::string_view line = TakeLine(text);
        if (line.starts_with("@<TRIPOS>"sv))
        {
            part = Trim(line.substr(9));
            if (part == "MOLECULE"sv && ++count > 1)
            {
                break;
            }
            continue;
        }
        const std::vector<std::string_view> words =
            part == "ATOM"sv || part == "BOND"sv ? Words(line) : std::vector<std::string_view>();
        if (part == "ATOM"sv && words.size() > 5)
        {
            // "C.ar" is carbon in a ring. In the names of other programs, only the first letter counts: "ca" is the
            // same.
            const std::string_view kind = words[5];
            const bool isShort =
                islower(static_cast<unsigned char>(kind[0])) && !kind.starts_with("cl"sv) && !kind.starts_with("br"sv);
            AddAtom(molecule, {{ToNumber(words[2]), ToNumber(words[3]), ToNumber(words[4])},
                               ToSign(kind.substr(0, isShort ? 1 : kind.find('.')))});
            numbers.insert_or_assign(ToInteger(words[0]), static_cast<int>(molecule.atoms.size()));
        }
        else if (part == "BOND"sv && words.size() > 3)
        {
            AddBond(molecule, numbers[ToInteger(words[1])], numbers[ToInteger(words[2])],
                    words[3] == "ar"sv ? 4 : std::max(ToInteger(words[3]), 1));
        }
    }
    return molecule;
}

// How many atoms there are, a remark, and then one in every line
Molecule ReadXyz(std::string_view text)
{
    Molecule molecule;
    const int count = ToInteger(TakeLine(text));
    TakeLine(text);
    for (int i = 0; i < count && !text.empty(); ++i)
    {
        const std::vector<std::string_view> words = Words(TakeLine(text));
        if (words.size() > 3)
        {
            AddAtom(molecule, {{ToNumber(words[1]), ToNumber(words[2]), ToNumber(words[3])}, ToSign(words[0])});
        }
    }
    FindBonds(molecule);
    return molecule;
}

// --- Life -----------------------------------------------------------------------------------------------------------

struct NamedAtom
{
    std::string name; // what it is called in its part, such as CA
    Atom atom;
};

// Puts the atoms of large molecules together: chains of many parts, and what is attached to them
class ChainBuilder
{
public:
    void Add(const std::string& chain, int number, std::string_view kind, NamedAtom atom)
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), ++m_count > kMostAtoms);
        if (m_parts.empty() || m_parts.back().chain != chain || m_parts.back().number != number ||
            m_parts.back().kind != kind)
        {
            m_parts.push_back({chain, number, std::string(kind), {}});
        }
        m_parts.back().atoms.push_back(std::move(atom));
    }
    void Fold(const std::string& chain, int first, int last, Link::Fold fold)
    {
        m_folds.push_back({chain, first, last, fold});
    }

    Molecule Finish()
    {
        Molecule molecule;
        std::vector<Atom> loose; // which could also be a small molecule for itself
        for (const Part& part : m_parts)
        {
            if (part.kind == "HOH"sv || part.kind == "WAT"sv || part.kind == "DOD"sv)
            {
                continue; // Water is everywhere.
            }
            std::optional<Link> link = MakeLink(part);
            const auto toAtom = [](const NamedAtom& each) { return each.atom; };
            std::ranges::transform(part.atoms, std::back_inserter(link ? loose : molecule.atoms), toAtom);
            if (link)
            {
                molecule.links.push_back(std::move(*link));
            }
        }
        constexpr size_t kFewest = 4;
        if (molecule.links.size() < kFewest)
        {
            molecule.links.clear();
            molecule.atoms.insert(molecule.atoms.end(), loose.begin(), loose.end());
        }
        // Next to thousands of them, small ones would only be dots.
        const bool isLarge = molecule.links.size() > 6000;
        if (isLarge)
        {
            molecule.atoms.clear();
        }
        FindBonds(molecule);
        FindFolds(molecule.links);
        return molecule;
    }

private:
    struct Part
    {
        std::string chain;
        int number = 0;
        std::string kind;
        std::vector<NamedAtom> atoms;
    };
    struct FoldOfPart
    {
        std::string chain;
        int first = 0;
        int last = 0;
        Link::Fold fold = Link::Fold::Loose;
    };

    static std::optional<Link> MakeLink(const Part& part)
    {
        const auto find = [&](std::string_view name) -> std::optional<Vector> {
            const auto found = std::ranges::find(part.atoms, name, &NamedAtom::name);
            return found != part.atoms.end() ? std::optional(found->atom.place) : std::nullopt;
        };
        Link link{.chain = part.chain, .number = part.number};
        const std::optional<Vector> alpha = find("CA");
        const std::optional<Vector> carbon = find("C");
        const std::optional<Vector> oxygen = find("O");
        const std::optional<Vector> sugar = find("C1'") ? find("C1'") : find("C1*");
        const bool isCalcium = part.atoms.size() == 1 && part.atoms[0].atom.element == "Ca";
        if (alpha && !isCalcium && (find("N") || part.atoms.size() == 1))
        {
            link.middle = *alpha;
            link.across = carbon && oxygen ? std::optional(*alpha + *oxygen - *carbon) : std::nullopt;
            return link;
        }
        const std::optional<Vector> phosphorus = find("P");
        const std::optional<Vector> end = find("C4'") ? find("C4'") : find("C4*");
        if (sugar && (phosphorus || end))
        {
            // Larger bases go on after the second ring.
            const std::optional<Vector> large = find("N9") ? find("N1") : find("N3");
            link.isNucleic = true;
            link.middle = phosphorus.value_or(*end);
            link.across = sugar;
            link.sugar = sugar;
            link.base = large;
            const size_t letter = part.kind.find_last_of("ACGTU");
            link.letter = letter != part.kind.npos ? part.kind[letter] : 0;
            return link;
        }
        return std::nullopt;
    }

    void FindFolds(std::vector<Link>& links) const
    {
        if (!m_folds.empty())
        {
            std::map<std::pair<std::string_view, int>, Link::Fold> folds;
            for (const FoldOfPart& fold : m_folds)
            {
                constexpr int kLongest = 5000;
                for (int number = fold.first; number <= std::min(fold.last, fold.first + kLongest); ++number)
                {
                    folds.insert_or_assign(std::pair<std::string_view, int>(fold.chain, number), fold.fold);
                }
            }
            for (Link& link : links)
            {
                const auto found = folds.find({link.chain, link.number});
                link.fold = found != folds.end() && !link.isNucleic ? found->second : Link::Fold::Loose;
            }
            return;
        }
        // Nobody has said so, but the distances do.
        for (size_t i = 0; i + 3 < links.size(); ++i)
        {
            const bool isTogether = links[i].chain == links[i + 3].chain && !links[i].isNucleic &&
                                    links[i + 3].number - links[i].number == 3;
            const double distance = Length(links[i + 3].middle - links[i].middle);
            const Link::Fold fold = !isTogether                        ? Link::Fold::Loose
                                    : distance > 4.4 && distance < 6.2 ? Link::Fold::Helix
                                    : distance > 9.2 && distance < 11  ? Link::Fold::Strand
                                                                       : Link::Fold::Loose;
            for (size_t j = i; j < i + 4 && fold != Link::Fold::Loose; ++j)
            {
                links[j].fold = links[j].fold == Link::Fold::Helix ? Link::Fold::Helix : fold;
            }
        }
        // A single turn is none.
        for (size_t begin = 0; begin < links.size();)
        {
            size_t end = begin + 1;
            while (end < links.size() && links[end].fold == links[begin].fold && links[end].chain == links[begin].chain)
            {
                ++end;
            }
            constexpr size_t kShortest = 5;
            if (end - begin < kShortest)
            {
                std::for_each(links.begin() + static_cast<ptrdiff_t>(begin),
                              links.begin() + static_cast<ptrdiff_t>(end),
                              [](Link& link) { link.fold = Link::Fold::Loose; });
            }
            begin = end;
        }
    }

    std::vector<Part> m_parts;
    std::vector<FoldOfPart> m_folds;
    size_t m_count = 0;
};

// The old format of the Protein Data Bank, where every value has its columns
Molecule ReadPdb(std::string_view text)
{
    ChainBuilder builder;
    while (!text.empty())
    {
        const std::string_view line = TakeLine(text);
        const auto chainAt = [&](size_t column) { return std::string(Columns(line, column, 1)); };
        if (line.starts_with("ATOM  "sv) || line.starts_with("HETATM"sv))
        {
            const std::string_view name = Columns(line, 12, 4);
            const std::string_view other = Columns(line, 16, 1);
            if (other != " "sv && other != "A"sv && other != "1"sv && !other.empty())
            {
                continue; // The same atom at another place
            }
            // If its sign is not there, it is in the first two columns of the name.
            std::string sign = ToSign(Trim(Columns(line, 76, 2)));
            if (sign.empty())
            {
                const bool isLong =
                    !name.empty() && isalpha(static_cast<unsigned char>(name[0])) && Trim(name).size() < 4;
                sign = ToSign(isLong ? name.substr(0, 2) : name.substr(std::min<size_t>(name.size(), 1), 1));
            }
            builder.Add(
                chainAt(21), ToInteger(Columns(line, 22, 4)), Trim(Columns(line, 17, 3)),
                {std::string(Trim(name)),
                 {{ToNumber(Columns(line, 30, 8)), ToNumber(Columns(line, 38, 8)), ToNumber(Columns(line, 46, 8))},
                  std::move(sign)}});
        }
        else if (line.starts_with("HELIX "sv))
        {
            builder.Fold(chainAt(19), ToInteger(Columns(line, 21, 4)), ToInteger(Columns(line, 33, 4)),
                         Link::Fold::Helix);
        }
        else if (line.starts_with("SHEET "sv))
        {
            builder.Fold(chainAt(21), ToInteger(Columns(line, 22, 4)), ToInteger(Columns(line, 33, 4)),
                         Link::Fold::Strand);
        }
        else if (line.starts_with("ENDMDL"sv))
        {
            break; // The others are the same in motion.
        }
    }
    return builder.Finish();
}

// --- Crystals -------------------------------------------------------------------------------------------------------

// Texts with names and values, such as "_cell_length_a 5.64", and tables of them
class CifFile
{
public:
    struct Table
    {
        std::vector<std::string_view> names;
        std::vector<std::string_view> values;

        size_t Rows() const noexcept { return names.empty() ? 0 : values.size() / names.size(); }
        // Which column has this name. Some have a point after the first part, and others do not.
        std::optional<size_t> Find(std::string_view name) const
        {
            const auto isSame = [&](std::string_view other) {
                return std::ranges::equal(other, name, [](char a, char b) { return a == b || (a == '.' && b == '_'); });
            };
            const auto found = std::ranges::find_if(names, isSame);
            return found != names.end() ? std::optional(static_cast<size_t>(found - names.begin())) : std::nullopt;
        }
        std::string_view At(size_t row, std::optional<size_t> column) const noexcept
        {
            return column ? values[row * names.size() + *column] : std::string_view();
        }
    };

    explicit CifFile(std::string_view text) : m_rest(text)
    {
        int blocks = 0;
        for (std::string_view word = Next(); !m_isAtEnd;)
        {
            if (!m_isQuoted && word.starts_with("data_"sv) && ++blocks > 1 && HasAtoms())
            {
                break;
            }
            if (!m_isQuoted && word == "loop_"sv)
            {
                Table table;
                word = Next();
                while (!m_isAtEnd && !m_isQuoted && word.starts_with('_'))
                {
                    table.names.push_back(word);
                    word = Next();
                }
                while (!m_isAtEnd &&
                       (m_isQuoted || !(word.starts_with('_') || word == "loop_"sv || word.starts_with("data_"sv))))
                {
                    table.values.push_back(word);
                    word = Next();
                }
                m_tables.push_back(std::move(table));
                continue;
            }
            if (!m_isQuoted && word.starts_with('_'))
            {
                const std::string_view name = word;
                word = Next();
                if (!m_isAtEnd)
                {
                    // It is a table with one row, together with others of the same kind.
                    m_single.names.push_back(name);
                    m_single.values.push_back(word);
                    word = Next();
                }
                continue;
            }
            word = Next();
        }
    }

    // The one with this column, or nothing
    const Table* Find(std::string_view name) const
    {
        for (const Table& table : m_tables)
        {
            if (table.Find(name))
            {
                return &table;
            }
        }
        return m_single.Find(name) ? &m_single : nullptr;
    }
    std::string_view Value(std::string_view name) const { return m_single.At(0, m_single.Find(name)); }

private:
    bool HasAtoms() const
    {
        return Find("_atom_site_fract_x") || Find("_atom_site_Cartn_x") || Find("_chem_comp_atom_atom_id");
    }

    std::string_view Next() noexcept
    {
        m_isQuoted = false;
        for (;;)
        {
            const size_t begin = m_rest.find_first_not_of(" \t\r\n");
            if (begin == m_rest.npos)
            {
                m_isAtEnd = true;
                return {};
            }
            const bool isNewLine =
                m_isAtBeginning || m_rest.substr(0, begin).find('\n') != m_rest.npos || (begin == 0 && m_wasLineEnd);
            m_isAtBeginning = false;
            m_rest.remove_prefix(begin);
            if (m_rest[0] == '#')
            {
                m_rest.remove_prefix(std::min(m_rest.find('\n'), m_rest.size()));
                continue;
            }
            m_wasLineEnd = false;
            if (m_rest[0] == ';' && isNewLine)
            {
                // Several lines, until one that begins in the same way
                m_isQuoted = true;
                const size_t end = std::min(m_rest.find("\n;"sv, 1), m_rest.size());
                const std::string_view text = m_rest.substr(1, end - 1);
                m_rest.remove_prefix(std::min(end + 2, m_rest.size()));
                return text;
            }
            if (m_rest[0] == '\'' || m_rest[0] == '"')
            {
                // The same sign can be in it, if no space comes after it.
                m_isQuoted = true;
                const char quote = m_rest[0];
                size_t end = m_rest.find(quote, 1);
                while (end != m_rest.npos && end + 1 < m_rest.size() &&
                       !isspace(static_cast<unsigned char>(m_rest[end + 1])))
                {
                    end = m_rest.find(quote, end + 1);
                }
                end = std::min(end, m_rest.size());
                const std::string_view text = m_rest.substr(1, end - 1);
                m_rest.remove_prefix(std::min(end + 1, m_rest.size()));
                return text;
            }
            const std::string_view word = m_rest.substr(0, m_rest.find_first_of(" \t\r\n"));
            m_rest.remove_prefix(word.size());
            return word;
        }
    }

    std::string_view m_rest;
    bool m_isAtEnd = false;
    bool m_isAtBeginning = true;
    bool m_wasLineEnd = false;
    bool m_isQuoted = false;
    std::vector<Table> m_tables;
    Table m_single;
};

// The new format of the Protein Data Bank
Molecule ReadChains(const CifFile& file, const CifFile::Table& atoms)
{
    ChainBuilder builder;
    const auto x = atoms.Find("_atom_site_Cartn_x");
    const auto y = atoms.Find("_atom_site_Cartn_y");
    const auto z = atoms.Find("_atom_site_Cartn_z");
    const auto sign = atoms.Find("_atom_site_type_symbol");
    const auto name = atoms.Find("_atom_site_label_atom_id");
    const auto kind = atoms.Find("_atom_site_label_comp_id");
    const auto chain = atoms.Find("_atom_site_auth_asym_id") ? atoms.Find("_atom_site_auth_asym_id")
                                                             : atoms.Find("_atom_site_label_asym_id");
    const auto number = atoms.Find("_atom_site_auth_seq_id") ? atoms.Find("_atom_site_auth_seq_id")
                                                             : atoms.Find("_atom_site_label_seq_id");
    const auto other = atoms.Find("_atom_site_label_alt_id");
    const auto model = atoms.Find("_atom_site_pdbx_PDB_model_num");
    for (size_t row = 0; row < atoms.Rows(); ++row)
    {
        const std::string_view place = atoms.At(row, other);
        const bool isAtOtherPlace =
            !(place.empty() || place == "."sv || place == "?"sv || place == "A"sv || place == "1"sv);
        if (isAtOtherPlace || atoms.At(row, model) != atoms.At(0, model))
        {
            continue;
        }
        builder.Add(std::string(atoms.At(row, chain)), ToInteger(atoms.At(row, number)), atoms.At(row, kind),
                    {std::string(atoms.At(row, name)),
                     {{ToNumber(atoms.At(row, x)), ToNumber(atoms.At(row, y)), ToNumber(atoms.At(row, z))},
                      ToSign(atoms.At(row, sign))}});
    }
    const auto addFolds = [&](const std::string& table, Link::Fold fold) {
        const CifFile::Table* const folds = file.Find(table + "_beg_auth_seq_id");
        for (size_t row = 0; folds && row < folds->Rows(); ++row)
        {
            const std::string_view type = folds->At(row, folds->Find(table + "_conf_type_id"));
            if (fold == Link::Fold::Strand || type.starts_with("HELX"sv))
            {
                builder.Fold(std::string(folds->At(row, folds->Find(table + "_beg_auth_asym_id"))),
                             ToInteger(folds->At(row, folds->Find(table + "_beg_auth_seq_id"))),
                             ToInteger(folds->At(row, folds->Find(table + "_end_auth_seq_id"))), fold);
            }
        }
    };
    addFolds("_struct_conf", Link::Fold::Helix);
    addFolds("_struct_sheet_range", Link::Fold::Strand);
    return builder.Finish();
}

// Where an atom is again: "-x, y+1/2, z", for example. The places are shares of the edges.
Vector Repeat(std::string_view rule, const Vector& place) noexcept
{
    std::array<double, 3> result{};
    for (size_t axis = 0; axis < result.size(); ++axis)
    {
        const std::string_view part = rule.substr(0, rule.find(','));
        rule.remove_prefix(std::min(part.size() + 1, rule.size()));
        double sign = 1;
        for (size_t i = 0; i < part.size(); ++i)
        {
            const char letter = static_cast<char>(tolower(static_cast<unsigned char>(part[i])));
            if (letter == '-' || letter == '+')
            {
                sign = letter == '-' ? -1 : 1;
            }
            else if (letter >= 'x' && letter <= 'z')
            {
                result[axis] += sign * (letter == 'x' ? place.x : letter == 'y' ? place.y : place.z);
            }
            else if (isdigit(static_cast<unsigned char>(letter)) || letter == '.')
            {
                const std::string_view number = part.substr(i, part.find_first_not_of("0123456789./", i) - i);
                const size_t line = number.find('/');
                const double below = line == number.npos ? 1 : ToNumber(number.substr(line + 1), 1);
                result[axis] += sign * ToNumber(number.substr(0, line)) / (below != 0 ? below : 1);
                i += number.size() - 1;
            }
        }
    }
    return {result[0], result[1], result[2]};
}

Molecule ReadCrystal(const CifFile& file, const CifFile::Table& atoms)
{
    // Behind a number, there can be how exact it is: 5.64(2)
    const auto numberOf = [](std::string_view text, double usual) {
        return ToNumber(text.substr(0, text.find('(')), usual);
    };
    const auto cell = [&](std::string_view name, double usual) { return numberOf(file.Value(name), usual); };
    constexpr double kDegree = 3.14159265358979 / 180;
    const double a = cell("_cell_length_a", 1);
    const double b = cell("_cell_length_b", 1);
    const double c = cell("_cell_length_c", 1);
    const double alpha = std::cos(cell("_cell_angle_alpha", 90) * kDegree);
    const double beta = std::cos(cell("_cell_angle_beta", 90) * kDegree);
    const double gamma = cell("_cell_angle_gamma", 90) * kDegree;
    const double sine = std::max(std::sin(gamma), 0.01);
    const double across = (alpha - beta * std::cos(gamma)) / sine;
    const Vector first = {a, 0, 0};
    const Vector second = {b * std::cos(gamma), b * sine, 0};
    const Vector third = {c * beta, c * across, c * std::sqrt(std::max(1 - beta * beta - across * across, 0.0001))};
    const auto toRoom = [&](const Vector& place) { return first * place.x + second * place.y + third * place.z; };

    const auto x = atoms.Find("_atom_site_fract_x");
    const auto y = atoms.Find("_atom_site_fract_y");
    const auto z = atoms.Find("_atom_site_fract_z");
    const auto label = atoms.Find("_atom_site_label");
    const auto sign = atoms.Find("_atom_site_type_symbol") ? atoms.Find("_atom_site_type_symbol") : label;
    const auto group = atoms.Find("_atom_site_disorder_group");
    std::vector<Atom> own; // in shares of the edges
    for (size_t row = 0; row < atoms.Rows(); ++row)
    {
        const std::string_view disorder = atoms.At(row, group);
        if (atoms.At(row, x) == "?"sv ||
            (!disorder.empty() && disorder != "."sv && disorder != "?"sv && ToInteger(disorder) > 1))
        {
            continue;
        }
        const Vector place = {numberOf(atoms.At(row, x), 0), numberOf(atoms.At(row, y), 0),
                              numberOf(atoms.At(row, z), 0)};
        own.push_back({place, ToSign(atoms.At(row, sign))});
    }
    Molecule molecule;
    constexpr size_t kFew = 12;
    if (own.size() > kFew)
    {
        // A whole molecule, which is more interesting than how it is repeated
        for (Atom& atom : own)
        {
            atom.place = toRoom(atom.place);
            AddAtom(molecule, std::move(atom));
        }
        FindBonds(molecule);
        return molecule;
    }
    // Metals, salts and stones only have a few atoms, but these are in many places.
    std::vector<std::string> rules;
    for (const std::string_view name :
         {"_space_group_symop_operation_xyz"sv, "_symmetry_equiv_pos_as_xyz"sv, "_space_group_symop.operation_xyz"sv})
    {
        const CifFile::Table* const table = rules.empty() ? file.Find(name) : nullptr;
        for (size_t row = 0; table && row < std::min<size_t>(table->Rows(), 200); ++row)
        {
            rules.emplace_back(table->At(row, table->Find(name)));
        }
    }
    if (rules.empty())
    {
        rules.emplace_back("x,y,z");
    }
    std::set<std::array<int, 3>> known;
    const auto add = [&](const Atom& atom, const Vector& place) {
        const auto round = [](double each) { return static_cast<int>(std::lround(each * 200)); };
        if (known.insert({round(place.x), round(place.y), round(place.z)}).second)
        {
            AddAtom(molecule, {toRoom(place), atom.element});
        }
    };
    for (const Atom& atom : own)
    {
        for (const std::string& rule : rules)
        {
            const Vector moved = Repeat(rule, atom.place);
            const auto inside = [](double each) {
                each -= std::floor(each);
                return each > 0.995 ? 0 : each;
            };
            const Vector place = {inside(moved.x), inside(moved.y), inside(moved.z)};
            // What is on an edge is also on the one opposite of it.
            for (int copy = 0; copy < 8; ++copy)
            {
                const auto isPossible = [&](int bit, double each) { return (copy & bit) == 0 || each < 0.005; };
                if (isPossible(1, place.x) && isPossible(2, place.y) && isPossible(4, place.z))
                {
                    add(atom, {place.x + (copy & 1), place.y + (copy >> 1 & 1), place.z + (copy >> 2)});
                }
            }
        }
    }
    for (int corner = 0; corner < 8; ++corner)
    {
        for (const int bit : {1, 2, 4})
        {
            if ((corner & bit) == 0)
            {
                const auto at = [&](int number) {
                    return toRoom({static_cast<double>(number & 1), static_cast<double>(number >> 1 & 1),
                                   static_cast<double>(number >> 2)});
                };
                molecule.edges.push_back({at(corner), at(corner | bit)});
            }
        }
    }
    FindBonds(molecule);
    // Between metals, everything would be connected with everything.
    constexpr size_t kMostBonds = 4;
    if (molecule.bonds.size() > kMostBonds * molecule.atoms.size())
    {
        molecule.bonds.clear();
    }
    return molecule;
}

// The description of a small part, such as a drug in a protein
Molecule ReadComponent(const CifFile& file, const CifFile::Table& atoms)
{
    Molecule molecule;
    const std::string beginning = "_chem_comp_atom_";
    const auto pick = [&](const std::string& axis) {
        const auto ideal = atoms.Find(beginning + "pdbx_model_Cartn_" + axis + "_ideal");
        const auto usual = atoms.Find(beginning + "model_Cartn_" + axis);
        return ideal && atoms.Rows() > 0 && atoms.At(0, ideal) != "?"sv ? ideal
               : usual                                                  ? usual
                                                                        : atoms.Find(beginning + axis);
    };
    const auto x = pick("x");
    const auto y = pick("y");
    const auto z = pick("z");
    const auto name = atoms.Find(beginning + "atom_id");
    const auto sign = atoms.Find(beginning + "type_symbol");
    std::map<std::string_view, int> numbers;
    for (size_t row = 0; row < atoms.Rows(); ++row)
    {
        AddAtom(molecule, {{ToNumber(atoms.At(row, x)), ToNumber(atoms.At(row, y)), ToNumber(atoms.At(row, z))},
                           ToSign(atoms.At(row, sign))});
        numbers.insert_or_assign(atoms.At(row, name), static_cast<int>(molecule.atoms.size()));
    }
    const CifFile::Table* const bonds = file.Find("_chem_comp_bond_atom_id_1");
    for (size_t row = 0; bonds && row < bonds->Rows(); ++row)
    {
        std::string order(bonds->At(row, bonds->Find("_chem_comp_bond_value_order")));
        std::ranges::transform(order, order.begin(),
                               [](unsigned char letter) { return static_cast<char>(toupper(letter)); });
        AddBond(molecule, numbers[bonds->At(row, bonds->Find("_chem_comp_bond_atom_id_1"))],
                numbers[bonds->At(row, bonds->Find("_chem_comp_bond_atom_id_2"))],
                order.starts_with("DOUB")   ? 2
                : order.starts_with("TRIP") ? 3
                : order.starts_with("AROM") ? 4
                                            : 1);
    }
    return molecule;
}

Molecule ReadCif(std::string_view text)
{
    const CifFile file(text);
    if (const CifFile::Table* const atoms = file.Find("_atom_site_Cartn_x"))
    {
        return ReadChains(file, *atoms);
    }
    if (const CifFile::Table* const atoms = file.Find("_atom_site_fract_x"))
    {
        return ReadCrystal(file, *atoms);
    }
    const CifFile::Table* const atoms = file.Find("_chem_comp_atom_atom_id");
    Require(atoms != nullptr);
    return ReadComponent(file, *atoms);
}

// --- All of them ----------------------------------------------------------------------------------------------------

enum class Format : uint8_t
{
    None,
    Mol,
    Mol2,
    Xyz,
    Pdb,
    Cif,
};

Format FindFormat(std::string_view text)
{
    std::string_view rest = text;
    std::array<std::string_view, 4> lines;
    std::ranges::generate(lines, [&] { return TakeLine(rest); });
    if (lines[3].size() >= 39 && (Columns(lines[3], 34, 5) == "V2000"sv || Columns(lines[3], 34, 5) == "V3000"sv))
    {
        return Format::Mol;
    }
    if (text.find("@<TRIPOS>MOLECULE"sv) != text.npos)
    {
        return Format::Mol2;
    }
    constexpr std::string_view kRecords[] = {"HEADER    ", "ATOM  ", "HETATM", "REMARK", "CRYST1", "TITLE     ",
                                             "COMPND",     "MODEL ", "EXPDTA", "AUTHOR", "SEQRES"};
    // Some programs leave out what would follow the first word.
    const bool isRecord = Trim(lines[0]) == "HEADER"sv || std::ranges::any_of(kRecords, [&](std::string_view record) {
                              return text.starts_with(record);
                          });
    if (isRecord && (text.starts_with("HEADER    "sv) || text.starts_with("ATOM  "sv) || text.starts_with("HETATM"sv) ||
                     text.find("\nATOM  "sv) != text.npos || text.find("\nHETATM"sv) != text.npos ||
                     text.find("\nREMARK "sv) != text.npos))
    {
        return Format::Pdb;
    }
    // Only remarks can come before the first name.
    for (rest = text; !rest.empty();)
    {
        const std::string_view line = Trim(TakeLine(rest));
        if (!line.empty() && line[0] != '#')
        {
            const bool isCif = line.starts_with("data_"sv) && text.find("\n_"sv) != text.npos;
            if (isCif)
            {
                return Format::Cif;
            }
            break;
        }
    }
    const std::vector<std::string_view> count = Words(lines[0]);
    const std::vector<std::string_view> atom = Words(lines[2]);
    const auto isNumber = [](std::string_view word) { return !std::isnan(ToNumber(word, NAN)); };
    const bool isXyz = count.size() == 1 && ToInteger(count[0]) > 0 && atom.size() > 3 &&
                       isalpha(static_cast<unsigned char>(atom[0][0])) && atom[0].size() < 5 && isNumber(atom[1]) &&
                       isNumber(atom[2]) && isNumber(atom[3]);
    return isXyz ? Format::Xyz : Format::None;
}

} // namespace

bool IsMolecule(std::span<const uint8_t> beginning) noexcept
try
{
    return FindFormat({reinterpret_cast<const char*>(beginning.data()), beginning.size()}) != Format::None;
}
catch (...)
{
    LOG_CAUGHT_EXCEPTION();
    return false;
}

std::unique_ptr<PictureReader> OpenMolecule(const std::vector<uint8_t>& file)
{
    const std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    const Format format = FindFormat(text.substr(0, 64 * 1024));
    const Molecule molecule = format == Format::Mol    ? ReadMol(text)
                              : format == Format::Mol2 ? ReadMol2(text)
                              : format == Format::Xyz  ? ReadXyz(text)
                              : format == Format::Pdb  ? ReadPdb(text)
                                                       : ReadCif(text);
    Require(!molecule.atoms.empty() || !molecule.links.empty());
    const bool isDrawing = (format == Format::Mol || format == Format::Mol2) && !molecule.bonds.empty() &&
                           std::ranges::all_of(molecule.atoms, [&](const Atom& atom) {
                               return std::abs(atom.place.z - molecule.atoms[0].place.z) < 1e-4;
                           });
    if (isDrawing)
    {
        return DrawFormula(molecule);
    }
    return std::make_unique<ModelReader>(MakeModel(molecule));
}

} // namespace lc
