#pragma once

#include "css_transform.h"
#include <litehtml/css_tokenizer.h>

namespace litehtml {
struct offset_values;
using offset_ptr = std::shared_ptr<const offset_values>;
// offset-position, -path, -distance, -rotate, -anchor in cascade order.
using offset_parts = std::array<const offset_values*, 5>;
offset_ptr parse_offset(TransformOption key, const css_token_vector& tokens);
offset_ptr compute_offset(const html_tag*, const font_metrics&, const offset_parts&);
struct offset_sample { double x, y, anchor_x, anchor_y, angle; };
offset_sample sample_offset(const render_item&, const position& box, double origin_x, double origin_y,
                            const offset_values&);
void append_offset_signature(std::string&, const offset_values&);
}
