#include "timecodes.h"

static bool cfr_time_ms(const VSVideoInfo* vi, int64_t frame, int64_t* ms)
{
    if (vi->fpsNum <= 0 || vi->fpsDen <= 0)
        return false;
    int64_t limit = INT64_MAX / 1000 / vi->fpsDen;
    if (frame < -limit || frame > limit)
        return false;
    *ms = frame * 1000 * vi->fpsDen / vi->fpsNum;
    return true;
}

bool time_interval_ms(int64_t start, int64_t end, int64_t* duration)
{
    if (end < start || (start < 0 && end > INT64_MAX + start))
        return false;
    *duration = end - start;
    return true;
}

static bool extend_time(int64_t origin, int64_t count, int64_t step, int64_t* ms)
{
    if (step < 1)
        step = 1;
    if (count > INT64_MAX / step || count < INT64_MIN / step)
        return false;
    int64_t delta = count * step;
    if ((delta > 0 && origin > INT64_MAX - delta) || (delta < 0 && origin < INT64_MIN - delta))
        return false;
    *ms = origin + delta;
    return true;
}

bool frame_time_ms(const VS_FilterInfo* fi, int64_t frame, int64_t* ms)
{
    const int64_t* ts = fi->user_data.timestamp;
    if (!ts)
        return cfr_time_ms(fi->vi, frame, ms);
    int end = fi->vi->numFrames;
    if (frame >= 0 && frame <= end) {
        *ms = ts[frame];
        return true;
    }

    // Continue the nearest frame duration for cues extending beyond the clip.
    int edge = frame < 0 ? 0 : end - 1;
    int anchor = frame < 0 ? 0 : end;
    int64_t step;
    return time_interval_ms(ts[edge], ts[edge + 1], &step) &&
        extend_time(ts[anchor], frame - anchor, step, ms);
}

int parse_timecodesv1(FILE* f, int total, udata* ud)
{
    int start, end, n = 0;
    double t = 0.0, basefps = 0.0, fps;
    char l[BUFSIZ];
    int64_t* ts = calloc((size_t)total + 1, sizeof(*ts));

    if (!ts)
        return 0;

    while ((fgets(l, BUFSIZ - 1, f) != NULL) && n < total) {
        if (l[0] == 0 || l[0] == '\n' || l[0] == '\r' || l[0] == '#')
            continue;

        if (sscanf(l, "Assume %lf", &basefps) == 1)
            continue;

        if (!(sscanf(l, "%d,%d,%lf", &start, &end, &fps) == 3))
            continue;

        if (basefps == 0.0)
            continue;

        while (n < start && n < total) {
            ts[n++] = (int64_t)(t + 0.5);
            t += 1000.0 / basefps;
        }

        while (n <= end && n < total) {
            ts[n++] = (int64_t)(t + 0.5);
            t += 1000.0 / fps;
        }
    }

    if (basefps == 0.0) {
        free(ts);
        return 0;
    }

    while (n < total) {
        ts[n++] = (int64_t)(t + 0.5);
        t += 1000.0 / basefps;
    }

    ts[total] = (int64_t)(t + 0.5);
    ud->timestamp = ts;

    return 1;
}

const char* parse_timecodesv2(FILE* f, const VSVideoInfo* vi, bool need_clip_end, udata* ud)
{
    size_t n = 0, total = vi->numFrames;
    size_t capacity = total + (need_clip_end ? 1 : 0);
    int64_t* ts = calloc(capacity, sizeof(*ts));
    int64_t step = 1;
    char l[BUFSIZ];
    const char* error = NULL;

    if (!ts)
        return "AssRender: out of memory";

    while (n < capacity && fgets(l, sizeof(l), f)) {
        const char* line = l + strspn(l, " \t\r\n");
        if (!*line || *line == '#')
            continue;

        ts[n] = atoll(line);
        if (need_clip_end && n && !time_interval_ms(ts[n - 1], ts[n], &step)) {
            error = "AssRender: invalid frame interval in timecodes file";
            goto fail;
        }
        n++;
    }

    if (n < total) {
        error = "AssRender: timecodes file had less frames than expected";
        goto fail;
    }
    if (n < capacity) {
        if (n == 1 && vi->fpsNum > 0 && !cfr_time_ms(vi, 1, &step)) {
            error = "AssRender: clip end time is out of range";
            goto fail;
        }
        if (!extend_time(ts[n - 1], 1, step, &ts[n])) {
            error = "AssRender: clip end time is out of range";
            goto fail;
        }
    }
    ud->timestamp = ts;
    return NULL;

fail:
    free(ts);
    return error;
}
