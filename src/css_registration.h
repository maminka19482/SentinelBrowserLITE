#pragma once
#include <litehtml/stylesheet.h>

namespace litehtml {
// CSSOM also needs the decoded syntax string and the original initial-value
// spacing. The renderer only retains the parsed forms.
struct registration_text {
    std::string syntax, initial;
};
bool parse_registration(const raw_rule&, std::string&, registered_property&, registration_text*);
}
