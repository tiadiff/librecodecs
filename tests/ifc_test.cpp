// Models of buildings. The tests write small ones and look at how large the bodies in them are: that is only right if
// every face is there, and if all of them look to the outside.

#include "pch.h"

#include "image/ifc_file.h"
#include "image/step_text.h"

#include <gtest/gtest.h>

#include <format>
#include <numbers>

namespace lctest
{
namespace
{

using lc::Model;

// The first things of every file. Numbers from 100 are free.
constexpr std::string_view kBeginning = R"(ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('ViewDefinition [CoordinationView]'),'2;1');
FILE_SCHEMA(('IFC4'));
ENDSEC;
DATA;
/* where everything is */
#1=IFCCARTESIANPOINT((0.,0.,0.));
#2=IFCDIRECTION((1.,0.,0.));
#3=IFCDIRECTION((0.,1.,0.));
#4=IFCDIRECTION((0.,0.,1.));
#5=IFCAXIS2PLACEMENT3D(#1,$,$);
#6=IFCLOCALPLACEMENT($,#5);
)";

Model Read(std::string_view things)
{
    const std::string text = std::string(kBeginning) + std::string(things) + "\nENDSEC;\nEND-ISO-10303-21;\n";
    const std::span<const uint8_t> file(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    EXPECT_TRUE(lc::IsIfc(file));
    return lc::ReadIfc(file);
}

// A product whose body is the thing with this number
std::string MakeProduct(std::string_view kind, int number, int body, std::string_view place = "#6")
{
    return std::format("#{0}={1}('id{0}',$,'name; with a sign',$,$,{2},#{3},$,$);\n"
                       "#{3}=IFCPRODUCTDEFINITIONSHAPE($,$,(#{4}));\n"
                       "#{4}=IFCSHAPEREPRESENTATION($,'Body','SweptSolid',(#{5}));\n",
                       number, kind, place, number + 1, number + 2, body);
}

// A box with its bottom around the middle
std::string MakeBox(int number, double width, double depth, double height)
{
    return std::format("#{0}=IFCEXTRUDEDAREASOLID(#{1},$,#4,{4});\n"
                       "#{1}=IFCRECTANGLEPROFILEDEF(.AREA.,$,$,{2},{3});\n",
                       number, number + 1, width, depth, height);
}

std::string MakePlace(int number, double x, double y, double z)
{
    return std::format("#{0}=IFCLOCALPLACEMENT($,#{1});\n"
                       "#{1}=IFCAXIS2PLACEMENT3D(#{2},$,$);\n"
                       "#{2}=IFCCARTESIANPOINT(({3},{4},{5}));\n",
                       number, number + 1, number + 2, x, y, z);
}

double VolumeOf(const Model& model)
{
    double volume = 0;
    for (const Model::Triangle& triangle : model.triangles)
    {
        const auto& [a, b, c] = triangle.corners;
        volume += a[0] * (double{b[1]} * c[2] - double{b[2]} * c[1]) +
                  a[1] * (double{b[2]} * c[0] - double{b[0]} * c[2]) +
                  a[2] * (double{b[0]} * c[1] - double{b[1]} * c[0]);
    }
    return volume / 6;
}

Model::Point SizeOf(const Model& model)
{
    Model::Point least = {INFINITY, INFINITY, INFINITY};
    Model::Point most = {-INFINITY, -INFINITY, -INFINITY};
    for (const Model::Triangle& triangle : model.triangles)
    {
        for (const Model::Point& corner : triangle.corners)
        {
            for (size_t axis = 0; axis < 3; ++axis)
            {
                least[axis] = std::min(least[axis], corner[axis]);
                most[axis] = std::max(most[axis], corner[axis]);
            }
        }
    }
    return {most[0] - least[0], most[1] - least[1], most[2] - least[2]};
}

void ExpectSize(const Model& model, float x, float y, float z)
{
    const Model::Point size = SizeOf(model);
    EXPECT_NEAR(size[0], x, 0.001);
    EXPECT_NEAR(size[1], y, 0.001);
    EXPECT_NEAR(size[2], z, 0.001);
}

// How much of the surface has this colour
double AreaOf(const Model& model, const Model::Color& color)
{
    double area = 0;
    for (const Model::Triangle& triangle : model.triangles)
    {
        if (triangle.color == color)
        {
            const auto& [a, b, c] = triangle.corners;
            const std::array<double, 3> u = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const std::array<double, 3> v = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            area += std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]) / 2;
        }
    }
    return area;
}

} // namespace

