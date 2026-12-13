/*
 * ui_images.h - <img> support for ui_app (internal): decoded images
 * cached by their src (relative to the page folder), sized for layout and
 * drawn from an RGBA atlas.
 *
 *   layout_replaced_handler h;
 *   ui_images_handler(imgs, &h);              -> page_options.replaced
 *   per frame:  ui_images_begin_paint(imgs);  ui_paint(...)
 *               if (ui_images_overflowed(imgs)) {
 *                 ui_images_clear_atlas(imgs); paint again }
 *               upload ui_images_atlas(imgs)'s dirty rows
 *   saved file: if (ui_images_file_changed(imgs, rel)) relayout
 *
 * A displayed image is kept in the atlas at the smallest power-of-two
 * side covering its drawn size (in device pixels), up to its natural
 * size, so a large photo shown small costs little atlas space.
 */
#ifndef UI_IMAGES_H
#define UI_IMAGES_H

#include "image.h"
#include "layout.h"

typedef struct ui_images ui_images;

/* `folder`: UTF-8, where relative src paths are read from. */
ui_images *ui_images_create(const char *folder, uint32_t atlas_size);
void ui_images_destroy(ui_images *images); /* accepts NULL */

void ui_images_handler(ui_images *images, layout_replaced_handler *out);

/* Reloads the image saved at `path` (relative to the folder) if it is
 * cached; returns 1 if so (its natural size may have changed). */
int ui_images_file_changed(ui_images *images, const char *path);

void ui_images_begin_paint(ui_images *images);
/* An image did not fit in the atlas during this paint. */
int ui_images_overflowed(const ui_images *images);
void ui_images_clear_atlas(ui_images *images);
image_atlas *ui_images_atlas(ui_images *images);

#endif /* UI_IMAGES_H */
