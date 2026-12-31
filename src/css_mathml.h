#pragma once
#include <memory>
#include <string>
#include <string_view>

namespace litehtml {
class render_item;
class render_item_block;
extern const char math_styles[];
int math_transform_keyword(std::string_view keyword);
void transform_math_text(std::string& text, int transform);
std::shared_ptr<render_item> init_math_layout(render_item_block& source);
}

