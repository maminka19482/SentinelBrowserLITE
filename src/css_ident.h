#pragma once
#include <functional>
#include <optional>
#include <string>

namespace litehtml {
using css_attribute_reader = std::function<std::optional<std::string>(const std::string&)>;
// Resolve identifiers for CSSOM reads and the motion player before layout exists.
std::optional<std::string> substitute_identifiers(const std::string& value, int index, int count,
                                                   const css_attribute_reader& read);
}
