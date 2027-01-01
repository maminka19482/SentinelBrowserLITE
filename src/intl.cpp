#include "intl.h"
#include "navigation.h"
#include <windows.h>
#include <icu.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace sbl {
namespace {
struct Budget { unsigned count = 0; };
struct Handle {
    std::shared_ptr<Budget> budget;
    UNumberFormat* number = nullptr;
    UDateFormat* date = nullptr;
    UCollator* collator = nullptr;
    URelativeDateTimeFormatter* relative = nullptr;
    UListFormatter* list = nullptr;
    bool relative_auto = false;
    std::string locale;
    std::wstring zone;
    explicit Handle(std::shared_ptr<Budget> b) : budget(std::move(b)) { ++budget->count; }
    ~Handle() {
        if (number) unum_close(number);
        if (date) udat_close(date);
        if (collator) ucol_close(collator);
        if (relative) ureldatefmt_close(relative);
        if (list) ulistfmt_close(list);
        --budget->count;
    }
};
struct Text {
    JSContext* ctx;
    size_t size = 0;
    const char* data;
    Text(JSContext* c, JSValueConst v) : ctx(c), data(JS_ToCStringLen(c, &size, v)) {}
    ~Text() { JS_FreeCString(ctx, data); }
    std::string string() const { return data && size <= 4096 ? std::string(data, size) : std::string{}; }
};
std::string string_option(JSContext* ctx, JSValueConst options, const char* key, const char* fallback = "") {
    JSValue value = JS_GetPropertyStr(ctx, options, key);
    std::string result = JS_IsUndefined(value) ? fallback : Text(ctx, value).string();
    JS_FreeValue(ctx, value);
    return result;
}
int int_option(JSContext* ctx, JSValueConst options, const char* key, int fallback, int low, int high) {
    JSValue value = JS_GetPropertyStr(ctx, options, key);
    int32_t result = fallback;
    if (!JS_IsUndefined(value) && JS_ToInt32(ctx, &result, value) < 0) result = low - 1;
    JS_FreeValue(ctx, value);
    return std::clamp(result, low, high);
}
bool locale_id(std::string_view tag, std::string& id) {
    if (tag.empty() || tag.size() > 255 || tag.find_first_of("_@") != tag.npos || tag.find('\0') != tag.npos) return false;
    UErrorCode error = U_ZERO_ERROR;
    char buffer[512];
    int32_t parsed = 0;
    int32_t length = uloc_forLanguageTag(std::string(tag).c_str(), buffer, sizeof(buffer), &parsed, &error);
    if (U_FAILURE(error) || parsed != tag.size() || length <= 0 || length >= sizeof(buffer)) return false;
    id.assign(buffer, length);
    return true;
}
std::string language_tag(const char* id) {
    UErrorCode error = U_ZERO_ERROR;
    char buffer[512];
    const int32_t length = uloc_toLanguageTag(id, buffer, sizeof(buffer), true, &error);
    return U_SUCCESS(error) && length > 0 && length < sizeof(buffer) ? std::string(buffer, length) : std::string{};
}
JSValue js_string(JSContext* ctx, std::wstring_view text) {
    return JS_NewStringUTF16(ctx, reinterpret_cast<const uint16_t*>(text.data()), text.size());
}
JSValue canonical(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    try {
        std::string id;
        if (!argc || !locale_id(Text(ctx, argv[0]).string(), id)) return JS_ThrowRangeError(ctx, "Invalid language tag");
        const auto tag = language_tag(id.c_str());
        if (tag.empty()) return JS_ThrowRangeError(ctx, "Invalid language tag");
        return JS_NewStringLen(ctx, tag.data(), tag.size());
    } catch (...) { return JS_ThrowOutOfMemory(ctx); }
}
JSValue supported(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    try {
        std::string id;
        if (!argc || !locale_id(Text(ctx, argv[0]).string(), id)) return JS_FALSE;
        char wanted[64], candidate[64];
        UErrorCode error = U_ZERO_ERROR;
        uloc_getLanguage(id.c_str(), wanted, sizeof(wanted), &error);
        if (U_FAILURE(error) || !wanted[0]) return JS_FALSE;
        for (int32_t i = 0; i < uloc_countAvailable(); ++i) {
            error = U_ZERO_ERROR;
            uloc_getLanguage(uloc_getAvailable(i), candidate, sizeof(candidate), &error);
            if (U_SUCCESS(error) && std::string_view(wanted) == candidate) return JS_TRUE;
        }
        return JS_FALSE;
    } catch (...) { return JS_ThrowOutOfMemory(ctx); }
}
JSValue default_locale(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH];
    const int length = GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    return length > 1 ? js_string(ctx, {locale, size_t(length - 1)}) : JS_NewString(ctx, "en-US");
}

