// Electronic invoices. Nobody reads the letters here, but the same invoice has to look the same in every format, and
// everything that is different in it has to be seen.

#include "pch.h"

#include "image/open_picture.h"
#include "image/previews.h"
#include "office/invoice.h"
#include "support/made_files.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

using namespace std::string_literals;

using Pixels = std::vector<uint8_t>;

Pixels Show(const std::string& file)
{
    const auto reader = lc::OpenPreview(*lc::InputStream::Create(ToStream(file).get()), L"invoice.xml");
    THROW_HR_IF_NULL(E_FAIL, reader);
    return reader->Decode(800).pixels;
}

// What can be different in one of them
struct Content
{
    std::string number = "147";
    std::string date = "2026-12-18";
    std::string seller = "Joinery";
    std::string buyer = "Hotel";
    std::string goods = "Table";
    std::string quantity = "6.00";
    std::string price = "480.00";
    std::string total = "3513.60";
    std::string kind = "380";
    std::string country = "DE";
};

std::string MakeUbl(const Content& content)
{
    const auto makeParty = [&](const std::string& name) {
        return "<cac:Party><cac:PartyName><cbc:Name>other</cbc:Name></cac:PartyName><cac:PostalAddress>"
               "<cbc:StreetName>Street 1</cbc:StreetName><cbc:CityName>City</cbc:CityName>"
               "<cbc:PostalZone>12345</cbc:PostalZone><cac:Country><cbc:IdentificationCode>" +
               content.country +
               "</cbc:IdentificationCode></cac:Country></cac:PostalAddress><cac:PartyTaxScheme>"
               "<cbc:CompanyID>DE123</cbc:CompanyID></cac:PartyTaxScheme><cac:PartyLegalEntity>"
               "<cbc:RegistrationName>" +
               name + "</cbc:RegistrationName></cac:PartyLegalEntity></cac:Party>";
    };
    return R"(<?xml version="1.0" encoding="UTF-8"?><!-- <other> --><ubl:Invoice )"
           R"(xmlns:ubl="urn:oasis:names:specification:ubl:schema:xsd:Invoice-2"><cbc:ID>)" +
           content.number + "</cbc:ID><cbc:IssueDate>" + content.date +
           "</cbc:IssueDate><cbc:DueDate>2027-01-31</cbc:DueDate><cbc:InvoiceTypeCode>" + content.kind +
           "</cbc:InvoiceTypeCode><cbc:Note>Thanks</cbc:Note><cbc:DocumentCurrencyCode>EUR</cbc:DocumentCurrencyCode>"
           "<cac:AccountingSupplierParty>" +
           makeParty(content.seller) + "</cac:AccountingSupplierParty><cac:AccountingCustomerParty>" +
           makeParty(content.buyer) +
           "</cac:AccountingCustomerParty><cac:PaymentMeans><cac:PayeeFinancialAccount><cbc:ID>DE75</cbc:ID>"
           "</cac:PayeeFinancialAccount></cac:PaymentMeans><cac:TaxTotal><cbc:TaxAmount>633.60</cbc:TaxAmount>"
           "<cac:TaxSubtotal><cbc:TaxAmount>633.60</cbc:TaxAmount><cac:TaxCategory><cbc:Percent>22</cbc:Percent>"
           "</cac:TaxCategory></cac:TaxSubtotal></cac:TaxTotal><cac:LegalMonetaryTotal>"
           "<cbc:TaxExclusiveAmount>2880.00</cbc:TaxExclusiveAmount><cbc:TaxInclusiveAmount>" +
           content.total + "</cbc:TaxInclusiveAmount></cac:LegalMonetaryTotal><cac:InvoiceLine><cbc:InvoicedQuantity>" +
           content.quantity +
           "</cbc:InvoicedQuantity><cbc:LineExtensionAmount>2880.00</cbc:LineExtensionAmount><cac:Item><cbc:Name>" +
           content.goods +
           "</cbc:Name><cac:ClassifiedTaxCategory><cbc:Percent>22</cbc:Percent></cac:ClassifiedTaxCategory></cac:Item>"
           "<cac:Price><cbc:PriceAmount>" +
           content.price + "</cbc:PriceAmount></cac:Price></cac:InvoiceLine></ubl:Invoice>";
}

