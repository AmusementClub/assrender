#include "assrender.h"
#include "render.h"
#include "sub.h"
#include "timecodes.h"

static char* read_file_bytes(FILE* fp, size_t* bufsize)
{
    int res;
    long sz;
    long bytes_read;
    char* buf;
    res = fseek(fp, 0, SEEK_END);
    if (res == -1) {
        fclose(fp);
        return 0;
    }

    sz = ftell(fp);
    rewind(fp);

    buf = sz < SIZE_MAX ? malloc(sz + 1) : NULL;
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    bytes_read = 0;
    do {
        res = fread(buf + bytes_read, 1, sz - bytes_read, fp);
        if (res <= 0) {
            fclose(fp);
            free(buf);
            return 0;
        }
        bytes_read += res;
    } while (sz - bytes_read > 0);
    buf[sz] = '\0';
    fclose(fp);

    if (bufsize)
        *bufsize = sz;
    return buf;
}

static const char* detect_bom(const char* buf, const size_t bufsize) {
    if (bufsize >= 4) {
        if (!strncmp(buf, "\xef\xbb\xbf", 3))
            return "UTF-8";
        if (!strncmp(buf, "\x00\x00\xfe\xff", 4))
            return "UTF-32BE";
        if (!strncmp(buf, "\xff\xfe\x00\x00", 4))
            return "UTF-32LE";
        if (!strncmp(buf, "\xfe\xff", 2))
            return "UTF-16BE";
        if (!strncmp(buf, "\xff\xfe", 2))
            return "UTF-16LE";
    }
    return "UTF-8";
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#ifdef _WIN32
static wchar_t *utf8_to_utf16le(const char *data) {
    const int out_size = MultiByteToWideChar(CP_UTF8, 0, data, -1, NULL, 0);
    if (!out_size)
        return NULL;
    wchar_t *out = malloc(out_size * sizeof(*out));
    if (out && !MultiByteToWideChar(CP_UTF8, 0, data, -1, out, out_size)) {
        free(out);
        return NULL;
    }
    return out;
}
#endif

bool file_exists(const char *path) {
#ifdef _WIN32
    wchar_t *path_utf16le = utf8_to_utf16le(path);
    if (!path_utf16le)
        return false;
    DWORD dwAttrib = GetFileAttributesW(path_utf16le);
    free(path_utf16le);
    return (dwAttrib != INVALID_FILE_ATTRIBUTES && !(dwAttrib & FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat path_stat;
    if (stat(path, &path_stat) != 0) {
        return false;
    }
    return S_ISREG(path_stat.st_mode);
#endif
}

static FILE* open_utf8_filename(const char* f, const char* m)
{
    if (!file_exists(f)) return NULL;
#ifdef _WIN32
    wchar_t* file_name = utf8_to_utf16le(f);
    wchar_t* mode = utf8_to_utf16le(m);
    FILE* fp = file_name && mode ? _wfopen(file_name, mode) : NULL;
    free(file_name);
    free(mode);
    return fp;
#else
    return fopen(f, m);
#endif
}

static char* strrepl(const char* in, const char* str, const char* repl)
{
    size_t siz;
    char* res, * outptr;
    const char* inptr;
    int count = 0;

    inptr = in;

    while ((inptr = strstr(inptr, str))) {
        count++;
        inptr++;
    }

    if (count == 0)
        return strdup(in);

    siz = (strlen(in) - strlen(str) * count + strlen(repl) * count) *
        sizeof(char) + 1;

#define VSMAX(a,b) ((a) > (b) ? (a) : (b))
    res = malloc(VSMAX(siz, strlen(in) * sizeof(char) + 1));
#undef VSMAX
    if (!res)
        return NULL;

    strcpy(res, in);

    outptr = res;
    inptr = in;

    while ((outptr = strstr(outptr, str)) && (inptr = strstr(inptr, str))) {
        outptr[0] = '\0';
        strcat(outptr, repl);
        strcat(outptr, (inptr + strlen(str)));

        outptr++;
        inptr++;
    }

    return res;
}
static bool frameToTime(int frame, int64_t fpsNum, int64_t fpsDen, char* str, size_t str_size)
{
    int64_t timeint, time_ms;
    time_t time_secs;
    struct tm* ti;
    if (frame != 0 && (INT64_MAX / fpsDen) < ((int64_t)frame * 100)) {
        //Overflow would occur
        return false;
    }
    else {
        timeint = (int64_t)frame * 100 * fpsDen / fpsNum;
    }
    time_secs = timeint / 100;
    time_ms = timeint % 100;
    ti = gmtime(&time_secs);
    snprintf(str, str_size, "%d:%02d:%02d.%02" PRIu64, ti->tm_hour, ti->tm_min, ti->tm_sec, time_ms);

    return true;
}

void VS_CC assrender_destroy_vs(void* instanceData, VSCore* core, const VSAPI* vsapi) {
    VS_FilterInfo* d = instanceData;
    udata* ud = &d->user_data;

    if (ud->ass)
        ass_free_track(ud->ass);
    if (ud->ass_renderer)
        ass_renderer_done(ud->ass_renderer);
    if (ud->ass_library)
        ass_library_done(ud->ass_library);

    for (int i = 0; i < 4; i++)
        free(ud->sub_img[i]);
    free(ud->timestamp);
    free(d->prop);
    vsapi->freeNode(d->node);
    free(d);
}

void VS_CC assrender_init_vs(VSMap* in, VSMap* out, void** instanceData, VSNode* node, VSCore* core, const VSAPI* vsapi) {
    const VS_FilterInfo* d = *instanceData;
    vsapi->setVideoInfo(d->vi, 1, node);
}

void VS_CC assrender_create_vs(const VSMap* in, VSMap* out, void* userData, VSCore* core, const VSAPI* vsapi) {
    static const char out_of_memory[] = "AssRender: out of memory";
    VS_FilterInfo* fi = calloc(1, sizeof(*fi));
    if (!fi) {
        vsapi->setError(out, out_of_memory);
        return;
    }
    fi->node = vsapi->propGetNode(in, "clip", 0, NULL);
    fi->vi = vsapi->getVideoInfo(fi->node);
    udata* data = &fi->user_data;
    const char* error = NULL;
    char message[256];
    int err = 0;

    const char* vfr = vsapi->propGetData(in, "vfr", 0, &err);
    int h = vsapi->propGetInt(in, "hinting", 0, &err);
    double scale = vsapi->propGetFloat(in, "scale", 0, &err);
    if (err) scale = 1.0;
    double line_spacing = vsapi->propGetFloat(in, "line_spacing", 0, &err);
    int frame_width = vsapi->propGetInt(in, "frame_width", 0, &err);
    int frame_height = vsapi->propGetInt(in, "frame_height", 0, &err);
    double dar = vsapi->propGetFloat(in, "dar", 0, &err);
    double sar = vsapi->propGetFloat(in, "sar", 0, &err);
    int set_default_storage_size = vsapi->propGetInt(in, "set_default_storage_size", 0, &err);
    if (err) set_default_storage_size = 1;
    int top = vsapi->propGetInt(in, "top", 0, &err);
    int bottom = vsapi->propGetInt(in, "bottom", 0, &err);
    int left = vsapi->propGetInt(in, "left", 0, &err);
    int right = vsapi->propGetInt(in, "right", 0, &err);
    const char* cs = vsapi->propGetData(in, "charset", 0, &err);
    if (err) cs = NULL;
    int debuglevel = vsapi->propGetInt(in, "debuglevel", 0, &err);
    const char* fontdir = vsapi->propGetData(in, "fontdir", 0, &err);
    if (err) fontdir = "";
    const char* srt_font = vsapi->propGetData(in, "srt_font", 0, &err);
    if (err) srt_font = "sans-serif";
    const char* colorspace = vsapi->propGetData(in, "colorspace", 0, &err);
    if (err) colorspace = "";

    matrix_type color_mt = ass_matrix(colorspace, YCBCR_DEFAULT);

    ASS_Hinting hinting;

    /*
    no unsupported colorspace left, bitness is checked at other place
    if (0 == 1) {
        v = avs_new_value_error(
                "AssRender: unsupported colorspace");
        avs_release_clip(c);
        return v;
    }
    */

    switch (h) {
    case 0:
        hinting = ASS_HINTING_NONE;
        break;
    case 1:
        hinting = ASS_HINTING_LIGHT;
        break;
    case 2:
        hinting = ASS_HINTING_NORMAL;
        break;
    case 3:
        hinting = ASS_HINTING_NATIVE;
        break;
    default:
        error = "AssRender: invalid hinting mode";
        goto fail;
    }

    if (!init_ass(
        fi->vi->width, fi->vi->height, scale, line_spacing, hinting,
        frame_width, frame_height, dar, sar, set_default_storage_size,
        top, bottom, left, right, debuglevel,
        fontdir, data)
    ) {
        error = "AssRender: failed to initialize";
        goto fail;
    }

    if (!strcmp(userData, "TextSub")) {
        const char* f = vsapi->propGetData(in, "file", 0, &err);
        if (!f) {
            error = "AssRender: no input file specified";
            goto fail;
        }
        const char* ext = strrchr(f, '.');
        bool is_srt = ext && !strcasecmp(ext, ".srt");
        FILE* fp = open_utf8_filename(f, is_srt ? "r" : "rb");
        if (!fp) {
            error = "AssRender: input file does not exist or is not a regular file";
            goto fail;
        }
        if (is_srt) {
            data->ass = parse_srt(fp, data, srt_font);
        }
        else {
            size_t bufsize;
            char* buf = read_file_bytes(fp, &bufsize);
            if (buf) {
                if (cs == NULL) cs = detect_bom(buf, bufsize);
                data->ass = ass_read_memory(data->ass_library, buf, bufsize, (char*)cs);
                free(buf);
            }
            if (data->ass && !*colorspace) {
                color_mt = ass_matrix("", data->ass->YCbCrMatrix);
                if (color_mt == MATRIX_NONE)
                    color_mt = ass_read_legacy_matrix(open_utf8_filename(f, "r"));
            }
        }
    }
    else if (!strcmp(userData, "Subtitle")){
#define BUFFER_SIZE 16
        int ntext = vsapi->propNumElements(in, "text");
        if (ntext < 1) {
            error = "AssRender: No text to be rendered";
            goto fail;
        }

        char **texts = calloc(ntext, sizeof(*texts));
        int *text_lengths = calloc(ntext, sizeof(*text_lengths));
        int *startframes = calloc(ntext, sizeof(*startframes));
        int *endframes = calloc(ntext, sizeof(*endframes));
        if (!texts || !text_lengths || !startframes || !endframes) {
            error = out_of_memory;
            goto clean;
        }
        for (int i = 0; i < ntext; i++) {
            const char *text = vsapi->propGetData(in, "text", i, &err);
            texts[i] = strrepl(err ? "" : text, "\n", "\\N");
            if (!texts[i]) {
                error = out_of_memory;
                goto clean;
            }
            text_lengths[i] = strlen(texts[i]);
        }

        const char *style = vsapi->propGetData(in, "style", 0, &err);
        if (err) style = "sans-serif,20,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,0,7,10,10,10,1";

        int nstart = vsapi->propNumElements(in, "start");
        int nend = vsapi->propNumElements(in, "end");
        int nspan = nstart < nend ? nstart : nend;
        if (nspan < 1) {
            for (int i = 0; i < ntext; i++)
                startframes[i] = 0, endframes[i] = fi->vi->numFrames;
        }
        else {
            for (int i = 0; i < nspan; i++) {
                startframes[i] = vsapi->propGetInt(in, "start", i, &err);
                if (err) startframes[i] = 0;
                endframes[i] = vsapi->propGetInt(in, "end", i, &err);
                if (err) endframes[i] = fi->vi->numFrames;
            }
            for (int i = nspan; i < ntext; ++i) {
                startframes[i] = startframes[nspan - 1];
                endframes[i] = endframes[nspan - 1];
            }
        }

        int full_dialogues_length = 0;
        for (int i = 0; i < ntext; i++) {
            char start[BUFFER_SIZE] = { 0 }, end[BUFFER_SIZE] = { 0 };
            if (!frameToTime(startframes[i], fi->vi->fpsNum, fi->vi->fpsDen, start, BUFFER_SIZE) ||
                !frameToTime(endframes[i], fi->vi->fpsNum, fi->vi->fpsDen, end, BUFFER_SIZE)) {
                snprintf(message, sizeof(message), "AssRender: Unable to calculate %s time", start[0] ? "end" : "start");
                error = message;
                goto clean;
            }
            int dialogue_space = 32 + strlen(start) + strlen(end) + text_lengths[i];
            char *tmp = malloc(dialogue_space);
            if (!tmp) {
                error = out_of_memory;
                goto clean;
            }
            snprintf(tmp, dialogue_space, "Dialogue: 0,%s,%s,Default,,0,0,0,,%s\n", start, end, texts[i]);
            free(texts[i]);
            texts[i] = tmp;
            text_lengths[i] = dialogue_space - 1;
            full_dialogues_length += text_lengths[i];
        }

        char x[BUFFER_SIZE], y[BUFFER_SIZE];
        const char *fmt = "[Script Info]\n"
            "ScriptType: v4.00+\n"
            "PlayResX: %s\n"
            "PlayResY: %s\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Default,%s\n"
            "[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";

        snprintf(x, BUFFER_SIZE, "%d", fi->vi->width);
        snprintf(y, BUFFER_SIZE, "%d", fi->vi->height);

        size_t siz = (412 + strlen(x) + strlen(y) + strlen(style) + full_dialogues_length) * sizeof(char);

        char *final_text = malloc(siz);
        if (!final_text) {
            error = out_of_memory;
            goto clean;
        }
        snprintf(final_text, siz, fmt, x, y, style);

        int pos = strlen(final_text);
        for (int i = 0; i < ntext; i++) {
            memcpy(final_text + pos, texts[i], text_lengths[i]);
            pos += text_lengths[i];
        }
        final_text[pos] = 0;

        data->ass = ass_read_memory(data->ass_library, final_text, pos, "UTF-8");

        free(final_text);

    clean:
        free(startframes);
        free(endframes);
        free(text_lengths);
        if (texts) {
            for (int i = 0; i < ntext; i++)
                free(texts[i]);
            free(texts);
        }
        if (error)
            goto fail;

    } else { // if (!strcmp(userData, "FrameProp")){
        const char *prop = vsapi->propGetData(in, "prop", 0, &err);
        if (!prop) prop = "ass";
        fi->prop = strdup(prop);
        if (!fi->prop) {
            error = out_of_memory;
            goto fail;
        }

        const char *style = vsapi->propGetData(in, "style", 0, &err);
        if (err) style = "sans-serif,20,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,0,7,10,10,10,1";

        char x[BUFFER_SIZE], y[BUFFER_SIZE];
        const char *fmt = "[Script Info]\n"
            "ScriptType: v4.00+\n"
            "PlayResX: %s\n"
            "PlayResY: %s\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Default,%s\n"
            "[Events]\n"
            "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";

        snprintf(x, BUFFER_SIZE, "%d", fi->vi->width);
        snprintf(y, BUFFER_SIZE, "%d", fi->vi->height);

        size_t siz = (strlen(fmt) + strlen(x) + strlen(y) + strlen(style) + 1) * sizeof(char);

        char *final_text = malloc(siz);
        if (!final_text) {
            error = out_of_memory;
            goto fail;
        }
        snprintf(final_text, siz, fmt, x, y, style);

        data->ass = ass_read_memory(data->ass_library, final_text, strlen(final_text), "UTF-8");

        free(final_text);

#undef BUFFER_SIZE
    }

    if (!data->ass) {
        error = "AssRender: unable to parse ass text";
        goto fail;
    }

    if (vfr) {
        int ver;
        FILE* fh = open_utf8_filename(vfr, "r");

        if (!fh) {
            snprintf(message, sizeof(message), "AssRender: could not read timecodes file '%s'", vfr);
            error = message;
            goto fail;
        }

        if (fscanf(fh, "# timecode format v%d", &ver) != 1 || (ver != 1 && ver != 2)) {
            snprintf(message, sizeof(message), "AssRender: invalid timecodes file '%s'", vfr);
            error = message;
        } else if (ver == 1 && !parse_timecodesv1(fh, fi->vi->numFrames, data)) {
            error = "AssRender: error parsing timecodes file";
        } else if (ver == 2 && !parse_timecodesv2(fh, fi->vi->numFrames, data)) {
            error = "AssRender: timecodes file had less frames than expected";
        }
        fclose(fh);
        if (error)
            goto fail;
        data->isvfr = 1;
    }

    bool use_frame_matrix = color_mt == MATRIX_FROM_FRAME;
    if (fi->vi->format->colorFamily == cmRGB)
        color_mt = MATRIX_NONE;
    else if (use_frame_matrix || color_mt == MATRIX_GUESS)
        color_mt = guess_matrix(fi->vi, false);
    else if (color_mt == MATRIX_NONE)
        color_mt = MATRIX_BT601;

    fi->cached_frame_matrix = use_frame_matrix ? color_mt : MATRIX_NONE;

    const int bits_per_pixel = fi->vi->format->bitsPerSample;
    const int pixelsize = fi->vi->format->bytesPerSample;
    const int greyscale = fi->vi->format->colorFamily == cmGray;

    if (bits_per_pixel == 8)
        data->f_make_sub_img = make_sub_img;
    else if (bits_per_pixel <= 16)
        data->f_make_sub_img = make_sub_img16;
    else {
        error = "AssRender: unsupported bit depth: 32";
        goto fail;
    }


    switch (fi->vi->format->id)
    {
    case pfYUV420P8:
        data->apply = apply_yv12;
        break;
    case pfYUV420P10:
    case pfYUV420P12:
    case pfYUV420P14:
    case pfYUV420P16:
        data->apply = apply_yuv420;
        break;
    case pfYUV422P8:
        data->apply = apply_yv16;
        break;
    case pfYUV422P10:
    case pfYUV422P12:
    case pfYUV422P14:
    case pfYUV422P16:
        data->apply = apply_yuv422;
        break;
    case pfYUV444P8:
    case pfRGB24:
        data->apply = apply_yv24;
        break;
    case pfYUV444P10:
    case pfYUV444P12:
    case pfYUV444P14:
    case pfYUV444P16:
    case pfRGB48:
        data->apply = apply_yuv444;
        break;
    case pfGray8:
        data->apply = apply_y8;
        break;
    case pfGray16:
        data->apply = apply_y;
        break;
    default:
        error = "AssRender: unsupported pixel type";
        goto fail;
    }

    // Fixed ASS matrices retain their legacy 8-bit conversion before bit-depth expansion.
    FillMatrix(&data->mx, color_mt, fi->cached_frame_matrix != MATRIX_NONE ? bits_per_pixel : 8);

    const size_t row_size = (size_t)fi->vi->width * pixelsize;
    for (int i = 0; i < 4; i++) {
        data->sub_img[i] = calloc(fi->vi->height, row_size);
        if (!data->sub_img[i]) {
            error = out_of_memory;
            goto fail;
        }
    }

    data->bits_per_pixel = bits_per_pixel;
    data->pixelsize = pixelsize;
    data->greyscale = greyscale;

    vsapi->createFilter(in, out, userData, assrender_init_vs, assrender_get_frame_vs, assrender_destroy_vs, fmParallelRequests, 0, fi, core);
    return;

fail:
    vsapi->setError(out, error);
    assrender_destroy_vs(fi, core, vsapi);
}
#define COMMON_PARAMS \
        "vfr:data:opt;" \
        "hinting:int:opt;" \
        "scale:float:opt;" \
        "line_spacing:float:opt;" \
        "frame_width:int:opt;" \
        "frame_height:int:opt;" \
        "dar:float:opt;" \
        "sar:float:opt;" \
        "set_default_storage_size:int:opt;" \
        "top:int:opt;" \
        "bottom:int:opt;" \
        "left:int:opt;" \
        "right:int:opt;" \
        "charset:data:opt;" \
        "debuglevel:int:opt;" \
        "fontdir:data:opt;" \
        "srt_font:data:opt;" \
        "colorspace:data:opt;",
void VS_CC VapourSynthPluginInit(VSConfigPlugin configFunc, VSRegisterFunction registerFunc, VSPlugin* plugin) {
    configFunc("com.pinterf.assrender", "assrender", "AssRender", VAPOURSYNTH_API_VERSION, 1, plugin);
    registerFunc("TextSub",
        "clip:clip;"
        "file:data;"
        COMMON_PARAMS
        assrender_create_vs, "TextSub", plugin);
    registerFunc("Subtitle",
        "clip:clip;"
        "text:data[];"
        "style:data:opt;"
        "start:int[]:opt;"
        "end:int[]:opt;"
        COMMON_PARAMS
        assrender_create_vs, "Subtitle", plugin);
    registerFunc("FrameProp",
        "clip:clip;"
        "prop:data:opt;"
        "style:data:opt;"
        COMMON_PARAMS
        assrender_create_vs, "FrameProp", plugin);
}