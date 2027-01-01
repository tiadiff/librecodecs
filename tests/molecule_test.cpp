// Molecules, from drawings to the chains of life. The tests look at the colours, because every element has its own, and
// at how large everything is.

#include "pch.h"

#include "chemistry/molecule.h"
#include "chemistry/molecule_file.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

#include <format>

namespace lctest
{
namespace
{

using namespace std::string_literals;
using lc::step::Vector;

lc::Picture Draw(const std::string& text, int size = 300)
{
    const std::vector<uint8_t> file(text.begin(), text.end());
    EXPECT_TRUE(lc::IsMolecule(file));
    return lc::OpenMolecule(file)->Decode(size);
}

// Which share of the picture has about the hue of this element
double ShareOf(const lc::Picture& picture, std::string_view element)
{
    const lc::Model::Color color = lc::FindElement(element).color;
    size_t count = 0;
    for (size_t i = 0; i < picture.pixels.size(); i += 4)
    {
        const std::array<int, 3> pixel = {picture.pixels[i + 2], picture.pixels[i + 1], picture.pixels[i]};
        const double light = static_cast<double>(pixel[0] + pixel[1] + pixel[2]) / (color[0] + color[1] + color[2]);
        bool isLike = light > 0.3;
        for (size_t channel = 0; channel < 3; ++channel)
        {
            isLike = isLike && std::abs(pixel[channel] - color[channel] * light) < 30;
        }
        count += isLike ? 1 : 0;
    }
    return static_cast<double>(count) / (picture.pixels.size() / 4);
}

struct MolAtom
{
    double x;
    double y;
    double z;
    std::string element;
};

// The format of MDL, where every number has its columns
std::string MakeMol(const std::vector<MolAtom>& atoms, const std::vector<std::array<int, 4>>& bonds,
                    const std::string& end = "")
{
    std::string text =
        std::format("name\n  test\n\n{:3}{:3}  0  0  0  0  0  0  0  0999 V2000\n", atoms.size(), bonds.size());
    for (const MolAtom& atom : atoms)
    {
        text += std::format("{:10.4f}{:10.4f}{:10.4f} {:<3} 0  0  0  0  0  0\n", atom.x, atom.y, atom.z, atom.element);
    }
    for (const auto& [first, second, order, depth] : bonds)
    {
        text += std::format("{:3}{:3}{:3}{:3}\n", first, second, order, depth);
    }
    return text + end + "M  END\n$$$$\n";
}

const std::vector<MolAtom> kWater = {{0, 0, 0, "O"}, {0.76, 0.59, 0.3, "H"}, {-0.76, 0.59, 0, "H"}};

std::string MakePdbLine(const std::string& kind, int number, const std::string& name, const std::string& part,
                        char chain, int place, const Vector& at, const std::string& element)
{
    return std::format("{:<6}{:5} {:<4} {:>3} {}{:4}    {:8.3f}{:8.3f}{:8.3f}  1.00  0.00          {:>2}\n", kind,
                       number, name, part, chain, place, at.x, at.y, at.z, element);
}

// A chain that goes straight on
std::string MakeChain(char chain, int count, double y, const std::string& kind = "ATOM")
{
    std::string text;
    for (int i = 0; i < count; ++i)
    {
        const double x = 3.6 * i;
        text += MakePdbLine(kind, 1, " N", "ALA", chain, i + 1, {x - 1.2, y, 0}, "N");
        text += MakePdbLine(kind, 2, " CA", "ALA", chain, i + 1, {x, y, 0}, "C");
        text += MakePdbLine(kind, 3, " C", "ALA", chain, i + 1, {x + 1.2, y, 0}, "C");
        text += MakePdbLine(kind, 4, " O", "ALA", chain, i + 1, {x + 1.2, y + 1.2, 0}, "O");
    }
    return text;
}

} // namespace

// For millions of triangles even the unused end of a vector can cost a 32-bit thumbnail server its address space.
TEST(Molecule, LeavesLittleUnusedSpaceForLargeModels)
{
    lc::Molecule molecule;
    constexpr size_t kAtoms = 5500;
    for (size_t i = 0; i < kAtoms; ++i)
    {
        molecule.atoms.push_back({{static_cast<double>(i % 100), static_cast<double>(i / 100), 0}, "C"});
    }
    molecule.bonds = {{0, 1, 1}, {1, 2, 2}, {2, 3, 3}, {3, 4, 4}};
    molecule.edges.push_back({Vector{0, 0, 0}, Vector{0, 0, 1}});
    const lc::Model model = lc::MakeModel(molecule);
    // 48 faces per ball at this detail, 24 per bond strand and 12 for a single edge.
    constexpr size_t kFaces = 48 * kAtoms + 24 * (1 + 2 + 3 + 1) + 12;
    ASSERT_EQ(model.triangles.size(), kFaces);
    ASSERT_EQ(model.covers.size(), kFaces);
    EXPECT_LE(model.triangles.capacity(), kFaces + kFaces / 10);
    EXPECT_LE(model.covers.capacity(), kFaces + kFaces / 10);
}

TEST(Molecule, AtomsAreBalls)
{
    const lc::Picture water = Draw(MakeMol(kWater, {{1, 2, 1, 0}, {1, 3, 1, 0}}));
    EXPECT_GT(ShareOf(water, "O"), 0.08);
    EXPECT_LT(ShareOf(water, "N"), 0.001);
    // Without bonds, those that are close enough have one: the format only says where the atoms are.
    const std::string places = "3\nwater\nO 0 0 0\nH 0.76 0.59 0.3\nH -0.76 0.59 0\n";
    EXPECT_EQ(Draw(places).pixels, water.pixels);
    lc::Molecule molecule{
        .atoms = {{{0, 0, 0}, "C"}, {{1.5, 0, 0}, "C"}, {{3.6, 0, 0}, "C"}, {{0, 1, 0}, "H"}, {{0.3, 1.2, 0}, "H"}}};
    lc::FindBonds(molecule);
    EXPECT_EQ(molecule.bonds.size(), 3u); // Two atoms of hydrogen are never connected here.
}

TEST(Molecule, FormatsSayTheSame)
{
    const std::string usual =
        MakeMol({{0, 0, 0, "N"}, {1.4, 0, 0.1, "C"}, {2.1, 1.2, 0, "O"}}, {{1, 2, 1, 0}, {2, 3, 2, 0}});
    const std::string newer =
        "name\n  test\n\n  0  0  0     0  0            999 V3000\nM  V30 BEGIN CTAB\nM  V30 COUNTS 3 2 0 0 0\n"
        "M  V30 BEGIN ATOM\nM  V30 7 N 0 0 0 0\nM  V30 8 C 1.4 0 0.1 0\nM  V30 9 O 2.1 1.2 0 0\nM  V30 END ATOM\n"
        "M  V30 BEGIN BOND\nM  V30 1 1 7 8\nM  V30 2 2 8 9\nM  V30 END BOND\nM  V30 END CTAB\nM  END\n";
    const std::string tripos =
        "# a remark\n@<TRIPOS>MOLECULE\nname\n3 2\nSMALL\nNO_CHARGES\n\n@<TRIPOS>ATOM\n1 N1 0 0 0 N.3 1 X 0\n"
        "2 C1 1.4 0 0.1 c3 1 X 0\n3 O1 2.1 1.2 0 O.2 1 X 0\n@<TRIPOS>BOND\n1 1 2 1\n2 2 3 2\n";
    const std::string component =
        "data_XYZ\n#\n_chem_comp.id XYZ\nloop_\n_chem_comp_atom.comp_id\n_chem_comp_atom.atom_id\n"
        "_chem_comp_atom.type_symbol\n_chem_comp_atom.model_Cartn_x\n_chem_comp_atom.model_Cartn_y\n"
        "_chem_comp_atom.model_Cartn_z\nXYZ N1 N 0 0 0\nXYZ \"C1'\" C 1.4 0 0.1\nXYZ O1 O 2.1 1.2 0\nloop_\n"
        "_chem_comp_bond.atom_id_1\n_chem_comp_bond.atom_id_2\n_chem_comp_bond.value_order\nN1 \"C1'\" SING\n"
        "\"C1'\" O1 DOUB\n";
    const lc::Picture picture = Draw(usual);
    EXPECT_GT(ShareOf(picture, "N"), 0.01);
    EXPECT_EQ(Draw(newer).pixels, picture.pixels);
    EXPECT_EQ(Draw(tripos).pixels, picture.pixels);
    EXPECT_EQ(Draw(component).pixels, picture.pixels);
}

TEST(Formula, FlatMoleculesAreDrawings)
{
    const auto draw = [](const std::vector<MolAtom>& atoms, const std::vector<std::array<int, 4>>& bonds,
                         const std::string& end = "") { return MakeMol(atoms, bonds, end); };
    const std::vector<MolAtom> chain = {{0, 0, 0, "C"}, {1.2, 0.7, 0, "C"}, {2.4, 0, 0, "O"}};
    const std::string usual = draw(chain, {{1, 2, 1, 0}, {2, 3, 1, 0}});
    // Alcohol: only the oxygen has a letter, and it is red.
    EXPECT_GT(ShareOf(Draw(usual), "O"), 0.002);
    // Everything that is different can be seen.
    std::vector<MolAtom> other = chain;
    other[2].element = "N";
    const std::vector<std::string> all = {usual,
                                          draw(other, {{1, 2, 1, 0}, {2, 3, 1, 0}}),
                                          draw(chain, {{1, 2, 2, 0}, {2, 3, 1, 0}}),
                                          draw(chain, {{1, 2, 3, 0}, {2, 3, 1, 0}}),
                                          draw(chain, {{1, 2, 1, 0}, {2, 3, 2, 0}}),
                                          draw(chain, {{1, 2, 1, 1}, {2, 3, 1, 0}}),
                                          draw(chain, {{1, 2, 1, 6}, {2, 3, 1, 0}}),
                                          draw(chain, {{1, 2, 1, 0}, {2, 3, 1, 0}}, "M  CHG  1   3  -1\n")};
    for (size_t i = 0; i < all.size(); ++i)
    {
        for (size_t j = 0; j < i; ++j)
        {
            EXPECT_FALSE(LookTheSame(all[i], all[j])) << i << " " << j;
        }
    }
}

TEST(Protein, ChainsAreRibbons)
{
    const std::string chain = MakeChain('A', 20, 0);
    const lc::Picture one = Draw("HEADER    TEST\n" + chain);
    // One chain has all colours, and two of them have one for each.
    const lc::Picture two = Draw("HEADER    TEST\n" + chain + MakeChain('B', 20, 12));
    EXPECT_NE(one.pixels, two.pixels);
    const auto countHues = [](const lc::Picture& picture) {
        std::array<int, 3> strongest{};
        for (size_t i = 0; i < picture.pixels.size(); i += 4)
        {
            const uint8_t* const pixel = &picture.pixels[i];
            const auto [least, most] = std::minmax({pixel[0], pixel[1], pixel[2]});
            if (most - least > 60)
            {
                ++strongest[static_cast<size_t>(std::max_element(pixel, pixel + 3) - pixel)];
            }
        }
        return std::ranges::count_if(strongest, [](int count) { return count > 40; });
    };
    EXPECT_EQ(countHues(one), 3);
    EXPECT_EQ(countHues(two), 2);
    // A helix is wider. Water is left out, the second place of an atom as well, and so is what comes after the first
    // model.
    const lc::Picture helix =
        Draw("HEADER    TEST\nHELIX    1   1 ALA A    3  ALA A   15  1                                  13\n" + chain);
    EXPECT_NE(helix.pixels, one.pixels);
    std::string second = MakePdbLine("ATOM", 9, " CA", "ALA", 'A', 3, {7.2, 9, 0}, "C");
    second[16] = 'B';
    const std::string more =
        second + MakePdbLine("HETATM", 1, " O", "HOH", 'A', 90, {5, 5, 5}, "O") + "ENDMDL\n" + MakeChain('C', 9, 30);
    EXPECT_EQ(Draw("HEADER    TEST\n" + chain + more).pixels, one.pixels);
    EXPECT_EQ(Draw("HEADER\nREMARK of a program that says no more\n" + chain).pixels, one.pixels);
    // What is attached to it is seen.
    const std::string iron = MakePdbLine("HETATM", 1, "FE", "HEM", 'A', 90, {30, 6, 0}, "FE");
    EXPECT_GT(ShareOf(Draw("HEADER    TEST\n" + chain + iron), "Fe"), 0.0005);
}

TEST(Protein, NewFilesHaveTables)
{
    std::string text =
        "data_TEST\n#\n_entry.id   TEST\n_struct.title 'It''s a test'\n_struct.details\n;loop_\n_not a name\n;\nloop_\n"
        "_atom_site.group_PDB\n_atom_site.type_symbol\n_atom_site.label_atom_id\n_atom_site.label_alt_id\n"
        "_atom_site.label_comp_id\n_atom_site.auth_asym_id\n_atom_site.auth_seq_id\n_atom_site.Cartn_x\n"
        "_atom_site.Cartn_y\n_atom_site.Cartn_z\n_atom_site.pdbx_PDB_model_num\n";
    for (int i = 0; i < 20; ++i)
    {
        const auto add = [&](const std::string& element, const std::string& name, double x, double y) {
            text += std::format("ATOM {} {} . ALA A {} {:.3f} {:.3f} 0.000 1\n", element, name, i + 1, x, y);
        };
        const double x = 3.6 * i;
        add("N", "N", x - 1.2, 0);
        add("C", "CA", x, 0);
        add("C", "C", x + 1.2, 0);
        add("O", "O", x + 1.2, 1.2);
    }
    text += "ATOM C CA . ALA A 99 0 80 0 2\n#\n";
    EXPECT_EQ(Draw(text).pixels, Draw("HEADER    TEST\n" + MakeChain('A', 20, 0)).pixels);
}

TEST(Crystal, SaltFillsItsCell)
{
    // Kitchen salt: only two atoms are in the file, and all others are where the rules say.
    const std::string text =
        "data_salt\n_cell_length_a 5.64(1)\n_cell_length_b 5.64\n_cell_length_c 5.64\n_cell_angle_alpha 90\n"
        "_cell_angle_beta 90\n_cell_angle_gamma 90\nloop_\n_symmetry_equiv_pos_as_xyz\n'x,y,z'\n'x, y+1/2, z+1/2'\n"
        "'x+1/2, y, 1/2+z'\n'1/2+x,y+0.5,z'\nloop_\n_atom_site_label\n_atom_site_type_symbol\n_atom_site_fract_x\n"
        "_atom_site_fract_y\n_atom_site_fract_z\nNa1 Na1+ 0 0 0\nCl1 Cl1- 0.5 0.5 0.5\n";
    const lc::Picture salt = Draw(text);
    EXPECT_GT(ShareOf(salt, "Na"), 0.02);
    EXPECT_GT(ShareOf(salt, "Cl"), 0.02);
    // Without the rules, there is only one atom of chlorine in the middle.
    const std::string alone = text.substr(0, text.find("loop_")) + text.substr(text.rfind("loop_"));
    EXPECT_LT(ShareOf(Draw(alone), "Cl"), ShareOf(salt, "Cl"));
}

TEST(Molecule, FilesMayBeDamaged)
{
    const auto isMolecule = [](const std::string& text) {
        return lc::IsMolecule({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    };
    EXPECT_FALSE(isMolecule(""));
    EXPECT_FALSE(isMolecule("Microsoft C/C++ MSF 7.00\r\n\x1a"
                            "DS")); // the other files with this name, for finding errors
    EXPECT_FALSE(isMolecule("1.0 2.0 3.0\n4.0 5.0 6.0\n7.0 8.0 9.0\n"));
    // Bonds to atoms that are not there, and fewer lines than promised
    EXPECT_NO_THROW(Draw(MakeMol(kWater, {{1, 9, 1, 0}, {-1, 2, 1, 0}, {2, 2, 1, 0}})));
    const std::string whole = MakeMol(kWater, {{1, 2, 1, 0}, {1, 3, 1, 0}});
    EXPECT_NO_THROW(Draw(whole.substr(0, whole.size() / 2)));
    EXPECT_ANY_THROW(Draw("HEADER    TEST\nATOM\n"s.substr(0, 15)));
}

} // namespace lctest
