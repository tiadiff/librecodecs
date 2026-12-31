#include "pch.h"

#include "office/invoice.h"
#include "common/xml.h"
#include "office/flow.h"
#include "office/number_format.h"

#include <charconv>
#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

// What is written beside the numbers, in the language of who has written the invoice
struct Words
{
    std::string_view countries;
    const wchar_t* invoice;
    const wchar_t* creditNote;
    const wchar_t* debitNote;
    const wchar_t* customer;
    const wchar_t* number;
    const wchar_t* description;
    const wchar_t* quantity;
    const wchar_t* price;
    const wchar_t* tax;
    const wchar_t* amount;
    const wchar_t* net;
    const wchar_t* total;
    const wchar_t* due;
};

constexpr Words kEnglish = {"",        L"Invoice",     L"Credit note", L"Debit note", L"Customer",
                            L"No.",    L"Description", L"Quantity",    L"Price",      L"VAT",
                            L"Amount", L"Net total",   L"Total",       L"Due"};
constexpr Words kOthers[] = {
    {"IT SM", L"Fattura", L"Nota di credito", L"Nota di debito", L"Cliente", L"N.", L"Descrizione", L"Quantit\u00e0",
     L"Prezzo", L"IVA", L"Importo", L"Imponibile", L"Totale", L"Scadenza"},
    {"DE AT", L"Rechnung", L"Gutschrift", L"Belastung", L"Kunde", L"Nr.", L"Beschreibung", L"Menge", L"Preis", L"USt.",
     L"Betrag", L"Nettobetrag", L"Gesamtbetrag", L"F\u00e4llig"},
    {"FR", L"Facture", L"Avoir", L"Note de d\u00e9bit", L"Client", L"N\u00b0", L"D\u00e9signation", L"Quantit\u00e9",
     L"Prix", L"TVA", L"Montant", L"Total HT", L"Total TTC", L"\u00c9ch\u00e9ance"},
    {"ES", L"Factura", L"Nota de cr\u00e9dito", L"Nota de d\u00e9bito", L"Cliente", L"N.\u00ba", L"Descripci\u00f3n",
     L"Cantidad", L"Precio", L"IVA", L"Importe", L"Base imponible", L"Total", L"Vencimiento"},
    {"NL", L"Factuur", L"Creditnota", L"Debetnota", L"Klant", L"Nr.", L"Omschrijving", L"Aantal", L"Prijs", L"Btw",
     L"Bedrag", L"Subtotaal", L"Totaal", L"Vervaldatum"},
};

struct Party
{
    std::wstring name;
    std::vector<std::wstring> lines;
    std::string country;
};

struct Position
{
    std::wstring text;
    std::optional<double> quantity;
    std::optional<double> price;
    std::optional<double> tax; // in percent
    std::optional<double> amount;
};

struct Tax
{
    std::optional<double> share; // in percent
    double amount = 0;
};

enum class Kind : uint8_t
{
    Invoice,
    CreditNote,
    DebitNote,
};

struct Invoice
{
    Kind kind = Kind::Invoice;
    std::wstring number;
    std::string date;
    std::wstring currency = L"EUR";
    Party seller;
    Party buyer;
    std::vector<std::wstring> remarks;
    std::vector<Position> positions;
    std::optional<double> net;
    std::vector<Tax> taxes;
    std::optional<double> total;
    std::string due; // until when
    std::wstring account;
};

// --- Reading --------------------------------------------------------------------------------------------------------

constexpr size_t kMostPositions = 100; // More are not on a page.

// An element farther inside, such as "Party/PartyName/Name"
const Xml& Find(const Xml& from, std::string_view path) noexcept
{
    const Xml* found = &from;
    while (!path.empty())
    {
        const std::string_view step = path.substr(0, path.find('/'));
        path.remove_prefix(std::min(step.size() + 1, path.size()));
        found = &found->Find(step);
    }
    return *found;
}

std::wstring TextAt(const Xml& from, std::string_view path)
{
    return FromXml(Find(from, path).Text());
}

std::optional<double> NumberAt(const Xml& from, std::string_view path) noexcept
{
    std::string_view text = Find(from, path).Text();
    text.remove_prefix(text.starts_with('+') ? 1 : 0);
    double number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? std::optional(number) : std::nullopt;
}

