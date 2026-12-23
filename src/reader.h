#pragma once
#include <windows.h>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "page_data.h"

namespace sbl {
class Reader {
public:
    Reader();
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    bool load(const std::string& markup, bool dark, int font_px);
    bool load_page(const std::string& markup, const PageData& data, int font_px, bool preserve = false);
    // A serialized DOM includes all previous edits. Subsequent edits take priority at reflow.
    void accept_script_snapshot();
    std::vector<std::pair<unsigned, std::string>> edited_controls() const;
    std::vector<std::string> take_image_requests();
    HMENU take_select_menu(POINT& origin, unsigned& node);
    bool select_option(unsigned node, int index);
    Action take_action();
    bool refresh_submission(Action& action);
    // Script events (script node, event kind) the last interaction raised, in dispatch order.
    std::vector<std::pair<unsigned, std::string>> take_events();
    bool key(UINT key, bool shift, bool ctrl);
    bool character(wchar_t ch);
    bool editing() const;
    bool scroll_anchor(const std::string& name);
    void discard_surface();
    void resize(int width, int height);
    void paint(HDC target, RECT dirty);
    // Print up to one viewport of document rows without clamping to the last scroll position.
    bool print_sheet(HDC target, int first_row, int output_width, int output_height);
    int height() const;
    int scroll() const;
    void scroll_to(int y);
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
