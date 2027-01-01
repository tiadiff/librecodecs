// Letters from a mailbox, and what is written for a browser in them. The tests write small ones, in which everything
// has a colour, so that a pixel tells whether it is at the right place. All lengths are points.

#include "pch.h"

#include "image/previews.h"
#include "office/mail.h"
#include "office/web_page.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

// --- What is written for a browser ----------------------------------------------------------------------------------

// Draws it on a page that is 200 points wide, and says which colour is somewhere.
class Web
{
public:
    explicit Web(const std::string& text)
    {
        const std::vector<lc::Block> blocks = lc::ReadWebPage({.text = text, .width = 200, .find = FindRed});
        lc::PrintedPage page(200, 200);
        lc::Typesetter typesetter;
        lc::Flow flow(typesetter, {0, 0, 200, 200}, {0, 0, 200, 200}, 0, 200);
        flow.Put(blocks);
        flow.Draw(page, 0, 0);
        m_picture = page.Decode(800);
    }

    uint32_t At(float x, float y) const
    {
        const auto column = static_cast<size_t>(x * 4);
        const auto row = static_cast<size_t>(y * 4);
        const uint8_t* const pixel = &m_picture.pixels[4 * (row * static_cast<size_t>(m_picture.width) + column)];
        return static_cast<uint32_t>(pixel[2] << 16 | pixel[1] << 8 | pixel[0]);
    }

    // How far down the first line goes in which there is something of this colour. -1 if there is none.
    float Find(uint32_t color, float x) const
    {
        for (float y = 0; y < 200; y += 0.25f)
        {
            if (At(x, y) == color)
            {
                return y;
            }
        }
        return -1;
    }

private:
    static std::shared_ptr<const lc::Picture> FindRed(std::string_view address)
    {
        if (address != "cid:red")
        {
            return nullptr;
        }
        return std::make_shared<lc::Picture>(
            lc::Picture{.width = 1, .height = 1, .pixels = std::vector<uint8_t>{0, 0, 255, 255}});
    }

    lc::Picture m_picture;
};

TEST(WebPage, ParagraphsHaveASpaceBetweenThem)
{
    const Web page(
        R"(<body><p style="margin:0;background:#ff0000">one</p>)"
        R"=(<p style="margin-top:20pt;background-color:rgb(0, 255, 0)">two<div style="background:blue">three</div>)=");
    EXPECT_EQ(page.At(150, 2), kRed);
    const float second = page.Find(kGreen, 150);
    const float third = page.Find(kBlue, 150);
    EXPECT_EQ(page.At(150, second - 2), kWhite);
    EXPECT_GT(second, 30);
    EXPECT_GT(third - second, 20) << "Nobody has said how much space is below the second one, so it is a usual one.";
    EXPECT_LT(third - second, 40);
}