// Several words with spaces between them. Those that are not there leave no gap.
std::wstring Join(std::initializer_list<std::wstring> words, std::wstring_view between = L" ")
{
    std::wstring text;
    for (const std::wstring& word : words)
    {
        text += !text.empty() && !word.empty() ? between : std::wstring_view();
        text += word;
    }
    return text;
}

void AddLine(std::vector<std::wstring>& lines, std::wstring line)
{
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
}

// Those of Italy. Every authority there only accepts these.
class ItalianReader
{
public:
    static Invoice Read(const Xml& root)
    {
        Invoice invoice;
        const Xml& header = root.Find("FatturaElettronicaHeader");
        const Xml& body = root.Find("FatturaElettronicaBody"); // the first one, if several are together
        const Xml& about = Find(body, "DatiGenerali/DatiGeneraliDocumento");
        const std::string_view kind = about.Find("TipoDocumento").Text();
        invoice.kind = kind == "TD04"sv || kind == "TD08"sv   ? Kind::CreditNote
                       : kind == "TD05"sv || kind == "TD09"sv ? Kind::DebitNote
                                                              : Kind::Invoice;
        invoice.number = TextAt(about, "Numero");
        invoice.date = about.Find("Data").Text();
        invoice.currency = TextAt(about, "Divisa");
        invoice.seller = ReadParty(header.Find("CedentePrestatore"));
        invoice.buyer = ReadParty(header.Find("CessionarioCommittente"));
        invoice.seller.country = "IT";
        std::wstring remark;
        for (const Xml& item : about.Items())
        {
            if (item.Name() == "Causale"sv)
            {
                // A long one is in several pieces.
                remark += (remark.size() % 200 == 0 ? L"" : L" ") + FromXml(item.Text());
            }
        }
        AddLine(invoice.remarks, std::move(remark));

        const Xml& goods = body.Find("DatiBeniServizi");
        double net = 0;
        for (const Xml& item : goods.Items())
        {
            if (item.Name() == "DettaglioLinee"sv && invoice.positions.size() < kMostPositions)
            {
                invoice.positions.push_back({.text = TextAt(item, "Descrizione"),
                                             .quantity = NumberAt(item, "Quantita"),
                                             .price = NumberAt(item, "PrezzoUnitario"),
                                             .tax = NumberAt(item, "AliquotaIVA"),
                                             .amount = NumberAt(item, "PrezzoTotale")});
            }
            else if (item.Name() == "DatiRiepilogo"sv)
            {
                net += NumberAt(item, "ImponibileImporto").value_or(0);
                invoice.taxes.push_back({NumberAt(item, "AliquotaIVA"), NumberAt(item, "Imposta").value_or(0)});
                invoice.net = net;
            }
            else if (!item.Find("Importo").IsNothing()) // The simplified ones only know what somebody has to pay.
            {
                invoice.positions.push_back({.text = TextAt(item, "Descrizione"),
                                             .tax = NumberAt(item, "DatiIVA/Aliquota"),
                                             .amount = NumberAt(item, "Importo")});
                invoice.total = invoice.total.value_or(0) + NumberAt(item, "Importo").value_or(0);
            }
        }
        const std::optional<double> written = NumberAt(about, "ImportoTotaleDocumento");
        double taxes = 0;
        std::ranges::for_each(invoice.taxes, [&](const Tax& tax) { taxes += tax.amount; });
        invoice.total = written ? written : invoice.net ? std::optional(net + taxes) : invoice.total;
        const Xml& payment = Find(body, "DatiPagamento/DettaglioPagamento");
        invoice.due = payment.Find("DataScadenzaPagamento").Text();
        invoice.account = TextAt(payment, "IBAN");
        return invoice;
    }

private:
    static Party ReadParty(const Xml& element)
    {
        const Xml& about = element.Find("DatiAnagrafici");
        const Xml& person = about.IsNothing() ? element : about; // in the simplified ones
        const Xml& name = person.Find("Anagrafica").IsNothing() ? person : person.Find("Anagrafica");
        const Xml& address = element.Find("Sede");
        const Xml& tax = person.Find("IdFiscaleIVA");
        Party party{.name = Join({TextAt(name, "Denominazione"), TextAt(name, "Nome"), TextAt(name, "Cognome")})};
        AddLine(party.lines, Join({TextAt(address, "Indirizzo"), TextAt(address, "NumeroCivico")}, L", "));
        const std::wstring province = TextAt(address, "Provincia");
        AddLine(party.lines, Join({TextAt(address, "CAP"), TextAt(address, "Comune"),
                                   province.empty() ? L"" : L"(" + province + L")"}));
        const std::wstring number = TextAt(tax, "IdPaese") + TextAt(tax, "IdCodice");
        AddLine(party.lines, number.empty() ? L"" : L"P. IVA " + number);
        const std::wstring code = TextAt(person, "CodiceFiscale");
        AddLine(party.lines, code.empty() || number.ends_with(code) ? L"" : L"C.F. " + code);
        AddLine(party.lines, Join({TextAt(element, "Contatti/Telefono"), TextAt(element, "Contatti/Email")}, L"  "));
        return party;
    }
};