std::string MakeCii(const Content& content)
{
    const auto makeParty = [&](const std::string& element, const std::string& name) {
        return "<ram:" + element + "><ram:Name>" + name +
               "</ram:Name><ram:PostalTradeAddress><ram:PostcodeCode>12345</ram:PostcodeCode>"
               "<ram:LineOne>Street 1</ram:LineOne><ram:CityName>City</ram:CityName><ram:CountryID>" +
               content.country +
               "</ram:CountryID></ram:PostalTradeAddress><ram:SpecifiedTaxRegistration><ram:ID>DE123</ram:ID>"
               "</ram:SpecifiedTaxRegistration></ram:" +
               element + ">";
    };
    std::string date = content.date;
    std::erase(date, '-');
    return R"(<rsm:CrossIndustryInvoice xmlns:rsm="urn:un:unece"><rsm:ExchangedDocument><ram:ID>)" + content.number +
           "</ram:ID><ram:TypeCode>" + content.kind +
           R"(</ram:TypeCode><ram:IssueDateTime><udt:DateTimeString format="102">)" + date +
           "</udt:DateTimeString></ram:IssueDateTime><ram:IncludedNote><ram:Content>Thanks</ram:Content>"
           "</ram:IncludedNote></rsm:ExchangedDocument><rsm:SupplyChainTradeTransaction>"
           "<ram:IncludedSupplyChainTradeLineItem><ram:SpecifiedTradeProduct><ram:Name>" +
           content.goods +
           "</ram:Name></ram:SpecifiedTradeProduct><ram:SpecifiedLineTradeAgreement><ram:NetPriceProductTradePrice>"
           "<ram:ChargeAmount>" +
           content.price +
           "</ram:ChargeAmount></ram:NetPriceProductTradePrice></ram:SpecifiedLineTradeAgreement>"
           "<ram:SpecifiedLineTradeDelivery><ram:BilledQuantity>" +
           content.quantity +
           "</ram:BilledQuantity></ram:SpecifiedLineTradeDelivery><ram:SpecifiedLineTradeSettlement>"
           "<ram:ApplicableTradeTax><ram:RateApplicablePercent>22</ram:RateApplicablePercent></ram:ApplicableTradeTax>"
           "<ram:SpecifiedTradeSettlementLineMonetarySummation><ram:LineTotalAmount>2880.00</ram:LineTotalAmount>"
           "</ram:SpecifiedTradeSettlementLineMonetarySummation></ram:SpecifiedLineTradeSettlement>"
           "</ram:IncludedSupplyChainTradeLineItem><ram:ApplicableHeaderTradeAgreement>" +
           makeParty("SellerTradeParty", content.seller) + makeParty("BuyerTradeParty", content.buyer) +
           "</ram:ApplicableHeaderTradeAgreement><ram:ApplicableHeaderTradeSettlement>"
           "<ram:InvoiceCurrencyCode>EUR</ram:InvoiceCurrencyCode><ram:SpecifiedTradeSettlementPaymentMeans>"
           "<ram:PayeePartyCreditorFinancialAccount><ram:IBANID>DE75</ram:IBANID>"
           "</ram:PayeePartyCreditorFinancialAccount></ram:SpecifiedTradeSettlementPaymentMeans>"
           "<ram:ApplicableTradeTax><ram:CalculatedAmount>633.60</ram:CalculatedAmount>"
           "<ram:RateApplicablePercent>22</ram:RateApplicablePercent></ram:ApplicableTradeTax>"
           "<ram:SpecifiedTradePaymentTerms><ram:DueDateDateTime><udt:DateTimeString>20270131</udt:DateTimeString>"
           "</ram:DueDateDateTime></ram:SpecifiedTradePaymentTerms>"
           "<ram:SpecifiedTradeSettlementHeaderMonetarySummation>"
           "<ram:TaxBasisTotalAmount>2880.00</ram:TaxBasisTotalAmount><ram:GrandTotalAmount>" +
           content.total +
           "</ram:GrandTotalAmount></ram:SpecifiedTradeSettlementHeaderMonetarySummation>"
           "</ram:ApplicableHeaderTradeSettlement></rsm:SupplyChainTradeTransaction></rsm:CrossIndustryInvoice>";
}

