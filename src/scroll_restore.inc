// Reader::Impl helpers. A script snapshot, a late image or an imported style
// can replace the whole litehtml tree. Keep just the positions of scrolled
// boxes and one visible anchor each, never nodes from the old document.
using ScrollNode = litehtml::element::ptr;

struct ScrollRef {
    unsigned id = 0;
    std::vector<size_t> path;

    explicit ScrollRef(ScrollNode node) : id(marker(node)) {
        // Non-script pages omit data-sbl on ordinary elements. Their tree
        // order stays stable when an image finishes decoding. The path also
        // avoids searching the entire document on unchanged script snapshots.
        while(auto parent = node->parent()) {
            const auto& siblings = parent->children();
            path.push_back(std::find(siblings.begin(), siblings.end(), node) - siblings.begin());
            node = std::move(parent);
        }
    }

    ScrollNode locate(const ScrollNode& root) const {
        if(path.empty()) return root;
        auto node = root;
        for(auto i = path.rbegin(); i != path.rend(); ++i) {
            if(*i >= node->children().size()) { node.reset(); break; }
            node = node->children()[*i];
        }
        if(id && marker(node) != id) return find_node(root, id);
        return node;
    }
};

struct ScrollRecord {
    ScrollRef port;
    double x, y;
    std::optional<ScrollRef> anchor;
    double visible_top = 0;
};

static bool excluded_anchor(const ScrollNode& node) {
    using namespace litehtml;
    return node->css().get_display() == display_none ||
           is_one_of(node->css().get_position(), element_position_fixed, element_position_sticky) ||
           interaction_keyword(node.get(), Interaction::overflow_anchor) == "none";
}

static litehtml::position anchor_box(const ScrollNode& node) {
    const auto item = node->get_render_item();
    auto box = item->get_placement();
    box += item->get_paddings();
    box += item->get_borders();
    return box;
}

static ScrollNode visible_anchor(const ScrollNode& parent, const litehtml::position& region) {
    using namespace litehtml;
    for(const auto& child : parent->children()) {
        if(child->is_text() || child->is_comment() || excluded_anchor(child) ||
           is_one_of(child->tag(), __tag_before_, __tag_after_)) continue;
        const auto item = child->get_render_item();
        if(!item || child->css().get_display() == display_contents) {
            if(auto inner = visible_anchor(child, region)) return inner;
            continue;
        }
        if(item->skip() || !item->is_visible()) continue;
        const auto box = anchor_box(child);
        if(box.right() <= region.left() || box.left() >= region.right() ||
           box.bottom() <= region.top() || box.top() >= region.bottom()) continue;
        const bool viable = box.width.value() > 0 && box.height.value() > 0 &&
                            child->css().get_display() != display_inline;
        if(viable && box.left() >= region.left() && box.right() <= region.right() &&
           box.top() >= region.top() && box.bottom() <= region.bottom()) return child;
        // Partly visible boxes can contain a more stable descendant, but
        // another scrollport handles movement inside its own content.
        if(!item->uses_overflow_scroll_view())
            if(auto inner = visible_anchor(child, region)) return inner;
        if(viable) return child;
    }
    return {};
}

double port_top(const ScrollNode& port) const {
    if(port == doc->root()) return offset;
    const auto item = port->get_render_item();
    return (item->get_placement().top() - item->get_paddings().top).value();
}

std::vector<ScrollRecord> save_scroll() const {
    using namespace litehtml;
    std::vector<ScrollRecord> positions;
    const auto save = [&](const ScrollNode& port, double x, double y) {
        auto& record = positions.emplace_back(ScrollRecord{ScrollRef(port), x, y, std::nullopt});
        if(y <= 0 || interaction_keyword(port.get(), Interaction::overflow_anchor) == "none") return;
        const auto item = port->get_render_item();
        position region(0, offset, width, height);
        if(port != doc->root()) {
            region = item->get_placement();
            region += item->get_paddings();
        }
        const auto start = region.top().value();
        const auto inset = [&](Interaction key) {
            return pixel_t(static_cast<float>(scroll_edge(port, key, region.height.value())));
        };
        const auto top = inset(Interaction::padding_top), bottom = inset(Interaction::padding_bottom);
        region.y += top;
        region.height -= top + bottom;
        if(region.height.value() <= 0) return;
        if(const auto anchor = visible_anchor(port, region)) {
            record.anchor.emplace(anchor);
            record.visible_top = anchor_box(anchor).top().value() - start;
        }
    };
    // Keep a deliberate return to the origin across later snapshots. The
    // reader records the individual scrollers as they move, so one scrolled
    // panel doesn't force a scan of every element in a long document.
    if(root_scrolled || offset) save(doc->root(), 0, offset);
    for(const auto& port : scrolled_ports) {
        const auto item = port->get_render_item();
        if(item && item->uses_overflow_scroll_view())
            save(port, item->get_scroll_left().value(), item->get_scroll_top().value());
    }
    return positions;
}

void restore_scroll(const std::vector<ScrollRecord>& positions) {
    using namespace litehtml;
    for(const auto& record : positions) {
        const auto port = record.port.locate(doc->root());
        if(!port || !port->get_render_item()) continue;
        const bool root = port == doc->root();
        double y = record.y;
        if(record.anchor && interaction_keyword(port.get(), Interaction::overflow_anchor) != "none") {
            const auto anchor = record.anchor->locate(doc->root());
            auto parent = anchor;
            for(; parent && parent != port; parent = parent->parent()) {
                if(excluded_anchor(parent)) break;
                const auto item = parent->get_render_item();
                if(parent != anchor && item && item->uses_overflow_scroll_view()) break;
            }
            if(parent == port && anchor && anchor->get_render_item() && anchor->get_render_item()->is_visible()) {
                const double current = root ? offset : port->get_render_item()->get_scroll_top().value();
                y = current + anchor_box(anchor).top().value() - port_top(port) - record.visible_top;
            }
        }
        if(root) {
            root_scrolled = true;
            offset = static_cast<int>(std::round(std::clamp(y, 0., double(max_offset()))));
            doc->set_viewport_scroll(0, offset);
        } else if(port->get_render_item()->uses_overflow_scroll_view()) {
            scrolled_ports.insert(port);
            scroll_item(port, pixel_t(static_cast<float>(record.x)), pixel_t(static_cast<float>(y)));
        }
    }
}
