#include "capture/tr_capture_pipewire.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void put32(FILE *f, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) fputc((int)(value >> (8 * i)) & 255, f);
}

static void pixels(uint8_t *out, unsigned shape, unsigned width, unsigned stride, bool bgra) {
    memset(out, 0xee, stride * 2);
    for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < width; ++x) {
        uint8_t *p = out + stride * y + x * 4;
        p[bgra ? 2 : 0] = (uint8_t)(10 + shape + x);
        p[1] = (uint8_t)(20 + y);
        p[bgra ? 0 : 2] = 30;
        p[3] = 128;
    }
}

static void fixture(const char *path, unsigned shape) {
    FILE *f = fopen(path, "wb");
    assert(f);
    fwrite("Xcur", 1, 4, f); put32(f, 16); put32(f, 0x10000); put32(f, 2);
    for (unsigned i = 0; i < 2; ++i) {
        put32(f, 0xfffd0002); put32(f, i ? 48 : 24); put32(f, i ? 92 : 40);
    }
    for (unsigned i = 0; i < 2; ++i) {
        unsigned w = i ? 3 : 2;
        put32(f, 36); put32(f, 0xfffd0002); put32(f, i ? 48 : 24); put32(f, 1);
        put32(f, w); put32(f, 2); put32(f, 0); put32(f, 0); put32(f, 100);
        uint8_t data[24]; pixels(data, shape, w, w * 4, true);
        fwrite(data, 1, w * 2 * 4, f);
    }
    fclose(f);
}

