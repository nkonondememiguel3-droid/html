# Images: decoding (stb_image, pinned by hash) and the RGBA atlas packer.
# stb_image.h v2.34 is kept as .deps/stb_image-2.34.h; it is copied into
# the build tree as stb_image.h for the includes.
ui_fetch_file(stb_dir
  URL https://raw.githubusercontent.com/nothings/stb/master/stb_image.h
  SHA256 dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020
  FILE stb_image-2.34.h)
configure_file(${stb_dir}/stb_image-2.34.h
               ${CMAKE_CURRENT_BINARY_DIR}/stb/stb_image.h COPYONLY)

add_library(ui_image STATIC image.c stb_impl.c)
ui_target_defaults(ui_image)
target_include_directories(ui_image PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(ui_image SYSTEM PRIVATE
                           ${CMAKE_CURRENT_BINARY_DIR}/stb)
