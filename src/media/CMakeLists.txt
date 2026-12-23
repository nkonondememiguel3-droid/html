# Audio and video playback (media.h).
#
# miniaudio (public domain or MIT-0) plays sound on every system and decodes
# WAV, FLAC and MP3; it is one header, built in. Everything else, all video
# included, is FFmpeg's (LGPL 2.1 or later): its shared libraries are loaded
# when the first file is opened, so nothing links to them, a program starts
# without them, and users can put in their own build, as the LGPL asks.
# Only FFmpeg's headers are used here, those of each major version that
# media_ffmpeg.c is compiled for.
ui_fetch_file(miniaudio_dir
  URL https://raw.githubusercontent.com/mackron/miniaudio/0.11.26/miniaudio.h
  SHA256 6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e
  FILE miniaudio-0.11.26.h)
configure_file(${miniaudio_dir}/miniaudio-0.11.26.h
               ${CMAKE_CURRENT_BINARY_DIR}/miniaudio/miniaudio.h COPYONLY)

# stb_impl.c's way: alone, so that its warnings are its own business.
add_library(ui_miniaudio STATIC miniaudio_impl.c)
target_include_directories(ui_miniaudio SYSTEM PUBLIC
                           ${CMAKE_CURRENT_BINARY_DIR}/miniaudio)
target_link_libraries(ui_miniaudio PUBLIC ui_core ${CMAKE_DL_LIBS})
if(UNIX)
  target_compile_definitions(ui_miniaudio PRIVATE _GNU_SOURCE)
endif()

add_library(ui_media STATIC media.c media_stretch.c media_builtin.c
                            media_load.c)
ui_target_defaults(ui_media)
target_include_directories(ui_media PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ui_media PRIVATE ui_miniaudio)

# media_ffmpeg.c once per major version of the libraries: structures change
# between those, never within one.
function(ui_media_ffmpeg major version sha256)
  ui_fetch_archive(ffmpeg${major}
    URL https://ffmpeg.org/releases/ffmpeg-${version}.tar.xz
    FILE ffmpeg-${version}.tar.xz SHA256 ${sha256})
  set(dir ${CMAKE_CURRENT_BINARY_DIR}/ffmpeg${major})
  if(NOT EXISTS ${dir}/${version}.done)
    file(REMOVE_RECURSE ${dir})
    set(headers)
    foreach(lib avutil avcodec avformat swresample swscale)
      list(APPEND headers "*/lib${lib}/*.h")
    endforeach()
    file(ARCHIVE_EXTRACT INPUT ${UI_DEPS_DIR}/ffmpeg-${version}.tar.xz
         DESTINATION ${dir} PATTERNS ${headers})
    # the one public header that FFmpeg's configure writes
    file(WRITE ${dir}/ffmpeg-${version}/libavutil/avconfig.h
         "#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 0\n")
    file(WRITE ${dir}/${version}.done "")
  endif()
  add_library(ui_media_ffmpeg${major} OBJECT media_ffmpeg.c)
  ui_target_defaults(ui_media_ffmpeg${major})
  target_compile_definitions(ui_media_ffmpeg${major} PRIVATE
                             MEDIA_FFMPEG=${major})
  target_include_directories(ui_media_ffmpeg${major} PRIVATE
                             ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_include_directories(ui_media_ffmpeg${major} SYSTEM PRIVATE
                             ${dir}/ffmpeg-${version})
  target_sources(ui_media PRIVATE $<TARGET_OBJECTS:ui_media_ffmpeg${major}>)
endfunction()
ui_media_ffmpeg(8 8.0.4
  4ac09a40b68b0d5328c195b264ed92021d821bfc26dfba80c3be25c47aec2e3a)
ui_media_ffmpeg(7 7.1.6
  d1406dea139dba8b99409d78222272fe25fe30cc5dad7e11c70874f45e4ed17f)
ui_media_ffmpeg(6 6.1.5
  05fbe9db1f5452a3605bb1d9bf91da9d4bb08162891692e4f172b58c49109412)