int main(void) {
    char temp[] = "/tmp/tr-cursor-hash-XXXXXX";
    assert(mkdtemp(temp));
    char theme[1024], cursors[1024], path[1200], alias[1200];
    snprintf(theme, sizeof(theme), "%s/Synthetic", temp); assert(mkdir(theme, 0700) == 0);
    snprintf(cursors, sizeof(cursors), "%s/Synthetic/cursors", temp); assert(mkdir(cursors, 0700) == 0);
    const char *expected[] = {"default", "none", "text", "pointer", "ew-resize", "ns-resize",
        "nwse-resize", "nesw-resize", "move", "wait", "progress", "crosshair", "not-allowed", "grab", "grabbing"};
    const char *aliases[] = {"left_ptr", "none", "xterm", "hand2", "sb_h_double_arrow", "sb_v_double_arrow",
        "top_left_corner", "top_right_corner", "fleur", "watch", "left_ptr_watch", "cross", "crossed_circle", "openhand", "closedhand"};
    for (unsigned shape = 0; shape < TR_CURSOR_SHAPE_COUNT; ++shape) {
        assert(!strcmp(expected[shape], tr_cursor_shape_name((uint8_t)shape)));
        snprintf(path, sizeof(path), "%s/image-%u", cursors, shape); fixture(path, shape);
        snprintf(alias, sizeof(alias), "%s/%s", cursors, aliases[shape]);
        assert(symlink(path, alias) == 0);
    }
    tr_cursor_hash_t *table = calloc(1, sizeof(*table)); assert(table);
    tr_cursor_theme_t settings = {0};
    snprintf(settings.theme, sizeof(settings.theme), "Synthetic");
    snprintf(settings.paths, sizeof(settings.paths), "%s", temp); settings.size = 24;
    tr_cursor_hash_load(table, &settings);
    assert(table->count == TR_CURSOR_SHAPE_COUNT * 4);
    char child[1024], index[1200];
    snprintf(child, sizeof(child), "%s/Child", temp); assert(mkdir(child, 0700) == 0);
    snprintf(index, sizeof(index), "%s/index.theme", child);
    FILE *inherit = fopen(index, "w"); assert(inherit);
    fputs("[Icon Theme]\nInherits=Synthetic\n", inherit); fclose(inherit);
    snprintf(settings.theme, sizeof(settings.theme), "Child");
    tr_cursor_hash_load(table, &settings);
    assert(table->count == TR_CURSOR_SHAPE_COUNT * 4);
    unlink(index); rmdir(child);
    assert(setenv("XCURSOR_THEME", "Synthetic", 1) == 0);
    assert(setenv("XCURSOR_PATH", temp, 1) == 0);
    assert(setenv("XCURSOR_SIZE", "48", 1) == 0);
    tr_cursor_theme_settings(&settings);
    assert(!strcmp(settings.theme, "Synthetic") && settings.size == 48);
    assert(!strcmp(settings.paths, temp));
    setenv("XCURSOR_THEME", "Changed", 1);
    tr_cursor_theme_settings(&settings);
    assert(!strcmp(settings.theme, "Changed"));
    for (unsigned shape = 0; shape < TR_CURSOR_SHAPE_COUNT; ++shape) {
        for (unsigned w = 2; w <= 3; ++w) {
            uint8_t rgba[40], bgra[24]; pixels(rgba, shape, w, 20, false); pixels(bgra, shape, w, w * 4, true);
            uint64_t hash = tr_cursor_bitmap_hash(rgba, sizeof(rgba), w, 2, 20, false);
            assert(hash == tr_cursor_bitmap_hash(bgra, w * 8, w, 2, w * 4, true));
            assert(tr_cursor_hash_lookup(table, hash) == shape);
            for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < w; ++x)
                for (unsigned c = 0; c < 3; ++c) {
                    uint8_t *v = rgba + y * 20 + x * 4 + c;
                    *v = (uint8_t)((*v * 255u + 64u) / 128u);
                }
            assert(tr_cursor_hash_lookup(table, tr_cursor_bitmap_hash(rgba, sizeof(rgba), w, 2, 20, false)) == shape);
        }
    }
    assert(tr_cursor_hash_lookup(table, UINT64_C(123456789)) == 0);
    assert(tr_cursor_bitmap_hash((const uint8_t *)"x", 1, 2, 2, 8, false) == 0);
    tr_pw_cursor_state_t state;
    tr_pw_cursor_state_init(&state, false); state.shapes = table;
    uint8_t data[40]; pixels(data, 3, 2, 20, false);
    tr_pw_cursor_state_handle_meta(&state, 1, 10, 20, true, TR_PW_SPA_FMT_RGBA,
        2, 2, 20, 24, 0, 0, data, sizeof(data), NULL, NULL, NULL);
    assert(state.shape == 3 && state.shape_known);
    uint64_t hash = state.bitmap_hash;
    tr_pw_cursor_state_handle_meta(&state, 1, 12, 20, false, 0, 0, 0, 0, 0, 0, 0,
        NULL, 0, NULL, NULL, NULL);
    assert(state.bitmap_hash == hash && state.shape == 3);
    memset(data, 0xff, sizeof(data));
    tr_pw_cursor_state_handle_meta(&state, 1, 12, 20, true, TR_PW_SPA_FMT_RGBA,
        2, 2, 20, 24, 0, 0, data, sizeof(data), NULL, NULL, NULL);
    assert(state.shape == 0);
    tr_pw_cursor_state_handle_meta(&state, 0, 0, 0, false, 0, 0, 0, 0, 0, 0, 0,
        NULL, 0, NULL, NULL, NULL);
    assert(state.shape == 1);
    tr_pw_cursor_state_destroy(&state);

    table = calloc(1, sizeof(*table)); assert(table);
    snprintf(path, sizeof(path), "%s/truncated", temp);
    char original[1200]; snprintf(original, sizeof(original), "%s/image-3", cursors);
    FILE *f = fopen(original, "rb"); assert(f); uint8_t file[152];
    size_t length = fread(file, 1, sizeof(file), f); fclose(f); assert(length == sizeof(file));
    for (size_t size = 0; size < length; ++size) {
        f = fopen(path, "wb"); assert(f); fwrite(file, 1, size, f); fclose(f);
        assert(!tr_cursor_hash_file(table, path, 3)); assert(table->count == 0);
    }
    for (size_t i = 0; i < length; ++i) {
        uint8_t old = file[i]; file[i] = 255;
        f = fopen(path, "wb"); assert(f); fwrite(file, 1, length, f); fclose(f);
        (void)tr_cursor_hash_file(table, path, 3); file[i] = old;
    }
    free(table); unlink(path);
    for (unsigned shape = 0; shape < TR_CURSOR_SHAPE_COUNT; ++shape) {
        snprintf(path, sizeof(path), "%s/image-%u", cursors, shape); unlink(path);
        snprintf(alias, sizeof(alias), "%s/%s", cursors, aliases[shape]); unlink(alias);
    }
    rmdir(cursors); rmdir(theme); rmdir(temp);
    puts("test_cursor_hash: all checks passed");
    return 0;
}
