#pragma once
#include <litehtml/web_color.h>

namespace litehtml {
// The live reader uses a light preference, with a dark palette for documents
// or subtrees that opt into dark alone.
inline const web_color dark_canvas{18, 18, 18};
inline const web_color dark_canvas_text{238, 238, 238};
const web_color* system_color(const std::string& name, bool dark);
}
