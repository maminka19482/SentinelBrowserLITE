cmake_minimum_required(VERSION 3.24)
project(SentinelBrowserLITE LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use an x64 Visual Studio developer shell on Windows.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/utf-8)
set(LITEHTML_ENABLE_LINT OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(rev 15a877d5f53bd3f3ccf53ff1ed82c984e0f3b6fe)
function(unpack name url digest dest)
    set(zip "${CMAKE_BINARY_DIR}/${name}.zip")
    file(DOWNLOAD "${url}" "${zip}" EXPECTED_HASH SHA256=${digest} TLS_VERIFY ON TIMEOUT 90)
    if(NOT EXISTS "${dest}/.pin-${digest}")
        file(ARCHIVE_EXTRACT INPUT "${zip}" DESTINATION "${dest}")
        file(TOUCH "${dest}/.pin-${digest}")
    endif()
endfunction()
unpack(litehtml "https://codeload.github.com/litehtml/litehtml/zip/${rev}"
    6b0ab2281390b1220d3df94f630c89bd9234a72b09f2f41edc76d4588ccda12e "${CMAKE_BINARY_DIR}/vendor")
unpack(qjs "https://codeload.github.com/quickjs-ng/quickjs/zip/refs/tags/v0.18.0"
    f640eeed1c91ceee5c26e6d0b939765c906ef46936db2956b169aff5c3726b7e "${CMAKE_BINARY_DIR}/vendor")
set(qjs_dir "${CMAKE_BINARY_DIR}/vendor/quickjs-0.18.0")
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
add_subdirectory("${qjs_dir}" quickjs-build EXCLUDE_FROM_ALL)
include(cmake/litehtml.cmake)
include(cmake/quickjs.cmake)
set(css_patches viewport display3 color4 values4 backgrounds4 conditional4 images3 values3 color5 env1
    flexbox1 align3 borders4 logical1 selectors4 variables1 overflow3 color3
    content3 variables2 values5 backgrounds3 advanced_values advanced_colors advanced_images)
prepare_litehtml(lite ${rev} ${css_patches} conditions scrollmetrics registered_properties advanced_substitutions motion disclosure advanced_random interaction style_sharing advanced_sizing fonts advanced_containment sparse_layout view_transitions counters advanced_queries breaks share_selectors dom_storage compact_render compact_length compact_text tree_storage text_layout parser_storage scoped_sharing transforms image_layout cascade anchor_layout svg_paint local_fonts gaps rhythm border_shapes clamp text_decorations shapes load_tracing mathml visibility nesting layout_sizing tiling selector_states border_images sticky renderer_storage sticky_flow paint_culling field_sizing flow_root identifier_values font_fallback scroll_features typographic oblique_fonts filter_effects font_palettes blending background_clip text_fill structural_selectors hyphenation snap_states color_scheme borrow_source stylesheet_links
    inline_styles selector_fidelity line_storage text_storage2 inline_storage descendant_layout flex_storage svg_descendants
    streamed_stylesheets snapshot_styles pending_images whitespace_runs style_cache scroll_overlays mixed_spaces
    candidate_index compact_declarations scroll_text raw_text borrow_stylesheets selector_branches raw_prefix sparse_styles
    viewport_overflow stylesheet_sources shared_tokens response_decoding)
add_subdirectory("${lite}" litehtml-build EXCLUDE_FROM_ALL)
# Page-defined CSS and HTML names must be released with their layout document.
set_source_files_properties("${lite}/src/string_id.cpp" TARGET_DIRECTORY litehtml PROPERTIES HEADER_FILE_ONLY ON)
target_sources(litehtml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/page_names.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_sharing.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_color_scheme.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_nesting.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_selectors.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_controls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_cascade.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_transform.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_blend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_background_clip.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_offset.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_shapes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_borders.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_border_images.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_queries.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_images.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_anchors.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_gaps.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_rhythm.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_clamp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_mathml.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_registration.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_easing.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_interaction.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_svg.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_fonts.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_text.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_pseudos.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_breaks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/css_motion.cpp")
target_include_directories(litehtml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
option(SBL_TRACE_LOAD "Enable opt-in page load timing and memory diagnostics" OFF)
if(SBL_TRACE_LOAD)
    # The HTTP-only tests do not link the renderer. All participants use one
    # trace writer and the same process-wide clock in diagnostic builds.
    add_library(load_profile STATIC src/load_profile.cpp)
    target_compile_definitions(load_profile PUBLIC SBL_TRACE_LOAD PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(load_profile PRIVATE psapi)
    target_compile_definitions(litehtml PRIVATE SBL_TRACE_LOAD NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
set(webp_rev 4fa21912338357f89e4fd51cf2368325b59e9bd9)
unpack(libwebp "https://codeload.github.com/webmproject/libwebp/zip/${webp_rev}"
    a1e18776b2bfdf59db4089cefb7453d3207bb6e77c24d649e0757e3a08fdca14 "${CMAKE_BINARY_DIR}/vendor")
set(webp_dir "${CMAKE_BINARY_DIR}/vendor/libwebp-${webp_rev}")
foreach(tool ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO LIBWEBPMUX WEBPMUX EXTRAS)
    set(WEBP_BUILD_${tool} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${webp_dir}" webp-build EXCLUDE_FROM_ALL)

# Keep the filter snapshot buildable after upstream removes an old revision.
configure_file(data/hagezi-light.txt "${CMAKE_BINARY_DIR}/hagezi-light.txt" COPYONLY)
configure_file(licenses/hagezi.txt "${CMAKE_BINARY_DIR}/hagezi-LICENSE.txt" COPYONLY)

add_library(native INTERFACE)
if(SBL_TRACE_LOAD)
    target_link_libraries(native INTERFACE load_profile)
endif()
target_include_directories(native INTERFACE src)
target_compile_definitions(native INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(native INTERFACE /W4 /permissive- /EHsc)
target_link_libraries(native INTERFACE user32 gdi32 shlwapi ole32)

enable_testing()
foreach(unit article navigation reader filter image http script file_actions document)
    add_library(${unit} STATIC src/${unit}.cpp)
    target_link_libraries(${unit} PUBLIC native)
    add_executable(${unit}_test tests/${unit}_test.cpp)
    target_link_libraries(${unit}_test PRIVATE ${unit})
    add_test(NAME ${unit} COMMAND ${unit}_test)
endforeach()
target_link_libraries(article PRIVATE gumbo)
target_link_libraries(document PRIVATE gumbo)
add_library(text_encoding STATIC src/text_encoding.cpp)
target_link_libraries(text_encoding PUBLIC native PRIVATE litehtml)
add_executable(text_encoding_test tests/text_encoding_test.cpp)
target_link_libraries(text_encoding_test PRIVATE text_encoding document reader)
add_test(NAME text_encoding COMMAND text_encoding_test)
target_link_libraries(navigation PRIVATE ws2_32 normaliz)
target_link_libraries(reader PRIVATE litehtml msimg32 navigation usp10 image)
target_sources(reader PRIVATE src/svg_paint.cpp)
target_sources(reader PRIVATE src/css_support.cpp src/css_rules.cpp src/font_layout.cpp src/local_fonts.cpp src/font_metadata.cpp)
target_link_libraries(script PRIVATE qjs navigation http reader document)
# Compile the bundled bridge once with the exact same engine as the browser.
# Compiler dependency tracking follows the nested .inc files in dom.inc.
add_executable(compile_bridge tools/compile_bridge.cpp)
target_link_libraries(compile_bridge PRIVATE native qjs)
target_link_options(compile_bridge PRIVATE /STACK:8388608)
set(bridge_header "${CMAKE_CURRENT_BINARY_DIR}/bridge_bytecode.h")
add_custom_command(OUTPUT "${bridge_header}"
    COMMAND compile_bridge "${bridge_header}.tmp"
    COMMAND "${CMAKE_COMMAND}" -E rename "${bridge_header}.tmp" "${bridge_header}"
    DEPENDS compile_bridge VERBATIM)
target_sources(script PRIVATE "${bridge_header}")
target_include_directories(script PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
# Share one static codec between DecompressionStream and QuickJS source storage.
unpack(zlib "https://zlib.net/fossils/zlib-1.4.tar.gz"
    02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584 "${CMAKE_BINARY_DIR}/vendor")
set(zlib_dir "${CMAKE_BINARY_DIR}/vendor/zlib-1.4")
add_library(sbl_zlib OBJECT "${zlib_dir}/adler32.c" "${zlib_dir}/crc32.c" "${zlib_dir}/inflate.c"
    "${zlib_dir}/deflate.c" "${zlib_dir}/trees.c"
    "${zlib_dir}/inffast.c" "${zlib_dir}/inftrees.c" "${zlib_dir}/zutil.c")
target_compile_definitions(sbl_zlib PRIVATE Z_SOLO)
target_include_directories(qjs PRIVATE "${zlib_dir}")
target_sources(qjs PRIVATE $<TARGET_OBJECTS:sbl_zlib>)
target_include_directories(script PRIVATE "${zlib_dir}")
target_sources(script PRIVATE src/fetch.cpp src/import_map.cpp)
target_link_libraries(file_actions PRIVATE image reader comdlg32)
target_link_libraries(http PRIVATE navigation winhttp normaliz)
target_sources(http PRIVATE src/site_data.cpp)
target_link_libraries(http PRIVATE crypt32 ws2_32)
add_executable(site_data_test tests/site_data_test.cpp)
target_link_libraries(site_data_test PRIVATE script http)
target_link_options(site_data_test PRIVATE /STACK:8388608)
add_test(NAME site_data COMMAND site_data_test)
add_executable(cookie_http_test tests/cookie_http_test.cpp)
target_link_libraries(cookie_http_test PRIVATE http ws2_32)
add_test(NAME cookie_http COMMAND cookie_http_test)
set_tests_properties(cookie_http PROPERTIES TIMEOUT 30)
add_executable(cors_http_test tests/cors_http_test.cpp)
target_link_libraries(cors_http_test PRIVATE http ws2_32)
add_test(NAME cors_http COMMAND cors_http_test)
set_tests_properties(cors_http PROPERTIES TIMEOUT 30)
target_link_options(script_test PRIVATE /STACK:8388608)
add_executable(quickjs_test tests/quickjs_test.cpp)
target_link_libraries(quickjs_test PRIVATE native qjs)
add_test(NAME quickjs_interrupts COMMAND quickjs_test)
add_executable(web_api_test tests/web_api_test.cpp)
target_link_libraries(web_api_test PRIVATE script)
target_link_options(web_api_test PRIVATE /STACK:8388608)
add_test(NAME web_api COMMAND web_api_test)
add_executable(import_map_test tests/import_map_test.cpp)
target_link_libraries(import_map_test PRIVATE script)
target_link_options(import_map_test PRIVATE /STACK:8388608)
add_test(NAME import_maps COMMAND import_map_test)
add_executable(page_test tests/page_test.cpp)
target_link_libraries(page_test PRIVATE reader)
add_test(NAME page COMMAND page_test)
target_link_libraries(image PUBLIC webp windowscodecs)
target_sources(image PRIVATE src/svg.cpp src/svg_scene.cpp src/svg_filter.cpp)
target_link_libraries(image PRIVATE d2d1 xmllite)
target_link_libraries(document PRIVATE image)
target_link_libraries(page_test PRIVATE document)
add_executable(css_test tests/css/runner.cpp)
target_link_libraries(css_test PRIVATE reader document script)
target_link_options(css_test PRIVATE /STACK:8388608)
foreach(section baseline cssom table_dom nesting conditional3 cssomview1 typedom1 typed_extended view_extended intersections animations_extended interaction_extended scroll_layout color_scheme text_layout line_storage text_storage inline_storage flex_storage typographic svg_paint svg_filters font_loading border_shapes border_images
    rules_extended motion breaks counters advanced_substitutions advanced_random disclosure style_sharing cascade3 transforms masking shapes advanced_sizing fonts advanced_containment advanced_queries image_layout anchor_layout gaps rhythm clamp mathml layout_sizing sticky paint_culling filters blending background_clip scrolling ${css_patches})
    target_sources(css_test PRIVATE tests/css/${section}.cpp)
    add_test(NAME css_${section} COMMAND css_test ${section})
endforeach()
add_executable(reader_stress tests/reader_stress.cpp src/heap.manifest)
target_link_libraries(reader_stress PRIVATE reader litehtml psapi)
add_test(NAME reader_stress COMMAND reader_stress)
add_test(NAME reader_repeated_layout COMMAND reader_stress --repeated-layout)
set_tests_properties(reader_stress PROPERTIES TIMEOUT 100)
add_executable(live_stress tests/live_stress.cpp src/heap.manifest)
target_link_libraries(live_stress PRIVATE document reader image script psapi)
target_link_options(live_stress PRIVATE /STACK:8388608)
add_test(NAME live_stress COMMAND live_stress)
set_tests_properties(live_stress PROPERTIES TIMEOUT 120)

# Manual offline replay. No network, user profile or desktop window required.
add_executable(scroll_bench EXCLUDE_FROM_ALL tests/scroll_bench.cpp src/heap.manifest)
target_link_libraries(scroll_bench PRIVATE document reader psapi)
target_link_options(scroll_bench PRIVATE /STACK:8388608)
add_executable(script_bench EXCLUDE_FROM_ALL tests/script_bench.cpp src/heap.manifest)
target_link_libraries(script_bench PRIVATE document script qjs psapi)
target_link_options(script_bench PRIVATE /STACK:8388608)
add_executable(framework_bench EXCLUDE_FROM_ALL tests/framework_bench.cpp src/heap.manifest)
target_link_libraries(framework_bench PRIVATE document script)
target_link_options(framework_bench PRIVATE /STACK:8388608)

add_library(mp4 STATIC src/mp4.cpp)
target_link_libraries(mp4 PUBLIC native)
add_executable(video_test tests/video_test.cpp)
target_link_libraries(video_test PRIVATE reader document mp4)
add_test(NAME video COMMAND video_test)
set_tests_properties(video PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tests")

add_executable(SentinelBrowserLITE WIN32 src/main.cpp src/browser.cpp src/web.cpp src/loader.cpp src/shell.cpp src/video.cpp src/heap.manifest)
target_link_libraries(SentinelBrowserLITE PRIVATE reader article navigation filter image file_actions http script document text_encoding
    comctl32 comdlg32 shell32 dwmapi mp4 mfuuid oleaut32)
target_link_options(SentinelBrowserLITE PRIVATE /OPT:REF /OPT:ICF /STACK:8388608
    "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'")
install(TARGETS SentinelBrowserLITE RUNTIME DESTINATION .)
install(FILES README.md LICENSE THIRD_PARTY_NOTICES.md SECURITY.md CONTRIBUTING.md CODE_OF_CONDUCT.md DESTINATION .)
install(FILES docs/usage.md docs/compatibility.md docs/verification.md DESTINATION docs)
install(FILES data/README.md DESTINATION docs RENAME filter-list.md)
install(FILES "${CMAKE_BINARY_DIR}/hagezi-light.txt" DESTINATION .)
install(FILES "${CMAKE_BINARY_DIR}/hagezi-LICENSE.txt" DESTINATION licenses RENAME hagezi.txt)
install(FILES "${webp_dir}/COPYING" DESTINATION licenses RENAME libwebp.txt)
install(FILES "${webp_dir}/PATENTS" DESTINATION licenses RENAME libwebp-PATENTS.txt)
install(FILES "${lite}/LICENSE" DESTINATION licenses RENAME litehtml.txt)
install(FILES "${lite}/src/gumbo/LICENSE" DESTINATION licenses RENAME gumbo.txt)
install(FILES "${qjs_dir}/LICENSE" DESTINATION licenses RENAME QuickJS-NG.txt)
install(FILES "${zlib_dir}/LICENSE" DESTINATION licenses RENAME zlib.txt)