TEST(Ifc, WindowsAreCutOutOfWalls)
{
    const std::string wall = MakeProduct("IFCWALL", 100, 110) + MakeBox(110, 4, 0.2, 3);
    const Model whole = Read(wall);
    ExpectSize(whole, 4, 0.2f, 3);
    EXPECT_NEAR(VolumeOf(whole), 2.4, 0.001);
    EXPECT_EQ(whole.triangles.size(), 12u);

    // One goes through the wall, and the other one ends in the middle of it.
    const std::string openings = MakeProduct("IFCOPENINGELEMENT", 200, 210, "#220") + MakeBox(210, 1, 0.5, 1) +
                                 MakePlace(220, 0.5, 0, 1) + MakeProduct("IFCOPENINGELEMENT", 300, 310, "#320") +
                                 MakeBox(310, 0.5, 0.2, 0.5) + MakePlace(320, -1, 0.1, 1) +
                                 "#400=IFCRELVOIDSELEMENT('a',$,$,$,#100,#200);\n"
                                 "#401=IFCRELVOIDSELEMENT('b',$,$,$,#100,#300);\n";
    const Model open = Read(wall + openings);
    ExpectSize(open, 4, 0.2f, 3);
    EXPECT_NEAR(VolumeOf(open), 2.4 - 0.2 - 0.025, 0.001);
}

TEST(Ifc, OpeningsEndWithTheWall)
{
    // A door that is exactly as thick as the wall and begins at its bottom, and a round window
    const std::string text = MakeProduct("IFCWALL", 100, 110) + MakeBox(110, 4, 0.2, 3) +
                             MakeProduct("IFCOPENINGELEMENT", 200, 210) + MakeBox(210, 1, 0.2, 2) +
                             MakeProduct("IFCOPENINGELEMENT", 300, 310, "#320") + MakePlace(320, 1.2, 0, 2) +
                             "#310=IFCEXTRUDEDAREASOLID(#311,#312,#4,1.);\n"
                             "#311=IFCCIRCLEPROFILEDEF(.AREA.,$,$,0.5);\n"
                             "#312=IFCAXIS2PLACEMENT3D(#313,#3,#2);\n"
                             "#313=IFCCARTESIANPOINT((0.,-0.5,0.));\n"
                             "#400=IFCRELVOIDSELEMENT('a',$,$,$,#100,#200);\n"
                             "#401=IFCRELVOIDSELEMENT('b',$,$,$,#100,#300);\n";
    const double circle = 24 * 0.5 * 0.25 * std::sin(std::numbers::pi / 12); // It has 24 corners.
    EXPECT_NEAR(VolumeOf(Read(text)), 0.2 * (12 - 2 - circle), 0.001);
}

TEST(Ifc, WallsEndAtTheRoof)
{
    const std::string wall = MakeProduct("IFCWALL", 100, 105) + MakeBox(110, 4, 0.2, 3);
    // A plane goes up from left to right. At the left end, 1 is left of the wall, and 3 at the right one.
    const std::string roof = "#120=IFCPLANE(#121);\n"
                             "#121=IFCAXIS2PLACEMENT3D(#122,#123,#3);\n"
                             "#122=IFCCARTESIANPOINT((0.,0.,2.));\n"
                             "#123=IFCDIRECTION((-1.,0.,2.));\n";
    const std::string all =
        "#105=IFCBOOLEANCLIPPINGRESULT(.DIFFERENCE.,#110,#106);\n#106=IFCHALFSPACESOLID(#120,.F.);\n";
    EXPECT_NEAR(VolumeOf(Read(wall + roof + all)), 0.2 * 8, 0.001);
    const std::string below =
        "#105=IFCBOOLEANCLIPPINGRESULT(.DIFFERENCE.,#110,#106);\n#106=IFCHALFSPACESOLID(#120,.T.);\n";
    EXPECT_NEAR(VolumeOf(Read(wall + roof + below)), 0.2 * 4, 0.001);

    // Only above an area, which goes inwards and has nothing to the right of the middle.
    const std::string part = "#105=IFCBOOLEANCLIPPINGRESULT(.DIFFERENCE.,#110,#106);\n"
                             "#106=IFCPOLYGONALBOUNDEDHALFSPACE(#120,.F.,#5,#107);\n"
                             "#107=IFCPOLYLINE((#130,#131,#132,#133,#134,#130));\n"
                             "#130=IFCCARTESIANPOINT((-3.,-1.));\n#131=IFCCARTESIANPOINT((0.,-1.));\n"
                             "#132=IFCCARTESIANPOINT((0.,1.));\n#133=IFCCARTESIANPOINT((-3.,1.));\n"
                             "#134=IFCCARTESIANPOINT((-2.5,0.));\n";
    EXPECT_NEAR(VolumeOf(Read(wall + roof + part)), 0.2 * (12 - 3), 0.001);
}

