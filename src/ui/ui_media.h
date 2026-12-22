/*
 * ui_media.h - <audio> and <video> for ui_app (internal): a player
 * (media.h) for each element, its events, pictures and controls.
 *
 *   ui_media_create(folder, images, ...);
 *   ui_media_handler(m, &h);   -> page_options.replaced (images included)
 *   ui_media_set_ui(m, ui);
 *   woken or before a frame:   if (ui_media_tick(m)) draw a frame
 *   per frame, after ui_paint: while (ui_media_upload(m, ...)) give the
 *                              picture to the renderer
 */
#ifndef UI_MEDIA_ELEMENTS_H
#define UI_MEDIA_ELEMENTS_H

#include "layout.h"
#include "ui.h"
#include "ui_images.h"

typedef struct ui_media ui_media;

/* `folder`: where relative paths are from. no_device: without sound, time
 * passes by ui_media_advance. `notify` (from any thread): tick is due. */
ui_media *ui_media_create(const char *folder, ui_images *images,
                          int no_device, void (*notify)(void *ud), void *ud);
void ui_media_destroy(ui_media *m); /* before the ui; accepts NULL */
void ui_media_set_ui(ui_media *m, ui *u);

/* Lays out and paints <audio>, <video> and, through the images, <img>. */
void ui_media_handler(ui_media *m, layout_replaced_handler *out);

/* no_device: plays on for this many ms. */
void ui_media_advance(ui_media *m, double ms);

/* Finds new elements and fires what events are due. Returns 1 if the page
 * looks different. Handlers may do anything but destroy the app. */
int ui_media_tick(ui_media *m);

/* The next picture that the last paint needs in a texture of the renderer;
 * 0 when there are no more. */
int ui_media_upload(ui_media *m, int *texture, const uint8_t **rgba,
                    uint32_t *w, uint32_t *h);

/* A file was saved (its path from the folder): opened again if it plays
 * here. Returns 1 if so. */
int ui_media_file_changed(ui_media *m, const char *path);

#endif /* UI_MEDIA_ELEMENTS_H */
