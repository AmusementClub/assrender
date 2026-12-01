#include <limits.h>
#include "sub.h"

matrix_type ass_matrix(const char *colorspace, ASS_YCbCrMatrix script_matrix)
{
    static const struct {
        const char *name;
        ASS_YCbCrMatrix header;
        matrix_type matrix;
    } matrices[] = {
        { "none",    YCBCR_NONE,         MATRIX_FROM_FRAME },
        { "tv.601",  YCBCR_BT601_TV,     MATRIX_BT601 },
        { "pc.601",  YCBCR_BT601_PC,     MATRIX_PC601 },
        { "tv.709",  YCBCR_BT709_TV,     MATRIX_BT709 },
        { "pc.709",  YCBCR_BT709_PC,     MATRIX_PC709 },
        { "tv.fcc",  YCBCR_FCC_TV,       MATRIX_TVFCC },
        { "pc.fcc",  YCBCR_FCC_PC,       MATRIX_PCFCC },
        { "tv.240m", YCBCR_SMPTE240M_TV, MATRIX_TV240M },
        { "pc.240m", YCBCR_SMPTE240M_PC, MATRIX_PC240M },
    };
    for (size_t i = 0; i < sizeof(matrices) / sizeof(matrices[0]); ++i) {
        if (*colorspace ? !strcasecmp(colorspace, matrices[i].name) : script_matrix == matrices[i].header)
            return matrices[i].matrix;
    }
    if (!strcasecmp(colorspace, "bt.709") || !strcasecmp(colorspace, "rec709"))
        return MATRIX_BT709;
    if (!strcasecmp(colorspace, "bt.2020") || !strcasecmp(colorspace, "rec2020"))
        return MATRIX_BT2020;
    if (!strcasecmp(colorspace, "bt.601") || !strcasecmp(colorspace, "rec601"))
        return MATRIX_BT601;
    if (!strcasecmp(colorspace, "guess"))
        return MATRIX_GUESS;
    return MATRIX_NONE;
}

matrix_type ass_read_legacy_matrix(FILE *fh)
{
    if (!fh)
        return MATRIX_NONE;

    matrix_type result = MATRIX_NONE;
    char line[BUFSIZ], name[BUFSIZ];
    while (fgets(line, sizeof(line), fh)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strcasecmp(line, "[Events]"))
            break;
        bool primary = sscanf(line, "YCbCr Matrix: %s", name) == 1;
        if (!primary && sscanf(line, "Video Colorspace: %s", name) != 1)
            continue;
        matrix_type mt = ass_matrix(name, YCBCR_DEFAULT);
        if (mt != MATRIX_NONE) {
            result = mt;
            if (primary)
                break;
        }
    }
    fclose(fh);
    return result;
}

typedef struct {
    char *data;
    size_t length, capacity;
} srt_buffer;

static bool srt_append(srt_buffer *buf, const char *text, size_t length)
{
    /* libass adds a terminator to its signed int byte count. */
    if (length >= (size_t)INT_MAX - buf->length)
        return false;
    size_t needed = buf->length + length + 1;
    if (needed > buf->capacity) {
        size_t capacity = buf->capacity <= INT_MAX / 2 ? buf->capacity * 2 : INT_MAX;
        if (capacity < needed)
            capacity = needed;
        char *data = realloc(buf->data, capacity);
        if (!data)
            return false;
        buf->data = data;
        buf->capacity = capacity;
    }
    memcpy(buf->data + buf->length, text, length);
    buf->length += length;
    buf->data[buf->length] = '\0';
    return true;
}

static bool read_srt_line(FILE *fh, srt_buffer *line)
{
    char chunk[BUFSIZ];
    line->length = 0;
    while (fgets(chunk, sizeof(chunk), fh)) {
        size_t n = strlen(chunk);
        bool newline = n && chunk[n - 1] == '\n';
        if (!srt_append(line, chunk, newline ? n - 1 : n))
            return false;
        if (newline)
            break;
    }
    if (line->length && line->data[line->length - 1] == '\r')
        line->data[--line->length] = '\0';
    return !ferror(fh);
}