// The format of Peppol, in which most countries exchange their invoices
class UblReader
{
public:
    static Invoice Read(const Xml& root)
    {
        Invoice invoice;
        const std::string_view kind = root.Find("InvoiceTypeCode").Text();
        invoice.kind = root.Name() == "CreditNote"sv || kind == "381"sv  ? Kind::CreditNote
                       : root.Name() == "DebitNote"sv || kind == "383"sv ? Kind::DebitNote
                                                                         : Kind::Invoice;
        invoice.number = TextAt(root, "ID");
        invoice.date = root.Find("IssueDate").Text();
        invoice.due = root.Find("DueDate").Text();
        invoice.currency = TextAt(root, "DocumentCurrencyCode");
        invoice.seller = ReadParty(Find(root, "AccountingSupplierParty/Party"));
        invoice.buyer = ReadParty(Find(root, "AccountingCustomerParty/Party"));
        for (const Xml& item : root.Items())
        {
            const std::string_view name = item.Name();
            if (name == "Note"sv)
            {
                AddLine(invoice.remarks, FromXml(item.Text()));
            }
            else if (name == "TaxTotal"sv && invoice.taxes.empty()) // Another one can be in another currency.
            {
                ReadTaxes(item, invoice.taxes);
            }
            else if (name.ends_with("Line"sv) && invoice.positions.size() < kMostPositions)
            {
                const Xml& quantity = item.Find("InvoicedQuantity");
                const Xml& goods = item.Find("Item");
                const std::wstring text = TextAt(goods, "Name");
                invoice.positions.push_back(
                    {.text = text.empty() ? TextAt(goods, "Description") : text,
                     .quantity = NumberAt(item, quantity.IsNothing() ? "CreditedQuantity" : "InvoicedQuantity"),
                     .price = NumberAt(item, "Price/PriceAmount"),
                     .tax = NumberAt(goods, "ClassifiedTaxCategory/Percent"),
                     .amount = NumberAt(item, "LineExtensionAmount")});
            }
        }
        const Xml& sums = root.Find("LegalMonetaryTotal");
        const std::optional<double> total = NumberAt(sums, "TaxInclusiveAmount");
        invoice.net = NumberAt(sums, "TaxExclusiveAmount");
        invoice.total = total ? total : NumberAt(sums, "PayableAmount");
        invoice.account = TextAt(root, "PaymentMeans/PayeeFinancialAccount/ID");
        return invoice;
    }

private:
    static void ReadTaxes(const Xml& element, std::vector<Tax>& taxes)
    {
        for (const Xml& item : element.Items())
        {
            if (item.Name() == "TaxSubtotal"sv)
            {
                taxes.push_back({NumberAt(item, "TaxCategory/Percent"), NumberAt(item, "TaxAmount").value_or(0)});
            }
        }
        if (taxes.empty() && NumberAt(element, "TaxAmount"))
        {
            taxes.push_back({std::nullopt, *NumberAt(element, "TaxAmount")});
        }
    }

    static Party ReadParty(const Xml& element)
    {
        const Xml& address = element.Find("PostalAddress");
        const std::wstring official = TextAt(element, "PartyLegalEntity/RegistrationName");
        const std::wstring usual = TextAt(element, "PartyName/Name");
        Party party{.name = !official.empty() ? official : usual};
        party.country = Find(address, "Country/IdentificationCode").Text();
        AddLine(party.lines, Join({TextAt(address, "StreetName"), TextAt(address, "AdditionalStreetName")}, L", "));
        AddLine(party.lines, Join({TextAt(address, "PostalZone"), TextAt(address, "CityName")}));
        AddLine(party.lines, TextAt(element, "PartyTaxScheme/CompanyID"));
        AddLine(party.lines, TextAt(element, "Contact/ElectronicMail"));
        return party;
    }
};

