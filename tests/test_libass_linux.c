// Exercise the Aegisub runtime API without linking against a system libass.
#define _GNU_SOURCE
#include <ass/ass.h>
#include <dlfcn.h>
#include <err.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static void log_message(int level, const char *fmt, va_list args, void *data) {
    if (level <= 4) {
        vfprintf(data, fmt, args);
        fputc('\n', data);
    }
}

#define LOAD(name) \
    __typeof__(&name) name = dlsym(handle, #name); \
    if (!name) errx(1, "%s", dlerror())

int main(int argc, char **argv) {
    if (argc != 3)
        errx(1, "usage: %s /path/to/libass.so /path/to/DejaVuSans.ttf", argv[0]);
    void *handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!handle)
        errx(1, "%s", dlerror());
    LOAD(ass_library_version);
    LOAD(ass_library_init);
    LOAD(ass_library_done);
    LOAD(ass_set_message_cb);
    LOAD(ass_set_extract_fonts);
    LOAD(ass_add_font);
    LOAD(ass_renderer_init);
    LOAD(ass_renderer_done);
    LOAD(ass_set_font_scale);
    LOAD(ass_set_frame_size);
    LOAD(ass_set_storage_size);
    LOAD(ass_set_fonts);
    LOAD(ass_read_memory);
    LOAD(ass_free_track);
    LOAD(ass_render_frame);
    Dl_info info;
    if (!dladdr(ass_library_version, &info) || strcmp(info.dli_fname, argv[1]))
        errx(1, "unexpected libass path");
    if (ass_library_version() != LIBASS_VERSION)
        errx(1, "SDK and runtime disagree");
    printf("Loaded %s (0x%08x)\n", info.dli_fname, ass_library_version());

    for (int attached = 0; attached <= 1; attached++) {
        ASS_Library *library = ass_library_init();
        if (!library)
            errx(1, "ass_library_init failed");
        ass_set_message_cb(library, log_message, stderr);
        ass_set_extract_fonts(library, 0);
        if (attached) {
            int fd = open(argv[2], O_RDONLY);
            struct stat st;
            if (fd < 0 || fstat(fd, &st))
                err(1, "%s", argv[2]);
            if (st.st_size <= 0 || st.st_size > INT_MAX)
                errx(1, "invalid font size");
            void *data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (data == MAP_FAILED)
                err(1, "mmap");
            ass_add_font(library, "DejaVuSans.ttf", data, st.st_size);
            if (munmap(data, st.st_size) || close(fd))
                err(1, "releasing font");
        }
        ASS_Renderer *renderer = ass_renderer_init(library);
        if (!renderer)
            errx(1, "ass_renderer_init failed");
        ass_set_storage_size(renderer, 640, 360);
        ass_set_frame_size(renderer, 640, 360);
        ass_set_font_scale(renderer, 1.0);
        // No default file. The two runs must find fonts by different routes.
        ass_set_fonts(renderer, NULL, "Sans", attached ? ASS_FONTPROVIDER_NONE : ASS_FONTPROVIDER_AUTODETECT, NULL, 1);
        char script[] =
            "[Script Info]\nScriptType: v4.00+\nPlayResX: 640\nPlayResY: 360\n"
            "[V4+ Styles]\n"
            "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, "
            "Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, "
            "Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
            "Style: Default,DejaVu Sans,32,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,"
            "0,0,0,0,100,100,0,0,1,2,0,2,10,10,10,1\n"
            "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
            "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Aegisub ffi العربية\n";
        ASS_Track *track = ass_read_memory(library, script, sizeof(script) - 1, NULL);
        if (!track || track->n_events != 1)
            errx(1, "cannot parse test subtitle");
        if (ass_render_frame(renderer, track, 999, NULL))
            errx(1, "unexpected image before subtitle");
        size_t pixels = 0;
        for (ASS_Image *img = ass_render_frame(renderer, track, 1500, NULL); img; img = img->next) {
            if (img->type != IMAGE_TYPE_CHARACTER || (img->color & 255) == 255)
                continue;
            for (int y = 0; y < img->h; y++)
                for (int x = 0; x < img->w; x++)
                    pixels += img->bitmap[y * img->stride + x] != 0;
        }
        if (!pixels || ass_render_frame(renderer, track, 2000, NULL))
            errx(1, "missing glyphs or incorrect subtitle end");
        printf("%s: %zu visible glyph pixels\n", attached ? "Attachment" : "Fontconfig", pixels);
        ass_free_track(track);
        ass_renderer_done(renderer);
        ass_library_done(library);
    }
    if (dlclose(handle))
        errx(1, "%s", dlerror());
    return 0;
}
