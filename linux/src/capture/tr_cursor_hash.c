#include "tr_cursor_hash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const names[] = {
    "default", "none", "text", "pointer", "ew-resize", "ns-resize",
    "nwse-resize", "nesw-resize", "move", "wait", "progress", "crosshair",
    "not-allowed", "grab", "grabbing"
};

const char *tr_cursor_shape_name(uint8_t shape) {
    return names[shape < TR_CURSOR_SHAPE_COUNT ? shape : 0];
}

static uint64_t byte_hash(uint64_t hash, uint8_t byte) {
    return (hash ^ byte) * UINT64_C(1099511628211);
}

uint64_t tr_cursor_bitmap_hash(const uint8_t *pixels, size_t length,
                               uint32_t width, uint32_t height, uint32_t stride,
                               bool bgra) {
    if (!pixels || !width || !height || width > 512 || height > 512 ||
        stride < width * 4u || (size_t)(height - 1) * stride + width * 4u > length)
        return 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (unsigned i = 0; i < 4; ++i) hash = byte_hash(hash, (uint8_t)(width >> (8 * i)));
    for (unsigned i = 0; i < 4; ++i) hash = byte_hash(hash, (uint8_t)(height >> (8 * i)));
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *row = pixels + (size_t)y * stride;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *p = row + x * 4;
            hash = byte_hash(hash, p[3] ? p[bgra ? 2 : 0] : 0);
            hash = byte_hash(hash, p[3] ? p[1] : 0);
            hash = byte_hash(hash, p[3] ? p[bgra ? 0 : 2] : 0);
            hash = byte_hash(hash, p[3]);
        }
    }
    return hash;
}

static void insert(tr_cursor_hash_t *table, uint64_t hash, uint8_t shape) {
    if (table->count >= TR_CURSOR_HASH_CAP / 2) return;
    size_t i = (size_t)hash & (TR_CURSOR_HASH_CAP - 1);
    while (table->entries[i].used) {
        if (table->entries[i].hash == hash) return;
        i = (i + 1) & (TR_CURSOR_HASH_CAP - 1);
    }
    table->entries[i] = (tr_cursor_hash_entry_t){hash, shape, true};
    table->count++;
}

uint8_t tr_cursor_hash_lookup(const tr_cursor_hash_t *table, uint64_t hash) {
    if (!table || !hash) return 0;
    size_t i = (size_t)hash & (TR_CURSOR_HASH_CAP - 1);
    while (table->entries[i].used) {
        if (table->entries[i].hash == hash) return table->entries[i].shape;
        i = (i + 1) & (TR_CURSOR_HASH_CAP - 1);
    }
    return 0;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool parse(tr_cursor_hash_t *table, uint8_t *data, size_t len, uint8_t shape,
                  bool add) {
    if (len < 16 || memcmp(data, "Xcur", 4)) return false;
    uint32_t hdr = le32(data + 4), count = le32(data + 12);
    if (hdr < 16 || hdr > len || count > (len - hdr) / 12) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *toc = data + hdr + i * 12;
        if (le32(toc) != 0xfffd0002u) continue;
        uint32_t pos = le32(toc + 8);
        if (pos > len || len - pos < 36) return false;
        uint8_t *chunk = data + pos;
        uint32_t ch = le32(chunk), w = le32(chunk + 16), h = le32(chunk + 20);
        if (ch < 36 || ch > len - pos || le32(chunk + 4) != 0xfffd0002u ||
            le32(chunk + 8) != le32(toc + 4) || !w || !h || w > 512 || h > 512 ||
            le32(chunk + 24) >= w || le32(chunk + 28) >= h ||
            (size_t)w * h * 4 > len - pos - ch) return false;
        if (!add) continue;
        uint8_t *pixels = chunk + ch;
        size_t bytes = (size_t)w * h * 4;
        insert(table, tr_cursor_bitmap_hash(pixels, bytes, w, h, w * 4, true), shape);
        for (size_t p = 0; p < bytes; p += 4) {
            unsigned alpha = pixels[p + 3];
            if (alpha == 0 || alpha == 255) continue;
            for (unsigned c = 0; c < 3; ++c) {
                unsigned value = ((unsigned)pixels[p + c] * 255u + alpha / 2) / alpha;
                pixels[p + c] = (uint8_t)(value > 255 ? 255 : value);
            }
        }
        insert(table, tr_cursor_bitmap_hash(pixels, bytes, w, h, w * 4, true), shape);
    }
    return true;
}

bool tr_cursor_hash_file(tr_cursor_hash_t *table, const char *path, uint8_t shape) {
    if (!table || !path || shape >= TR_CURSOR_SHAPE_COUNT) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    bool ok = false;
    if (fseek(file, 0, SEEK_END) != 0) goto done;
    long size = ftell(file);
    if (size < 16 || size > 64 * 1024 * 1024 || fseek(file, 0, SEEK_SET) != 0) goto done;
    uint8_t *data = malloc((size_t)size);
    if (!data) goto done;
    if (fread(data, 1, (size_t)size, file) == (size_t)size &&
        parse(table, data, (size_t)size, shape, false))
        ok = parse(table, data, (size_t)size, shape, true);
    free(data);
done:
    fclose(file);
    return ok;
}
