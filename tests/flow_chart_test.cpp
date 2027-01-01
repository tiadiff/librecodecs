// Diagrams of boxes and lines, from four programs. All of them measure in pixels, so that four of them are three
// points. In every test, the drawing is 200 pixels wide, and has a margin of 9 points around it.

#include "pch.h"

#include "image/previews.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

#include <format>

namespace lctest
{
namespace
{

using namespace std::string_literals;

constexpr float kWidth = 200 * 0.75f + 18;
constexpr int kBare = -15; // Packed without a beginning, such as in archives

// Pixels of the program instead of points
class Drawing
{
public:
    explicit Drawing(const std::string& file) : m_page(file, kWidth) {}

    uint32_t At(float x, float y) const { return m_page.At(9 + x * 0.75f, 9 + y * 0.75f); }
    bool Has(uint32_t color, float left, float top, float right, float bottom) const
    {
        return m_page.Has(color, 9 + left * 0.75f, 9 + top * 0.75f, 9 + right * 0.75f, 9 + bottom * 0.75f);
    }

private:
    Page m_page;
};

// --- diagrams.net ---------------------------------------------------------------------------------------------------

std::string MakeModel(const std::string& cells, const std::string& about = "")
{
    return "<mxGraphModel " + about + "><root><mxCell id=\"0\"/><mxCell id=\"1\" parent=\"0\"/>" + cells +
           "</root></mxGraphModel>";
}

std::string MakeGraph(const std::string& cells, const std::string& about = "")
{
    return "<mxfile host=\"test\"><diagram name=\"Page-1\">" + MakeModel(cells, about) + "</diagram></mxfile>";
}

std::string MakeBox(const std::string& id, const std::string& style, const std::string& place,
                    const std::string& parent = "1", const std::string& label = "")
{
    return std::format(R"(<mxCell id="{}" value="{}" style="{}" vertex="1" parent="{}">)"
                       R"(<mxGeometry {} as="geometry"/></mxCell>)",
                       id, label, style, parent, place);
}

std::string MakeLine(const std::string& style, const std::string& ends, const std::string& inside = "")
{
    return std::format(R"(<mxCell id="line" style="strokeColor=#ff0000;strokeWidth=8;{}" edge="1" parent="1" {}>)"
                       R"(<mxGeometry relative="1" as="geometry">{}</mxGeometry></mxCell>)",
                       style, ends, inside);
}

const std::string kAll = R"(x="0" y="0" width="200" height="100")";
const std::string kPaper = MakeBox("all", "fillColor=#ffffff;strokeColor=none;", kAll);

} // namespace

TEST(GraphModel, BoxesHaveAPlace)
{
    const std::string cells =
        kPaper + MakeBox("a", "fillColor=#ff0000;strokeColor=none;", R"(x="20" y="10" width="100" height="80")") +
        MakeBox("b", "ellipse;fillColor=#0000ff;strokeColor=none;", R"(x="50" y="20" width="40" height="40")", "a") +
        MakeBox("c", "rhombus;fillColor=light-dark(#00ff00,#ffffff);strokeColor=none;",
                R"(x="1" y="0" width="40" height="40" relative="1")", "a");
    const Drawing drawing(MakeGraph(cells));
    EXPECT_EQ(drawing.At(10, 50), kWhite);
    EXPECT_EQ(drawing.At(30, 50), kRed);
    EXPECT_EQ(drawing.At(90, 50), kBlue); // in the box around it
    EXPECT_EQ(drawing.At(73, 33), kRed);  // the corner of a circle
    EXPECT_EQ(drawing.At(140, 30), kGreen);
    EXPECT_EQ(drawing.At(125, 15), kWhite);

    // It can also be packed, after it was written like an address.
    std::string address;
    for (const char letter : MakeModel(cells))
    {
        address += isalnum(static_cast<unsigned char>(letter)) ? std::string(1, letter)
                                                               : std::format("%{:02X}", static_cast<int>(letter));
    }
    const std::string packed = "<mxfile><diagram>" + EncodeBase64(Pack(address, kBare)) + "</diagram></mxfile>";
    EXPECT_TRUE(LookTheSame(packed, MakeGraph(cells)));
    EXPECT_TRUE(LookTheSame(MakeModel(cells), MakeGraph(cells)));
    // The first page can be empty.
    const std::string second =
        "<mxfile><diagram>" + MakeModel("") + "</diagram><diagram>" + MakeModel(cells) + "</diagram></mxfile>";
    EXPECT_TRUE(LookTheSame(second, MakeGraph(cells)));
    EXPECT_ANY_THROW(Drawing(MakeGraph("")));
}

TEST(GraphModel, SomeBoxesAreHidden)
{
    const std::string box = MakeBox("a", "fillColor=#ff0000;", R"(x="20" y="10" width="100" height="80")");
    const std::string inside = MakeBox("b", "fillColor=#0000ff;", R"(x="5" y="5" width="20" height="20")", "a");
    std::string hidden = box + inside;
    hidden.insert(hidden.find("vertex"), "visible=\"0\" ");
    EXPECT_TRUE(LookTheSame(MakeGraph(kPaper + hidden), MakeGraph(kPaper)));
    std::string closed = box + inside;
    closed.insert(closed.find("vertex"), "collapsed=\"1\" ");
    EXPECT_TRUE(LookTheSame(MakeGraph(kPaper + closed), MakeGraph(kPaper + box)));
    // A line to something hidden is hidden as well.
    const std::string line = MakeLine("", R"(source="all" target="a")");
    EXPECT_TRUE(LookTheSame(MakeGraph(kPaper + hidden + line), MakeGraph(kPaper)));
}

TEST(GraphModel, LinesGoFromBoxToBox)
{
    const std::string boxes = kPaper + MakeBox("a", "fillColor=#0000ff;", R"(x="0" y="0" width="40" height="40")") +
                              MakeBox("b", "fillColor=#0000ff;", R"(x="160" y="60" width="40" height="40")");
    const std::string ends = R"(source="a" target="b")";
    // Straight ahead, from one edge to the other
    const Drawing straight(MakeGraph(boxes + MakeLine("endArrow=none;", ends)));
    EXPECT_EQ(straight.At(100, 50), kRed);
    EXPECT_EQ(straight.At(50, 29), kRed);
    EXPECT_EQ(straight.At(20, 20), kBlue);
    EXPECT_EQ(straight.At(160, 20), kWhite);
    // Along the axes, with a corner in the middle of the way
    const Drawing corner(MakeGraph(boxes + MakeLine("edgeStyle=orthogonalEdgeStyle;endArrow=none;", ends)));
    EXPECT_EQ(corner.At(70, 20), kRed);
    EXPECT_EQ(corner.At(100, 50), kRed);
    EXPECT_EQ(corner.At(130, 80), kRed);
    EXPECT_EQ(corner.At(130, 50), kWhite);
    // The style can say where it begins and ends.
    const std::string where = "exitX=0.5;exitY=1;entryX=0;entryY=0.5;";
    const Drawing around(MakeGraph(boxes + MakeLine("edgeStyle=orthogonalEdgeStyle;endArrow=none;" + where, ends)));
    EXPECT_EQ(around.At(20, 60), kRed);
    EXPECT_EQ(around.At(90, 80), kRed);
    // And it can go through other places.
    const Drawing through(
        MakeGraph(boxes + MakeLine("endArrow=none;", ends, R"(<Array as="points"><mxPoint x="180" y="20"/></Array>)")));
    EXPECT_EQ(through.At(100, 20), kRed);
    EXPECT_EQ(through.At(180, 45), kRed);
    // Without boxes, it has places for both ends.
    const Drawing free(MakeGraph(boxes + MakeLine("endArrow=none;", "",
                                                  R"(<mxPoint x="60" y="90" as="sourcePoint"/>)"
                                                  R"(<mxPoint x="140" y="90" as="targetPoint"/>)")));
    EXPECT_EQ(free.At(100, 90), kRed);
    EXPECT_EQ(free.At(50, 90), kWhite);
}

TEST(GraphModel, LinesHaveTips)
{
    const auto draw = [](const std::string& style) {
        return Drawing(MakeGraph(kPaper + MakeLine(style, "",
                                                   R"(<mxPoint x="20" y="50" as="sourcePoint"/>)"
                                                   R"(<mxPoint x="180" y="50" as="targetPoint"/>)")));
    };
    // The usual one is wider than the line, and gets narrower.
    EXPECT_EQ(draw("").At(159, 44), kRed);
    EXPECT_EQ(draw("").At(176, 44), kWhite);
    EXPECT_EQ(draw("endArrow=none;").At(159, 44), kWhite);
    EXPECT_EQ(draw("startArrow=classic;").At(41, 44), kRed);
    EXPECT_EQ(draw("endArrow=block;strokeWidth=3;").At(170, 50), kRed);
    EXPECT_EQ(draw("endArrow=block;endFill=0;strokeWidth=3;").At(170, 50), kWhite); // hollow
}

TEST(GraphModel, LabelsAreInTheBox)
{
    const std::string place = R"(x="20" y="10" width="160" height="80")";
    const auto draw = [&](const std::string& style, const std::string& label) {
        return MakeGraph(kPaper + MakeBox("a", "fillColor=none;" + style, place, "1", label));
    };
    // Written like a website, or not
    EXPECT_TRUE(LookTheSame(draw("html=1;", "one&lt;br&gt;two"), draw("", "one\ntwo")));
    EXPECT_FALSE(LookTheSame(draw("html=1;", "one&lt;br&gt;two"), draw("", "one two")));
    EXPECT_TRUE(LookTheSame(draw("html=1;", "&lt;b&gt;one&lt;/b&gt;"), draw("fontStyle=1;", "one")));
    EXPECT_TRUE(LookTheSame(draw("html=1;", "&lt;div&gt;&lt;br&gt;&lt;/div&gt;"), draw("", "")));
    // Each of these changes something.
    const std::string usual = draw("", "label");
    for (const std::string style :
         {"fontSize=24;", "fontColor=#ff0000;", "align=left;", "verticalAlign=top;", "spacingLeft=30;",
          "verticalLabelPosition=bottom;", "rotation=20;", "horizontal=0;", "labelBackgroundColor=#00ff00;"})
    {
        EXPECT_FALSE(LookTheSame(draw(style, "label"), usual)) << style;
    }
    // Details can be written elsewhere.
    const std::string object = R"(<object id="a" label="%name% %other%" name="label" placeholders="1">)" +
                               MakeBox("", "fillColor=none;", place) + "</object>";
    EXPECT_TRUE(LookTheSame(MakeGraph(kPaper + object), draw("", "label %other%")));
}

TEST(GraphModel, LinesHaveLabels)
{
    const std::string line = MakeLine("endArrow=none;", "",
                                      R"(<mxPoint x="0" y="50" as="sourcePoint"/>)"
                                      R"(<mxPoint x="200" y="50" as="targetPoint"/>)");
    const std::string label =
        R"(<mxCell id="text" value="WWWWWW" style="edgeLabel;fontColor=#0000ff;" vertex="1" parent="line">)"
        R"(<mxGeometry x="0.5" relative="1" as="geometry"><mxPoint y="-30" as="offset"/></mxGeometry></mxCell>)";
    const Drawing drawing(MakeGraph(kPaper + line + label));
    EXPECT_TRUE(drawing.Has(kBlue, 130, 12, 170, 28)); // in the middle of the second half, and higher
    EXPECT_EQ(drawing.At(150, 50), kRed);
}

TEST(GraphModel, ShapesCanBeInTheFile)
{
    // A triangle that somebody has made for this diagram, and a picture
    const std::string stencil =
        R"(<shape w="10" h="10" aspect="variable"><background><path><move x="0" y="0"/><line x="10" y="0"/>)"
        R"(<line x="0" y="10"/><close/></path></background><foreground><fillstroke/><fillcolor color="#00ff00"/>)"
        R"(<ellipse x="0" y="0" w="2" h="2"/><fill/></foreground></shape>)";
    const std::string packed = EncodeBase64(Pack(stencil, kBare));
    const std::string cells = kPaper +
                              MakeBox("a", "shape=stencil(" + packed + ");fillColor=#ff0000;strokeColor=none;",
                                      R"(x="0" y="0" width="100" height="100")") +
                              MakeBox("b", "shape=image;image=data:image/png," + EncodeBase64(MakePng(kBlue)) + ";",
                                      R"(x="120" y="20" width="60" height="60")");
    const Drawing drawing(MakeGraph(cells));
    EXPECT_EQ(drawing.At(30, 30), kRed);
    EXPECT_EQ(drawing.At(70, 70), kWhite);
    EXPECT_EQ(drawing.At(10, 10), kGreen);
    EXPECT_EQ(drawing.At(150, 50), kBlue);
}

TEST(GraphModel, LanesHaveTitles)
{
    const std::string style = "swimlane;startSize=20;fillColor=#ff0000;swimlaneFillColor=#00ff00;strokeColor=none;";
    const Drawing drawing(MakeGraph(MakeBox("a", style, kAll)));
    EXPECT_EQ(drawing.At(100, 10), kRed);
    EXPECT_EQ(drawing.At(100, 50), kGreen);
    const Drawing upright(MakeGraph(MakeBox("a", style + "horizontal=0;", kAll)));
    EXPECT_EQ(upright.At(10, 50), kRed);
    EXPECT_EQ(upright.At(100, 10), kGreen);

    // A table has lines between its cells.
    const std::string table =
        MakeBox("t", "shape=table;startSize=0;strokeColor=#0000ff;strokeWidth=4;fillColor=none;", kAll) +
        MakeBox("r1", "shape=tableRow;fillColor=none;top=0;left=0;bottom=0;right=0;", R"(width="200" height="50")",
                "t") +
        MakeBox("r2", "shape=tableRow;fillColor=none;top=0;left=0;bottom=0;right=0;",
                R"(y="50" width="200" height="50")", "t") +
        MakeBox("c1", "shape=partialRectangle;fillColor=#ff0000;top=0;left=0;bottom=0;right=0;",
                R"(width="80" height="50")", "r1") +
        MakeBox("c2", "shape=partialRectangle;fillColor=none;top=0;left=0;bottom=0;right=0;",
                R"(x="80" width="120" height="50")", "r1");
    const Drawing cells(MakeGraph(table));
    EXPECT_EQ(cells.At(40, 25), kRed);
    EXPECT_EQ(cells.At(80, 25), kBlue);
    EXPECT_EQ(cells.At(80, 75), kBlue);
    EXPECT_EQ(cells.At(150, 50), kBlue);
    EXPECT_EQ(cells.At(150, 25), kWhite);
}

// --- Excalidraw -----------------------------------------------------------------------------------------------------

static std::string MakeScene(const std::string& elements, const std::string& files = "")
{
    // A white box that says how large it is
    return R"({"type": "excalidraw", "version": 2, "source": "test", "elements": [)"
           R"({"type": "rectangle", "x": -100, "y": 0, "width": 200, "height": 100, "strokeColor": "transparent",)"
           R"("backgroundColor": "#ffffff", "fillStyle": "solid"})" +
           elements + R"(], "appState": {"viewBackgroundColor": "#ffffff"}, "files": {)" + files + "}}";
}

TEST(Whiteboard, ShapesAreSeen)
{
    const std::string shapes =
        R"(,{"type": "ellipse", "x": -80, "y": 20, "width": 60, "height": 60, "strokeColor": "transparent",)"
        R"("backgroundColor": "#ff0000", "fillStyle": "solid", "opacity": 100})"
        R"(,{"type": "diamond", "x": 20, "y": 20, "width": 60, "height": 60, "strokeColor": "transparent",)"
        R"("backgroundColor": "#0000ff", "fillStyle": "solid"})"
        R"(,{"type": "rectangle", "x": -100, "y": 0, "width": 200, "height": 100, "isDeleted": true,)"
        R"("backgroundColor": "#00ff00", "fillStyle": "solid"})"
        R"(,{"type": "line", "x": -10, "y": 10, "width": 20, "height": 20, "strokeColor": "transparent",)"
        R"("backgroundColor": "#00ff00", "fillStyle": "solid", "points": [[0,0],[20,0],[20,20],[0,20],[0,0]]})";
    const Drawing drawing(MakeScene(shapes));
    EXPECT_EQ(drawing.At(50, 50), kRed);
    EXPECT_EQ(drawing.At(23, 23), kWhite);
    EXPECT_EQ(drawing.At(150, 50), kBlue);
    EXPECT_EQ(drawing.At(125, 25), kWhite);
    EXPECT_EQ(drawing.At(100, 20), kGreen);
}

TEST(Whiteboard, LinesAreSeen)
{
    const std::string usual = R"("strokeColor": "#ff0000", "strokeWidth": 8, "opacity": 100)";
    const Drawing drawing(MakeScene(
        R"(,{"type": "arrow", "x": -90, "y": 20, "endArrowhead": "triangle", "points": [[0,0],[80,0]],)" + usual + "}" +
        R"(,{"type": "freedraw", "x": 10, "y": 80, "points": [[0,0],[20,0],[40,0],[80,0]],)" + usual + "}" +
        // Turned by a quarter around its middle
        R"(,{"type": "line", "x": 10, "y": 30, "angle": 1.5707963, "points": [[0,0],[40,0]],)" + usual + "}"));
    EXPECT_EQ(drawing.At(40, 20), kRed);
    EXPECT_EQ(drawing.At(69, 14), kRed); // the tip
    EXPECT_EQ(drawing.At(150, 80), kRed);
    EXPECT_EQ(drawing.At(130, 15), kRed);
    EXPECT_EQ(drawing.At(115, 30), kWhite);
}

TEST(Whiteboard, TextsAndPicturesAreSeen)
{
    const std::string picture =
        R"("one": {"mimeType": "image/png", "dataURL": "data:image/png;base64,)" + EncodeBase64(MakePng(kBlue)) + "\"}";
    const std::string image = R"(,{"type": "image", "fileId": "one", "x": 0, "y": 20, "width": 60, "height": 60})";
    EXPECT_EQ(Drawing(MakeScene(image, picture)).At(130, 50), kBlue);
    const auto makeText = [](const std::string& text, const std::string& more = "") {
        return MakeScene(
            R"(,{"type": "text", "x": -90, "y": 10, "width": 180, "height": 50, "fontSize": 20, "text": ")" + text +
            "\"" + more + "}");
    };
    EXPECT_FALSE(LookTheSame(makeText("one"), makeText("two")));
    EXPECT_FALSE(LookTheSame(makeText("one"), makeText("one", R"(,"fontFamily": 3)")));
    EXPECT_FALSE(LookTheSame(makeText("one"), makeText("one", R"(,"textAlign": "right")")));
    EXPECT_ANY_THROW(Drawing(R"({"type": "excalidraw", "elements": []})"));
}

