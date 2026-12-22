# Images: decoding and the RGBA atlas packer.
#
# PNG through libpng (with zlib), JPEG through libjpeg-turbo, WebP through
# libwebp; GIF (first frame), BMP and TGA through stb_image limited to
# those three formats. Every archive is pinned by SHA-256 and built static
# from source with this project's flags (so ASan instruments it), and every
# library allocates through ui_mem (ui_redirect_allocations).
set(gh https://codeload.github.com)

ui_fetch_archive(zlib
  URL ${gh}/madler/zlib/tar.gz/refs/tags/v1.3.1
  FILE zlib-1.3.1.tar.gz SOURCE_SUBDIR none
  SHA256 17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c)
ui_fetch_archive(libpng
  URL ${gh}/pnggroup/libpng/tar.gz/refs/tags/v1.6.47
  FILE libpng-1.6.47.tar.gz SOURCE_SUBDIR none
  SHA256 631a4c58ea6c10c81f160c4b21fa8495b715d251698ebc2552077e8450f30454)
ui_fetch_archive(libjpeg_turbo
  URL ${gh}/libjpeg-turbo/libjpeg-turbo/tar.gz/refs/tags/3.1.0
  FILE libjpeg-turbo-3.1.0.tar.gz SOURCE_SUBDIR none
  SHA256 35fec2e1ddfb05ecf6d93e50bc57c1e54bc81c16d611ddf6eff73fff266d8285)
ui_fetch_archive(libwebp
  URL ${gh}/webmproject/libwebp/tar.gz/refs/tags/v1.5.0
  FILE libwebp-1.5.0.tar.gz
  SHA256 668c9aba45565e24c27e17f7aaf7060a399f7f31dba6c97a044e1feacb930f37)

# stb_image.h v2.34 is kept as .deps/stb_image-2.34.h; it is copied into
# the build tree as stb_image.h for the includes.
ui_fetch_file(stb_dir
  URL https://raw.githubusercontent.com/nothings/stb/master/stb_image.h
  SHA256 dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020
  FILE stb_image-2.34.h)
configure_file(${stb_dir}/stb_image-2.34.h
               ${CMAKE_CURRENT_BINARY_DIR}/stb/stb_image.h COPYONLY)

# libwebp's own CMake works as a subproject; only the libraries.
set(WEBP_LINK_STATIC ON CACHE BOOL "" FORCE)
set(WEBP_USE_THREAD OFF CACHE BOOL "" FORCE)
foreach(opt ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO
            LIBWEBPMUX WEBPMUX EXTRAS WEBP_JS FUZZTEST)
  set(WEBP_BUILD_${opt} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_MakeAvailable(zlib libpng libjpeg_turbo libwebp)
foreach(t sharpyuv webpdecode webpdspdecode webputilsdecode webpencode
          webpdsp webputils webp webpdemux)
  if(TARGET ${t})
    ui_redirect_allocations(${t})
  endif()
endforeach()

# --- zlib (deflate is used by the tests' PNG encoder) ----------------------
set(z ${zlib_SOURCE_DIR})
add_library(ui_zlib STATIC
  ${z}/adler32.c ${z}/compress.c ${z}/crc32.c ${z}/deflate.c
  ${z}/infback.c ${z}/inffast.c ${z}/inflate.c ${z}/inftrees.c
  ${z}/trees.c ${z}/uncompr.c ${z}/zutil.c)
target_include_directories(ui_zlib SYSTEM PUBLIC ${z})
target_compile_definitions(ui_zlib PRIVATE _CRT_SECURE_NO_WARNINGS)
ui_redirect_allocations(ui_zlib)

# --- libpng (with its SSE2 filters on x64) ---------------------------------
set(p ${libpng_SOURCE_DIR})
configure_file(${p}/scripts/pnglibconf.h.prebuilt
               ${CMAKE_CURRENT_BINARY_DIR}/png/pnglibconf.h COPYONLY)
add_library(ui_png STATIC
  ${p}/png.c ${p}/pngerror.c ${p}/pngget.c ${p}/pngmem.c ${p}/pngpread.c
  ${p}/pngread.c ${p}/pngrio.c ${p}/pngrtran.c ${p}/pngrutil.c
  ${p}/pngset.c ${p}/pngtrans.c ${p}/pngwio.c ${p}/pngwrite.c
  ${p}/pngwtran.c ${p}/pngwutil.c)
target_include_directories(ui_png SYSTEM PUBLIC ${p}
                           ${CMAKE_CURRENT_BINARY_DIR}/png)
target_compile_definitions(ui_png PRIVATE _CRT_SECURE_NO_WARNINGS)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  target_sources(ui_png PRIVATE
    ${p}/intel/intel_init.c ${p}/intel/filter_sse2_intrinsics.c)
  target_compile_definitions(ui_png PRIVATE PNG_INTEL_SSE)
else()
  target_compile_definitions(ui_png PRIVATE PNG_ARM_NEON_OPT=0)
endif()
target_link_libraries(ui_png PUBLIC ui_zlib)
ui_redirect_allocations(ui_png)

# --- libjpeg-turbo ----------------------------------------------------------
# Its CMake refuses to be a subproject, so the library is built here from
# its source lists (8-bit API, with the 12- and 16-bit objects its master
# code links against). Without its SIMD (that needs its own build of the
# NASM sources): the portable C code paths.
set(j ${libjpeg_turbo_SOURCE_DIR}/src)
set(VERSION 3.1.0)
set(COPYRIGHT_YEAR "1991-2024")
set(LIBJPEG_TURBO_VERSION_NUMBER 3001000)
set(JPEG_LIB_VERSION 62)
set(C_ARITH_CODING_SUPPORTED 1)
set(D_ARITH_CODING_SUPPORTED 1)
set(BUILD "ui")
set(HIDDEN "")
if(MSVC)
  set(INLINE "__forceinline")
  set(THREAD_LOCAL "__declspec(thread)")
  set(HAVE_INTRIN_H 1)
else()
  set(INLINE "inline __attribute__((always_inline))")
  set(THREAD_LOCAL "__thread")
  set(HAVE_BUILTIN_CTZL 1)
endif()
set(CMAKE_PROJECT_NAME_SAVED ${CMAKE_PROJECT_NAME})
set(SIZE_T 8)
configure_file(${j}/jconfig.h.in ${CMAKE_CURRENT_BINARY_DIR}/jpeg/jconfig.h)
set(CMAKE_PROJECT_NAME libjpeg-turbo)
configure_file(${j}/jconfigint.h.in
               ${CMAKE_CURRENT_BINARY_DIR}/jpeg/jconfigint.h)
set(CMAKE_PROJECT_NAME ${CMAKE_PROJECT_NAME_SAVED})
configure_file(${j}/jversion.h.in ${CMAKE_CURRENT_BINARY_DIR}/jpeg/jversion.h)
set(jpeg16 jcapistd jccolor jcdiffct jclossls jcmainct jcprepct jcsample
           jdapistd jdcolor jddiffct jdlossls jdmainct jdpostct jdsample jutils)
set(jpeg12 ${jpeg16} jccoefct jcdctmgr jdcoefct jddctmgr jdmerge jfdctfst
           jfdctint jidctflt jidctfst jidctint jidctred jquant1 jquant2)
set(jpeg8 ${jpeg12} jcapimin jchuff jcicc jcinit jclhuff jcmarker jcmaster
          jcomapi jcparam jcphuff jctrans jdapimin jdatadst jdatasrc jdhuff
          jdicc jdinput jdlhuff jdmarker jdmaster jdphuff jdtrans jerror
          jfdctflt jmemmgr jmemnobs jpeg_nbits jaricom jcarith jdarith)
list(TRANSFORM jpeg16 PREPEND ${j}/)
list(TRANSFORM jpeg16 APPEND .c)
list(TRANSFORM jpeg12 PREPEND ${j}/)
list(TRANSFORM jpeg12 APPEND .c)
list(TRANSFORM jpeg8 PREPEND ${j}/)
list(TRANSFORM jpeg8 APPEND .c)
add_library(ui_jpeg12 OBJECT ${jpeg12})
target_compile_definitions(ui_jpeg12 PRIVATE BITS_IN_JSAMPLE=12)
add_library(ui_jpeg16 OBJECT ${jpeg16})
target_compile_definitions(ui_jpeg16 PRIVATE BITS_IN_JSAMPLE=16)
add_library(ui_jpeg STATIC ${jpeg8} $<TARGET_OBJECTS:ui_jpeg12>
                           $<TARGET_OBJECTS:ui_jpeg16>)
foreach(t ui_jpeg ui_jpeg12 ui_jpeg16)
  target_include_directories(${t} SYSTEM PUBLIC ${j}
                             ${CMAKE_CURRENT_BINARY_DIR}/jpeg)
  target_compile_definitions(${t} PRIVATE _CRT_SECURE_NO_WARNINGS)
  ui_redirect_allocations(${t})
endforeach()

# --- ours -------------------------------------------------------------------
add_library(ui_image STATIC image.c stb_impl.c)
ui_target_defaults(ui_image)
target_include_directories(ui_image PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(ui_image SYSTEM PRIVATE
                           ${CMAKE_CURRENT_BINARY_DIR}/stb)
target_link_libraries(ui_image PRIVATE ui_png ui_jpeg webp)
