#ifndef _TIMECODE_H_
#define _TIMECODE_H_

#include "assrender.h"

int parse_timecodesv1(FILE* f, int total, udata* ud);

const char* parse_timecodesv2(FILE* f, const VSVideoInfo* vi, bool need_clip_end, udata* ud);

bool time_interval_ms(int64_t start, int64_t end, int64_t* duration);

// Subtitle event boundaries may also fall at the clip end or outside the clip.
bool frame_time_ms(const VS_FilterInfo* fi, int64_t frame, int64_t* ms);

#endif