TEST(Ifc, ProfilesHaveManyShapes)
{
    const std::vector<std::pair<std::string, double>> profiles = {
        {"IFCRECTANGLEPROFILEDEF(.AREA.,$,$,2.,3.)", 6},
        {"IFCRECTANGLEHOLLOWPROFILEDEF(.AREA.,$,$,2.,3.,0.5,$,$)", 6 - 2},
        {"IFCISHAPEPROFILEDEF(.AREA.,$,$,2.,3.,0.2,0.5,$)", 2 + 0.4},
        {"IFCASYMMETRICISHAPEPROFILEDEF(.AREA.,$,$,2.,3.,0.2,0.5,$,1.,0.4,$)", 1 + 0.4 + 0.42},
        {"IFCLSHAPEPROFILEDEF(.AREA.,$,$,3.,2.,0.5,$,$,$)", 1 + 1.25},
        {"IFCTSHAPEPROFILEDEF(.AREA.,$,$,3.,2.,0.2,0.5,$,$,$,$,$)", 1 + 0.5},
        {"IFCUSHAPEPROFILEDEF(.AREA.,$,$,3.,2.,0.2,0.5,$,$,$)", 2 + 0.4},
        {"IFCZSHAPEPROFILEDEF(.AREA.,$,$,3.,2.,0.2,0.5,$,$)", 2 + 0.4},
        {"IFCCSHAPEPROFILEDEF(.AREA.,$,$,3.,2.,0.2,0.5,$)", 0.8 + 0.52 + 0.12},
        {"IFCTRAPEZIUMPROFILEDEF(.AREA.,$,$,3.,1.,2.,0.5)", 4},
        {"IFCARBITRARYCLOSEDPROFILEDEF(.AREA.,$,#120)", 3},
        {"IFCARBITRARYPROFILEDEFWITHVOIDS(.AREA.,$,#125,(#130,#135))", 100 - 1 - 1},
        {"IFCCENTERLINEPROFILEDEF(.AREA.,$,#120,0.1)", 0},
        {"IFCDERIVEDPROFILEDEF(.AREA.,$,#113,#140,$)", 24},
        {"IFCMIRROREDPROFILEDEF(.AREA.,$,#113,$,$)", 6},
        {"IFCCOMPOSITEPROFILEDEF(.AREA.,$,(#113,#113),$)", 12},
        {"IFCSOMETHINGELSE(.AREA.,$,$,3.)", -1},
    };
    const std::string beginning = MakeProduct("IFCBEAM", 100, 110) + R"(
#110=IFCEXTRUDEDAREASOLID(#111,#5,#4,2.);
#113=IFCRECTANGLEPROFILEDEF(.AREA.,$,$,2.,3.);
#120=IFCINDEXEDPOLYCURVE(#121,$,$);
#121=IFCCARTESIANPOINTLIST2D(((0.,0.),(2.,0.),(2.,1.),(1.,1.),(1.,2.),(0.,2.)));
#125=IFCINDEXEDPOLYCURVE(#126,(IFCLINEINDEX((1,2,3,4,1))),$);
#126=IFCCARTESIANPOINTLIST2D(((0.,0.),(10.,0.),(10.,10.),(0.,10.)));
#130=IFCINDEXEDPOLYCURVE(#131,(IFCLINEINDEX((1,2,3,4,1))),$);
#131=IFCCARTESIANPOINTLIST2D(((1.,1.),(2.,1.),(2.,2.),(1.,2.)));
#135=IFCINDEXEDPOLYCURVE(#136,(IFCLINEINDEX((1,2,3,4,1))),$);
#136=IFCCARTESIANPOINTLIST2D(((8.,1.),(8.,2.),(7.,2.),(7.,1.)));
#140=IFCCARTESIANTRANSFORMATIONOPERATOR2D($,$,#1,2.);
)";
    for (const auto& [profile, area] : profiles)
    {
        SCOPED_TRACE(profile);
        const std::string text = beginning + "#111=" + profile + ";\n";
        if (area < 0)
        {
            EXPECT_ANY_THROW(Read(text));
        }
        else if (area > 0)
        {
            EXPECT_NEAR(VolumeOf(Read(text)), 2 * area, 0.001);
        }
        else
        {
            EXPECT_GT(VolumeOf(Read(text)), 1); // Its corners are not described.
        }
    }
}

