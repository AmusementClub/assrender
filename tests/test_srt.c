#include <stdio.h>
#include "sub.h"

static void repeat_text(char *dest, size_t size, const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; i < size - 1; ++i)
        dest[i] = text[i % length];
    dest[size - 1] = '\0';
}

static bool check_track(const ASS_Track *track, const char *expected, const char *font)
{
    if (!track || track->n_events != 2) {
        fprintf(stderr, "Expected two subtitle cues\n");
        return false;
    }
    const ASS_Event *first = &track->events[0];
    const ASS_Event *last = &track->events[1];
    if (!first->Text || strcmp(first->Text, expected)) {
        fprintf(stderr, "First cue text differs (expected %zu bytes, got %zu)\n",
                strlen(expected), first->Text ? strlen(first->Text) : 0);
        return false;
    }
    if (!last->Text || strcmp(last->Text, "{\\blur0.7}last cue") ||
        first->Start != 1230 || first->Duration != 1220 || last->Start != 3000) {
        fprintf(stderr, "Cue timing or final cue text differs\n");
        return false;
    }
    if (first->Style < 0 || first->Style >= track->n_styles ||
        !track->styles[first->Style].FontName || strcmp(track->styles[first->Style].FontName, font)) {
        fprintf(stderr, "SRT font name differs\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return EXIT_FAILURE;

    const char *eol = "\r\n";
    char first_line[BUFSIZ - 1] = "first line";
    char second_line[2 * BUFSIZ + 17] = "second line";
    char font[BUFSIZ + 1] = "Example Sans";
    if (!strcmp(argv[1], "boundaries")) {
        /* Place CR and LF on opposite sides of a read, then span two more reads. */
        repeat_text(first_line, sizeof(first_line), "first line ");
        repeat_text(second_line, sizeof(second_line), "second line");
        memcpy(second_line + BUFSIZ - 2, "\xe2\x80\x94", 3); /* UTF-8 em dash across reads */
        repeat_text(font, sizeof(font), "FontFamily");
    } else if (!strcmp(argv[1], "lf")) {
        eol = "\n";
    } else if (strcmp(argv[1], "crlf")) {
        return EXIT_FAILURE;
    }
    char expected[sizeof(first_line) + sizeof(second_line) + sizeof("{\\blur0.7}\\N")];
    snprintf(expected, sizeof(expected), "{\\blur0.7}%s\\N%s", first_line, second_line);

    /* tmpfile opens a binary stream, so the parser sees the literal line endings. */
    FILE *file = tmpfile();
    if (!file)
        return EXIT_FAILURE;
    const char *lines[] = {
        "1", "00:00:01,230 --> 00:00:02,450", first_line, second_line, "",
        "2", "00:00:03,000 --> 00:00:04,000", "last cue"
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        if (i)
            fputs(eol, file);
        fputs(lines[i], file);
    }
    if (ferror(file) || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return EXIT_FAILURE;
    }
    udata data = {0};
    data.ass_library = ass_library_init();
    if (!data.ass_library) {
        fclose(file);
        return EXIT_FAILURE;
    }
    ASS_Track *track = parse_srt(file, &data, font);
    bool ok = check_track(track, expected, font);
    ass_free_track(track);
    ass_library_done(data.ass_library);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
