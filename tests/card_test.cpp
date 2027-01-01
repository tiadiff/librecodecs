// Business cards and dates from calendars. Nobody reads the letters here, but everything that is different in one of
// them has to be seen, and the same has to look the same in every way in which it can be written.

#include "pch.h"

#include "image/previews.h"
#include "office/cards.h"
#include "support/made_files.h"
#include "support/printed_page.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

lc::Picture Show(const std::string& file)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), L"card");
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode(400);
}

// The shares are those of its width and height.
uint32_t ColorAt(const lc::Picture& picture, float across, float down)
{
    const auto x = static_cast<size_t>(across * static_cast<float>(picture.width));
    const auto y = static_cast<size_t>(down * static_cast<float>(picture.height));
    const uint8_t* const pixel = &picture.pixels[4 * (y * static_cast<size_t>(picture.width) + x)];
    return static_cast<uint32_t>(pixel[2] << 16 | pixel[1] << 8 | pixel[0]);
}

std::string MakePerson(const std::string& lines)
{
    return "BEGIN:VCARD\r\nVERSION:3.0\r\n" + lines + "END:VCARD\r\n";
}

const std::string kPerson =
    "FN:Anna Rossi\r\nORG:Joinery;Wood\r\nTITLE:Boss\r\nTEL;TYPE=CELL:+39 1\r\nEMAIL:anna@example.org\r\n"
    "ADR;TYPE=HOME:;;Street 1;City;VI;12345;Italy\r\nURL:https://example.org\r\n";

std::string Replaced(std::string text, const std::string& before, const std::string& after)
{
    return text.replace(text.find(before), before.size(), after);
}

TEST(Card, EverythingAboutAPersonIsSeen)
{
    for (const auto& [before, after] :
         std::vector<std::pair<std::string, std::string>>{{"Anna Rossi", "Carlo Bianchi"},
                                                          {"Joinery", "Bakery"},
                                                          {"Wood", "Bread"},
                                                          {"Boss", "Baker"},
                                                          {"+39 1", "+39 2"},
                                                          {"anna@", "carlo@"},
                                                          {"Street 1", "Street 2"},
                                                          {"City", "Town"},
                                                          {"12345", "12346"},
                                                          {"Italy", "France"},
                                                          {"https://example.org", "https://example.net"}})
    {
        EXPECT_FALSE(LookTheSame(MakePerson(Replaced(kPerson, before, after)), MakePerson(kPerson))) << before;
    }
}

TEST(Card, CanBeWrittenInManyWays)
{
    const std::string usual = MakePerson(kPerson);
    for (const auto& [before, after] : std::vector<std::pair<std::string, std::string>>{
             {"FN:Anna Rossi", "N:Rossi;Anna;;;"},    // The last name comes first.
             {"FN:Anna Rossi", "FN:Anna\r\n  Rossi"}, // A long line can be cut.
             {"FN:Anna Rossi", "item1.fn;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:=41nna=20R=\r\nossi"},
             {"TEL;TYPE=CELL:+39 1", "TEL;VALUE=uri:tel:+39 1"},
             {"EMAIL:", "EMAIL;TYPE=\"a:b\":"}, // The colon between quotes says nothing.
         })
    {
        EXPECT_TRUE(LookTheSame(MakePerson(Replaced(kPerson, before, after)), usual)) << after;
    }
    const std::string old = MakePerson(Replaced(kPerson, "FN:Anna Rossi", "FN;CHARSET=ISO-8859-1:Ann\xe0 Rossi"));
    EXPECT_FALSE(LookTheSame(old, usual));
    EXPECT_TRUE(LookTheSame(old, MakePerson(Replaced(kPerson, "Anna Rossi", "Ann\xc3\xa0 Rossi"))));
}