TEST(Ifc, CurvesBecomeCorners)
{
    // Half of a circle and a line, in degrees and by points, both ways round
    const std::vector<std::string> curves = {
        "IFCCOMPOSITECURVE((#121,#122),.F.)",
        "IFCINDEXEDPOLYCURVE(#130,(IFCARCINDEX((1,2,3)),IFCLINEINDEX((3,1))),$)",
    };
    const std::vector<std::string> arcs = {
        "IFCTRIMMEDCURVE(#124,(IFCPARAMETERVALUE(0.)),(IFCPARAMETERVALUE(180.)),.T.,.PARAMETER.)",
        "IFCTRIMMEDCURVE(#124,(#127),(#126),.T.,.CARTESIAN.)",
        "IFCTRIMMEDCURVE(#124,(#126),(#127),.F.,.CARTESIAN.)",
    };
    const std::string beginning = MakeProduct("IFCSLAB", 100, 110) + R"(
#90=IFCUNITASSIGNMENT((#91));
#91=IFCCONVERSIONBASEDUNIT($,.PLANEANGLEUNIT.,'DEGREE',#92);
#92=IFCMEASUREWITHUNIT(IFCPLANEANGLEMEASURE(0.0174532925199433),#93);
#110=IFCEXTRUDEDAREASOLID(#111,#5,#4,1.);
#111=IFCARBITRARYCLOSEDPROFILEDEF(.AREA.,$,#120);
#121=IFCCOMPOSITECURVESEGMENT(.CONTINUOUS.,.T.,#123);
#122=IFCCOMPOSITECURVESEGMENT(.CONTINUOUS.,.T.,#125);
#124=IFCCIRCLE(#5,2.);
#125=IFCPOLYLINE((#126,#127));
#126=IFCCARTESIANPOINT((-2.,0.));
#127=IFCCARTESIANPOINT((2.,0.));
#130=IFCCARTESIANPOINTLIST2D(((2.,0.),(0.,2.),(-2.,0.)));
)";
    const double half = 12 * 0.5 * 4 * std::sin(std::numbers::pi / 12);
    for (const std::string& curve : curves)
    {
        for (const std::string& arc : arcs)
        {
            SCOPED_TRACE(curve + arc);
            EXPECT_NEAR(VolumeOf(Read(beginning + "#120=" + curve + ";\n#123=" + arc + ";\n")), half, 0.001);
        }
    }
    // A spline whose points are on a line is a line.
    const std::string spline = beginning + R"(
#120=IFCCOMPOSITECURVE((#121,#122,#128),.F.);
#123=IFCBSPLINECURVEWITHKNOTS(2,(#140,#141,#142),.UNSPECIFIED.,.F.,.F.,(3,3),(0.,1.),.UNSPECIFIED.);
#128=IFCCOMPOSITECURVESEGMENT(.CONTINUOUS.,.T.,#129);
#129=IFCRATIONALBEZIERCURVE(1,(#127,#143,#140),.UNSPECIFIED.,.F.,.F.,(1.,1.,1.));
#140=IFCCARTESIANPOINT((0.,-1.));
#141=IFCCARTESIANPOINT((-1.,-0.5));
#142=IFCCARTESIANPOINT((-2.,0.));
#143=IFCCARTESIANPOINT((2.,-1.));
)";
    EXPECT_NEAR(VolumeOf(Read(spline)), 1 + 2, 0.001);
}

TEST(Ifc, TheSameShapeIsInManyPlaces)
{
    // Twice as large, moved, and in a mirror, inside of something that is moved as well
    const std::string text = MakeProduct("IFCWINDOW", 100, 110, "#170") + MakeProduct("IFCWINDOW", 200, 210) +
                             MakePlace(170, 500'000, 5'000'000, 0) + MakeBox(120, 1, 2, 3) + R"(
#110=IFCMAPPEDITEM(#111,#112);
#111=IFCREPRESENTATIONMAP(#5,#113);
#112=IFCCARTESIANTRANSFORMATIONOPERATOR3D(#114,#3,#115,2.,#4);
#113=IFCSHAPEREPRESENTATION($,'Body','SweptSolid',(#120));
#114=IFCDIRECTION((-1.,0.,0.));
#115=IFCCARTESIANPOINT((10.,0.,0.));
)";
    const Model one = Read(text);
    ExpectSize(one, 2, 4, 6);
    EXPECT_NEAR(VolumeOf(one), 48, 0.001);

    const Model uneven = Read(text + "#210=IFCMAPPEDITEM(#111,#211);\n"
                                     "#211=IFCCARTESIANTRANSFORMATIONOPERATOR3DNONUNIFORM($,$,#1,1.,$,3.,2.);\n"
                                     "#300=IFCWINDOW('x',$,$,$,$,#170,#201,$,$);\n");
    EXPECT_NEAR(VolumeOf(uneven), 48 + 36, 0.01); // The one in the middle of the world is too far away.
}

