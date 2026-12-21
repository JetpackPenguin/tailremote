#include "capture/drm/tr_capture_hdr_display.h"
#include "tr_json.h"
#include "capture/tr_portal_session.h"
#include <drm_mode.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tr_host_write_display_json(tr_jb_t *, const tr_display_t *, bool, tr_capture_backend_t);

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void check_display(const void *metadata, size_t size, tr_capture_backend_t backend, bool expected) {
    tr_display_t display = {.id = "DP-1", .width = 3840, .height = 2160, .scale = 2};
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_host_write_display_json(&jb, &display, tr_capture_hdr_metadata(metadata, size), backend);
    size_t length = 0;
    char *json = tr_jb_take(&jb, &length);
    CHECK(json);
    tr_jv_t *root = tr_json_parse(json, length);
    const tr_jv_t *hdr = tr_jv_get(root, "hdr");
    CHECK(tr_jv_is_bool(hdr));
    CHECK(tr_jv_bool(hdr, !expected) == expected);
    CHECK(tr_jv_i64(tr_jv_get(root, "width"), 0) == 1920);
    CHECK(tr_jv_i64(tr_jv_get(root, "pixelWidth"), 0) == 3840);
    tr_json_free(root);
    free(json);
}

int main(int argc, char **argv) {
    if (argc == 2) {
        tr_display_t display = {0};
        snprintf(display.id, sizeof(display.id), "%s", argv[1]);
        printf("display=%s hdr=%s\n", display.id, tr_capture_display_hdr(&display) ? "true" : "false");
        return 0;
    }
    struct hdr_output_metadata metadata = {0};
    check_display(NULL, 0, TR_CAPTURE_BACKEND_PORTAL, false);
    check_display(&metadata, sizeof(metadata), TR_CAPTURE_BACKEND_PORTAL, false);
    metadata.hdmi_metadata_type1.eotf = 2;
    check_display(&metadata, sizeof(metadata), TR_CAPTURE_BACKEND_PORTAL, true);
    check_display(&metadata, sizeof(metadata), TR_CAPTURE_BACKEND_WLR, false);
    check_display(&metadata, sizeof(metadata), TR_CAPTURE_BACKEND_NONE, false);
    check_display(&metadata, sizeof(metadata) - 1, TR_CAPTURE_BACKEND_PORTAL, false);
    metadata.hdmi_metadata_type1.eotf = 3;
    check_display(&metadata, sizeof(metadata), TR_CAPTURE_BACKEND_PORTAL, false);
    metadata.hdmi_metadata_type1.eotf = 2;
    metadata.metadata_type = 1;
    check_display(&metadata, sizeof(metadata), TR_CAPTURE_BACKEND_PORTAL, false);
    puts("test_display_hdr: 8 metadata/backend/JSON contracts passed");
    return 0;
}