// The format that is also in PDF files of ZUGFeRD and Factur-X
class CiiReader
{
public:
    static Invoice Read(const Xml& root)
    {
        // Older ones call everything a bit differently.
        const auto either = [](const Xml& from, std::string_view now, std::string_view before) -> const Xml& {
            const Xml& found = from.Find(now);
            return found.IsNothing() ? from.Find(before) : found;
        };
        Invoice invoice;
        const Xml& about = either(root, "ExchangedDocument", "HeaderExchangedDocument");
        const Xml& trade = either(root, "SupplyChainTradeTransaction", "SpecifiedSupplyChainTradeTransaction");
        const Xml& agreement = either(trade, "ApplicableHeaderTradeAgreement", "ApplicableSupplyChainTradeAgreement");
        const Xml& settlement =
            either(trade, "ApplicableHeaderTradeSettlement", "ApplicableSupplyChainTradeSettlement");
        const std::string_view kind = about.Find("TypeCode").Text();
        invoice.kind = kind == "381"sv ? Kind::CreditNote : kind == "383"sv ? Kind::DebitNote : Kind::Invoice;
        invoice.number = TextAt(about, "ID");
        invoice.date = Find(about, "IssueDateTime/DateTimeString").Text();
        invoice.due = Find(settlement, "SpecifiedTradePaymentTerms/DueDateDateTime/DateTimeString").Text();
        invoice.currency = TextAt(settlement, "InvoiceCurrencyCode");
        invoice.seller = ReadParty(agreement.Find("SellerTradeParty"));
        invoice.buyer = ReadParty(agreement.Find("BuyerTradeParty"));
        for (const Xml& item : about.Items())
        {
            if (item.Name() == "IncludedNote"sv)
            {
                AddLine(invoice.remarks, TextAt(item, "Content"));
            }
        }
        for (const Xml& item : trade.Items())
        {
            if (item.Name() == "IncludedSupplyChainTradeLineItem"sv && invoice.positions.size() < kMostPositions)
            {
                const Xml& price = either(item, "SpecifiedLineTradeAgreement", "SpecifiedSupplyChainTradeAgreement");
                const Xml& sum = either(item, "SpecifiedLineTradeSettlement", "SpecifiedSupplyChainTradeSettlement");
                const Xml& way = either(item, "SpecifiedLineTradeDelivery", "SpecifiedSupplyChainTradeDelivery");
                const Xml& tax = sum.Find("ApplicableTradeTax");
                invoice.positions.push_back(
                    {.text = TextAt(item, "SpecifiedTradeProduct/Name"),
                     .quantity = NumberAt(way, "BilledQuantity"),
                     .price = NumberAt(price, "NetPriceProductTradePrice/ChargeAmount"),
                     .tax = NumberAt(tax, tax.Find("RateApplicablePercent").IsNothing() ? "ApplicablePercent"
                                                                                        : "RateApplicablePercent"),
                     .amount = NumberAt(either(sum, "SpecifiedTradeSettlementLineMonetarySummation",
                                               "SpecifiedTradeSettlementMonetarySummation"),
                                        "LineTotalAmount")});
            }
        }
        for (const Xml& item : settlement.Items())
        {
            if (item.Name() == "ApplicableTradeTax"sv)
            {
                const std::optional<double> share = NumberAt(item, "RateApplicablePercent");
                invoice.taxes.push_back({share ? share : NumberAt(item, "ApplicablePercent"),
                                         NumberAt(item, "CalculatedAmount").value_or(0)});
            }
        }
        const Xml& sums = either(settlement, "SpecifiedTradeSettlementHeaderMonetarySummation",
                                 "SpecifiedTradeSettlementMonetarySummation");
        invoice.net = NumberAt(sums, "TaxBasisTotalAmount");
        invoice.total = NumberAt(sums, "GrandTotalAmount");
        invoice.account =
            TextAt(settlement, "SpecifiedTradeSettlementPaymentMeans/PayeePartyCreditorFinancialAccount/IBANID");
        return invoice;
    }

private:
    static Party ReadParty(const Xml& element)
    {
        const Xml& address = element.Find("PostalTradeAddress");
        Party party{.name = TextAt(element, "Name")};
        party.country = address.Find("CountryID").Text();
        AddLine(party.lines, Join({TextAt(address, "LineOne"), TextAt(address, "LineTwo")}, L", "));
        AddLine(party.lines, Join({TextAt(address, "PostcodeCode"), TextAt(address, "CityName")}));
        AddLine(party.lines, TextAt(element, "SpecifiedTaxRegistration/ID"));
        return party;
    }
};

