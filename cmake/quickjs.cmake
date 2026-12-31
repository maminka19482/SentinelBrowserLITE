# Build only the changed translation unit from a staged copy of the pinned
# release. Keep the upstream directory pristine, including across reconfigures.
find_package(Git REQUIRED)
set(qjs_patches "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/shared_source.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compile_interrupts.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/line_tables.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/module_specifiers.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compact_jumps.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/scan_module.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/declaration_index.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/pass_interrupts.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/lazy_catch_table.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/packed_locations.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compiler_buffers.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/values_x64.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/property_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/object_storage.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/shared_function_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/function_tables.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/packed_source.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/code_pass.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/weak_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/bytecode_locals.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/trim_parsed.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/inline_captures.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compiler_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/local_indices.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/function_layout.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/disposal_labels.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compiler_storage.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/bytecode_storage.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/var_ref_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/array_length.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/property_growth.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/map_storage.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/class_payload.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/binding_storage.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/inline_pointer.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/region_links.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/capture_indices.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/literal_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/named_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compiler_regions.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/function_link.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/symbol_slots.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/local_scopes.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/line_tail.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compiler_definitions.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs/compiler_bytecode.patch")
target_include_directories(qjs PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/patches/quickjs")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${qjs_patches})
set(qjs_stage "${CMAKE_BINARY_DIR}/quickjs-src")
file(MAKE_DIRECTORY "${qjs_stage}/patch")
foreach(file quickjs.c quickjs-opcode.h quickjs.h)
    configure_file("${qjs_dir}/${file}" "${qjs_stage}/patch/${file}" COPYONLY)
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${qjs_stage}"
    "${GIT_EXECUTABLE}" -c core.autocrlf=false apply --whitespace=nowarn ${qjs_patches}
    WORKING_DIRECTORY "${qjs_stage}/patch" COMMAND_ERROR_IS_FATAL ANY)
foreach(file quickjs.c quickjs-opcode.h quickjs.h)
    file(COPY_FILE "${qjs_stage}/patch/${file}" "${qjs_stage}/${file}" ONLY_IF_DIFFERENT)
endforeach()
set_source_files_properties("${qjs_dir}/quickjs.c" TARGET_DIRECTORY qjs PROPERTIES HEADER_FILE_ONLY ON)
target_sources(qjs PRIVATE "${qjs_stage}/quickjs.c")

# All consumers must see the same JSValue representation as quickjs.c.
target_include_directories(qjs BEFORE PUBLIC "${qjs_stage}")