TEST(Card, PeopleCanHaveAPhoto)
{
    const std::string photo = EncodeBase64(MakePng(kRed));
    for (const std::string& line : {"PHOTO;ENCODING=b;TYPE=PNG:" + photo, "PHOTO;PNG;BASE64:\r\n " + photo + "\r\n",
                                    "PHOTO:data:image/png;base64," + photo})
    {
        const lc::Picture card = Show(MakePerson("FN:Anna\r\n" + line + "\r\n"));
        const float middle = 74.0f / 400; // of the circle, which has the same place from both sides
        const float down = 74.0f / 400 * static_cast<float>(card.width) / static_cast<float>(card.height);
        EXPECT_EQ(ColorAt(card, middle, down), kRed) << line.substr(0, 30);
        EXPECT_EQ(ColorAt(card, 0.02f, 0.05f), 0xffffffu);
    }
    EXPECT_NO_THROW(Show(MakePerson("FN:Anna\r\nPHOTO;VALUE=uri:http://far.away/a.png\r\n"))) << "Nobody looks for it.";
}

TEST(Card, SeveralPeopleAreAList)
{
    const std::string one = MakePerson(kPerson);
    const std::string other = MakePerson("FN:Carlo Bianchi\r\nTEL:+39 2\r\n");
    const lc::Picture two = Show(one + other);
    EXPECT_EQ(two.width, 400);
    EXPECT_LT(two.height, 160);
    EXPECT_FALSE(LookTheSame(one + other, one + one));
    std::string many;
    for (int i = 0; i < 300; ++i)
    {
        many += other;
    }
    EXPECT_EQ(Show(many).height, 400) << "It ends somewhere.";
}

std::string MakeDate(const std::string& lines)
{
    return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VTIMEZONE\r\nTZID:Rome\r\nBEGIN:STANDARD\r\nDTSTART:"
           "19701025T030000\r\n"
           "END:STANDARD\r\nEND:VTIMEZONE\r\nBEGIN:VEVENT\r\n" +
           lines + "BEGIN:VALARM\r\nDESCRIPTION:Reminder\r\nEND:VALARM\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
}

const std::string kDate = "SUMMARY:Party\r\nDTSTART;TZID=Rome:20261231T200000\r\nDTEND;TZID=Rome:20261231T233000\r\n"
                          "LOCATION:Square\r\nDESCRIPTION:With music\r\n";

TEST(Card, EverythingAboutADateIsSeen)
{
    const lc::Picture usual = Show(MakeDate(kDate));
    EXPECT_EQ(ColorAt(usual, 0.08f, 0.17f), 0xd13438u) << "the sheet of a calendar";
    for (const auto& [before, after] :
         std::vector<std::pair<std::string, std::string>>{{"Party", "Dinner"},
                                                          {"20261231T200000", "20261230T200000"},
                                                          {"T200000", "T203000"},
                                                          {"T233000", "T234500"},
                                                          {"Square", "Theatre"},
                                                          {"music", "food"},
                                                          {"20261231T200000", "20261231"}})
    {
        EXPECT_FALSE(LookTheSame(MakeDate(Replaced(kDate, before, after)), MakeDate(kDate))) << before;
    }
    EXPECT_TRUE(LookTheSame(MakeDate(Replaced(kDate, "DTSTART;TZID=Rome", "DTSTART")), MakeDate(kDate)));
}

TEST(Card, SeveralDatesAreInOrder)
{
    const std::string first = MakeDate("SUMMARY:One\r\nDTSTART:20260101T100000\r\n");
    const std::string second = MakeDate("SUMMARY:Two\r\nDTSTART:20260102T100000\r\n");
    EXPECT_TRUE(LookTheSame(first + second, second + first));
}

TEST(Card, FilesMayBeDamaged)
{
    const auto isCard = [](const std::string& text) {
        return lc::IsCard({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    };
    EXPECT_TRUE(isCard("\xef\xbb\xbf\r\nbegin:vcard\r\n"));
    EXPECT_FALSE(isCard("BEGIN:SOMETHING\r\n"));
    EXPECT_FALSE(isCard(""));
    EXPECT_THROW(Show("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n"), wil::ResultException) << "There is nothing in it.";
    for (const std::string& file : {MakePerson(kPerson), MakeDate(kDate)})
    {
        for (size_t i = 0; i < file.size(); i += 4)
        {
            for (const char letter : {'\n', ':', ';', '\0'})
            {
                std::string damaged = file;
                damaged[i] = letter;
                for (const std::string& each : {damaged, file.substr(0, i)})
                {
                    try
                    {
                        Show(each);
                    }
                    catch (const wil::ResultException&) // It only has to end.
                    {
                    }
                }
            }
        }
    }
}

} // namespace
} // namespace lctest
