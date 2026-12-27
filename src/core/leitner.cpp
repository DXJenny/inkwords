#include "leitner.h"
#include <ArduinoJson.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

void progress_word_key(const char* en, char* out, size_t out_len) {
    if (out_len == 0) return;
    while (*en == ' ') en++;
    size_t n = strlen(en);
    while (n > 0 && en[n - 1] == ' ') n--;
    if (n >= out_len) n = out_len - 1;
    for (size_t i = 0; i < n; i++) out[i] = (char)tolower((unsigned char)en[i]);
    out[n] = '\0';
}

// 二分查找; 找不到时 *at 为应插入的位置
static bool store_find(const ProgressStore& store, const char* key, int* at) {
    int lo = 0, hi = store.count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(store.items[mid].word, key);
        if (c == 0) {
            *at = mid;
            return true;
        }
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    *at = lo;
    return false;
}

static bool store_put_key(ProgressStore& store, const char* key, uint8_t box, int32_t due_day, uint8_t lapses) {
    int at;
    if (!store_find(store, key, &at)) {
        if (store.count >= store.capacity) return false;
        memmove(&store.items[at + 1], &store.items[at], (store.count - at) * sizeof(WordProgress));
        store.count++;
        snprintf(store.items[at].word, sizeof(store.items[at].word), "%s", key);
    }
    store.items[at].box = box;
    store.items[at].due_day = due_day;
    store.items[at].lapses = lapses;
    return true;
}

bool store_put(ProgressStore& store, const char* en, const CardProgress& p) {
    char key[sizeof(WordProgress::word)];
    progress_word_key(en, key, sizeof(key));
    return store_put_key(store, key, p.box, p.due_day, p.lapses);
}

bool store_get(const ProgressStore& store, const char* en, CardProgress& out) {
    char key[sizeof(WordProgress::word)];
    progress_word_key(en, key, sizeof(key));
    int at;
    if (!store_find(store, key, &at)) return false;
    out = {store.items[at].box, store.items[at].due_day, true, store.items[at].lapses};
    return true;
}

bool store_parse(const char* json, size_t len, ProgressStore& store) {
    store.count = 0;
    store.state = {0, 0};
    if (!json || len == 0) return false;

    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    store.state.day = doc["day"] | 0;
    store.state.new_today = doc["new_today"] | 0;
    for (JsonPairConst kv : doc["words"].as<JsonObjectConst>()) {
        char key[sizeof(WordProgress::word)];
        if (strlen(kv.key().c_str()) >= sizeof(key)) continue;
        progress_word_key(kv.key().c_str(), key, sizeof(key));
        int box = kv.value()["b"] | 1;
        box = box < 1 ? 1 : box > LEITNER_MASTERED ? LEITNER_MASTERED : box;
        int lapses = kv.value()["l"] | 0;
        lapses = lapses < 0 ? 0 : lapses > 255 ? 255 : lapses;
        if (!store_put_key(store, key, (uint8_t)box, kv.value()["d"] | 0, (uint8_t)lapses)) break;
    }
    return true;
}

void store_load_deck(const ProgressStore& store, const Deck& deck, CardProgress* progress) {
    char key[sizeof(WordProgress::word)];
    for (int i = 0; i < deck.count; i++) {
        progress[i] = {1, 0, false, 0};
        progress_word_key(deck.cards[i].en, key, sizeof(key));
        int at;
        if (store_find(store, key, &at))
            progress[i] = {store.items[at].box, store.items[at].due_day, true, store.items[at].lapses};
    }
}

// 单词最长 47 字节, 转义后最多翻倍, 一条约 130 字节
size_t store_json_capacity(const ProgressStore& store) { return 64 + (size_t)store.count * 130; }

// 往 out 追加格式化文本; 超出后 n 停在 out_len, 调用方据此判断缓冲不够
static void append(char* out, size_t out_len, size_t& n, const char* fmt, ...) {
    if (n >= out_len) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(out + n, out_len - n, fmt, ap);
    va_end(ap);
    n = (w < 0 || (size_t)w >= out_len - n) ? out_len : n + (size_t)w;
}