TEST(Ifc, ProductsCanShareTheirBody)
{
    // There is a hole in one of them, but not in the others.
    const std::string text = MakeBox(110, 1, 1, 3) + MakeProduct("IFCCOLUMN", 100, 110) +
                             MakeProduct("IFCCOLUMN", 200, 110, "#220") + MakePlace(220, 5, 0, 0) +
                             MakeProduct("IFCCOLUMN", 300, 110, "#320") + MakePlace(320, 10, 0, 0) +
                             MakeProduct("IFCOPENINGELEMENT", 400, 410) + MakeBox(410, 0.5, 2, 1) +
                             "#500=IFCRELVOIDSELEMENT('a',$,$,$,#100,#400);\n";
    const Model columns = Read(text);
    ExpectSize(columns, 11, 1, 3);
    EXPECT_NEAR(VolumeOf(columns), 3 * 3 - 0.5, 0.001);
}

TEST(Ifc, BodiesCanBeSurfaces)
{
    // A box whose top has a hole, with a smaller box below it
    const std::string points = "#120=IFCCARTESIANPOINTLIST3D(((0.,0.,0.),(4.,0.,0.),(4.,4.,0.),(0.,4.,0.),"
                               "(0.,0.,2.),(4.,0.,2.),(4.,4.,2.),(0.,4.,2.),"
                               "(1.,1.,1.),(2.,1.,1.),(2.,2.,1.),(1.,2.,1.),"
                               "(1.,1.,2.),(2.,1.,2.),(2.,2.,2.),(1.,2.,2.)));\n";
    const std::string set = MakeProduct("IFCFURNITURE", 100, 110) + points + R"(
#110=IFCPOLYGONALFACESET(#120,.T.,(#121,#122,#123,#124,#125,#126,#127,#128,#129,#130,#131),$);
#121=IFCINDEXEDPOLYGONALFACE((1,4,3,2));
#122=IFCINDEXEDPOLYGONALFACE((1,2,6,5));
#123=IFCINDEXEDPOLYGONALFACE((2,3,7,6));
#124=IFCINDEXEDPOLYGONALFACE((3,4,8,7));
#125=IFCINDEXEDPOLYGONALFACE((4,1,5,8));
#126=IFCINDEXEDPOLYGONALFACEWITHVOIDS((5,6,7,8),((13,14,15,16)));
#127=IFCINDEXEDPOLYGONALFACE((9,10,11,12));
#128=IFCINDEXEDPOLYGONALFACE((9,13,14,10));
#129=IFCINDEXEDPOLYGONALFACE((10,14,15,11));
#130=IFCINDEXEDPOLYGONALFACE((11,15,16,12));
#131=IFCINDEXEDPOLYGONALFACE((12,16,13,9));
#140=IFCINDEXEDCOLOURMAP(#110,$,#141,(1,2,1,1,1,1,1,1,1,1,1));
#141=IFCCOLOURRGBLIST(((1.,0.,0.),(0.,0.,1.)));
)";
    const Model model = Read(set);
    EXPECT_NEAR(VolumeOf(model), 32 - 1, 0.001);
    EXPECT_NEAR(AreaOf(model, {0, 0, 255}), 8, 0.001);
    EXPECT_NEAR(AreaOf(model, {255, 0, 0}), 16 + 24 + 16 - 1 + 1 + 4, 0.001);

    // The numbers go to another list of numbers first.
    const std::string pyramid =
        MakeProduct("IFCFURNITURE", 100, 110) + points +
        "#110=IFCTRIANGULATEDFACESET(#120,$,.T.,((1,3,2),(1,2,4),(2,3,4),(3,1,4)),(1,2,3,7));\n";
    EXPECT_NEAR(VolumeOf(Read(pyramid)), 4 * 4 * 2 / 6.0, 0.001);

    // The same with faces that have loops, one of which goes the wrong way round
    const std::string brep = MakeProduct("IFCFURNITURE", 100, 110) + R"(