// --- Writing --------------------------------------------------------------------------------------------------------

constexpr uint32_t kBlack = 0xff202020;
constexpr uint32_t kGrey = 0xff707070;
constexpr uint32_t kStrong = 0xff2b579a;
constexpr uint32_t kPale = 0xfff1f4f9;

class InvoiceWriter
{
public:
    explicit InvoiceWriter(const Invoice& invoice) : m_invoice(invoice), m_words(WordsOf(invoice.seller.country)) {}

    std::unique_ptr<PrintedPage> Write()
    {
        constexpr Frame kPaper = {0, 0, 595.3f, 841.9f}; // A4
        constexpr float kMargin = 46;
        constexpr float kPadding = 9;
        constexpr float kHalf = 0.52f;
        const float left = kMargin;
        const float right = kPaper.right - kMargin;
        const float width = right - left;
        const float bottom = kPaper.bottom - kMargin;
        auto page = std::make_unique<PrintedPage>(kPaper.right, kPaper.bottom);

        const LaidText seller(m_typesetter, MakeParty(m_invoice.seller, 15, kBlack), width * kHalf);
        const LaidText title(m_typesetter, MakeTitle(), width * (1 - kHalf) - kPadding);
        seller.Draw(*page, left, kMargin);
        title.Draw(*page, left + width * kHalf + kPadding, kMargin);
        float top = kMargin + std::max(seller.Height(), title.Height()) + 20;

        const LaidText buyer(m_typesetter, MakeBuyer(), width * kHalf - 2 * kPadding);
        const float below = top + buyer.Height() + 2 * kPadding;
        page->Fill({left, top, left + width * kHalf, below}, kPale);
        buyer.Draw(*page, left + kPadding, top + kPadding);
        top = below + 16;
        if (!m_invoice.remarks.empty())
        {
            const LaidText remarks(m_typesetter, MakeRemarks(), width);
            remarks.Draw(*page, left, top);
            top += remarks.Height() + 12;
        }

        // What somebody has to pay is always seen, even if there is no space for all positions.
        constexpr float kSums = 210;
        const LaidText sums(m_typesetter, MakeSums(kSums), kSums);
        const LaidText payment(m_typesetter, MakePayment(), width - kSums - 2 * kPadding);
        const float lowest = std::max(bottom - std::max(sums.Height(), payment.Height()) - 14, top + 1);
        std::vector<Block> positions;
        positions.push_back(MakePositions(width));
        Flow flow(m_typesetter, kPaper, {left, top, right, lowest}, top, lowest);
        flow.Put(positions);
        flow.Draw(*page, 0, 0);
        top = flow.Bottom() + 12;
        sums.Draw(*page, right - kSums, top);
        payment.Draw(*page, left, top);
        return page;
    }

private:
    static const Words& WordsOf(std::string_view country) noexcept
    {
        const auto found = std::ranges::find_if(kOthers, [&](const Words& words) {
            return country.size() == 2 && words.countries.find(country) != words.countries.npos;
        });
        return found != std::end(kOthers) ? *found : kEnglish;
    }

    static Block MakeBlock(std::wstring text, float size, uint32_t color, bool isBold = false, Side side = Side::Left)
    {
        // Somebody may have written a whole letter into it.
        constexpr size_t kMost = 1500;
        text.resize(std::min(text.size(), kMost));
        const Letters letters = {.font = L"Segoe UI", .size = size, .color = color, .isBold = isBold};
        Block block;
        block.paragraph = Paragraph{.end = letters, .side = side};
        block.paragraph->pieces.push_back({.text = std::move(text), .letters = letters});
        return block;
    }

    std::wstring ToMoney(double amount) const { return WriteNumber(amount, "#,##0.00", m_signs).text; }

    std::wstring WithCurrency(double amount) const
    {
        const std::wstring sign =
            m_invoice.currency == L"EUR" || m_invoice.currency.empty() ? L"\u20ac" : m_invoice.currency;
        return ToMoney(amount) + L" " + sign;
    }

