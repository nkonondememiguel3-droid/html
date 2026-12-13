/*
 * stb_impl.c - stb_image, compiled alone so its own warnings stay out of
 * the project's /W4 /WX build. Only GIF, BMP and TGA (PNG, JPEG and WebP
 * have libpng, libjpeg-turbo and libwebp); no stdio (files are read by
 * image.c, with UTF-8 paths).
 */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 16384
#include "ui_mem.h"
#define STBI_MALLOC(size) ui_mem_malloc(size)
#define STBI_REALLOC(ptr, size) ui_mem_realloc(ptr, size)
#define STBI_FREE(ptr) ui_mem_free(ptr)

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "stb_image.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