#110=IFCFACETEDBREP(#111);
#111=IFCCLOSEDSHELL((#112,#113,#114,#115));
#112=IFCFACE((#116));
#113=IFCFACE((#117));
#114=IFCFACE((#118));
#115=IFCFACE((#119));
#116=IFCFACEOUTERBOUND(#120,.T.);
#117=IFCFACEOUTERBOUND(#121,.F.);
#118=IFCFACEBOUND(#122,.T.);
#119=IFCFACEOUTERBOUND(#123,.T.);
#120=IFCPOLYLOOP((#1,#132,#131));
#121=IFCPOLYLOOP((#133,#131,#1));
#122=IFCPOLYLOOP((#131,#132,#133));
#123=IFCPOLYLOOP((#132,#1,#133));
#131=IFCCARTESIANPOINT((4.,0.,0.));
#132=IFCCARTESIANPOINT((4.,4.,0.));
#133=IFCCARTESIANPOINT((4.,4.,2.));
)";
    EXPECT_NEAR(VolumeOf(Read(brep)), 4 * 4 * 2 / 6.0, 0.001);
}

TEST(Ifc, BodiesCanGoAround)
{
    const double share = 24 * std::sin(std::numbers::pi / 12) / (2 * std::numbers::pi); // 24 corners, not a circle
    const std::string ring = MakeProduct("IFCPIPEFITTING", 100, 110) + R"(
#110=IFCREVOLVEDAREASOLID(#111,#5,#112,6.283185307179586);
#111=IFCRECTANGLEPROFILEDEF(.AREA.,$,$,1.,2.);
#112=IFCAXIS1PLACEMENT(#113,#3);
#113=IFCCARTESIANPOINT((5.,0.,0.));
)";
    EXPECT_NEAR(VolumeOf(Read(ring)), 2 * 2 * std::numbers::pi * 5 * share, 0.01);

    // A bar with a corner in the middle, where both parts end at the same plane
    const std::string bar = MakeProduct("IFCREINFORCINGBAR", 100, 110) + R"(
#110=IFCSWEPTDISKSOLID(#111,0.1,$,$,$);
#111=IFCPOLYLINE((#1,#112,#113));
#112=IFCCARTESIANPOINT((10.,0.,0.));
#113=IFCCARTESIANPOINT((10.,10.,0.));
)";
    const Model bent = Read(bar);
    EXPECT_NEAR(VolumeOf(bent), 20 * 8 * 0.005 * std::sin(std::numbers::pi / 4), 0.0001); // It has 8 sides.
    ExpectSize(bent, 10.1f, 10.1f, 0.2f);

    const std::vector<std::pair<std::string, double>> bodies = {
        {"IFCBLOCK(#5,1.,2.,3.)", 6},
        {"IFCRECTANGULARPYRAMID(#5,1.,2.,3.)", 2},
        {"IFCRIGHTCIRCULARCYLINDER(#5,3.,1.)", 3 * std::numbers::pi * share},
        {"IFCRIGHTCIRCULARCONE(#5,3.,1.)", std::numbers::pi * share},
        {"IFCSPHERE(#5,1.)", 4.07}, // instead of 4.19, because of its corners
    };
    for (const auto& [body, volume] : bodies)
    {
        SCOPED_TRACE(body);
        const std::string text =
            MakeProduct("IFCFURNITURE", 100, 110) + "#110=IFCCSGSOLID(#111);\n#111=" + body + ";\n";
        EXPECT_NEAR(VolumeOf(Read(text)), volume, 0.02);
    }
}