const char* number_field(int field, double number) {
    switch (field) {
    case UNUM_INTEGER_FIELD: return std::isnan(number) ? "nan" : std::isinf(number) ? "infinity" : "integer";
    case UNUM_FRACTION_FIELD: return "fraction";
    case UNUM_DECIMAL_SEPARATOR_FIELD: return "decimal";
    case UNUM_GROUPING_SEPARATOR_FIELD: return "group";
    case UNUM_CURRENCY_FIELD: return "currency";
    case UNUM_PERCENT_FIELD: return "percentSign";
    case UNUM_SIGN_FIELD: return std::signbit(number) ? "minusSign" : "plusSign";
    case UNUM_EXPONENT_FIELD: return "exponentInteger";
    case UNUM_EXPONENT_SYMBOL_FIELD: return "exponentSeparator";
    case UNUM_EXPONENT_SIGN_FIELD: return "exponentMinusSign";
    case UNUM_COMPACT_FIELD: return "compact";
    default: return "literal";
    }
}
const char* date_field(int field) {
    switch (field) {
    case UDAT_ERA_FIELD: return "era";
    case UDAT_YEAR_FIELD: case UDAT_EXTENDED_YEAR_FIELD: return "year";
    case UDAT_MONTH_FIELD: case UDAT_STANDALONE_MONTH_FIELD: return "month";
    case UDAT_DATE_FIELD: return "day";
    case UDAT_DAY_OF_WEEK_FIELD: case UDAT_DOW_LOCAL_FIELD: case UDAT_STANDALONE_DAY_FIELD: return "weekday";
    case UDAT_HOUR_OF_DAY1_FIELD: case UDAT_HOUR_OF_DAY0_FIELD:
    case UDAT_HOUR1_FIELD: case UDAT_HOUR0_FIELD: return "hour";
    case UDAT_MINUTE_FIELD: return "minute";
    case UDAT_SECOND_FIELD: return "second";
    case UDAT_FRACTIONAL_SECOND_FIELD: return "fractionalSecond";
    case UDAT_AM_PM_FIELD: return "dayPeriod";
    case UDAT_TIMEZONE_FIELD: case UDAT_TIMEZONE_RFC_FIELD: case UDAT_TIMEZONE_GENERIC_FIELD:
    case UDAT_TIMEZONE_SPECIAL_FIELD: case UDAT_TIMEZONE_LOCALIZED_GMT_OFFSET_FIELD:
    case UDAT_TIMEZONE_ISO_FIELD: case UDAT_TIMEZONE_ISO_LOCAL_FIELD: return "timeZoneName";
    default: return "literal";
    }
}

