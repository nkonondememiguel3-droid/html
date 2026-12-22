# --- third-party, pinned by hash (see cmake/UiFetch.cmake) ---------------
set(gh https://codeload.github.com)

# FreeType rasterizes glyphs. No optional codecs, so nothing is looked up
# on the system.
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
ui_fetch_archive(freetype
  URL ${gh}/freetype/freetype/tar.gz/refs/tags/VER-2-13-3
  FILE freetype-VER-2-13-3.tar.gz
  SHA256 bc5c898e4756d373e0d991bab053036c5eb2aa7c0d5c67e8662ddc6da40c4103)

# HarfBuzz shapes text: ligatures, kerning, Arabic joining, marks.
set(HB_HAVE_FREETYPE OFF CACHE BOOL "" FORCE)
set(HB_BUILD_SUBSET OFF CACHE BOOL "" FORCE)
set(HB_BUILD_UTILS OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GLIB OFF CACHE BOOL "" FORCE)
set(HB_HAVE_ICU OFF CACHE BOOL "" FORCE)
set(HB_HAVE_GOBJECT OFF CACHE BOOL "" FORCE)
ui_fetch_archive(harfbuzz
  URL ${gh}/harfbuzz/harfbuzz/tar.gz/refs/tags/10.1.0
  FILE harfbuzz-10.1.0.tar.gz
  SHA256 c758fdce8587641b00403ee0df2cd5d30cbea7803d43c65fddd76224f7b49b88)

# SheenBidi: the Unicode bidirectional algorithm (UAX #9).
ui_fetch_archive(sheenbidi
  URL ${gh}/Tehreer/SheenBidi/tar.gz/refs/tags/v2.8
  FILE SheenBidi-v2.8.tar.gz SOURCE_SUBDIR none
  SHA256 6f27d5f347447f593bde573e4cb477925f7ed96afa4f936e7852803e1ddf3fea)

# libunibreak: line break opportunities (UAX #14).
ui_fetch_archive(libunibreak
  URL ${gh}/adah1972/libunibreak/tar.gz/refs/tags/libunibreak_6_1
  FILE libunibreak-libunibreak_6_1.tar.gz SOURCE_SUBDIR none
  SHA256 890674996168ef5ba143d80d49ab8b61594a4eb70198dcac76caf6e1bd264a41)

FetchContent_MakeAvailable(freetype harfbuzz sheenbidi libunibreak)

# SheenBidi as one translation unit.
add_library(sheenbidi STATIC ${sheenbidi_SOURCE_DIR}/Source/SheenBidi.c)
target_compile_definitions(sheenbidi PUBLIC SB_CONFIG_UNITY)
target_include_directories(sheenbidi SYSTEM
  PUBLIC ${sheenbidi_SOURCE_DIR}/Headers
  PRIVATE ${sheenbidi_SOURCE_DIR}/Source)

# libunibreak: only the code files; its data files are #included by them.
set(ub ${libunibreak_SOURCE_DIR}/src)
add_library(unibreak STATIC
  ${ub}/linebreak.c ${ub}/linebreakdata.c ${ub}/linebreakdef.c
  ${ub}/unibreakbase.c ${ub}/unibreakdef.c ${ub}/emojidef.c
  ${ub}/eastasianwidthdef.c ${ub}/graphemebreak.c)
target_include_directories(unibreak SYSTEM PUBLIC ${ub})

if(MSVC)
  foreach(t freetype harfbuzz sheenbidi unibreak)
    target_compile_options(${t} PRIVATE /utf-8 /W0)
  endforeach()
endif()

# Every allocation goes through ui_mem (the embedder's allocator): the C
# libraries by a force-included header, HarfBuzz by its own hooks.
foreach(t freetype sheenbidi unibreak)
  ui_redirect_allocations(${t})
endforeach()
target_compile_definitions(harfbuzz PRIVATE
  hb_malloc_impl=ui_mem_malloc hb_calloc_impl=ui_mem_calloc
  hb_realloc_impl=ui_mem_realloc hb_free_impl=ui_mem_free)
target_include_directories(harfbuzz PRIVATE ${CMAKE_SOURCE_DIR}/src/core/include)

# --- our text library ----------------------------------------------------
add_library(ui_text STATIC text.c text_fonts.c text_atlas.c text_unicode.c)
if(WIN32)
  target_sources(ui_text PRIVATE text_sysfonts_win32.c)
  target_link_libraries(ui_text PRIVATE advapi32)
else()
  find_package(Fontconfig REQUIRED)
  target_sources(ui_text PRIVATE text_sysfonts_fontconfig.c)
  target_link_libraries(ui_text PRIVATE Fontconfig::Fontconfig)
endif()
ui_target_defaults(ui_text)
target_include_directories(ui_text PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_text
  PUBLIC ui_display_list ui_conc
  PRIVATE freetype harfbuzz sheenbidi unibreak)