TEST(Ifc, FacesCanBeRound)
{
    // Half of a pipe
    const std::string text = MakeProduct("IFCPIPESEGMENT", 100, 110) + R"(
#110=IFCADVANCEDBREP(#111);
#111=IFCCLOSEDSHELL((#112,#113,#114,#115));
#112=IFCADVANCEDFACE((#120),#121,.T.);
#113=IFCADVANCEDFACE((#122),#123,.T.);
#114=IFCADVANCEDFACE((#124),#125,.T.);
#115=IFCADVANCEDFACE((#126),#127,.F.);
#120=IFCFACEOUTERBOUND(#130,.T.);
#121=IFCCYLINDRICALSURFACE(#5,2.);
#122=IFCFACEOUTERBOUND(#131,.T.);
#123=IFCPLANE(#128);
#124=IFCFACEOUTERBOUND(#132,.T.);
#125=IFCPLANE(#129);
#126=IFCFACEOUTERBOUND(#133,.T.);
#127=IFCPLANE(#5);
#128=IFCAXIS2PLACEMENT3D(#1,#3,#2);
#129=IFCAXIS2PLACEMENT3D(#160,#4,#2);
#130=IFCEDGELOOP((#140,#141,#142,#143));
#131=IFCEDGELOOP((#144,#145,#146,#147));
#132=IFCEDGELOOP((#148,#149));
#133=IFCEDGELOOP((#150,#151));
#140=IFCORIENTEDEDGE(*,*,#170,.T.);
#141=IFCORIENTEDEDGE(*,*,#171,.T.);
#142=IFCORIENTEDEDGE(*,*,#172,.F.);
#143=IFCORIENTEDEDGE(*,*,#173,.F.);
#144=IFCORIENTEDEDGE(*,*,#174,.T.);
#145=IFCORIENTEDEDGE(*,*,#171,.F.);
#146=IFCORIENTEDEDGE(*,*,#175,.F.);
#147=IFCORIENTEDEDGE(*,*,#173,.T.);
#148=IFCORIENTEDEDGE(*,*,#172,.T.);
#149=IFCORIENTEDEDGE(*,*,#175,.T.);
#150=IFCORIENTEDEDGE(*,*,#170,.T.);
#151=IFCORIENTEDEDGE(*,*,#174,.T.);
#160=IFCCARTESIANPOINT((0.,0.,3.));
#161=IFCCARTESIANPOINT((2.,0.,0.));
#162=IFCCARTESIANPOINT((-2.,0.,0.));
#163=IFCCARTESIANPOINT((2.,0.,3.));
#164=IFCCARTESIANPOINT((-2.,0.,3.));
#165=IFCVERTEXPOINT(#161);
#166=IFCVERTEXPOINT(#162);
#167=IFCVERTEXPOINT(#163);
#168=IFCVERTEXPOINT(#164);
#170=IFCEDGECURVE(#165,#166,#180,.T.);
#171=IFCEDGECURVE(#166,#168,#181,.T.);
#172=IFCEDGECURVE(#167,#168,#182,.T.);
#173=IFCEDGECURVE(#165,#167,#183,.T.);
#174=IFCEDGECURVE(#166,#165,#184,.T.);
#175=IFCEDGECURVE(#168,#167,#185,.T.);
#180=IFCCIRCLE(#5,2.);
#181=IFCLINE(#162,#186);
#182=IFCCIRCLE(#129,2.);
#183=IFCLINE(#161,#186);
#184=IFCLINE(#162,#187);
#185=IFCLINE(#164,#187);
#186=IFCVECTOR(#4,1.);
#187=IFCVECTOR(#2,1.);
)";
    const Model model = Read(text);
    ExpectSize(model, 4, 2, 3);
    EXPECT_NEAR(std::abs(VolumeOf(model)), 6 * std::numbers::pi, 0.3);
}

TEST(Ifc, ThingsHaveColors)
{
    constexpr Model::Color kRed = {255, 0, 0};
    constexpr Model::Color kBlue = {0, 0, 255};
    const std::string wall = MakeProduct("IFCWALL", 100, 110) + MakeBox(110, 1, 1, 1);
    const std::string styles = R"(
#120=IFCSURFACESTYLE('red',.BOTH.,(#121));
#121=IFCSURFACESTYLERENDERING(#122,0.5,$,$,$,$,$,$,.NOTDEFINED.);
#122=IFCCOLOURRGB($,1.,0.,0.);
#123=IFCPRESENTATIONSTYLEASSIGNMENT((#124,#125));
#124=IFCCURVESTYLE($,$,$,#122);
#125=IFCSURFACESTYLE('blue',.BOTH.,(#126));
#126=IFCSURFACESTYLESHADING(#127);
#127=IFCCOLOURRGB($,0.,0.,1.);
#130=IFCMATERIAL('brick');
#131=IFCMATERIALDEFINITIONREPRESENTATION($,$,(#132),#130);
#132=IFCSTYLEDREPRESENTATION($,'Style','Material',(#133));
#133=IFCSTYLEDITEM($,(#123),$);
#134=IFCMATERIALLAYERSETUSAGE(#135,.AXIS2.,.POSITIVE.,0.);
#135=IFCMATERIALLAYERSET((#136),$);
#136=IFCMATERIALLAYER(#130,0.2,$);
)";
    const std::string material = "#140=IFCRELASSOCIATESMATERIAL('a',$,$,$,(#100),#134);\n";
    const std::string type = "#140=IFCRELASSOCIATESMATERIAL('a',$,$,$,(#150),#130);\n"
                             "#141=IFCRELDEFINESBYTYPE('b',$,$,$,(#100),#150);\n"
                             "#150=IFCWALLTYPE('c',$,$,$,$,$,$,$,$,.STANDARD.);\n";
    const std::string own = "#160=IFCSTYLEDITEM(#110,(#120),$);\n";
    EXPECT_NEAR(AreaOf(Read(wall + styles + material), kBlue), 6, 0.001);
    EXPECT_NEAR(AreaOf(Read(wall + styles + type), kBlue), 6, 0.001);
    const Model red = Read(wall + styles + material + own);
    EXPECT_NEAR(AreaOf(red, kRed), 6, 0.001);
    ASSERT_EQ(red.materials.size(), 1u);
    EXPECT_FLOAT_EQ(red.materials[0].opacity, 0.5f);

    // Without any, it is known what most things look like.
    const Model usual = Read(wall + MakeProduct("IFCWINDOW", 200, 110));
    EXPECT_EQ(usual.triangles.size(), 24u);
    EXPECT_NE(usual.triangles.front().color, usual.triangles.back().color);
    EXPECT_EQ(usual.materials.size(), 2u);
}