    std::wstring ToAmount(double number) const
    {
        const bool isWhole = number == std::floor(number);
        return WriteNumber(number, isWhole ? "#,##0" : "#,##0.00##", m_signs).text;
    }

    // Written like 2026-12-31 or 20261231. Everybody sees it in the way of the computer.
    static std::wstring ToDate(std::string_view text)
    {
        std::string digits;
        std::ranges::copy_if(text.substr(0, 10), std::back_inserter(digits), [](char letter) { return letter != '-'; });
        int number = 0;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
        const SYSTEMTIME date = {.wYear = static_cast<WORD>(number / 10'000),
                                 .wMonth = static_cast<WORD>(number / 100 % 100),
                                 .wDay = static_cast<WORD>(number % 100)};
        std::array<wchar_t, 80> written{};
        const bool isDate = digits.size() == 8 && error == std::errc() &&
                            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &date, nullptr, written.data(),
                                            static_cast<int>(written.size()), nullptr) > 0;
        return isDate ? std::wstring(written.data()) : FromXml(text);
    }

    static std::vector<Block> MakeParty(const Party& party, float size, uint32_t color)
    {
        std::vector<Block> blocks;
        blocks.push_back(MakeBlock(party.name, size, color, true));
        for (const std::wstring& line : party.lines)
        {
            blocks.push_back(MakeBlock(line, 9, kGrey));
        }
        return blocks;
    }

    std::vector<Block> MakeTitle() const
    {
        const wchar_t* const kind = m_invoice.kind == Kind::CreditNote  ? m_words.creditNote
                                    : m_invoice.kind == Kind::DebitNote ? m_words.debitNote
                                                                        : m_words.invoice;
        std::vector<Block> blocks;
        blocks.push_back(MakeBlock(kind, 23, kStrong, true, Side::Right));
        blocks.push_back(MakeBlock(Join({m_words.number, m_invoice.number}), 11, kBlack, true, Side::Right));
        blocks.push_back(MakeBlock(ToDate(m_invoice.date), 11, kBlack, false, Side::Right));
        return blocks;
    }

    std::vector<Block> MakeBuyer() const
    {
        std::vector<Block> blocks = MakeParty(m_invoice.buyer, 12, kBlack);
        blocks.insert(blocks.begin(), MakeBlock(m_words.customer, 8, kStrong, true));
        return blocks;
    }

    std::vector<Block> MakeRemarks() const
    {
        constexpr size_t kMost = 3;
        std::vector<Block> blocks;
        for (size_t i = 0; i < std::min(m_invoice.remarks.size(), kMost); ++i)
        {
            blocks.push_back(MakeBlock(m_invoice.remarks[i].substr(0, 300), 9, kGrey));
        }
        return blocks;
    }

    static Cell MakeCell(std::wstring text, float size, uint32_t color, bool isBold, Side side)
    {
        Cell cell;
        cell.blocks.push_back(MakeBlock(std::move(text), size, color, isBold, side));
        cell.margins = {5, 3.5f, 5, 3.5f};
        return cell;
    }

    // Without a column that nobody has used
    Block MakePositions(float width) const
    {
        struct Column
        {
            const wchar_t* title;
            float width;
            std::optional<double> Position::* value;
            std::wstring (InvoiceWriter::*write)(double) const;
        };
        const std::array<Column, 4> all = {{
            {m_words.quantity, 58, &Position::quantity, &InvoiceWriter::ToAmount},
            {m_words.price, 70, &Position::price, &InvoiceWriter::ToAmountWithCents},
            {m_words.tax, 46, &Position::tax, &InvoiceWriter::ToShare},
            {m_words.amount, 78, &Position::amount, &InvoiceWriter::ToMoney},
        }};
        std::vector<Column> columns;
        std::ranges::copy_if(all, std::back_inserter(columns), [&](const Column& column) {
            return std::ranges::any_of(m_invoice.positions,
                                       [&](const Position& position) { return (position.*column.value).has_value(); });
        });
        Block block;
        block.table = std::make_unique<Table>();
        Table& table = *block.table;
        table.columns = {width};
        Row& titles = table.rows.emplace_back();
        titles.cells.push_back(MakeCell(m_words.description, 9, 0xffffffff, true, Side::Left));
        for (const Column& column : columns)
        {
            table.columns[0] -= column.width;
            table.columns.push_back(column.width);
            titles.cells.push_back(MakeCell(column.title, 9, 0xffffffff, true, Side::Right));
        }
        std::ranges::for_each(titles.cells, [](Cell& cell) { cell.paper = kStrong; });
        for (const Position& position : m_invoice.positions)
        {
            Row& row = table.rows.emplace_back();
            row.cells.push_back(MakeCell(position.text, 9.5f, kBlack, false, Side::Left));
            for (const Column& column : columns)
            {
                const std::optional<double> value = position.*column.value;
                row.cells.push_back(
                    MakeCell(value ? (this->*column.write)(*value) : L"", 9.5f, kBlack, false, Side::Right));
            }
            std::ranges::for_each(row.cells, [](Cell& cell) { cell.edges[3] = {.color = 0xffd9d9d9, .width = 0.5f}; });
        }
        return block;
    }

