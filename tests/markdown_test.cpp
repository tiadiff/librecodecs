// Texts whose format is written with a few signs. They become a text for a browser, and that is easy to read here.

#include "pch.h"

#include "office/markdown.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

TEST(Markdown, WordsHaveSigns)
{
    const std::pair<std::string, std::string> examples[] = {
        {"one *two* **three** `f<oo` ~~four~~", "<p>one <i>two</i> <b>three</b> <code>f&lt;oo</code> <s>four</s></p>"},
        {"a_name_here and _words_ __more__", "<p>a_name_here and <i>words</i> <b>more</b></p>"},
        {"**a *b* c** 2 * 3 * 4", "<p><b>a <i>b</i> c</b> 2 * 3 * 4</p>"},
        {R"(\*no\* a & b &amp; 1 < 2)", "<p>*no* a &amp; b &amp; 1 &lt; 2</p>"},
        {"[a [b] c](http://x.y) <http://x.y>", "<p><a href=\"x\">a [b] c</a> <a href=\"x\">http://x.y</a></p>"},
        {"![far away](http://x.y/z.png) here", "<p> here</p>"},
        {"[![only a sign](http://x.y/z.svg)](http://x.y)", ""},
        {"one  \ntwo\nthree", "<p>one<br> two three</p>"},
    };
    for (const auto& [text, expected] : examples)
    {
        EXPECT_EQ(lc::FromMarkdown(text), expected);
    }
}

TEST(Markdown, LinesHaveSigns)
{
    const std::pair<std::string, std::string> examples[] = {
        {"# One #\n## Two\n#no", "<h1>One</h1><h2>Two</h2><p>#no</p>"},
        {"One\n===\nTwo\n---\n\n---", "<h1>One</h1><h2>Two</h2><hr>"},
        {"- one\n- two\n  - inside\n\n    more\n- [x] done",
         "<ul><li>one</li><li>two<ul><li>inside<p>more</p></li></ul></li><li>&#9745; done</li></ul>"},
        {"1. one\n2. two\n\ntext", "<ol><li>one</li><li>two</li></ol><p>text</p>"},
        {"> a\n> - b\n\n> [!NOTE]\n> c",
         "<blockquote><p>a</p><ul><li>b</li></ul></blockquote><blockquote><p><b>Note</b></p><p>c</p></blockquote>"},
        {"```cpp\na < b;\n\n# no title\n```\nend", "<pre>a &lt; b;\n\n# no title\n</pre><p>end</p>"},
        {"    a program\n", "<pre>a program\n</pre>"},
        {"| a | b |\n|---|--:|\n| 1 | `x\\|y` |\n\nend",
         "<table border=1 cellspacing=0 cellpadding=5><tr><th align=left>a</th><th align=right>b</th></tr><tr>"
         "<td align=left>1</td><td align=right><code>x\\|y</code></td></tr></table><p>end</p>"},
        {"<div align=center>\n<b>x</b>\n</div>\n\n*y*", "<div align=center>\n<b>x</b>\n</div>\n<p><i>y</i></p>"},
        {"<!--\nA licence\n\n  with <b>empty</b> lines\n-->\n# One\n\ntwo <!-- <b>x</b> -->three",
         "<h1>One</h1><p>two three</p>"},
        {"<!-- one --> *x*\n<!-- two -->\n< [y](z) >\n\n<!-- without an end\n\nx",
         "*x*\n<p>&lt; <a href=\"x\">y</a> &gt;</p>"},
    };
    for (const auto& [text, expected] : examples)
    {
        EXPECT_EQ(lc::FromMarkdown(text), expected);
    }
}

TEST(Markdown, IsShownAsAPage)
{
    const std::string head = "---\ntitle: \"A title\"\ntags: [one]\n---\n";
    EXPECT_TRUE(LookTheSame(head + "text", "# A title\n\ntext", L"a.md"));
    EXPECT_FALSE(LookTheSame("text", "# text", L"a.md"));
    const auto isMarkdown = [](const std::string& text, const wchar_t* name) {
        return lc::IsMarkdown({reinterpret_cast<const uint8_t*>(text.data()), text.size()}, name);
    };
    EXPECT_TRUE(isMarkdown("text", L"README.MD"));
    EXPECT_FALSE(isMarkdown("text", L"readme.txt"));
    EXPECT_FALSE(isMarkdown("\0\1"s, L"a.md")) << "Games have files with this ending as well.";
}

TEST(Markdown, NotebooksHaveProgramsAndPictures)
{
    const std::string file =
        R"({"nbformat": 4, "metadata": {}, "cells": [{"cell_type": "markdown", "source": ["# One\n", "two"]},)"
        R"=({"cell_type": "code", "source": "print(1)", "outputs": [{"output_type": "display_data", "data":)="
        R"({"text/plain": "a", "image/jpeg": ")" +
        EncodeBase64(MakeJpeg(kRed, 200, 100)) + R"("}}]}]})";
    const Page page(file, 595.3f);
    bool hasPicture = false;
    for (float y = 40; y < 400; y += 1)
    {
        const uint32_t color = page.At(100, y);
        hasPicture = hasPicture || (color >> 16 > 0xe0 && (color & 0xffff) < 0x3000);
    }
    EXPECT_TRUE(hasPicture);
    const auto makeNotebook = [](const std::string& cells) {
        return R"({"cells": [)" + cells + R"(], "nbformat": 4, "metadata": {}})";
    };
    EXPECT_FALSE(LookTheSame(makeNotebook(R"({"cell_type": "code", "source": "a"})"),
                             makeNotebook(R"({"cell_type": "markdown", "source": "a"})")));
    EXPECT_TRUE(LookTheSame(makeNotebook(R"({"cell_type": "markdown", "source": "caff\u00e8"})"),
                            makeNotebook("{\"cell_type\": \"markdown\", \"source\": [\"caf\", \"f\xc3\xa8\"]}")));
    EXPECT_TRUE(LookTheSame(R"({"nbformat": 3, "worksheets": [{"cells": [{"cell_type": "code", "input": "a"}]}]})",
                            makeNotebook(R"({"cell_type": "code", "source": "a"})")))
        << "Older ones have other names for the same things.";
}

TEST(Markdown, TextsMayBeStrange)
{
    for (const std::string& text :
         {std::string(5000, '*'), std::string(5000, '>'), std::string(5000, '['), std::string(5000, '`'),
          std::string(5000, '|') + "\n" + std::string(5000, '-') + "|", std::string(500, ' ') + "- a", "- \n- \n"s,
          "***\n**\n*"s, "|\n|-|\n|"s, "```"s, "<"s, "&"s, "[a]("s, "1."s, "<!--"s, "<!-->"s, "a <!--"s, ""s})
    {
        EXPECT_NO_THROW(lc::FromMarkdown(text)) << text.substr(0, 20);
    }
    std::string deep;
    for (int i = 0; i < 300; ++i)
    {
        deep += std::string(static_cast<size_t>(2 * i), ' ') + "- a\n";
    }
    EXPECT_NO_THROW(lc::FromMarkdown(deep));
}

} // namespace
} // namespace lctest