JSValue create(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int handle_class, JSValue* data) {
    if (argc != 3 || !JS_IsObject(argv[2])) return JS_ThrowTypeError(ctx, "Invalid formatter options");
    auto* state = static_cast<Handle*>(JS_GetOpaque(data[0], handle_class));
    if (!state) return JS_ThrowTypeError(ctx, "Formatter unavailable");
    if (state->budget->count >= 256) JS_RunGC(JS_GetRuntime(ctx));
    if (state->budget->count >= 256) return JS_ThrowRangeError(ctx, "Too many live locale formatters");
    try {
        int32_t kind = 0;
        if (JS_ToInt32(ctx, &kind, argv[0]) < 0) return JS_EXCEPTION;
        auto handle = std::make_unique<Handle>(state->budget);
        if (!locale_id(Text(ctx, argv[1]).string(), handle->locale)) return JS_ThrowRangeError(ctx, "Invalid language tag");
        UErrorCode error = U_ZERO_ERROR;
        const auto options = argv[2];
        if (kind == 0) {
            const auto style = string_option(ctx, options, "style", "decimal");
            const auto display = string_option(ctx, options, "currencyDisplay", "symbol");
            UNumberFormatStyle format = style == "percent" ? UNUM_PERCENT : style == "currency" ?
                (display == "code" ? UNUM_CURRENCY_ISO : display == "name" ? UNUM_CURRENCY_PLURAL : UNUM_CURRENCY) : UNUM_DECIMAL;
            const auto notation = string_option(ctx, options, "notation", "standard");
            if (notation == "scientific" || notation == "engineering") format = UNUM_SCIENTIFIC;
            if (notation == "compact") format = string_option(ctx, options, "compactDisplay", "short") == "long" ?
                UNUM_DECIMAL_COMPACT_LONG : UNUM_DECIMAL_COMPACT_SHORT;
            handle->number = unum_open(format, nullptr, 0, handle->locale.c_str(), nullptr, &error);
            if (U_FAILURE(error) || !handle->number) return JS_ThrowRangeError(ctx, "Unsupported number format");
            if (style == "currency") {
                const auto currency = wide(string_option(ctx, options, "currency"));
                if (currency.size() != 3) return JS_ThrowRangeError(ctx, "Invalid currency");
                unum_setTextAttribute(handle->number, UNUM_CURRENCY_CODE, reinterpret_cast<const UChar*>(currency.data()), 3, &error);
            }
            unum_setAttribute(handle->number, UNUM_ROUNDING_MODE, UNUM_ROUND_HALFUP);
            unum_setAttribute(handle->number, UNUM_MIN_INTEGER_DIGITS, int_option(ctx, options, "minimumIntegerDigits", 1, 1, 21));
            const int min_fraction = int_option(ctx, options, "minimumFractionDigits", unum_getAttribute(handle->number, UNUM_MIN_FRACTION_DIGITS), 0, 100);
            const int max_fraction = int_option(ctx, options, "maximumFractionDigits", std::max(min_fraction, unum_getAttribute(handle->number, UNUM_MAX_FRACTION_DIGITS)), 0, 100);
            unum_setAttribute(handle->number, UNUM_MIN_FRACTION_DIGITS, min_fraction);
            unum_setAttribute(handle->number, UNUM_MAX_FRACTION_DIGITS, max_fraction);
            const int significant = int_option(ctx, options, "maximumSignificantDigits", 0, 0, 21);
            if (significant) {
                unum_setAttribute(handle->number, UNUM_SIGNIFICANT_DIGITS_USED, true);
                unum_setAttribute(handle->number, UNUM_MIN_SIGNIFICANT_DIGITS, int_option(ctx, options, "minimumSignificantDigits", 1, 1, 21));
                unum_setAttribute(handle->number, UNUM_MAX_SIGNIFICANT_DIGITS, significant);
            }
            unum_setAttribute(handle->number, UNUM_GROUPING_USED, string_option(ctx, options, "useGrouping", "true") != "false");
            if (notation == "engineering") unum_setAttribute(handle->number, UNUM_MAX_INTEGER_DIGITS, 3);
        } else if (kind == 1) {
            handle->zone = wide(string_option(ctx, options, "timeZone"));
            UChar zone[256];
            if (handle->zone.empty()) {
                const int32_t length = ucal_getDefaultTimeZone(zone, 256, &error);
                if (U_FAILURE(error) || length <= 0 || length >= 256) return JS_ThrowRangeError(ctx, "Time zone unavailable");
                handle->zone.assign(reinterpret_cast<wchar_t*>(zone), length);
            }
            UBool system = false;
            const int32_t length = ucal_getCanonicalTimeZoneID(reinterpret_cast<const UChar*>(handle->zone.data()),
                static_cast<int32_t>(handle->zone.size()), zone, 256, &system, &error);
            if (U_FAILURE(error) || length <= 0 || length >= 256 || !system) return JS_ThrowRangeError(ctx, "Invalid time zone");
            handle->zone.assign(reinterpret_cast<wchar_t*>(zone), length);
            auto skeleton = wide(string_option(ctx, options, "skeleton", "yMd"));
            std::unique_ptr<UDateTimePatternGenerator, decltype(&udatpg_close)> generator(udatpg_open(handle->locale.c_str(), &error), udatpg_close);
            if (U_FAILURE(error) || !generator) return JS_ThrowRangeError(ctx, "Date format unavailable");
            UChar pattern[256];
            const int32_t pattern_size = udatpg_getBestPattern(generator.get(), reinterpret_cast<const UChar*>(skeleton.data()),
                static_cast<int32_t>(skeleton.size()), pattern, 256, &error);
            if (U_FAILURE(error) || pattern_size <= 0 || pattern_size >= 256) return JS_ThrowRangeError(ctx, "Invalid date format");
            handle->date = udat_open(UDAT_PATTERN, UDAT_PATTERN, handle->locale.c_str(),
                reinterpret_cast<const UChar*>(handle->zone.data()), static_cast<int32_t>(handle->zone.size()), pattern, pattern_size, &error);
        } else if (kind == 2) {
            handle->collator = ucol_open(handle->locale.c_str(), &error);
            if (U_FAILURE(error) || !handle->collator) return JS_ThrowRangeError(ctx, "Collation unavailable");
            const auto sensitivity = string_option(ctx, options, "sensitivity", "variant");
            ucol_setAttribute(handle->collator, UCOL_STRENGTH, sensitivity == "base" || sensitivity == "case" ? UCOL_PRIMARY :
                sensitivity == "accent" ? UCOL_SECONDARY : UCOL_TERTIARY, &error);
            if (sensitivity == "case") ucol_setAttribute(handle->collator, UCOL_CASE_LEVEL, UCOL_ON, &error);
            ucol_setAttribute(handle->collator, UCOL_NUMERIC_COLLATION, string_option(ctx, options, "numeric", "false") == "true" ? UCOL_ON : UCOL_OFF, &error);
            ucol_setAttribute(handle->collator, UCOL_ALTERNATE_HANDLING, string_option(ctx, options, "ignorePunctuation", "false") == "true" ? UCOL_SHIFTED : UCOL_NON_IGNORABLE, &error);
        } else if (kind == 3) {
            const auto style = string_option(ctx, options, "style", "long");
            handle->relative_auto = string_option(ctx, options, "numeric", "always") == "auto";
            handle->relative = ureldatefmt_open(handle->locale.c_str(), nullptr,
                style == "narrow" ? UDAT_STYLE_NARROW : style == "short" ? UDAT_STYLE_SHORT : UDAT_STYLE_LONG,
                UDISPCTX_CAPITALIZATION_NONE, &error);
        } else if (kind == 4) {
            const auto type = string_option(ctx, options, "type", "conjunction");
            const auto style = string_option(ctx, options, "style", "long");
            const auto open = reinterpret_cast<decltype(&ulistfmt_openForType)>(GetProcAddress(GetModuleHandleW(L"icu.dll"), "ulistfmt_openForType"));
            if (open) handle->list = open(handle->locale.c_str(), type == "disjunction" ? ULISTFMT_TYPE_OR :
                type == "unit" ? ULISTFMT_TYPE_UNITS : ULISTFMT_TYPE_AND,
                style == "narrow" ? ULISTFMT_WIDTH_NARROW : style == "short" ? ULISTFMT_WIDTH_SHORT : ULISTFMT_WIDTH_WIDE, &error);
            else if (type == "conjunction" && style == "long") handle->list = ulistfmt_open(handle->locale.c_str(), &error);
            else return JS_ThrowRangeError(ctx, "This list style requires a newer ICU version");
        } else return JS_ThrowRangeError(ctx, "Unsupported locale formatter");
        if (U_FAILURE(error) || JS_HasException(ctx)) return JS_ThrowRangeError(ctx, "Invalid formatter options");
        JSValue result = JS_NewObjectClass(ctx, handle_class);
        if (!JS_IsException(result)) JS_SetOpaque(result, handle.release());
        return result;
    } catch (...) { return JS_ThrowOutOfMemory(ctx); }
}