    std::wstring ToAmountWithCents(double number) const { return WriteNumber(number, "#,##0.00####", m_signs).text; }
    std::wstring ToShare(double number) const { return ToAmount(number) + L"%"; }

    std::vector<Block> MakeSums(float width) const
    {
        std::vector<Block> blocks(1);
        blocks[0].table = std::make_unique<Table>();
        Table& table = *blocks[0].table;
        table.columns = {width * 0.5f, width * 0.5f};
        const auto add = [&](std::wstring name, const std::wstring& value, bool isLast) {
            Row& row = table.rows.emplace_back();
            const float size = isLast ? 13.0f : 9.5f;
            row.cells.push_back(MakeCell(std::move(name), size, isLast ? kStrong : kGrey, isLast, Side::Left));
            row.cells.push_back(MakeCell(value, size, kBlack, isLast, Side::Right));
            if (isLast)
            {
                std::ranges::for_each(row.cells, [](Cell& cell) { cell.edges[1] = {.color = kStrong, .width = 1.2f}; });
            }
        };
        if (m_invoice.net)
        {
            add(m_words.net, WithCurrency(*m_invoice.net), false);
        }
        constexpr size_t kMostTaxes = 6;
        for (size_t i = 0; i < std::min(m_invoice.taxes.size(), kMostTaxes); ++i)
        {
            const Tax& tax = m_invoice.taxes[i];
            add(tax.share ? Join({m_words.tax, ToShare(*tax.share)}) : m_words.tax, WithCurrency(tax.amount), false);
        }
        if (m_invoice.total)
        {
            add(m_words.total, WithCurrency(*m_invoice.total), true);
        }
        if (table.rows.empty())
        {
            blocks.clear();
        }
        return blocks;
    }

    std::vector<Block> MakePayment() const
    {
        std::vector<Block> blocks;
        if (!m_invoice.due.empty())
        {
            blocks.push_back(MakeBlock(Join({m_words.due, ToDate(m_invoice.due)}), 9.5f, kBlack));
        }
        if (!m_invoice.account.empty())
        {
            blocks.push_back(MakeBlock(Join({L"IBAN", m_invoice.account}), 9.5f, kBlack));
        }
        return blocks;
    }

    const Invoice& m_invoice;
    const Words& m_words;
    const NumberSigns m_signs = NumberSigns::OfUser();
    Typesetter m_typesetter;
};

} // namespace

bool IsInvoice(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    const std::string_view name = NameOfRoot(text);
    const bool isUbl = (name == "Invoice"sv || name == "CreditNote"sv || name == "DebitNote"sv) &&
                       text.find(":ubl:schema:"sv) != text.npos;
    return isUbl || name == "FatturaElettronica"sv || name == "FatturaElettronicaSemplificata"sv ||
           name == "CrossIndustryInvoice"sv || name == "CrossIndustryDocument"sv;
}

std::unique_ptr<PictureReader> OpenInvoice(const std::vector<uint8_t>& file)
{
    constexpr size_t kMostElements = 200'000;
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()}, kMostElements);
    const bool isItalian = root.Name().starts_with("Fattura"sv);
    const bool isCii = root.Name().starts_with("CrossIndustry"sv);
    const Invoice invoice = isItalian ? ItalianReader::Read(root)
                            : isCii   ? CiiReader::Read(root)
                                      : UblReader::Read(root);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, invoice.seller.name.empty() && invoice.positions.empty());
    return InvoiceWriter(invoice).Write();
}

} // namespace lc
