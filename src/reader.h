#pragma once
#include <windows.h>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "page_data.h"

namespace sbl {
class Reader {
public:
    enum class Media { Screen, Print };
    explicit Reader(Media media = Media::Screen);
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    bool load(const std::string& markup, bool dark, int font_px);
    bool load_page(const std::string& markup, const PageData& data, int font_px, bool preserve = false);
    // A serialized DOM includes all previous edits. Subsequent edits take priority at reflow.
    void accept_script_snapshot();
    // Layout coordinates are relative to the viewport (left, top, right, bottom).
    using Rect = std::array<double, 4>;
    struct LayoutBox {
        Rect bounds{}, layout_bounds{}, border{}, padding{}, margin{};
        std::array<double, 9> transform{1,0,0, 0,1,0, 0,0,1};
        unsigned offset_parent = 0;
        bool present = false, inline_box = false, visible = false, transparent = false, fixed = false;
        double scroll_left = 0, scroll_top = 0, scroll_width = 0, scroll_height = 0;
        std::vector<Rect> fragments;
    };
    Rect client_rect(unsigned node) const;
    enum class PseudoBox {
        None, Before, After, Selection, FirstLine, FirstLetter, Prefix, Suffix, Marker, BeforeMarker, AfterMarker
    };
    LayoutBox layout_box(unsigned node, bool fragments = false, PseudoBox pseudo = PseudoBox::None,
                         bool untransformed = false, bool metrics = true) const;
    // Measure pending script output without replacing the visible layout or
    // publishing controls, resource requests or focus from an unfinished turn.
    LayoutBox measure_pending(const std::string& markup, unsigned node) const;
    bool large_stylesheet() const;
    // Resolve a batch of layout observers in one document traversal. Geometry
    // itself is sampled on every update, including nested scrolling.
    void prepare_observations(const std::vector<unsigned>& nodes);
    struct Observation {
        Rect bounds, clipped;
        bool scrollport;
    };
    std::optional<Observation> observation(unsigned node, unsigned root, const Rect& scroll_margin,
                                           unsigned percent) const;
    struct ScrollDestination {
        double x, y;
        unsigned inline_target = 0, block_target = 0;
    };
    // Resolve the end position once, before an optional smooth interpolation.
    ScrollDestination scroll_destination(unsigned node, double left, double top, bool relative,
                                         unsigned target = 0, int horizontal = 0, int vertical = 0) const;
    bool scroll_element(unsigned node, double left, double top);
    // Returns nullopt if the caller must publish a full snapshot, otherwise
    // whether a changed opacity needs painting.
    std::optional<bool> sample_opacity(const std::vector<std::pair<unsigned, float>>& samples, RECT* damage = nullptr);
    struct PseudoSample { unsigned node; PseudoBox pseudo; float opacity; std::string transform; };
    std::optional<bool> sample_pseudo(const std::vector<PseudoSample>& samples, RECT* damage = nullptr);
    // A contained wheel at the edge is consumed without moving any pixels.
    bool wheel(int x, int y, int amount, bool horizontal, unsigned& moved, RECT* damage = nullptr);
    bool focus_element(unsigned node);
    // Markers for the hovered, pressed, focused and visibly focused elements.
    std::array<unsigned, 4> selector_states() const;
    // Flat node/axis pairs. Bit 0 is the inline axis and bit 1 the block axis.
    std::vector<unsigned> snap_states() const;
    std::string interaction_style(unsigned node, const std::string& property) const;
    // An empty type string closes the transition. Each named region has its
    // own blend weight, expressed as the opacity of the outgoing image.
    struct TransitionRegion { Rect bounds; double weight; };
    bool transition_state(std::string types, bool capture = false);
    void transition_frame(double weight, std::vector<TransitionRegion> regions);
    std::vector<unsigned> elements_at(double x, double y, bool first) const;
    // Text nodes have no HTML marker. Address runs by UTF-16 offsets into
    // the concatenated direct text children of their marked parent.
    struct TextFragment { Rect bounds; unsigned start, end; };
    std::vector<TextFragment> text_rects(unsigned parent, unsigned start, unsigned end, bool untransformed = false) const;
    std::optional<bool> match_media(const std::string& query) const;
    std::vector<std::pair<unsigned, std::string>> edited_controls() const;
    std::vector<std::string> take_image_requests();
    // Notify after installing a decoded raster in PageData. Multiple arrivals
    // can be presented together, using the most expensive required update.
    enum class ImageUpdate { None, Paint, Layout, Rebuild };
    ImageUpdate image_ready(const std::string& key);
    void reflow_images();
    std::vector<std::string> take_style_requests();
    // Resolves the URL against the document base, without requesting new resources.
    // The caller checks the script origin before sharing the returned sheet.
    const Stylesheet* loaded_stylesheet(std::string& url) const;
    HMENU take_select_menu(POINT& origin, unsigned& node);
    bool select_option(unsigned node, int index);
    Action take_action();
    bool refresh_submission(Action& action);
    bool refresh_video(Action& action);
    // Script events (script node, event kind) the last interaction raised, in dispatch order.
    std::vector<std::pair<unsigned, std::string>> take_events();
    bool key(UINT key, bool shift, bool ctrl);
    bool character(wchar_t ch);
    bool editing() const;
    bool scroll_anchor(const std::string& name);
    bool refresh_local_links();
    void discard_surface();
    void resize(int width, int height);
    void paint(HDC target, RECT dirty);
    struct Sheet { int start, rows; }; // Zero rows denotes a parity blank.
    struct Pagination { std::vector<Sheet> sheets; bool truncated = false; };
    Pagination print_pages(int limit) const;
    // Print up to one viewport of document rows without clamping to the last scroll position.
    bool print_sheet(HDC target, int first_row, int output_width, int output_height, int rows = -1);
    int height() const;
    bool allows_user_scroll() const;
    int scroll() const;
    void scroll_to(int y);
    // A window may reuse the previous viewport by shifting its pixels by dy.
    // Repaint the uncovered strip and the old/new ink of pinned elements.
    struct ScrollUpdate {
        int dy = 0;
        bool repaint_all = false;
        std::vector<RECT> overlays;
    };
    ScrollUpdate scroll_viewport(int y);
    // Returns true when the document asked for a repaint (hover, focus or selection change).
    bool mouse(UINT message, int x, int y);
    // Moves the link focus. Returns true when a link took the focus; false when the document has no
    // links or the step would wrap, in which case the document focus is cleared so the shell can
    // continue its own focus order.
    bool focus_next(bool reverse);
    void activate();
    std::string take_link();
    std::string selection() const;
    void select_all();
    std::size_t peak_pixels_bytes() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