JSValue format(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int handle_class) {
    auto* handle = argc ? static_cast<Handle*>(JS_GetOpaque2(ctx, argv[0], handle_class)) : nullptr;
    if (!handle || argc < 2) return JS_ThrowTypeError(ctx, "Invalid formatter");
    try {
        double value;
        if (JS_ToFloat64(ctx, &value, argv[1]) < 0) return JS_EXCEPTION;
        if (handle->date && (!std::isfinite(value) || std::abs(value) > 8.64e15)) return JS_ThrowRangeError(ctx, "Invalid time value");
        UErrorCode error = U_ZERO_ERROR;
        std::unique_ptr<UFieldPositionIterator, decltype(&ufieldpositer_close)> fields(ufieldpositer_open(&error), ufieldpositer_close);
        if (U_FAILURE(error) || !fields) return JS_ThrowOutOfMemory(ctx);
        UChar buffer[2048];
        int32_t length = handle->number ? unum_formatDoubleForFields(handle->number, value, buffer, 2048, fields.get(), &error) :
            handle->date ? udat_formatForFields(handle->date, value, buffer, 2048, fields.get(), &error) : -1;
        int field_offset = 0;
        if (handle->relative) {
            if (!std::isfinite(value) || argc < 4) return JS_ThrowRangeError(ctx, "Invalid relative time");
            const auto unit = Text(ctx, argv[3]).string();
            const char* names[] = {"year","quarter","month","week","day","hour","minute","second"};
            const URelativeDateTimeUnit units[] = {UDAT_REL_UNIT_YEAR,UDAT_REL_UNIT_QUARTER,UDAT_REL_UNIT_MONTH,UDAT_REL_UNIT_WEEK,
                UDAT_REL_UNIT_DAY,UDAT_REL_UNIT_HOUR,UDAT_REL_UNIT_MINUTE,UDAT_REL_UNIT_SECOND};
            unsigned index = 0;
            while (index < 8 && unit != names[index]) ++index;
            if (index == 8) return JS_ThrowRangeError(ctx, "Invalid relative time unit");
            length = handle->relative_auto ? ureldatefmt_format(handle->relative, value, units[index], buffer, 2048, &error) :
                ureldatefmt_formatNumeric(handle->relative, value, units[index], buffer, 2048, &error);
            if (U_FAILURE(error) || length < 0 || length >= 2048) return JS_ThrowRangeError(ctx, "Relative time format failed");
            std::unique_ptr<UNumberFormat, decltype(&unum_close)> number(unum_open(UNUM_DECIMAL, nullptr, 0, handle->locale.c_str(), nullptr, &error), unum_close);
            if (U_FAILURE(error) || !number) return JS_ThrowRangeError(ctx, "Relative number format failed");
            UChar digits[256];
            const auto count = unum_formatDoubleForFields(number.get(), std::abs(value), digits, 256, fields.get(), &error);
            if (U_SUCCESS(error) && count > 0 && count < 256) {
                const auto position = std::u16string_view(reinterpret_cast<char16_t*>(buffer), length).find(
                    std::u16string_view(reinterpret_cast<char16_t*>(digits), count));
                field_offset = position == std::u16string_view::npos ? length : static_cast<int>(position);
            } else field_offset = length;
        }
        if (U_FAILURE(error) || length < 0 || length >= 2048) return JS_ThrowRangeError(ctx, "Formatted value too large");
        if (argc < 3 || !JS_ToBool(ctx, argv[2])) return JS_NewStringUTF16(ctx, reinterpret_cast<uint16_t*>(buffer), length);
        struct Field { int id, begin, end; };
        std::vector<Field> spans;
        int32_t begin, end, id;
        while ((id = ufieldpositer_next(fields.get(), &begin, &end)) >= 0)
            if (begin >= 0 && end + field_offset <= length && begin < end) spans.push_back({id, begin + field_offset, end + field_offset});
        std::stable_sort(spans.begin(), spans.end(), [](const Field& a, const Field& b) { return a.end - a.begin > b.end - b.begin; });
        std::vector<const char*> types(length, "literal");
        for (const auto& span : spans)
            std::fill(types.begin() + span.begin, types.begin() + span.end, handle->number || handle->relative ? number_field(span.id, handle->relative ? std::abs(value) : value) : date_field(span.id));
        JSValue result = JS_NewArray(ctx);
        unsigned index = 0;
        for (int at = 0; at < length;) {
            int next = at + 1;
            while (next < length && std::string_view(types[next]) == types[at]) ++next;
            JSValue part = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, part, "type", JS_NewString(ctx, types[at]));
            JS_SetPropertyStr(ctx, part, "value", JS_NewStringUTF16(ctx, reinterpret_cast<uint16_t*>(buffer + at), next - at));
            if (JS_SetPropertyUint32(ctx, result, index++, part) < 0) { JS_FreeValue(ctx, result); return JS_EXCEPTION; }
            at = next;
        }
        return result;
    } catch (...) { return JS_ThrowOutOfMemory(ctx); }
}
JSValue format_list(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int handle_class) {
    auto* handle = argc ? static_cast<Handle*>(JS_GetOpaque2(ctx, argv[0], handle_class)) : nullptr;
    if (!handle || !handle->list || argc < 2 || !JS_IsArray(argv[1])) return JS_ThrowTypeError(ctx, "Invalid list formatter");
    try {
        JSValue size = JS_GetPropertyStr(ctx, argv[1], "length");
        uint32_t count = 0;
        const int converted = JS_ToUint32(ctx, &count, size);
        JS_FreeValue(ctx, size);
        if (converted < 0) return JS_EXCEPTION;
        if (count > 128) return JS_ThrowRangeError(ctx, "List too large");
        std::vector<std::wstring> items;
        for (uint32_t i = 0; i < count; ++i) {
            JSValue item = JS_GetPropertyUint32(ctx, argv[1], i);
            if (!JS_IsString(item)) { JS_FreeValue(ctx,item); return JS_ThrowTypeError(ctx, "List elements must be strings"); }
            size_t length = 0;
            const auto* text = JS_ToCStringLenUTF16(ctx, &length, item);
            JS_FreeValue(ctx, item);
            if (!text) return JS_EXCEPTION;
            if (length > 4096) { JS_FreeCStringUTF16(ctx, text); return JS_ThrowRangeError(ctx, "List element too large"); }
            items.emplace_back(reinterpret_cast<const wchar_t*>(text), length);
            JS_FreeCStringUTF16(ctx, text);
        }
        std::vector<const UChar*> strings;
        std::vector<int32_t> lengths;
        for (const auto& item : items) {
            strings.push_back(reinterpret_cast<const UChar*>(item.data()));
            lengths.push_back(static_cast<int32_t>(item.size()));
        }
        UErrorCode error = U_ZERO_ERROR;
        std::vector<UChar> buffer(16384);
        const auto length = ulistfmt_format(handle->list, strings.data(), lengths.data(), static_cast<int32_t>(count), buffer.data(), static_cast<int32_t>(buffer.size()), &error);
        if (U_FAILURE(error) || length < 0 || length >= buffer.size()) return JS_ThrowRangeError(ctx, "Formatted list too large");
        const std::wstring_view output(reinterpret_cast<wchar_t*>(buffer.data()), length);
        if (argc < 3 || !JS_ToBool(ctx,argv[2])) return js_string(ctx,output);
        const auto symbol = [](const char* name) { return GetProcAddress(GetModuleHandleW(L"icu.dll"),name); };
        const auto open = reinterpret_cast<decltype(&ulistfmt_openResult)>(symbol("ulistfmt_openResult"));
        const auto close = reinterpret_cast<decltype(&ulistfmt_closeResult)>(symbol("ulistfmt_closeResult"));
        const auto fill = reinterpret_cast<decltype(&ulistfmt_formatStringsToResult)>(symbol("ulistfmt_formatStringsToResult"));
        const auto value = reinterpret_cast<decltype(&ulistfmt_resultAsValue)>(symbol("ulistfmt_resultAsValue"));
        const auto open_position = reinterpret_cast<decltype(&ucfpos_open)>(symbol("ucfpos_open"));
        const auto close_position = reinterpret_cast<decltype(&ucfpos_close)>(symbol("ucfpos_close"));
        const auto category = reinterpret_cast<decltype(&ucfpos_constrainCategory)>(symbol("ucfpos_constrainCategory"));
        const auto next = reinterpret_cast<decltype(&ufmtval_nextPosition)>(symbol("ufmtval_nextPosition"));
        const auto field = reinterpret_cast<decltype(&ucfpos_getField)>(symbol("ucfpos_getField"));
        const auto indexes = reinterpret_cast<decltype(&ucfpos_getIndexes)>(symbol("ucfpos_getIndexes"));
        if (!open || !close || !fill || !value || !open_position || !close_position || !category || !next || !field || !indexes)
            return JS_ThrowInternalError(ctx,"List fields require a newer ICU version");
        std::unique_ptr<UFormattedList,decltype(close)> formatted(open(&error),close);
        std::unique_ptr<UConstrainedFieldPosition,decltype(close_position)> cursor(open_position(&error),close_position);
        if (U_FAILURE(error) || !formatted || !cursor) return JS_ThrowOutOfMemory(ctx);
        fill(handle->list, strings.data(), lengths.data(), static_cast<int32_t>(count), formatted.get(), &error);
        const auto* fields = value(formatted.get(),&error);
        category(cursor.get(),UFIELD_CATEGORY_LIST,&error);
        struct Field { int32_t begin, end, type; };
        std::vector<Field> spans;
        while (U_SUCCESS(error) && next(fields,cursor.get(),&error)) {
            int32_t begin = 0, end = 0;
            indexes(cursor.get(),&begin,&end,&error);
            if (begin >= 0 && begin < end && end <= length) spans.push_back({begin,end,field(cursor.get(),&error)});
        }
        if (U_FAILURE(error)) return JS_ThrowInternalError(ctx,"List fields unavailable");
        std::sort(spans.begin(),spans.end(),[](const Field& a,const Field& b) { return a.begin < b.begin; });
        JSValue result = JS_NewArray(ctx);
        unsigned index = 0;
        size_t position = 0;
        const auto append = [&](const char* type, std::wstring_view text) {
            JSValue part = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, part, "type", JS_NewString(ctx, type));
            JS_SetPropertyStr(ctx, part, "value", js_string(ctx, text));
            return JS_SetPropertyUint32(ctx, result, index++, part);
        };
        for (const auto& span : spans) {
            if (span.begin < position) continue;
            if (span.begin > position && append("literal", output.substr(position, span.begin - position)) < 0) { JS_FreeValue(ctx, result); return JS_EXCEPTION; }
            if (append(span.type == ULISTFMT_ELEMENT_FIELD ? "element" : "literal", output.substr(span.begin,span.end-span.begin)) < 0) { JS_FreeValue(ctx, result); return JS_EXCEPTION; }
            position = span.end;
        }
        if (position < output.size() && append("literal", output.substr(position)) < 0) { JS_FreeValue(ctx, result); return JS_EXCEPTION; }
        return result;
    } catch (...) { return JS_ThrowOutOfMemory(ctx); }
}
JSValue compare(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int handle_class) {
    auto* handle = argc ? static_cast<Handle*>(JS_GetOpaque2(ctx, argv[0], handle_class)) : nullptr;
    if (!handle || !handle->collator || argc != 3) return JS_ThrowTypeError(ctx, "Invalid collator");
    Text a(ctx, argv[1]), b(ctx, argv[2]);
    if (!a.data || !b.data) return JS_EXCEPTION;
    if (a.size > 1024 * 1024 || b.size > 1024 * 1024) return JS_ThrowRangeError(ctx, "Collation input too large");
    UErrorCode error = U_ZERO_ERROR;
    const auto order = ucol_strcollUTF8(handle->collator, a.data, static_cast<int32_t>(a.size), b.data, static_cast<int32_t>(b.size), &error);
    return U_SUCCESS(error) ? JS_NewInt32(ctx, order) : JS_ThrowRangeError(ctx, "Invalid collation input");
}
JSValue info(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int handle_class) {
    auto* handle = argc ? static_cast<Handle*>(JS_GetOpaque2(ctx, argv[0], handle_class)) : nullptr;
    if (!handle) return JS_ThrowTypeError(ctx, "Invalid formatter");
    JSValue result = JS_NewObject(ctx);
    const auto locale = language_tag(handle->locale.c_str());
    JS_SetPropertyStr(ctx, result, "locale", JS_NewStringLen(ctx, locale.data(), locale.size()));
    if (handle->number) {
        for (const auto& [name, attr] : {std::pair{"minimumIntegerDigits", UNUM_MIN_INTEGER_DIGITS},
            {"minimumFractionDigits", UNUM_MIN_FRACTION_DIGITS}, {"maximumFractionDigits", UNUM_MAX_FRACTION_DIGITS}})
            JS_SetPropertyStr(ctx, result, name, JS_NewInt32(ctx, unum_getAttribute(handle->number, attr)));
        JS_SetPropertyStr(ctx, result, "numberingSystem", JS_NewString(ctx, "latn"));
    }
    if (handle->date) {
        JS_SetPropertyStr(ctx, result, "timeZone", js_string(ctx, handle->zone == L"Etc/UTC" || handle->zone == L"Etc/GMT" ? L"UTC" : handle->zone));
        UErrorCode error = U_ZERO_ERROR;
        JS_SetPropertyStr(ctx, result, "calendar", JS_NewString(ctx, ucal_getType(udat_getCalendar(handle->date), &error)));
        UChar pattern[256];
        const auto n = udat_toPattern(handle->date, false, pattern, 256, &error);
        if (U_SUCCESS(error) && n > 0 && n < 256)
            JS_SetPropertyStr(ctx, result, "pattern", JS_NewStringUTF16(ctx, reinterpret_cast<uint16_t*>(pattern), n));
    }
    return result;
}
}

