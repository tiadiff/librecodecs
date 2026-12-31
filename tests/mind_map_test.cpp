// Maps of thoughts. Nobody reads the letters here, but everything that is different in one of them has to be seen.

#include "pch.h"

#include "image/previews.h"
#include "office/mind_map.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

std::string MakeMap(const std::string& topics, const std::string& about = "")
{
    return R"(<map version="1.0.1"><node TEXT="first" )" + about + ">" + topics + "</node></map>";
}

TEST(MindMap, EverythingInItIsSeen)
{
    const std::string usual = MakeMap(R"(<node TEXT="one"><node TEXT="more"/></node><node TEXT="two"/>)");
    for (const std::string& other :
         {MakeMap(R"(<node TEXT="one"><node TEXT="more"/></node><node TEXT="three"/>)"),
          MakeMap(R"(<node TEXT="one"/><node TEXT="more"/><node TEXT="two"/>)"),
          MakeMap(R"(<node TEXT="one"><node TEXT="more"/></node><node TEXT="two" POSITION="left"/>)"),
          MakeMap(R"(<node TEXT="one"><node TEXT="more"/></node><node TEXT="two"><edge COLOR="#ff0000"/></node>)"),
          MakeMap(R"(<node TEXT="one"><node TEXT="more"/></node><node TEXT="two"/>)", R"(COLOR="#00ff00")")})
    {
        EXPECT_FALSE(LookTheSame(other, usual)) << other;
    }
    // Longer texts are written like pages for a browser.
    const std::string words = R"(<node><richcontent TYPE="NODE"><html><head><style>a</style></head><body><p>o<b>ne</b>)"
                              R"(</p></body></html></richcontent><node TEXT="more"/></node><node TEXT="two"/>)";
    EXPECT_TRUE(LookTheSame(MakeMap(words), usual));
}

TEST(MindMap, TopicsHaveAPlace)
{
    const std::string topic = R"(<node TEXT="a" BACKGROUND_COLOR="#ff0000"/>)";
    const std::string left = R"(<node TEXT="a" BACKGROUND_COLOR="#0000ff" POSITION="left"/>)";
    const Page page(MakeMap(topic + left, R"(BACKGROUND_COLOR="#00ff00")"), 100);
    const float middle = page.Height() / 2;
    EXPECT_TRUE(page.Has(kBlue, 0, middle - 3, 33, middle + 3));
    EXPECT_TRUE(page.Has(kGreen, 33, middle - 3, 66, middle + 3));
    EXPECT_TRUE(page.Has(kRed, 66, middle - 3, 100, middle + 3));
}

TEST(MindMap, SomeTopicsAreFolded)
{
    std::string many;
    for (int i = 0; i < 8; ++i)
    {
        many += R"(<node TEXT="topic"/>)";
    }
    const std::string folded = R"(<node TEXT="a" FOLDED="true"><node TEXT="b"/></node>)";
    EXPECT_TRUE(LookTheSame(MakeMap(many + folded), MakeMap(many + R"(<node TEXT="a"/>)")));
    EXPECT_FALSE(LookTheSame(MakeMap(folded), MakeMap(R"(<node TEXT="a"/>)"))) << "Otherwise, there is nothing to see.";
    std::string thousands;
    for (int i = 0; i < 3000; ++i)
    {
        thousands += R"(<node TEXT="topic"><node TEXT="more"/></node>)";
    }
    EXPECT_TRUE(LookTheSame(MakeMap(thousands), MakeMap(thousands + many)));
}

TEST(MindMap, CanBeAList)
{
    const auto makeList = [](const std::string& items, const std::string& title = "List") {
        return R"(<?xml version="1.0"?><opml version="2.0"><head><title>)" + title + "</title></head><body>" + items +
               "</body></opml>";
    };
    const std::string usual = makeList(R"(<outline text="one"><outline text="two"/></outline>)");
    EXPECT_FALSE(LookTheSame(makeList(R"(<outline text="one"/><outline text="two"/>)"), usual));
    EXPECT_FALSE(LookTheSame(makeList(R"(<outline text="one"><outline text="two"/></outline>)", "Other"), usual));
    EXPECT_TRUE(
        LookTheSame(makeList(R"(<outline title="one"><outline text="&lt;b&gt;two&lt;/b&gt;"/></outline>)"), usual));
}

TEST(MindMap, OtherTextsAreNone)
{
    const auto isMap = [](const std::string& text) {
        return lc::IsMindMap({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    };
    EXPECT_TRUE(isMap(MakeMap("")));
    EXPECT_FALSE(isMap("<html></html>"));
    EXPECT_FALSE(isMap("#import <Foundation/Foundation.h>")) << "Programs for a Mac have the same ending.";
    std::string deep;
    for (int i = 0; i < 5000; ++i)
    {
        deep += R"(<node TEXT="a">)";
    }
    try
    {
        LookTheSame(MakeMap(deep), MakeMap(deep));
    }
    catch (const wil::ResultException&) // It only has to end.
    {
    }
}

} // namespace
} // namespace lctest