// --- BPMN -----------------------------------------------------------------------------------------------------------

static std::string MakeProcess(const std::string& things, const std::string& places)
{
    return R"(<bpmn:definitions xmlns:bpmn="http://www.omg.org/spec/BPMN/20100524/MODEL"><bpmn:process id="p">)" +
           things + R"(</bpmn:process><bpmndi:BPMNDiagram><bpmndi:BPMNPlane bpmnElement="p">)" + places +
           "</bpmndi:BPMNPlane></bpmndi:BPMNDiagram></bpmn:definitions>";
}

static std::string MakeShape(const std::string& element, const std::string& bounds, const std::string& about = "")
{
    return "<bpmndi:BPMNShape bpmnElement=\"" + element + "\" " + about + "><dc:Bounds " + bounds +
           "/></bpmndi:BPMNShape>";
}

TEST(ProcessMap, EveryThingHasAPlace)
{
    const std::string things =
        R"(<bpmn:laneSet id="s"><bpmn:lane id="l"/></bpmn:laneSet><bpmn:task id="t"/>)"
        R"(<bpmn:exclusiveGateway id="g"/><bpmn:sequenceFlow id="f" sourceRef="t" targetRef="g"/>)";
    // The lane is the last one in the file, but the others are on it.
    const std::string places =
        MakeShape("t", R"(x="40" y="20" width="60" height="60")", R"(bioc:fill="#ff0000" bioc:stroke="#ff0000")") +
        MakeShape("g", R"(x="150" y="30" width="40" height="40")", R"(color:background-color="#0000ff")") +
        R"(<bpmndi:BPMNEdge bpmnElement="f" bioc:stroke="#000000"><di:waypoint x="100" y="50"/>)"
        R"(<di:waypoint x="150" y="50"/></bpmndi:BPMNEdge>)" +
        MakeShape("l", R"(x="0" y="0" width="200" height="100")", R"(bioc:fill="#00ff00")");
    const Drawing drawing(MakeProcess(things, places));
    EXPECT_EQ(drawing.At(70, 50), kRed);
    EXPECT_EQ(drawing.At(170, 37), kBlue);
    EXPECT_EQ(drawing.At(153, 33), kGreen); // It is no box.
    EXPECT_TRUE(drawing.Has(0, 110, 48, 130, 52));
    EXPECT_EQ(drawing.At(120, 80), kGreen);
    // Without places, nobody knows how to draw it.
    EXPECT_ANY_THROW(Drawing(MakeProcess(things, "")));
}

TEST(ProcessMap, ThingsLookDifferent)
{
    std::vector<std::string> all;
    for (const std::string thing :
         {R"(<bpmn:task id="a"/>)",
          R"(<bpmn:userTask id="a"/>)",
          R"(<bpmn:sendTask id="a"/>)",
          R"(<bpmn:receiveTask id="a"/>)",
          R"(<bpmn:serviceTask id="a"/>)",
          R"(<bpmn:scriptTask id="a"/>)",
          R"(<bpmn:callActivity id="a"/>)",
          R"(<bpmn:startEvent id="a"/>)",
          R"(<bpmn:endEvent id="a"/>)",
          R"(<bpmn:intermediateCatchEvent id="a"><bpmn:timerEventDefinition/></bpmn:intermediateCatchEvent>)",
          R"(<bpmn:intermediateCatchEvent id="a"><bpmn:messageEventDefinition/></bpmn:intermediateCatchEvent>)",
          R"(<bpmn:exclusiveGateway id="a"/>)",
          R"(<bpmn:parallelGateway id="a"/>)",
          R"(<bpmn:inclusiveGateway id="a"/>)",
          R"(<bpmn:dataObjectReference id="a"/>)",
          R"(<bpmn:dataStoreReference id="a"/>)",
          R"(<bpmn:group id="a"/>)",
          R"(<bpmn:textAnnotation id="a"><bpmn:text>about it</bpmn:text></bpmn:textAnnotation>)",
          R"(<bpmn:task id="a" name="name"/>)",
          R"(<bpmn:startEvent id="a" name="name"/>)"})
    {
        all.push_back(MakeProcess(thing, MakeShape("a", R"(x="0" y="0" width="100" height="100")")));
        for (size_t i = 0; i + 1 < all.size(); ++i)
        {
            EXPECT_FALSE(LookTheSame(all.back(), all[i])) << thing;
        }
    }
}

// --- yEd ------------------------------------------------------------------------------------------------------------

static std::string MakeNode(const std::string& id, const std::string& place, const std::string& about,
                            const std::string& kind = "ShapeNode")
{
    return "<node id=\"" + id + "\"><data key=\"d0\"><y:" + kind + "><y:Geometry " + place + "/>" + about +
           "</y:" + kind + "></data></node>";
}

static std::string MakeGraphMl(const std::string& things, const std::string& resources = "")
{
    return R"(<graphml xmlns:y="http://www.yworks.com/xml/graphml"><key for="node" id="d0"/>)"
           R"(<graph edgedefault="directed" id="G">)" +
           things + "</graph><data key=\"d1\"><y:Resources>" + resources + "</y:Resources></data></graphml>";
}

const std::string kPaperNode = MakeNode("paper", R"(x="-50" y="0" width="200" height="100")",
                                        R"(<y:Fill color="#FFFFFF"/><y:BorderStyle hasColor="false"/>)");

TEST(GraphMl, NodesHaveAPlace)
{
    const auto fill = [](const std::string& color) {
        return "<y:Fill color=\"" + color + "\" transparent=\"false\"/><y:BorderStyle hasColor=\"false\"/>";
    };
    const std::string nodes =
        kPaperNode +
        MakeNode("a", R"(x="-30" y="20" width="60" height="60")", fill("#FF0000") + R"(<y:Shape type="ellipse"/>)") +
        MakeNode("b", R"(x="70" y="20" width="60" height="60")", fill("#0000FF"));
    const std::string edge =
        R"(<edge source="a" target="b"><data key="d2"><y:PolyLineEdge><y:Path sx="0" sy="0" tx="0" ty="0"/>)"
        R"(<y:LineStyle color="#00FF00" width="8"/><y:Arrows source="none" target="none"/></y:PolyLineEdge></data></edge>)";
    const Drawing drawing(MakeGraphMl(nodes + edge));
    EXPECT_EQ(drawing.At(50, 50), kRed); // The line only begins outside of it.
    EXPECT_EQ(drawing.At(23, 23), kWhite);
    EXPECT_EQ(drawing.At(150, 50), kBlue);
    EXPECT_EQ(drawing.At(100, 50), kGreen);

    // Colours can have an opacity, and nodes can be in others.
    const std::string group =
        "<node id=\"g\"><data key=\"d0\"><y:ProxyAutoBoundsNode><y:Realizers active=\"1\"><y:GroupNode><y:Geometry "
        "x=\"-50\" "
        "y=\"0\" width=\"200\" height=\"100\"/>" +
        fill("#00FF00") + "</y:GroupNode><y:GroupNode><y:Geometry x=\"-50\" y=\"0\" width=\"200\" height=\"100\"/>" +
        fill("#FF0000") + "</y:GroupNode></y:Realizers></y:ProxyAutoBoundsNode></data><graph id=\"g:\">" +
        MakeNode("g::a", R"(x="0" y="20" width="60" height="60")", fill("#0000FF80")) + "</graph></node>";
    const Drawing inside(MakeGraphMl(group));
    EXPECT_EQ(inside.At(20, 50), kRed);
    EXPECT_EQ(inside.At(80, 50), 0x770088u);
}

TEST(GraphMl, NodesHaveLabelsAndPictures)
{
    const std::string place = R"(x="0" y="0" width="60" height="60")";
    const std::string label = R"(<y:NodeLabel x="5" y="20" width="50" height="18">text</y:NodeLabel>)";
    EXPECT_FALSE(LookTheSame(MakeGraphMl(kPaperNode + MakeNode("a", place, label)),
                             MakeGraphMl(kPaperNode + MakeNode("a", place, ""))));
    const std::string picture =
        "<y:Resource id=\"1\" type=\"java.awt.image.BufferedImage\">" + EncodeBase64(MakePng(kBlue)) + "</y:Resource>";
    const Drawing drawing(MakeGraphMl(
        kPaperNode + MakeNode("a", place, R"(<y:Image alphaImage="true" refid="1"/>)", "ImageNode"), picture));
    EXPECT_EQ(drawing.At(80, 30), kBlue);
}

TEST(GraphMl, SomeOnlyHaveNames)
{
    // They are next to each other instead of all in the same place.
    const std::string place = R"(width="30" height="30")";
    const std::string look = R"(<y:Fill color="#FF0000"/><y:BorderStyle hasColor="false"/>)";
    const Page page(MakeGraphMl(MakeNode("a", place, look) + MakeNode("b", place, look)), 100 * 0.75f + 18);
    EXPECT_EQ(page.At(9 + 15 * 0.75f, 9 + 11), kRed);
    EXPECT_EQ(page.At(9 + 50 * 0.75f, 9 + 11), kWhite);
    EXPECT_EQ(page.At(9 + 85 * 0.75f, 9 + 11), kRed);
    // Those of other programs say even less.
    const std::string other =
        R"(<graphml xmlns="http://graphml.graphdrawing.org/xmlns"><graph><node id="a"/></graph></graphml>)";
    EXPECT_EQ(lc::OpenPreview(*lc::InputStream::Create(ToStream(other).get())), nullptr);
}

} // namespace lctest
