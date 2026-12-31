#pragma once
#include <string_view>

namespace litehtml {
class element;
class html_tag;

// Script snapshots keep current state separate from checked/selected defaults.
struct control_state {
    bool edited = false;
    bool committed = false;
    bool mixed = false;
    bool restore(const element& node, bool initial = false);
};
bool commit_control(element& node);
bool same_form(const element& lhs, const element& rhs);
bool defined_name(std::string_view tag);
bool matches_meter(std::string_view selector, std::string_view value, std::string_view min,
                   std::string_view max, std::string_view low, std::string_view high, std::string_view optimum);

// The DOM and native controls share the checks that depend on the field's value.
struct field_constraints {
    std::string_view type, value, min, max, step, initial, min_length, max_length;
    bool required = false, multiple = false, edited = false;
};
enum field_issue : unsigned {
    missing = 1, bad_input = 2, wrong_type = 4, too_short = 8, too_long = 16,
    too_low = 32, too_high = 64, wrong_step = 128, range_applies = 256
};
unsigned field_validity(const field_constraints& field);
bool matches_control(const html_tag& node, std::string_view selector);
bool value_affects_selectors(const element& node);
bool content_sized_field(const element* node);
} // namespace litehtml