ASS_Track* parse_srt(FILE* fh, udata* ud, const char* srt_font)
{
    if (!fh)
        return NULL;

    static const char style_prefix[] = "[V4+ Styles]\nStyle: Default,";
    static const char style_suffix[] = ",20,&H1EFFFFFF,&H00FFFFFF,"
        "&H29000000,&H3C000000,0,0,0,0,100,100,0,0,1,1,1.2,2,10,10,12,1\n\n[Events]\n";
    srt_buffer record = {0}, line = {0};
    ASS_Track *ass = ass_new_track(ud->ass_library);
    if (!ass)
        goto done;
    if (!srt_append(&record, style_prefix, sizeof(style_prefix) - 1) ||
        !srt_append(&record, srt_font, strlen(srt_font)) ||
        !srt_append(&record, style_suffix, sizeof(style_suffix) - 1))
        goto fail;
    ass_process_data(ass, record.data, (int)record.length);

    for (;;) {
        if (!read_srt_line(fh, &line))
            goto fail;
        if (!line.length) {
            if (feof(fh))
                goto done;
            continue;
        }

        int start[4], end[4];
        if (sscanf(line.data, "%d:%d:%d,%d --> %d:%d:%d,%d", &start[0], &start[1],
                   &start[2], &start[3], &end[0], &end[1], &end[2], &end[3]) != 8)
            continue;
        char prefix[BUFSIZ];
        int prefix_length = snprintf(prefix, sizeof(prefix),
            "Dialogue: 0,%d:%02d:%02d.%02d,%d:%02d:%02d.%02d,Default,,0,0,0,,{\\blur0.7}",
            start[0], start[1], start[2], (int)((double)start[3] / 10.0 + 0.5),
            end[0], end[1], end[2], (int)((double)end[3] / 10.0 + 0.5));
        record.length = 0;
        if (prefix_length < 0 || (size_t)prefix_length >= sizeof(prefix) ||
            !srt_append(&record, prefix, (size_t)prefix_length))
            goto fail;

        bool has_text = false;
        for (;;) {
            if (!read_srt_line(fh, &line))
                goto fail;
            if (!line.length)
                break;
            if ((has_text && !srt_append(&record, "\\N", 2)) ||
                !srt_append(&record, line.data, line.length))
                goto fail;
            has_text = true;
        }
        ass_process_data(ass, record.data, (int)record.length);
    }

fail:
    ass_free_track(ass);
    ass = NULL;
done:
    free(line.data);
    free(record.data);
    fclose(fh);
    return ass;
}

void msg_callback(int level, const char* fmt, va_list va, void* data)
{
    if (level > (intptr_t)data)
        return;

    fprintf(stderr, "libass: ");
    vfprintf(stderr, fmt, va);
    fprintf(stderr, "\n");
}

int init_ass(int w, int h, double scale, double line_spacing, ASS_Hinting hinting,
             int frame_width, int frame_height, double dar, double sar, int set_default_storage_size,
             int top, int bottom, int left, int right, int verbosity,
             const char* fontdir, udata* ud)
{
    ASS_Renderer* ass_renderer;
    ASS_Library* ass_library = ass_library_init();

    if (!ass_library)
        return 0;

    ass_set_message_cb(ass_library, msg_callback, (void*)(intptr_t)verbosity);
    ass_set_extract_fonts(ass_library, 0);
    ass_set_style_overrides(ass_library, 0);

    ass_renderer = ass_renderer_init(ass_library);

    if (!ass_renderer) {
        ass_library_done(ass_library);
        return 0;
    }

    ass_set_font_scale(ass_renderer, scale);
    ass_set_hinting(ass_renderer, hinting);
    ass_set_margins(ass_renderer, top, bottom, left, right);
    ass_set_use_margins(ass_renderer, 1);

    if (line_spacing)
        ass_set_line_spacing(ass_renderer, line_spacing);

    if (frame_width && frame_height) {
        ass_set_frame_size(ass_renderer, frame_width, frame_height);
        ass_set_storage_size(ass_renderer, w, h);
    }
    else if (dar && sar) {
        ass_set_frame_size(ass_renderer, w, h);
        ass_set_pixel_aspect(ass_renderer, dar / sar);
    }
    else {
        ass_set_frame_size(ass_renderer, w, h);
        if (set_default_storage_size) {
            ass_set_storage_size(ass_renderer, w, h);
        }
    }

    if (strcmp(fontdir, ""))
        ass_set_fonts_dir(ass_library, fontdir);

    ass_set_fonts(ass_renderer, NULL, NULL, 1, NULL, 1);
    ud->ass_library = ass_library;
    ud->ass_renderer = ass_renderer;

    return 1;
}
