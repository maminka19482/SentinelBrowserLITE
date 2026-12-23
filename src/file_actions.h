#pragma once
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

#include "page_data.h"

// Shell-facing actions that are not the browser window itself: the --webp
// command line, the PNG -> WebP and save-page dialogs, and native printing.
// Nothing here writes a file or talks to a printer before the user picked the
// destination in a common dialog.
//
// Link requirements: comdlg32 (PrintDlgW, GetOpenFileNameW, GetSaveFileNameW),
// gdi32 and user32 through `native`, and `image` for export_webp (which brings
// libwebp and windowscodecs with it).

namespace sbl {

// ---- --webp ---------------------------------------------------------------
//   --webp <input.png> <output.webp> [max-edge]
//
// max-edge is ASCII digits only and bounded to 1..1536; omitting it means 1280.
// The WebP is published with CREATE_NEW, so an existing destination is never
// replaced and a refused or failed run leaves no file behind.
inline constexpr unsigned webp_default_edge = 1280;
inline constexpr unsigned webp_max_edge = 1536;

// The parsed command line, split out so the contract is testable without a file
// system or a comdlg32 dialog.
struct WebpCli {
    std::filesystem::path input;
    std::filesystem::path output;
    unsigned max_edge = webp_default_edge;
};
bool parse_webp_cli(const std::vector<std::wstring>& args, WebpCli& out);
bool webp_cli(const std::vector<std::wstring>& args);

// ---- dialogs --------------------------------------------------------------
// PNG in, WebP out, both chosen in common dialogs. Always 1280 max edge, and a
// name that already exists is refused instead of replaced.
void convert_dialog(HWND owner);

// Saves the loaded markup as UTF-8 to a .html path the user picks, asking before
// an existing file is replaced.
void save_page(HWND owner, const std::string& markup);

// ---- printing -------------------------------------------------------------
// The print layout uses 900 logical pixels across and sends one strip at a time.
inline constexpr int print_logical_width = 900;
inline constexpr int print_font_px = 16;
inline constexpr int print_min_height = 240;
inline constexpr int print_max_height = 2400;
inline constexpr int print_max_pages = 400;

// Logical page height for the printable area, clamped to
// print_min_height..print_max_height. Zero when the area is unusable.
int print_page_height(int logical_width, int printable_width, int printable_height);

struct PrintPagination {
    int pages = 0;        // pages to render, capped at print_max_pages
    bool truncated = false;
};
// Page n covers [n*page_height, (n+1)*page_height), so no line is drawn twice.
PrintPagination paginate_pages(int document_height, int page_height);

// Prints with PRINTER dialog -> PD_RETURNDC, then StartDoc/StartPage/EndPage/
// EndDoc on a temporary Reader that lives only for this call. Null data prints
// the markup in reader paper mode; otherwise the page data is used, so live
// pages keep their images and styles.
void print_page(HWND owner, const std::string& markup, const PageData* data);

}  // namespace sbl
