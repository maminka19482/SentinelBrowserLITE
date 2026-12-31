#include "file_actions.h"

#include "image.h"
#include "reader.h"

#include <commdlg.h>

#include <algorithm>
#include <string_view>

namespace sbl {
namespace {

constexpr wchar_t kTitle[] = L"Sentinel Browser Lite";
constexpr std::size_t kMaxPathChars = 32768;

void notify(HWND owner, const wchar_t* text, UINT icon = MB_ICONERROR) {
    MessageBoxW(owner, text, kTitle, MB_OK | icon);
}

bool file_exists(const std::filesystem::path& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// Writes bytes in 1 MiB chunks. A half-written CREATE_NEW file is removed again,
// so a failed save cannot leave a truncated page where nothing was before.
bool write_bytes(const std::filesystem::path& path, std::string_view bytes, DWORD disposition) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, disposition,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    std::size_t done = 0;
    while (done < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - done, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(file, bytes.data() + done, chunk, &written, nullptr) || written != chunk) {
            ok = false;
            break;
        }
        done += written;
    }
    CloseHandle(file);
    if (!ok && disposition == CREATE_NEW) DeleteFileW(path.c_str());
    return ok;
}

}  // namespace

// ---- command line ---------------------------------------------------------

bool parse_webp_cli(const std::vector<std::wstring>& args, WebpCli& out) {
    if (args.size() < 3 || args.size() > 4) return false;
    if (args[0] != L"--webp") return false;
    if (args[1].empty() || args[2].empty()) return false;

    unsigned edge = webp_default_edge;
    if (args.size() == 4) {
        const std::wstring& value = args[3];
        // Digits only: no sign, no spaces, no locale digits, no overflow.
        if (value.empty() || value.size() > 4) return false;
        unsigned parsed = 0;
        for (const wchar_t ch : value) {
            if (ch < L'0' || ch > L'9') return false;
            parsed = parsed * 10 + static_cast<unsigned>(ch - L'0');
        }
        if (parsed == 0 || parsed > webp_max_edge) return false;
        edge = parsed;
    }

    out.input = args[1];
    out.output = args[2];
    out.max_edge = edge;
    return true;
}

bool webp_cli(const std::vector<std::wstring>& args) {
    WebpCli parsed;
    if (!parse_webp_cli(args, parsed)) return false;
    return export_webp(parsed.input, parsed.output, parsed.max_edge);
}

// ---- dialogs --------------------------------------------------------------

void convert_dialog(HWND owner) {
    std::vector<wchar_t> source(kMaxPathChars, L'\0');
    OPENFILENAMEW open{sizeof(open)};
    open.hwndOwner = owner;
    open.lpstrFile = source.data();
    open.nMaxFile = static_cast<DWORD>(source.size());
    open.lpstrTitle = L"Choose a PNG to convert to WebP";
    open.lpstrFilter = L"PNG images\0*.png\0All files\0*.*\0";
    open.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&open)) return;

    const std::filesystem::path input(source.data());
    if (input.empty()) return;

    // Prefill the matching .webp next to the source, but the user decides.
    std::filesystem::path suggested = input.parent_path() / input.stem();
    suggested += L".webp";
    const std::wstring suggestion = suggested.wstring();

    std::vector<wchar_t> target(kMaxPathChars, L'\0');
    if (suggestion.size() < target.size())
        std::copy(suggestion.begin(), suggestion.end(), target.begin());

    OPENFILENAMEW save{sizeof(save)};
    save.hwndOwner = owner;
    save.lpstrFile = target.data();
    save.nMaxFile = static_cast<DWORD>(target.size());
    save.lpstrTitle = L"Save the WebP as";
    save.lpstrFilter = L"WebP images\0*.webp\0All files\0*.*\0";
    save.lpstrDefExt = L"webp";
    // No OFN_OVERWRITEPROMPT: an occupied name is refused, never replaced.
    save.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&save)) return;

    std::filesystem::path output(target.data());
    if (output.empty()) return;
    if (output.extension().empty()) output += L".webp";
    if (file_exists(output)) {
        notify(owner,
               L"That file already exists. Choose another name: converting never replaces an "
               L"existing file.");
        return;
    }
    // export_webp repeats the CREATE_NEW check, so a race cannot overwrite either.
    if (!export_webp(input, output, webp_default_edge))
        notify(owner,
               L"The PNG could not be converted. Choose a valid, nonempty PNG no larger than "
               L"16 MiB.");
}

void save_page(HWND owner, const std::string& markup) {
    if (markup.empty()) {
        notify(owner, L"There is no page to save.", MB_ICONINFORMATION);
        return;
    }

    std::vector<wchar_t> name(kMaxPathChars, L'\0');
    const std::wstring suggested = L"page.html";
    std::copy(suggested.begin(), suggested.end(), name.begin());

    OPENFILENAMEW save{sizeof(save)};
    save.hwndOwner = owner;
    save.lpstrFile = name.data();
    save.nMaxFile = static_cast<DWORD>(name.size());
    save.lpstrTitle = L"Save this page";
    save.lpstrFilter = L"HTML pages\0*.html;*.htm\0All files\0*.*\0";
    save.lpstrDefExt = L"html";
    save.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY |
                 OFN_EXPLORER;
    if (!GetSaveFileNameW(&save)) return;

    std::filesystem::path path(name.data());
    if (path.empty()) return;
    if (path.extension().empty()) path += L".html";

    // CREATE_ALWAYS only when the file exists and the dialog already asked;
    // CREATE_NEW otherwise, so a name that appeared meanwhile is not clobbered.
    const DWORD disposition = file_exists(path) ? CREATE_ALWAYS : CREATE_NEW;
    if (!write_bytes(path, markup, disposition))
        notify(owner, L"The page could not be saved. Choose a writable folder and try again.");
}