void install_intl_helpers(JSContext* ctx, JSValueConst bridge) {
    JSClassID handle_class = 0;
    JS_NewClassID(JS_GetRuntime(ctx), &handle_class);
    JSClassDef def{};
    def.class_name = "LocaleFormatter";
    def.finalizer = [](JSRuntime*, JSValue value) { delete static_cast<Handle*>(JS_GetOpaque(value, JS_GetClassID(value))); };
    if (JS_NewClass(JS_GetRuntime(ctx), handle_class, &def) < 0) return;
    JSValue state = JS_NewObjectClass(ctx, handle_class);
    if (JS_IsException(state)) return;
    try { JS_SetOpaque(state, new Handle(std::make_shared<Budget>())); }
    catch (...) { JS_FreeValue(ctx, state); JS_ThrowOutOfMemory(ctx); return; }
    JS_SetPropertyStr(ctx, bridge, "intlCreate", JS_NewCFunctionData(ctx, create, 3, handle_class, 1, &state));
    JS_FreeValue(ctx, state);
    JS_SetPropertyStr(ctx, bridge, "intlCanonical", JS_NewCFunction(ctx, canonical, "canonicalLocale", 1));
    JS_SetPropertyStr(ctx, bridge, "intlSupported", JS_NewCFunction(ctx, supported, "supportedLocale", 1));
    JS_SetPropertyStr(ctx, bridge, "intlDefault", JS_NewCFunction(ctx, default_locale, "defaultLocale", 0));
    JS_SetPropertyStr(ctx, bridge, "intlFormat", JS_NewCFunctionMagic(ctx, format, "format", 4, JS_CFUNC_generic_magic, handle_class));
    JS_SetPropertyStr(ctx, bridge, "intlList", JS_NewCFunctionMagic(ctx, format_list, "formatList", 3, JS_CFUNC_generic_magic, handle_class));
    JS_SetPropertyStr(ctx, bridge, "intlCompare", JS_NewCFunctionMagic(ctx, compare, "compare", 3, JS_CFUNC_generic_magic, handle_class));
    JS_SetPropertyStr(ctx, bridge, "intlInfo", JS_NewCFunctionMagic(ctx, info, "resolvedOptions", 1, JS_CFUNC_generic_magic, handle_class));
}
}
