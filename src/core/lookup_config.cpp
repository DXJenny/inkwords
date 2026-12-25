#include "lookup_config.h"
#include <string.h>
#include <stdio.h>

static void trim_copy(char* dst, size_t cap, const char* s, size_t n) {
    while (n > 0 && (*s == ' ' || *s == '\t')) { s++; n--; }
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) n--;
    if (n >= cap) n = cap - 1;
    memcpy(dst, s, n);
    dst[n] = '\0';
}

bool lookup_config_parse(const char* text, size_t len, LookupConfig& cfg) {
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.asr_host, sizeof(cfg.asr_host), "dashscope.aliyuncs.com");
    cfg.utc_offset = 8;
    if (!text) return false;
    size_t i = 0;
    while (i < len) {
        size_t e = i;
        while (e < len && text[e] != '\n') e++;
        const char* line = text + i;
        size_t ll = e - i;
        i = e + 1;
        // 跳过开头空白与 UTF-8 BOM
        if (ll >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) {
            line += 3; ll -= 3;
        }
        while (ll > 0 && (*line == ' ' || *line == '\t')) { line++; ll--; }
        if (ll == 0 || *line == '#') continue;
        const char* eq = (const char*)memchr(line, '=', ll);
        if (!eq) continue;
        char key[32];
        trim_copy(key, sizeof(key), line, (size_t)(eq - line));
        const char* v = eq + 1;
        size_t vl = ll - (size_t)(v - line);
        if (strcmp(key, "wifi_ssid") == 0) trim_copy(cfg.wifi_ssid, sizeof(cfg.wifi_ssid), v, vl);
        else if (strcmp(key, "wifi_password") == 0) trim_copy(cfg.wifi_password, sizeof(cfg.wifi_password), v, vl);
        else if (strcmp(key, "api_key") == 0) trim_copy(cfg.api_key, sizeof(cfg.api_key), v, vl);
        else if (strcmp(key, "asr_host") == 0) {
            char h[96];
            trim_copy(h, sizeof(h), v, vl);
            if (h[0]) snprintf(cfg.asr_host, sizeof(cfg.asr_host), "%s", h);
        } else if (strcmp(key, "utc_offset") == 0) {
            char t[8];
            trim_copy(t, sizeof(t), v, vl);
            int off = 0;
            if (t[0] && sscanf(t, "%d", &off) == 1 && off >= -12 && off <= 14) cfg.utc_offset = off;
        }
    }
    return cfg.wifi_ssid[0] && cfg.api_key[0];
}
