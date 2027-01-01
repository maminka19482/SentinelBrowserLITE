#include "check.h"
#include "script.h"
#include <windows.h>
#include <string>

int main() {
    const auto icu = GetModuleHandleW(L"icu.dll");
    CHECK(icu);
    const bool typed_lists = GetProcAddress(icu, "ulistfmt_openForType") != nullptr;
    const char* const field_symbols[] = {"ulistfmt_openResult", "ulistfmt_closeResult", "ulistfmt_formatStringsToResult",
        "ulistfmt_resultAsValue", "ucfpos_open", "ucfpos_close", "ucfpos_constrainCategory",
        "ufmtval_nextPosition", "ucfpos_getField", "ucfpos_getIndexes"};
    bool list_fields = true;
    for (const auto* name : field_symbols) list_fields &= GetProcAddress(icu, name) != nullptr;
    const auto capabilities = std::string("const typedLists = ") + (typed_lists ? "true" : "false") +
        ", listFields = " + (list_fields ? "true" : "false") + ";";
    for (unsigned pass = 0; pass < 3; ++pass) {
        sbl::Script page;
        auto update = page.start("https://example.org/", "",
            R"([[1,0,"html",{},""],[2,1,"head",{},""],[3,1,"body",{},""]])", {capabilities + R"JS(
            function check(value, message) { if (!value) throw Error(message); }
            window.onerror = message => document.title = "FAIL " + message;
            check(Intl.getCanonicalLocales(["EN-us","en-US","de-at"]).join() === "en-US,de-AT", "canonical locales");
            let rejected = 0;
            for (const value of ["en_US","not_a_locale", "en-", "*"]) {
              try { Intl.getCanonicalLocales(value); } catch (e) { if (e instanceof RangeError) ++rejected; }
            }
            check(rejected === 4, "invalid language tags");
            check(Intl.NumberFormat.supportedLocalesOf(["de-DE","en-US","zz-ZZ"]).join() === "de-DE,en-US", "supported locales");
            const money = new Intl.NumberFormat("de-DE",{style:"currency",currency:"EUR"});
            check(money.format(1234.5) === "1.234,50\u00a0€", "currency");
            const parts = money.formatToParts(-1234.5);
            check(parts.map(p=>p.value).join("") === money.format(-1234.5) &&
              parts.some(p=>p.type === "currency" && p.value === "€") && parts.some(p=>p.type === "group" && p.value === ".") &&
              parts.some(p=>p.type === "minusSign") && parts.some(p=>p.type === "fraction" && p.value === "50"), "number parts");
            const bound = money.format;
            check(bound === money.format && bound(12) === money.format(12), "bound number format");
            const resolved = money.resolvedOptions(); resolved.currency = "USD";
            check(money.resolvedOptions().currency === "EUR" && money.resolvedOptions().maximumFractionDigits === 2, "resolved options copy");
            check(Intl.NumberFormat("en-US",{maximumFractionDigits:0}).format(12.5) === "13", "rounding");
            check(new Intl.NumberFormat("en-US",{style:"percent"}).format(.25) === "25%", "percent");
            check(new Intl.NumberFormat("en-US").formatToParts(NaN).some(p=>p.type === "nan"), "NaN parts");
            const date = new Intl.DateTimeFormat("en-GB",{timeZone:"UTC",year:"numeric",month:"2-digit",day:"2-digit"});
            const time = Date.UTC(2024,0,2,13,4,5);
            check(date.format(time) === "02/01/2024" && date.formatToParts(time).map(p=>p.value).join("") === date.format(time), "UTC date");
            check(date.formatToParts(time).some(p=>p.type === "year" && p.value === "2024") &&
              date.resolvedOptions().timeZone === "UTC", "date fields");
            const clock = new Intl.DateTimeFormat("en-US",{timeZone:"UTC",hour:"numeric",minute:"2-digit",hour12:false});
            check(clock.formatToParts(time).some(p=>p.type === "hour" && p.value === "13"), "24 hour clock");
            let bad = 0;
            for (const action of [()=>date.format(NaN),()=>new Intl.DateTimeFormat("en-US",{timeZone:"Invalid/Zone"}),
              ()=>new Intl.NumberFormat("en-US",{minimumFractionDigits:4,maximumFractionDigits:2})]) {
              try { action(); } catch (e) { if (e instanceof RangeError) ++bad; }
            }
            check(bad === 3, "invalid formatter options");
            const collator = new Intl.Collator("en-US",{numeric:true,sensitivity:"base"});
            check(collator.compare("file2","file10") < 0 && collator.compare("é","E") === 0 &&
              collator.compare === collator.compare, "collation");
            const relative = new Intl.RelativeTimeFormat("en-US",{numeric:"auto"});
            check(relative.format(-1,"day") === "yesterday" && relative.format(2,"days") === "in 2 days", "relative time");
            const relativeParts = relative.formatToParts(1234.5,"second");
            check(relativeParts.map(p=>p.value).join("") === relative.format(1234.5,"second") &&
              relativeParts.some(p=>p.type === "integer" && p.unit === "second"), "relative parts");
            if (typedLists) {
              const list = new Intl.ListFormat("en-US",{type:"disjunction"});
              check(list.format(["A","B"]) === "A or B", "disjunction formatting");
              if (listFields) check(list.formatToParts(["A","B"]).filter(p=>p.type === "element").length === 2, "disjunction parts");
            } else {
              let unavailable = 0;
              for (const options of [{type:"disjunction"},{style:"short"}]) {
                try { new Intl.ListFormat("en-US",options); }
                catch (e) { if (e instanceof RangeError && e.message === "This list style requires a newer ICU version") ++unavailable; }
              }
              check(unavailable === 2, "older ICU list style errors");
            }
            const conjunction = new Intl.ListFormat("en-US");
            check(conjunction.format(["A","B"]) === "A and B", "conjunction formatting");
            check(conjunction.format([]) === "" && conjunction.format([""]) === "", "empty lists");
            if (listFields) {
              const listParts = conjunction.formatToParts(["A","and"]);
              check(JSON.stringify(listParts) === JSON.stringify([{type:"element",value:"A"},{type:"literal",value:" and "},
                {type:"element",value:"and"}]),"list separator fields");
            } else {
              let unavailable = false;
              try { conjunction.formatToParts(["A","and"]); }
              catch (e) { unavailable = e instanceof RangeError && e.message === "List fields require a newer ICU version"; }
              check(unavailable, "older ICU list field error");
            }
            for (let i = 0; i < 600; ++i) new Intl.NumberFormat("en-US").format(i);
            check(Object.prototype.toString.call(money) === "[object Intl.NumberFormat]", "formatter tag");
            document.title = "Intl passed";
        )JS"});
        while (page.starting()) update = page.tick();
        if (update.title != "Intl passed") std::fprintf(stderr, "%s\n", update.title.c_str());
        CHECK(!update.interrupted && update.title == "Intl passed");
    }
}