// ---- printing -------------------------------------------------------------

int print_page_height(int logical_width, int printable_width, int printable_height) {
    if (logical_width <= 0 || printable_width <= 0 || printable_height <= 0) return 0;
    const long long scaled = static_cast<long long>(logical_width) * printable_height;
    const long long rounded = (scaled + printable_width / 2) / printable_width;
    if (rounded <= 0) return 0;
    return static_cast<int>(std::clamp<long long>(rounded, print_min_height, print_max_height));
}

PrintPagination paginate_pages(int document_height, int page_height) {
    PrintPagination result;
    if (document_height <= 0 || page_height <= 0) return result;
    const long long needed =
        (static_cast<long long>(document_height) + page_height - 1) / page_height;
    result.pages = static_cast<int>(std::min<long long>(needed, print_max_pages));
    result.truncated = needed > print_max_pages;
    return result;
}

void print_page(HWND owner, const std::string& markup, const PageData* data) {
    if (markup.empty()) {
        notify(owner, L"There is no page to print.", MB_ICONINFORMATION);
        return;
    }

    PRINTDLGW dialog{};
    dialog.lStructSize = static_cast<DWORD>(sizeof(dialog));
    dialog.hwndOwner = owner;
    // Nothing is carried over from an earlier run: the dialog allocates its own
    // device mode below and everything is freed when this call returns.
    // A hook keeps the dialog in process. The Windows 11 print proxy can
    // re-enable the owner on Cancel while PrintDlgW still waits for it.
    dialog.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOPAGENUMS | PD_HIDEPRINTTOFILE | PD_ENABLEPRINTHOOK;
    dialog.lpfnPrintHook = [](HWND, UINT, WPARAM, LPARAM) -> UINT_PTR { return 0; };

    // One guard for the DC and the two global blocks PrintDlg owns, so a cancel,
    // an error and a completed job all clean up the same way.
    struct DialogGuard {
        PRINTDLGW& dialog;
        ~DialogGuard() {
            if (dialog.hDC) DeleteDC(dialog.hDC);
            if (dialog.hDevMode) GlobalFree(dialog.hDevMode);
            if (dialog.hDevNames) GlobalFree(dialog.hDevNames);
        }
    } guard{dialog};

    if (!PrintDlgW(&dialog)) {
        if (CommDlgExtendedError()) notify(owner, L"The print dialog could not be opened.");
        return;
    }
    HDC printer = dialog.hDC;
    if (!printer) return;

    const int printable_width = GetDeviceCaps(printer, HORZRES);
    const int printable_height = GetDeviceCaps(printer, VERTRES);
    const int page_height = print_page_height(print_logical_width, printable_width, printable_height);
    if (page_height <= 0) {
        notify(owner, L"The printer reported no usable page area.");
        return;
    }

    // A temporary Reader that lives for this job only: paper mode for plain
    // markup, page mode when the caller supplied the live page data.
    Reader reader(Reader::Media::Print);
    reader.resize(print_logical_width, page_height);
    const bool loaded = data ? reader.load_page(markup, *data, print_font_px)
                             : reader.load(markup, false, print_font_px);
    if (!loaded) {
        notify(owner, L"This page could not be prepared for printing.");
        return;
    }

    const auto pagination = reader.print_pages(print_max_pages);
    if (pagination.sheets.empty()) {
        notify(owner, L"There is no page to print.", MB_ICONINFORMATION);
        return;
    }
    // Printer DC coordinates already start at the printable area's top left.
    int draw_width = printable_width;
    int draw_height = MulDiv(page_height, printable_width, print_logical_width);
    if (draw_height > printable_height) {
        draw_height = printable_height;
        draw_width = MulDiv(print_logical_width, printable_height, page_height);
    }
    if (draw_width <= 0 || draw_height <= 0) {
        notify(owner, L"The printer reported no usable page area.");
        return;
    }

    DOCINFOW doc{};
    doc.cbSize = static_cast<int>(sizeof(doc));
    doc.lpszDocName = L"Sentinel Browser Lite";
    if (StartDocW(printer, &doc) <= 0) {
        notify(owner, L"The printer could not start this document.");
        return;
    }

    SetStretchBltMode(printer, HALFTONE);
    SetBrushOrgEx(printer, 0, 0, nullptr);

    bool ok = true;
    for (const auto& sheet : pagination.sheets) {
        if (!ok) break;
        if (StartPage(printer) <= 0) {
            ok = false;
            break;
        }
        if (sheet.rows) ok = reader.print_sheet(printer, sheet.start, draw_width, draw_height, sheet.rows);
        if (EndPage(printer) <= 0) ok = false;
    }

    if (ok) {
        if (EndDoc(printer) <= 0) ok = false;
    } else {
        AbortDoc(printer);
    }

    if (!ok) {
        notify(owner, L"Printing did not finish. The printer may be offline or out of paper.");
    } else if (pagination.truncated) {
        notify(owner, L"Only the first pages of this document were printed.", MB_ICONINFORMATION);
    }
}

}  // namespace sbl
