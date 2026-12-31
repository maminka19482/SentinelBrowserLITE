#pragma once
#include <litehtml/css_tokenizer.h>
#include <optional>

namespace litehtml {
std::optional<double> sample_easing(const css_token&, double);
}
