#include "css_background_clip.h"
#include "css_shapes.h"
#include "css_transform.h"
#include <litehtml/document_container.h>
#include <litehtml/el_text.h>
#include <litehtml/render_item.h>

namespace litehtml {
// CSS Backgrounds 4 §2.8 includes in-flow and floated descendants. Use the
// existing text painter for the final shaped and truncated runs as well as
// their decorations, omitting selection, shadows and descendant backgrounds.
void render_item::draw_background_text(uint_ptr hdc, pixel_t x, pixel_t y, const position* clip,
                                       const clipping* chain) const {
    position origin = m_pos;
    origin.x += x - get_scroll_left();
    origin.y += y - get_scroll_top();
    clipping own;
    const auto* child_chain = make_children_clipping(x,y,chain,own);
    auto* container = src_el()->get_document()->container();
    for(const auto& child : m_children) {
        if(!child->paints_subtree() || (clip && !child->intersects_paint(*clip,origin.x,origin.y))) continue;
        if(is_one_of(child->css().get_position(),element_position_absolute,element_position_fixed)) continue;
        if(child->src_el()->is_text()) {
            if(!child->children().empty()) {
                child->draw_background_text(hdc,origin.x,origin.y,clip,child_chain);
            } else if(child->is_visible()) {
                auto& text = static_cast<el_text&>(*child->src_el());
                text.draw_run(hdc,origin.x,origin.y,clip,child_chain,child,true);
            }
            continue;
        }
        if(child->children().empty()) continue;
        transform_scope transform(container,hdc,*child,origin.x,origin.y,child_chain);
        if(!transform.visible) continue;
        shapes::Clip path(container,hdc,*child,origin.x,origin.y);
        child->draw_background_text(hdc,origin.x,origin.y,transform.active() ? nullptr : clip,
                                    transform.active() ? nullptr : child_chain);
    }
    if(is_visible() && css().limit() && css().limit()->marker) draw_block_ellipsis(hdc,origin,child_chain);
}
}