size_t store_serialize(const ProgressStore& store, char* out, size_t out_len) {
    size_t n = 0;
    append(out, out_len, n, "{\"day\":%ld,\"new_today\":%d,\"words\":{", (long)store.state.day,
           store.state.new_today);
    for (int i = 0; i < store.count; i++) {
        char esc[2 * sizeof(WordProgress::word)];
        size_t e = 0;
        for (const char* c = store.items[i].word; *c; c++) {
            if (*c == '"' || *c == '\\') esc[e++] = '\\';
            esc[e++] = *c;
        }
        esc[e] = '\0';
        append(out, out_len, n, "%s\n\"%s\":{\"b\":%d,\"d\":%ld", i ? "," : "", esc, store.items[i].box,
               (long)store.items[i].due_day);
        if (store.items[i].lapses) append(out, out_len, n, ",\"l\":%d", store.items[i].lapses);
        append(out, out_len, n, "}");
    }
    append(out, out_len, n, "}}\n");
    return n < out_len ? n : 0;
}

int study_unique_words(const Deck& deck, int* idx, int n) {
    char a[sizeof(WordProgress::word)], b[sizeof(WordProgress::word)];
    int kept = 0;
    for (int i = 0; i < n; i++) {
        progress_word_key(deck.cards[idx[i]].en, a, sizeof(a));
        bool dup = false;
        for (int j = 0; j < kept && !dup; j++) {
            progress_word_key(deck.cards[idx[j]].en, b, sizeof(b));
            dup = strcmp(a, b) == 0;
        }
        if (!dup) idx[kept++] = idx[i];
    }
    return kept;
}

bool study_roll_day(StudyState& state, int32_t today) {
    if (state.day == today) return false;
    state.day = today;
    state.new_today = 0;
    return true;
}

bool study_grade(CardProgress& p, bool remembered, int32_t today, StudyState& state, bool peeked) {
    const bool was_seen = p.seen;
    if (!was_seen && remembered && !peeked) {
        // 早就认识: 不占当日新词名额, 一周后毕业考验证
        p.seen = true;
        p.box = LEITNER_BOX_COUNT;
        p.due_day = today + KNOWN_EXAM_DAYS;
        return true;
    }
    if (!p.seen) state.new_today++;
    p.seen = true;
    if (p.box == LEITNER_BOX_COUNT && was_seen) {
        // 毕业考
        if (remembered && !peeked) {
            p.box = LEITNER_MASTERED;
            p.due_day = (int32_t)LEITNER_MASTERED_DUE;
        } else if (remembered) {
            p.due_day = today + 7;  // 看了答案: 7 天后再考
        } else {
            if (p.lapses < 255) p.lapses++;
            p.box = 3;  // 记了一个多月, 忘一次不用从头来
            p.due_day = today + LEITNER_BOX_DAYS[p.box];
        }
        return false;
    }
    if (remembered) {
        if (p.box < LEITNER_BOX_COUNT) p.box++;
        else p.box = LEITNER_MASTERED;
    } else {
        if (was_seen && p.lapses < 255) p.lapses++;
        p.box = 1;
    }
    p.due_day = p.box == LEITNER_MASTERED ? (int32_t)LEITNER_MASTERED_DUE : today + LEITNER_BOX_DAYS[p.box];
    return false;
}

