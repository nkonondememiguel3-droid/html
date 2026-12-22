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
#include "ui.h"

typedef struct ui_images ui_images;

/* `folder`: UTF-8, where relative src paths are read from. */
ui_images *ui_images_create(const char *folder, uint32_t atlas_size);
const char *ui_images_folder(const ui_images *images);
void ui_images_destroy(ui_images *images); /* accepts NULL */

void ui_images_handler(ui_images *images, layout_replaced_handler *out);

/* Reloads the image saved at `path` (relative to the folder) if it is
 * cached; returns 1 if so (its natural size may have changed). */
int ui_images_file_changed(ui_images *images, const char *path);

/* `ui`: whose styles say how pictures fill their boxes (object-fit). */
void ui_images_set_ui(ui_images *images, const ui *ui);

/* Draws the picture at `src`, its box being r, for the element's
 * object-fit. 0 if there is none. */
int ui_images_draw(ui_images *images, const char *src, const dom_node *el,
                   dl_list *list, dl_rect r, dl_radii radii, float opacity);
/* The natural size of the picture at `src`; 0 if there is none. */
int ui_images_size(ui_images *images, const char *src, float *w, float *h);

/* Where something w x h goes in the box r by an element's object-fit. */
dl_rect ui_object_rect(const ui *ui, const dom_node *el, dl_rect r, float w,
                       float h);

/* The absolute form of a src or href relative to a folder; 0 for URLs,
 * which are not read, and for what is too long. */
int ui_local_path(const char *folder, const char *src, char *out, size_t cap);

void ui_images_begin_paint(ui_images *images);
/* An image did not fit in the atlas during this paint. */
int ui_images_overflowed(const ui_images *images);
void ui_images_clear_atlas(ui_images *images);
image_atlas *ui_images_atlas(ui_images *images);

#endif /* UI_IMAGES_H */
