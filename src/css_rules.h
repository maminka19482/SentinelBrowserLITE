#pragma once
#include "css_support.h"
#include <litehtml/stylesheet.h>

namespace sbl {
using UnicodeRange = std::pair<unsigned, unsigned>;
bool font_unicode_range(const litehtml::css_token_vector& tokens, UnicodeRange& result);
bool valid_font_descriptor(const std::string& name, const litehtml::css_token_vector& tokens);
bool valid_palette_descriptor(const std::string& name, const litehtml::css_token_vector& tokens);
bool valid_feature_value(const std::string& kind, const std::string& name, const litehtml::css_token_vector& tokens);
bool append_css_rule(std::vector<StyleRule>& out, const litehtml::raw_rule& rule,
                     const std::string& kind, RuleContext context, bool namespaces);
}