std::string MakeItalian(const Content& content)
{
    const auto makeParty = [](const std::string& element, const std::string& name) {
        return "<" + element +
               "><DatiAnagrafici><IdFiscaleIVA><IdPaese>IT</IdPaese><IdCodice>123</IdCodice></IdFiscaleIVA><Anagrafica>"
               "<Denominazione>" +
               name +
               "</Denominazione></Anagrafica></DatiAnagrafici><Sede><Indirizzo>Via</Indirizzo><CAP>12345</CAP>"
               "<Comune>City</Comune></Sede></" +
               element + ">";
    };
    return R"(<p:FatturaElettronica versione="FPR12"><FatturaElettronicaHeader>)" +
           makeParty("CedentePrestatore", content.seller) + makeParty("CessionarioCommittente", content.buyer) +
           "</FatturaElettronicaHeader><FatturaElettronicaBody><DatiGenerali><DatiGeneraliDocumento><TipoDocumento>" +
           (content.kind == "381" ? "TD04" : "TD01") + "</TipoDocumento><Divisa>EUR</Divisa><Data>" + content.date +
           "</Data><Numero>" + content.number + "</Numero><ImportoTotaleDocumento>" + content.total +
           "</ImportoTotaleDocumento></DatiGeneraliDocumento></DatiGenerali><DatiBeniServizi><DettaglioLinee>"
           "<Descrizione>" +
           content.goods + "</Descrizione><Quantita>" + content.quantity + "</Quantita><PrezzoUnitario>" +
           content.price +
           "</PrezzoUnitario><PrezzoTotale>2880.00</PrezzoTotale><AliquotaIVA>22.00</AliquotaIVA></DettaglioLinee>"
           "<DatiRiepilogo><AliquotaIVA>22.00</AliquotaIVA><ImponibileImporto>2880.00</ImponibileImporto>"
           "<Imposta>633.60</Imposta></DatiRiepilogo></DatiBeniServizi></FatturaElettronicaBody></"
           "p:FatturaElettronica>";
}

TEST(Invoice, LooksTheSameInBothFormatsOfEurope)
{
    EXPECT_EQ(Show(MakeUbl({})), Show(MakeCii({})));
    const Content other = {.number = "9", .date = "2025-01-02", .seller = "Bakery", .goods = "Bread", .total = "3"};
    EXPECT_EQ(Show(MakeUbl(other)), Show(MakeCii(other)));
}

TEST(Invoice, EverythingInItIsSeen)
{
    const Content others[] = {{.number = "148"},   {.date = "2026-12-19"}, {.seller = "Bakery"},
                              {.buyer = "Inn"},    {.goods = "Chair"},     {.quantity = "7.00"},
                              {.price = "481.00"}, {.total = "3513.61"},   {.kind = "381"}};
    for (const auto make : {MakeUbl, MakeCii, MakeItalian})
    {
        const Pixels usual = Show(make({}));
        for (const Content& other : others)
        {
            EXPECT_NE(Show(make(other)), usual) << (&other - others);
        }
    }
    EXPECT_NE(Show(MakeUbl({.country = "FR"})), Show(MakeUbl({}))) << "It is in the language of the seller.";
}

TEST(Invoice, TheSumIsSeenAfterManyPositions)
{
    const auto makeLong = [](const std::string& total) {
        std::string file = MakeUbl({.total = total});
        const size_t begin = file.find("<cac:InvoiceLine>");
        const std::string line = file.substr(begin, file.find("</ubl:Invoice>") - begin);
        for (int i = 0; i < 80; ++i)
        {
            file.insert(begin, line);
        }
        return file;
    };
    EXPECT_NE(Show(makeLong("1.00")), Show(makeLong("2.00")));
}

TEST(Invoice, SomeBeginWithALicence)
{
    const std::string remark = "<!-- " + std::string(5000, 'x') + " <other> -->\n";
    EXPECT_EQ(Show("<?xml version='1.0'?>" + remark + MakeCii({})), Show(MakeCii({})));
    const auto isPicture = [](const std::string& text) {
        return lc::FindPictureFormat(*lc::InputStream::Create(ToStream(text).get())) != nullptr;
    };
    EXPECT_FALSE(isPicture("<?xml version='1.0'?>" + remark + MakeCii({}))) << "Drawings can begin in the same way.";
    EXPECT_TRUE(isPicture("<?xml version='1.0'?>" + remark + "<svg xmlns='http://www.w3.org/2000/svg'/>"));
}

TEST(Invoice, OthersAreNone)
{
    const auto isInvoice = [](const std::string& text) {
        return lc::IsInvoice({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    };
    EXPECT_TRUE(isInvoice(MakeItalian({})));
    EXPECT_TRUE(isInvoice("\xef\xbb\xbf" + MakeUbl({})));
    EXPECT_FALSE(isInvoice("<Invoice><Number>1</Number></Invoice>")) << "Everybody can call something like this.";
    EXPECT_FALSE(isInvoice("<html><!-- <FatturaElettronica> --></html>"));
    EXPECT_FALSE(isInvoice("FatturaElettronica"));
    EXPECT_FALSE(isInvoice(""));
    EXPECT_THROW(Show("<FatturaElettronica/>"), wil::ResultException) << "There is nothing in it.";
}

} // namespace
} // namespace lctest