TEST(WebPage, LooksComeFromTheBeginning)
{
    const Web page(
        R"(<html><head><title>no</title><style>/* a remark */ .other, div.wide { background: #f00 } )"
        R"(@media print { div { background: #000 } } #one { background: #00f } p span { background: #000 } </style>)"
        R"(</head><body><div class="wide">a</div><div id="one" class="wide">b</div><div CLASS='x other'>c</div>)"
        R"(<div class=wide style="background: #0f0">d</div><div>e</div></body></html>)");
    const float line = page.Find(kBlue, 150);
    ASSERT_GT(line, 5);
    EXPECT_EQ(page.At(150, line / 2), kRed);
    EXPECT_EQ(page.At(150, line * 1.5f), kBlue);
    EXPECT_EQ(page.At(150, line * 2.5f), kRed);
    EXPECT_EQ(page.At(150, line * 3.5f), kGreen);
    EXPECT_EQ(page.At(150, line * 4.5f), kWhite);
}

TEST(WebPage, TablesHaveCells)
{
    const std::string cell = "<td bgcolor=";
    const Web page("<table width=200pt cellpadding=0 align=center><tr height=20>" + cell + "#ff0000 width=25%>&nbsp;" +
                   cell + "#00ff00>&nbsp;<tr>" + cell + "#0000ff rowspan=2>&nbsp;</td>" + cell +
                   "#ffff00>&nbsp;</td></tr><tr><td>&nbsp;</table>");
    EXPECT_EQ(page.At(25, 5), kRed);
    EXPECT_EQ(page.At(55, 5), kGreen);
    EXPECT_EQ(page.At(195, 5), kGreen);
    const float second = page.Find(kBlue, 25);
    EXPECT_NEAR(second, 15, 1.5f);
    EXPECT_EQ(page.At(150, second + 5), kYellow);
    EXPECT_EQ(page.At(150, second + 20), kWhite);
    EXPECT_EQ(page.At(25, second + 20), kBlue) << "It covers two rows.";
}

TEST(WebPage, PicturesCanBeFarAway)
{
    const Web page(R"(<div><img src="cid:red" width="80" height="40"></div><div><img src="http://far.away/a.png" )"
                   R"(width="80" height="40"></div><div style="background:#00f"><img src="http://far.away/count.gif" )"
                   R"(width=1 height=1>text</div>)");
    EXPECT_EQ(page.At(30, 15), kRed);
    EXPECT_EQ(page.At(70, 15), kWhite);
    EXPECT_EQ(page.At(30, 50), 0xe4e4e4u) << "Nobody looks for it, but there is its place.";
    EXPECT_NEAR(page.Find(kBlue, 150), 60, 1) << "The last one only counts who reads the letter.";
}

TEST(WebPage, SomeThingsAreNotSeen)
{
    const Web page("<!-- <div style='background:#f00'>a</div> --><script>if (a < b) document.write('<div>')</script>"
                   "<div style='display:none;background:#f00'>b</div><div style='background:#0f0'>c</div>");
    EXPECT_EQ(page.At(150, 5), kGreen);
    EXPECT_EQ(page.Find(kRed, 150), -1);
}

TEST(WebPage, LettersCanHaveNames)
{
    EXPECT_EQ(lc::FromHtml("caff&egrave; &amp; t&#232; &lt;3 AT&T &nbsp;&euro;5 so&shy;so"),
              L"caff\u00e8 & t\u00e8 <3 AT&T \u00a0\u20ac5 soso");
}

TEST(WebPage, TextsMayBeDamaged)
{
    const auto lay = [](const std::string& text) {
        const std::vector<lc::Block> blocks = lc::ReadWebPage({.text = text, .width = 200});
        lc::Typesetter typesetter;
        lc::Flow(typesetter, 200, 1000).Put(blocks);
    };
    const std::string whole =
        R"(<style>p.a{color:red;background:url("a;b")}</style><table border=1><tr><td colspan="2">)"
        R"(<ul><li><p>one<li>two</ul><td><img src=cid:red width=9 height=9></table>&eacute;)";
    for (size_t i = 0; i < whole.size(); ++i)
    {
        for (const char letter : {'<', '>', '"', '\0', '9', ';'})
        {
            std::string damaged = whole;
            damaged[i] = letter;
            EXPECT_NO_THROW(lay(damaged)) << damaged;
        }
        EXPECT_NO_THROW(lay(whole.substr(0, i)));
    }
    std::string deep;
    for (int i = 0; i < 5000; ++i)
    {
        deep += "<table><tr><td><div>";
    }
    EXPECT_NO_THROW(lay(deep + "text"));
}

// --- Letters --------------------------------------------------------------------------------------------------------

constexpr float kPaper = 595.3f; // how wide it is

const std::string kHead =
    "From: =?utf-8?Q?Andr=C3=A9?= Rossi <andre@example.org>\r\nTo: \"Bianchi, Anna\" <anna@example.org>,\r\n"
    " carlo@example.org\r\nSubject: Hello\r\nDate: Thu, 31 Dec 2026 06:10:11 +0100\r\n"
    "MIME-Version: 1.0\r\n";

constexpr const wchar_t* kName = L"letter.eml";

TEST(Mail, HasTextsAndPictures)
{
    const std::string web = R"(<div style="background:#0000ff">text</div><img src="cid:a@b" width="400" height="100">)";
    const std::string picture =
        "Content-Type: image/png; name=\"a.png\"\r\nContent-ID: <a@b>\r\nContent-Transfer-Encoding: base64\r\n\r\n" +
        EncodeBase64(MakePng(kRed)) + "\r\n";
    const std::string file =
        kHead +
        "Content-Type: multipart/related;\r\n boundary=\"two words\"\r\n\r\nremark\r\n--two words\r\n"
        "Content-Type: multipart/alternative; boundary=in\r\n\r\n--in\r\n"
        "Content-Type: text/plain\r\n\r\nnobody sees this\r\n--in\r\n"
        "Content-Type: text/html; charset=utf-8\r\nContent-Transfer-Encoding: base64\r\n\r\n" +
        EncodeBase64(web) + "\r\n--in--\r\n--two words\r\n" + picture + "--two words--\r\n";
    const Page page(file, kPaper);
    EXPECT_TRUE(page.Has(kBlue, 300, 100, 500, 200));
    EXPECT_TRUE(page.Has(kRed, 300, 100, 340, 300));
    EXPECT_FALSE(page.Has(kRed, 360, 100, 500, 300)) << "It is 400 pixels wide.";
}

TEST(Mail, EverythingInItIsSeen)
{
    const std::string text = "Content-Type: text/plain; charset=\"iso-8859-1\"\r\n";
    const std::string usual = kHead + text + "\r\ncaff\xe8 = 1\r\n";
    const auto isTheSameWith = [&](const std::string& before, const std::string& after) {
        std::string changed = usual;
        changed.replace(changed.find(before), before.size(), after);
        return LookTheSame(changed, usual, kName);
    };
    for (const auto& [before, after] : std::vector<std::pair<std::string, std::string>>{{"Hello", "Goodbye"},
                                                                                        {"Rossi", "Verdi"},
                                                                                        {"andre@", "other@"},
                                                                                        {"Bianchi, Anna", "Neri"},
                                                                                        {"31 Dec", "30 Dec"},
                                                                                        {"caff", "the"}})
    {
        EXPECT_FALSE(isTheSameWith(before, after)) << before;
    }
    // The same letters in other ways
    EXPECT_TRUE(isTheSameWith("Subject: Hello", "Subject: =?iso-8859-1?B?SGVs?=\r\n =?iso-8859-1?B?bG8=?="));
    EXPECT_TRUE(isTheSameWith("=?utf-8?Q?Andr=C3=A9?=", "=?utf-8?Q?Andr=C3?= =?utf-8?Q?=A9?=")) << "cut in two";
    EXPECT_TRUE(isTheSameWith(text + "\r\ncaff\xe8 = 1",
                              "Content-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: "
                              "quoted-printable\r\n\r\nca=\r\nff=C3=A8 =3D 1"));
    EXPECT_TRUE(isTheSameWith("Date: Thu, 31 Dec 2026 06:10:11 +0100", "Date: 31 dec 26 06:10 GMT"));
    EXPECT_TRUE(isTheSameWith("From: ", "From somebody Thu Dec 31 06:10:11 2026\r\nFrom: ")) << "from a mailbox";
}

TEST(Mail, FilesInItHaveAName)
{
    const auto makeWith = [](const std::string& disposition) {
        return kHead +
               "Content-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\n\r\ntext\r\n--b\r\nContent-Type: "
               "application/pdf\r\nContent-Disposition: attachment" +
               disposition + "\r\n\r\n%PDF\r\n--b--";
    };
    const std::string usual = makeWith("; filename=\"caff\xc3\xa8 1.pdf\"");
    EXPECT_FALSE(LookTheSame(makeWith(""), usual, kName));
    EXPECT_TRUE(LookTheSame(makeWith("; filename*=UTF-8''caff%C3%A8%201.pdf"), usual, kName));
    EXPECT_TRUE(LookTheSame(makeWith(";\r\n\tfilename=\"=?utf-8?B?Y2FmZsOoIDEucGRm?=\""), usual, kName));
}

TEST(Mail, BrowsersStorePagesLikeLetters)
{
    // Some programs give the page a name, as if it had come along with something else.
    for (const std::string& name : {""s, "Content-Disposition: inline;\r\n\tfilename=\"page.html\"\r\n"s})
    {
        const std::string file =
            "From: <Saved by Blink>\r\nSnapshot-Content-Location: https://example.org/\r\nSubject: Page\r\n"
            "MIME-Version: 1.0\r\nContent-Type: multipart/related; boundary=b--\r\n\r\n--b--\r\n" +
            name +
            "Content-Type: text/html\r\nContent-Location: https://example.org/\r\n\r\n"
            "<body><nav style=\"background:#ff0000\">other pages</nav><main><div "
            "style=\"background:#0000ff\">text</div>"
            "<img src=\"https://example.org/a.png\" width=400 height=100></main></body>\r\n--b--\r\n"
            "Content-Type: image/png\r\nContent-Location: https://example.org/a.png\r\n"
            "Content-Transfer-Encoding: base64\r\n\r\n" +
            EncodeBase64(MakePng(kGreen)) + "\r\n--b----\r\n";
        const Page page(file, kPaper);
        EXPECT_TRUE(page.Has(kBlue, 300, 40, 500, 60)) << "It begins with the page, and nobody has sent it.";
        EXPECT_TRUE(page.Has(kGreen, 300, 60, 340, 160)) << name;
        EXPECT_FALSE(page.Has(kRed, 40, 40, 500, 200)) << name;
    }
    const auto makeLetter = [](const std::string& about) {
        return kHead +
               "Content-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\n\r\ntext\r\n--b\r\nContent-Type: "
               "text/html\r\n" +
               about + "\r\n<div style=\"background:#ff0000\">text</div>\r\n--b--";
    };
    EXPECT_FALSE(
        Page(makeLetter("Content-Disposition: inline; filename=a.html\r\n"), kPaper).Has(kRed, 40, 40, 500, 200))
        << "This one has really come along with a letter.";
    EXPECT_TRUE(Page(makeLetter(""), kPaper).Has(kRed, 40, 40, 500, 300));
}

TEST(Mail, ProgramsAddNotes)
{
    const std::string letter = kHead + "Content-Type: text/plain\r\n\r\ntext\r\n";
    const std::string noted = std::to_string(letter.size()) + "      \n" + letter + "<?xml version=\"1.0\"?><plist/>";
    EXPECT_TRUE(LookTheSame(noted, letter, L"1.emlx"));
}

TEST(Mail, OutlookStoresTheSame)
{
    const auto wide = [](const std::wstring& text) {
        return std::string(reinterpret_cast<const char*>(text.data()), 2 * text.size());
    };
    const std::string page =
        R"(<html><meta charset="utf-8"><div style="background:#0000ff">text</div><img src="cid:one" )"
        R"(width=400 height=100></html>)";
    const std::string file = MakeStorage({
        {"__properties_version1.0", std::string(32, '\0')},
        {"__substg1.0_0037001F", wide(L"Hello")},
        {"__substg1.0_0C1A001E", "Rossi"},
        {"__substg1.0_10130102", page},
        {"__attach_version1.0_#00000000/__substg1.0_3712001F", wide(L"one")},
        {"__attach_version1.0_#00000000/__substg1.0_3707001F", wide(L"one.png")},
        {"__attach_version1.0_#00000000/__substg1.0_37010102", MakePng(kRed)},
    });
    const Page shown(file, kPaper);
    EXPECT_TRUE(shown.Has(kBlue, 300, 100, 500, 200));
    EXPECT_TRUE(shown.Has(kRed, 300, 100, 340, 300));
    EXPECT_FALSE(shown.Has(kRed, 360, 100, 500, 300));
}

TEST(Mail, OtherTextsAreNone)
{
    const auto isMail = [](const std::string& text, const wchar_t* name) {
        return lc::IsMail({reinterpret_cast<const uint8_t*>(text.data()), text.size()}, name);
    };
    EXPECT_TRUE(isMail(kHead, L"letter.txt"));
    EXPECT_TRUE(isMail("X-Something: 1\r\n\r\ntext", L"LETTER.EML"));
    EXPECT_FALSE(isMail("X-Something: 1\r\n\r\ntext", L"letter.txt"));
    EXPECT_FALSE(isMail("Shopping list:\n- bread", L"list.eml"));
    EXPECT_FALSE(isMail("From: here\nwe go\nTo: there\nDate: today\nSubject: way", nullptr));
    EXPECT_FALSE(isMail("", L"empty.eml"));
}

TEST(Mail, LettersMayBeDamaged)
{
    const std::string file = kHead +
                             "Content-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\nContent-Type: text/html\r\n"
                             "Content-Transfer-Encoding: quoted-printable\r\n\r\n<b>=C3=A8</b>\r\n--b--";
    for (size_t i = 0; i < file.size(); i += 5)
    {
        for (const char letter : {'\n', '"', '\0'})
        {
            std::string damaged = file;
            damaged[i] = letter;
            for (const std::string& each : {damaged, file.substr(0, i)})
            {
                try
                {
                    if (const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(each).get()), kName))
                    {
                        reader->Decode(1000);
                    }
                }
                catch (const wil::ResultException&) // It only has to end.
                {
                }
            }
        }
    }
}

} // namespace
} // namespace lctest
