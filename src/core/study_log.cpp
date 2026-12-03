#include "study_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int MILESTONES[] = {7, 14, 30, 60, 100, 180, 365, 500, 730, 1000};
static const int N_MILESTONES = sizeof(MILESTONES) / sizeof(MILESTONES[0]);

bool study_log_parse(const char* text, size_t len, StudyLog& log) {
    log.n = 0;
    log.shown = 0;
    if (!text || len == 0) return false;
    const char* p = text;
    const char* end = text + len;
    if (len > 6 && strncmp(p, "shown ", 6) == 0) {
        log.shown = (uint32_t)strtoul(p + 6, nullptr, 10);
        while (p < end && *p != '\n') p++;
    }
    while (p < end) {
        while (p < end && (*p < '0' || *p > '9')) p++;
        if (p >= end) break;
        char* q;
        long v = strtol(p, &q, 10);
        p = q;
        study_log_mark(log, (int32_t)v);
    }
    return true;
}

size_t study_log_serialize(const StudyLog& log, char* out, size_t cap) {
    size_t k = snprintf(out, cap, "shown %lu\n", (unsigned long)log.shown);
    for (int i = 0; i < log.n && k < cap; i++) k += snprintf(out + k, cap - k, "%ld\n", (long)log.days[i]);
    return k < cap ? k : 0;
}

bool study_log_has(const StudyLog& log, int32_t day) {
    int lo = 0, hi = log.n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (log.days[mid] == day) return true;
        if (log.days[mid] < day) lo = mid + 1;
        else hi = mid - 1;
    }
    return false;
}

bool study_log_mark(StudyLog& log, int32_t day) {
    if (study_log_has(log, day)) return false;
    if (log.n >= STUDY_LOG_MAX) {  // 满了丢掉最早的
        memmove(log.days, log.days + 1, (log.n - 1) * sizeof(int32_t));
        log.n--;
    }
    int i = log.n;
    while (i > 0 && log.days[i - 1] > day) {
        log.days[i] = log.days[i - 1];
        i--;
    }
    log.days[i] = day;
    log.n++;
    return true;
}

int study_weekday(int32_t day) { return (int)(((day + 3) % 7 + 7) % 7); }

uint8_t study_log_week_mask(const StudyLog& log, int32_t today) {
    int wd = study_weekday(today);
    uint8_t m = 0;
    for (int i = 0; i <= wd; i++)
        if (study_log_has(log, today - wd + i)) m |= 1 << i;
    return m;
}

int study_log_streak(const StudyLog& log, int32_t today) {
    int32_t d = study_log_has(log, today) ? today : today - 1;
    int s = 0;
    while (study_log_has(log, d)) {
        s++;
        d--;
    }
    return s;
}

int study_log_milestone(int i) { return (i >= 0 && i < N_MILESTONES) ? MILESTONES[i] : 0; }

int study_log_pending_milestone(const StudyLog& log) {
    int best = -1;
    for (int i = 0; i < N_MILESTONES; i++)
        if (log.n >= MILESTONES[i] && !(log.shown & (1u << i))) best = i;
    return best;
}

int study_log_next_milestone(const StudyLog& log) {
    for (int i = 0; i < N_MILESTONES; i++)
        if (log.n < MILESTONES[i]) return MILESTONES[i];
    return 0;
}