static uint32_t xorshift(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static void shuffle(int* a, int n, uint32_t seed) {
    uint32_t s = seed ? seed : 0x9E3779B9u;
    for (int i = n - 1; i > 0; i--) {
        int j = (int)(xorshift(s) % (uint32_t)(i + 1));
        int t = a[i];
        a[i] = a[j];
        a[j] = t;
    }
}

int study_build_queue(const CardProgress* progress, const int* candidates, int n, int32_t today,
                      int new_per_day, const StudyState& state, uint32_t seed, int* out) {
    int new_left = new_per_day == NEW_PER_DAY_UNLIMITED ? n
                 : new_per_day == NEW_PER_DAY_REVIEW_ONLY ? 0 : new_per_day - state.new_today;
    int q = 0;
    for (int i = 0; i < n; i++) {
        const CardProgress& p = progress[candidates[i]];
        if (p.seen) {
            if (p.due_day <= today) out[q++] = candidates[i];
        } else if (new_left > 0) {
            out[q++] = candidates[i];
            new_left--;
        }
    }
    shuffle(out, q, seed);
    return q;
}

int study_build_all(const int* candidates, int n, uint32_t seed, int* out) {
    memcpy(out, candidates, n * sizeof(int));
    shuffle(out, n, seed);
    return n;
}

int study_count_due(const CardProgress* progress, const int* candidates, int n, int32_t day) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        const CardProgress& p = progress[candidates[i]];
        if (p.seen && p.due_day <= day) c++;
    }
    return c;
}

int study_count_unseen(const CardProgress* progress, const int* candidates, int n) {
    int c = 0;
    for (int i = 0; i < n; i++) c += !progress[candidates[i]].seen;
    return c;
}

void study_count_boxes(const CardProgress* progress, const int* candidates, int n, int counts[8]) {
    memset(counts, 0, 8 * sizeof(int));
    for (int i = 0; i < n; i++) {
        const CardProgress& p = progress[candidates[i]];
        if (!p.seen) counts[0]++;
        else if (p.box >= 1 && p.box <= LEITNER_MASTERED) counts[p.box]++;
    }
}

// 期望值模拟: 每一盒、每一天各有多少张 (小数), 按答对率分流到下一盒或回盒 1
StudyForecast study_forecast(const CardProgress* progress, const int* candidates, int n, int32_t today,
                             int new_per_day, float pass_rate) {
    enum { H = 30, SPAN = H + 64 };
    static float due[LEITNER_BOX_COUNT + 1][SPAN];
    memset(due, 0, sizeof(due));
    int unseen = 0;
    for (int i = 0; i < n; i++) {
        const CardProgress& p = progress[candidates[i]];
        if (!p.seen) { unseen++; continue; }
        if (p.box < 1 || p.box > LEITNER_BOX_COUNT) continue;  // 已掌握
        int32_t off = p.due_day - today;
        if (off < 1) off = 1;  // 已到期的算明天
        if (off < SPAN) due[p.box][off] += 1.0f;
    }
    StudyForecast f;
    const bool review_only = new_per_day == NEW_PER_DAY_REVIEW_ONLY;
    f.days_to_all_seen = unseen == 0 ? 0 : review_only ? -1
                       : (new_per_day <= 0 ? 1 : (unseen + new_per_day - 1) / new_per_day);
    const float q = 1.0f - pass_rate;
    float left = (float)unseen, total = 0;
    for (int d = 1; d <= H; d++) {
        float reviews = 0;
        for (int b = 1; b <= LEITNER_BOX_COUNT; b++) {
            float c = due[b][d];
            if (c <= 0) continue;
            reviews += c;
            if (b < LEITNER_BOX_COUNT) {
                int nd = d + LEITNER_BOX_DAYS[b + 1];
                if (nd < SPAN) due[b + 1][nd] += c * pass_rate;
            }
            if (d + 1 < SPAN) due[1][d + 1] += c * q;
        }
        float k = review_only ? 0 : new_per_day <= 0 ? left : (left < new_per_day ? left : (float)new_per_day);
        left -= k;
        if (d + 1 < SPAN) due[1][d + 1] += k;
        // 没记住的当天会重来, 平均再看 1.3 次
        total += reviews + k + (reviews + k) * q * 1.3f;
    }
    f.cards_per_day = total / H;
    return f;
}
