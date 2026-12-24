/*
 * Reel - a media player laid out like VLC. What it looks like is index.html
 * and app.css, which also say what each button and key does; here is the
 * playlist, and what "next" means.
 *
 *   media_player [file...]
 *
 * It lists the files of its media folder, and those opened with Ctrl+O.
 */
#include "html.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TYPES                                                                                                          \
    "mp3 flac wav ogg oga opus m4a aac wma "                                                                           \
    "mp4 m4v webm mkv mov avi ogv mpg mpeg wmv 3gp"

enum { MAX_TRACKS = 4096 };
enum { LOOP_OFF, LOOP_ALL, LOOP_ONE };

static struct {
    char file[HTML_PATH]; /* what <video> plays; "": nothing */
    char search[64];
    double volume, speed;
    int muted, loop, random;
    int current, chosen; /* rows of the playlist, or -1 */
} app = { .volume = 0.8, .speed = 1, .current = -1, .chosen = -1 };
HTML_STATE(app, file, search, volume, speed, muted, loop, random, current, chosen)

static struct track {
    char path[HTML_PATH], title[128], artist[128];
    double length;
    int playing, broken, hidden;
} tracks[MAX_TRACKS];
static int count;
HTML_LIST(tracks, count, path, title, artist, length, playing, broken, hidden)

/* --- the playlist --- */

static void filter(struct track* t)
{
    t->hidden = !html_contains(t->title, app.search) && !html_contains(t->artist, app.search);
}

HTML_ACTION(search)
{
    for (int i = 0; i < count; ++i)
        filter(&tracks[i]);
}

/* What a file says of itself goes in its row. */
static void describe(const char* path, html_media m)
{
    for (int i = 0; i < count; ++i) {
        struct track* t = &tracks[i];
        if (strcmp(t->path, path) != 0)
            continue;
        t->broken = m.error != NULL;
        t->length = m.duration;
        if (m.title[0])
            html_copy(t->title, m.title);
        html_copy(t->artist, m.artist);
        filter(t);
    }
}

/* Its row; the one it has if it is there already. */
static int add(const char* path)
{
    for (int i = 0; i < count; ++i)
        if (strcmp(tracks[i].path, path) == 0)
            return i;
    if (count == MAX_TRACKS)
        return -1;
    struct track* t = &tracks[count];
    memset(t, 0, sizeof *t);
    html_copy(t->path, path);
    html_copy(t->title, html_name(path));
    filter(t);
    html_probe(path, describe);
    return count++;
}

/* --- playing --- */

static void play_track(int i)
{
    if (app.current >= 0)
        tracks[app.current].playing = 0;
    app.current = i;
    tracks[i].playing = 1;
    html_copy(app.file, tracks[i].path);
    html_seek("player", 0); /* the same file again starts again */
    html_play("player");
}

HTML_ACTION(stop) { app.file[0] = '\0'; }

HTML_ACTION(play)
{
    if (app.file[0]) {
        int playing = html_media_of("player").playing;
        if (playing)
            html_pause("player");
        else
            html_play("player");
        html_flash("osd", playing ? "Paused" : "Play");
    } else if (count > 0) {
        play_track(app.current >= 0 ? app.current : app.chosen >= 0 ? app.chosen : 0);
    }
}

HTML_ACTION(play_chosen)
{
    if (app.chosen >= 0)
        play_track(app.chosen);
}

/* data-do="step 1", "step -1". 0 if there is nothing to go to. */
static int step(int by)
{
    int i = app.current + by;
    if (count == 0)
        return 0;
    if (app.random && count > 1) {
        i = rand() % (count - 1);
        i += i >= app.current; /* not the same again */
    } else if (app.loop == LOOP_ALL) {
        i = (i + count) % count;
    }
    if (i < 0 || i >= count)
        return 0;
    play_track(i);
    return 1;
}
HTML_ACTION(step) { step((int)html_arg()); }

HTML_ACTION(ended)
{
    if (app.loop == LOOP_ONE)
        play_track(app.current);
    else if (!step(1))
        HTML_CALL(stop);
}

HTML_ACTION(loaded)
{
    html_media m = html_media_of("player");
    describe(app.file, m);
    if (m.title[0])
        html_flash("osd", "%s", m.title);
}

HTML_ACTION(jump)
{
    html_media m = html_media_of("player");
    if (!m.ready)
        return;
    double to = fmin(fmax(m.time + html_arg(), 0), m.duration);
    html_seek("player", to);
    html_flash("osd", "%s / %s", html_clock(to), html_clock(m.duration));
}

/* --- sound, speed, order --- */

HTML_ACTION(louder)
{
    app.volume = fmin(fmax(app.volume + html_arg() / 100, 0), 1);
    app.muted = 0;
    html_flash("osd", "Volume: %.0f%%", app.volume * 100);
}

/* Up and Down: in the playlist they scroll. */
HTML_ACTION(louder_key)
{
    if (html_number("listing"))
        html_pass();
    else
        HTML_CALL(louder);
}

HTML_ACTION(mute)
{
    app.muted = !app.muted;
    html_flash("osd", app.muted ? "Muted" : "Volume: %.0f%%", app.volume * 100);
}

/* VLC's steps: as many up as down get back to 1. "speed 0": normal. */
HTML_ACTION(speed)
{
    static const double steps[] = { 0.25, 0.33, 0.5, 0.67, 0.8, 0.9, 1, 1.1, 1.25, 1.5, 2, 3, 4 };
    int n = sizeof steps / sizeof steps[0], i = 0;
    while (i + 1 < n && steps[i + 1] <= app.speed + 1e-6)
        ++i;
    i += (int)html_arg();
    app.speed = html_arg() == 0 ? 1 : steps[i < 0 ? 0 : i >= n ? n - 1 : i];
    html_flash("osd", "Speed: %.2fx", app.speed);
}

HTML_ACTION(loop)
{
    static const char* const says[] = { "off", "all", "one" };
    app.loop = (app.loop + 1) % 3;
    html_flash("osd", "Loop: %s", says[app.loop]);
}

HTML_ACTION(random)
{
    app.random = !app.random;
    html_flash("osd", "Random: %s", app.random ? "on" : "off");
}

/* --- files --- */

static void add_quietly(const char* path, int nth)
{
    (void)nth;
    add(path);
}

static void add_and_play(const char* path, int nth)
{
    int i = add(path);
    if (nth == 0 && i >= 0)
        play_track(i);
}

HTML_ACTION(open) { html_pick_files("Music and videos", TYPES, add_and_play); }

HTML_ACTION(remove)
{
    int i = app.chosen;
    if (i < 0)
        return;
    if (i == app.current) {
        HTML_CALL(stop);
        app.current = -1;
    } else if (i < app.current) {
        --app.current;
    }
    --count;
    memmove(&tracks[i], &tracks[i + 1], (size_t)(count - i) * sizeof *tracks);
    app.chosen = -1;
}

HTML_ACTION(clear)
{
    HTML_CALL(stop);
    app.current = app.chosen = -1;
    count = 0;
}

HTML_START
{
    srand((unsigned)time(NULL));
    html_folder("media", TYPES, add_quietly);
    html_each_argument(add_and_play);
}