TEST(Ifc, TheBuildingIsWhatCounts)
{
    const std::string house = MakeProduct("IFCWALL", 100, 110) + MakeBox(110, 10, 10, 5);
    const std::string ground = MakeProduct("IFCSITE", 200, 210) + MakeBox(210, 1000, 1000, 0.5);
    // Only a part of the ground is there.
    ExpectSize(Read(house + ground), 18, 18, 5);
    ExpectSize(Read(ground), 1000, 1000, 0.5f);

    // A mark is far away.
    const std::string mark =
        MakeProduct("IFCBUILDINGELEMENTPROXY", 300, 310, "#320") + MakeBox(310, 1, 1, 1) + MakePlace(320, -200, 0, 0);
    ExpectSize(Read(house + mark), 10, 10, 5);

    // The air in a room and the hole for a window are nothing, unless there is nothing else.
    const std::string room = MakeProduct("IFCSPACE", 400, 410) + MakeBox(410, 20, 20, 3);
    ExpectSize(Read(house + room), 10, 10, 5);
    ExpectSize(Read(room), 20, 20, 3);
}

TEST(Ifc, LibrariesHaveTypes)
{
    const std::string text = MakeBox(110, 1, 2, 3) + MakeBox(120, 2, 1, 1) + R"(
#100=IFCDOORTYPE('a',$,'one',$,$,$,(#101),$,$,.DOOR.,.NOTDEFINED.,$,$);
#101=IFCREPRESENTATIONMAP(#5,#102);
#102=IFCSHAPEREPRESENTATION($,'Body','SweptSolid',(#110));
#103=IFCDOORSTYLE('b',$,'other',$,$,$,(#104),$,.NOTDEFINED.,.NOTDEFINED.,.F.,.F.);
#104=IFCREPRESENTATIONMAP(#5,#105);
#105=IFCSHAPEREPRESENTATION($,'Body','SweptSolid',(#120));
)";
    const Model model = Read(text);
    EXPECT_NEAR(VolumeOf(model), 6 + 2, 0.001);
    ExpectSize(model, 2.4f + 2, 2, 3); // next to each other
}

TEST(Ifc, NumbersAreExact)
{
    for (const std::string text :
         {"0.", "-1.", ".5", "1.E-3", "-6.02E23", "9007199254740991.", "9007199254740993.", "0.1234567890123456789",
          "0.00000000000000000000025", "123456789012345678901234567.5"})
    {
        EXPECT_EQ(lc::step::ToNumber(text), std::strtod(text.c_str(), nullptr)) << text;
    }
    for (int i = 1; i < 2000; ++i)
    {
        const std::string text = std::format("{:.{}f}", 1e6 / i - 7000, i % 19);
        EXPECT_EQ(lc::step::ToNumber(text), std::strtod(text.c_str(), nullptr)) << text;
    }
    EXPECT_EQ(lc::step::ToNumber("+2.5"), 2.5);
    for (const std::string_view text : {"", "-", "$", "*", ".T.", "#12", "1.E999"})
    {
        EXPECT_EQ(lc::step::ToNumber(text), 0) << text;
    }
}

TEST(Ifc, FilesMayBeDamaged)
{
    EXPECT_ANY_THROW(Read(""));
    // It is a part of itself.
    EXPECT_ANY_THROW(Read(MakeProduct("IFCWALL", 100, 110) + "#110=IFCBOOLEANRESULT(.UNION.,#110,#110);\n"));
    EXPECT_ANY_THROW(Read(MakeProduct("IFCWALL", 100, 110) + "#110=IFCMAPPEDITEM(#111,#112);\n"
                                                             "#111=IFCREPRESENTATIONMAP(#5,#102);\n"));
    // Places can also go around.
    const std::string around = MakeProduct("IFCWALL", 100, 110, "#120") + MakeBox(110, 1, 1, 1) +
                               "#120=IFCLOCALPLACEMENT(#121,#5);\n#121=IFCLOCALPLACEMENT(#120,#5);\n";
    ExpectSize(Read(around), 1, 1, 1);
}

} // namespace lctest
