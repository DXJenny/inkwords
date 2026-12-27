#include "dict_lookup.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>

const char* dict_word_at(const DictIndex& d, int i) { return (const char*)(d.data + (size_t)i * DICT_REC_SIZE); }

uint16_t dict_rank_at(const DictIndex& d, int i) {
    const uint8_t* p = d.data + (size_t)i * DICT_REC_SIZE + DICT_WORD_MAX;
    return (uint16_t)(p[0] | (p[1] << 8));
}

uint32_t dict_offset_at(const DictIndex& d, int i) {
    const uint8_t* p = d.data + (size_t)i * DICT_REC_SIZE + DICT_WORD_MAX + 2;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int dict_find(const DictIndex& d, const char* word) {
    int lo = 0, hi = d.count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strncmp(dict_word_at(d, mid), word, DICT_WORD_MAX);
        if (c == 0) return mid;
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

// 编辑距离, 超过 limit 提前返回 limit + 1
static int edit_distance(const char* a, const char* b, int limit) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (la - lb > limit || lb - la > limit) return limit + 1;
    if (la >= DICT_WORD_MAX || lb >= DICT_WORD_MAX) return limit + 1;
    int prev[DICT_WORD_MAX + 1], cur[DICT_WORD_MAX + 1];
    for (int j = 0; j <= lb; j++) prev[j] = j;
    for (int i = 1; i <= la; i++) {
        cur[0] = i;
        int row_min = cur[0];
        for (int j = 1; j <= lb; j++) {
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int v = prev[j - 1] + cost;
            if (prev[j] + 1 < v) v = prev[j] + 1;
            if (cur[j - 1] + 1 < v) v = cur[j - 1] + 1;
            cur[j] = v;
            if (v < row_min) row_min = v;
        }
        if (row_min > limit) return limit + 1;
        memcpy(prev, cur, sizeof(int) * (lb + 1));
    }
    return prev[lb];
}

static int common_prefix(const char* a, const char* b) {
    int n = 0;
    while (a[n] && a[n] == b[n]) n++;
    return n;
}

int dict_suggest(const DictIndex& d, const char* query, int* out, int max) {
    if (max > DICT_MAX_CANDS) max = DICT_MAX_CANDS;
    int n = 0;
    int exact = dict_find(d, query);
    if (exact < 0 && strchr(query, ' ')) {  // "eco friendly" -> "eco-friendly" / "ecofriendly"
        char v[DICT_WORD_MAX];
        snprintf(v, sizeof(v), "%s", query);
        for (char* c = v; *c; c++) if (*c == ' ') *c = '-';
        exact = dict_find(d, v);
        if (exact < 0) {
            size_t m = 0;
            for (const char* c = query; *c && m < sizeof(v) - 1; c++) if (*c != ' ') v[m++] = *c;
            v[m] = '\0';
            exact = dict_find(d, v);
        }
    }
    if (exact >= 0) out[n++] = exact;
    if (n >= max) return n;
    int qlen = (int)strlen(query);
    int limit = qlen <= 4 ? 1 : 2;
    // 依次收距离 1, 2 的词; 同一距离内前缀越长越靠前 (分数 = 距离 * 100 - 前缀长度)
    int best_idx[DICT_MAX_CANDS];
    int best_score[DICT_MAX_CANDS];
    int nb = 0;
    for (int i = 0; i < d.count; i++) {
        if (i == exact) continue;
        const char* w = dict_word_at(d, i);
        int dist = edit_distance(query, w, limit);
        if (dist > limit) continue;
        int rank = dict_rank_at(d, i);
        // 距离为主; 前缀越长越前; 变形 (rank 65535) 往后放; 常用词略靠前
        int score = dist * 1000 - common_prefix(query, w) * 20 + (rank == 0xFFFF ? 300 : rank / 700);
        if (nb < max - n) {
            best_idx[nb] = i; best_score[nb] = score; nb++;
        } else {
            int worst = 0;
            for (int k = 1; k < nb; k++) if (best_score[k] > best_score[worst]) worst = k;
            if (score >= best_score[worst]) continue;
            best_idx[worst] = i; best_score[worst] = score;
        }
    }
    // 按分数排序后接在精确命中后面
    for (int a = 0; a < nb; a++)
        for (int b = a + 1; b < nb; b++)
            if (best_score[b] < best_score[a]) {
                int t = best_score[a]; best_score[a] = best_score[b]; best_score[b] = t;
                t = best_idx[a]; best_idx[a] = best_idx[b]; best_idx[b] = t;
            }
    for (int a = 0; a < nb && n < max; a++) out[n++] = best_idx[a];
    return n;
}

static void copy_field(char* dst, size_t cap, const char* src) {
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;  // 不截断 UTF-8 字符
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

bool dict_parse_line(char* line, DictEntry& e) {
    memset(&e, 0, sizeof(e));
    char* fields[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    int nf = 0;
    char* p = line;
    fields[nf++] = p;
    while (*p && *p != '\n' && *p != '\r') {
        if (*p == '\t' && nf < 6) { *p = '\0'; fields[nf++] = p + 1; }
        p++;
    }
    *p = '\0';
    if (!fields[0][0] || nf < 2) return false;
    copy_field(e.word, sizeof(e.word), fields[0]);
    if (fields[1][0] == '=') {
        copy_field(e.lemma, sizeof(e.lemma), fields[1] + 1);
        return true;
    }
    copy_field(e.ipa, sizeof(e.ipa), fields[1]);
    copy_field(e.zh, sizeof(e.zh), fields[2]);
    copy_field(e.def, sizeof(e.def), fields[3]);
    copy_field(e.ex_en, sizeof(e.ex_en), fields[4]);
    copy_field(e.ex_zh, sizeof(e.ex_zh), fields[5]);
    return true;
}

bool asr_to_query(const char* asr_text, char* out, size_t out_len, const DictIndex* d) {
    // 1. 小写, 标点变空格, 只留字母、空格、连字符、撇号
    char buf[128];
    size_t n = 0;
    for (const char* s = asr_text; *s && n < sizeof(buf) - 1; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 0x80) { buf[n++] = ' '; continue; }  // 非 ASCII (如识别出的中文) 当分隔
        if (isalpha(c)) buf[n++] = (char)tolower(c);
        else if (c == '-' || c == '\'') buf[n++] = (char)c;
        else buf[n++] = ' ';
    }
    buf[n] = '\0';
    // 2. 切词
    char* tok[24];
    int nt = 0;
    for (char* t = strtok(buf, " "); t && nt < 24; t = strtok(nullptr, " ")) tok[nt++] = t;
    out[0] = '\0';
    if (nt == 0) return false;
    // 3. 念字母: 全部 (或除首尾外几乎全部) 是单个字母, 且至少 2 个 -> 拼起来
    int singles = 0;
    for (int i = 0; i < nt; i++) singles += strlen(tok[i]) == 1;
    if (nt >= 2 && singles == nt) {
        size_t m = 0;
        for (int i = 0; i < nt && m < out_len - 1; i++) out[m++] = tok[i][0];
        out[m] = '\0';
        return m > 0;
    }
    // 4. 整句不超过 3 个词时当词组, 否则取第一个词
    if (nt <= 3) {
        size_t m = 0;
        for (int i = 0; i < nt; i++) {
            size_t l = strlen(tok[i]);
            if (m + l + (i ? 1 : 0) >= out_len || m + l + 1 > DICT_WORD_MAX - 1) break;
            if (i) out[m++] = ' ';
            memcpy(out + m, tok[i], l);
            m += l;
        }
        out[m] = '\0';
        return m > 0;
    }
    // 5. 长句: 取词典里最不常用的词 (如 "I want to know the word convenient" -> convenient)
    int pick = 0, pick_rank = -1;
    if (d) {
        for (int i = 0; i < nt; i++) {
            int at = dict_find(*d, tok[i]);
            if (at < 0) continue;
            int r = dict_rank_at(*d, at);
            if (r == 0xFFFF) r = 30000;  // 变形按中等常用算
            if (r > pick_rank) { pick_rank = r; pick = i; }
        }
    }
    snprintf(out, out_len, "%s", tok[pick]);
    return out[0] != '\0';
}

// 第一个 >= key 的下标 (索引按词排序)
static int lower_bound_word(const DictIndex& d, const char* key) {
    int lo = 0, hi = d.count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (strcmp(dict_word_at(d, mid), key) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int dict_prefix(const DictIndex& d, const char* prefix, int* out, int max) {
    size_t pl = strlen(prefix);
    if (pl == 0 || max <= 0) return 0;
    int n = 0;
    for (int i = lower_bound_word(d, prefix); i < d.count; i++) {
        const char* w = dict_word_at(d, i);
        if (strncmp(w, prefix, pl) != 0) break;
        uint16_t r = dict_rank_at(d, i);
        if (r == 0xFFFF) continue;  // 变形词不列, 原形会列
        // 按常用度插入 (小的在前), 只留前 max 个
        int pos = n;
        while (pos > 0 && dict_rank_at(d, out[pos - 1]) > r) pos--;
        if (pos >= max) continue;
        int last = n < max ? n : max - 1;
        for (int k = last; k > pos; k--) out[k] = out[k - 1];
        out[pos] = i;
        if (n < max) n++;
    }
    return n;
}

char dict_next_letter(const DictIndex& d, const char* prefix) {
    size_t pl = strlen(prefix);
    uint32_t score[26] = {0};
    for (int i = lower_bound_word(d, prefix); i < d.count; i++) {
        const char* w = dict_word_at(d, i);
        if (strncmp(w, prefix, pl) != 0) break;
        char c = w[pl];
        if (c < 'a' || c > 'z') continue;
        uint16_t r = dict_rank_at(d, i);
        if (r == 0xFFFF) continue;
        score[c - 'a'] += 65536u / (1u + r / 64u);  // 越常用权重越大
    }
    int best = -1;
    for (int k = 0; k < 26; k++)
        if (score[k] && (best < 0 || score[k] > score[best])) best = k;
    return best < 0 ? 0 : (char)('a' + best);
}

// ---- 中文反查 ----

// UTF-8 三字节字符是不是常用汉字 (U+4E00..U+9FFF)
static bool is_cjk3(const unsigned char* p) {
    if ((p[0] & 0xF0) != 0xE0 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false;
    unsigned cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    return cp >= 0x4E00 && cp <= 0x9FFF;
}

bool text_is_chinese(const char* s) {
    bool cjk = false;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (*p < 0x80) {
            if (isalpha(*p)) return false;
        } else if (p[1] && p[2] && is_cjk3(p)) {
            cjk = true;
            p += 2;
        }
    }
    return cjk;
}

static void remove_all(char* s, const char* what) {
    size_t wl = strlen(what);
    for (char* p = strstr(s, what); p; p = strstr(s, what)) memmove(p, p + wl, strlen(p + wl) + 1);
}

bool zh_clean_query(const char* text, char* out, size_t out_len) {
    size_t n = 0;
    out[0] = '\0';
    if (out_len < 4) return false;
    for (const unsigned char* p = (const unsigned char*)text; *p;) {
        if (p[0] >= 0x80 && p[1] && p[2] && is_cjk3(p)) {
            if (n + 3 < out_len) {
                memcpy(out + n, p, 3);
                n += 3;
            }
            p += 3;
        } else {
            p++;
        }
    }
    out[n] = '\0';
    // 长的先去, 免得 "英语" 先被去掉后 "用怎么说" 剩下来
    static const char* const FILLERS[] = {
        "用英语怎么说", "用英文怎么说", "英语怎么说", "英文怎么说", "用英语说", "用英文说", "怎么说", "英语单词",
        "英文单词", "我想知道", "我想问问", "我想问", "我想查", "想知道", "的英语", "的英文", "用英语", "用英文", "英语", "英文", "是什么意思", "什么意思", "的意思",
        "这个词", "这个单词", "单词", "是什么", "请问", "一下"};
    char keep[96];
    snprintf(keep, sizeof(keep), "%s", out);
    for (const char* f : FILLERS) remove_all(out, f);
    if (!out[0]) snprintf(out, out_len, "%s", keep);  // 全被当成废话去掉了 (比如就说了 "英语"), 那就查原话
    return out[0] != '\0';
}

int zh_find(const ZhIndex& z, const char* term, uint32_t* off) {
    if (!z.read || z.count <= 0 || !term[0] || strlen(term) >= ZH_TERM_MAX) return -1;
    uint8_t rec[ZH_REC_SIZE];
    int lo = 0, hi = z.count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (!z.read(z.ctx, mid, rec)) return -1;
        rec[ZH_TERM_MAX - 1] = 0;
        int c = strcmp((const char*)rec, term);
        if (c == 0) {
            if (off) *off = (uint32_t)rec[28] | ((uint32_t)rec[29] << 8) | ((uint32_t)rec[30] << 16) | ((uint32_t)rec[31] << 24);
            return mid;
        }
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

bool zh_match(const ZhIndex& z, const char* query, char* matched, size_t matched_len, uint32_t* off) {
    const int nch = (int)strlen(query) / 3;  // 查询词只剩汉字, 每个 3 字节
    if (nch <= 0) return false;
    if (zh_find(z, query, off) >= 0) {
        snprintf(matched, matched_len, "%s", query);
        return true;
    }
    // 句子里最长的词 (最多 8 个字), 同样长取靠前的; 单个字只在整句就一个字时才查 (上面已查过)
    char sub[ZH_TERM_MAX];
    for (int len = nch - 1 < 8 ? nch - 1 : 8; len >= 2; len--) {
        for (int st = 0; st + len <= nch; st++) {
            memcpy(sub, query + st * 3, len * 3);
            sub[len * 3] = '\0';
            if (zh_find(z, sub, off) >= 0) {
                snprintf(matched, matched_len, "%s", sub);
                return true;
            }
        }
    }
    return false;
}

int zh_parse_line(char* line, char** words, int max) {
    char* nl = strchr(line, '\n');
    if (nl) *nl = '\0';
    char* tab = strchr(line, '\t');
    if (!tab) return 0;
    int n = 0;
    for (char* t = strtok(tab + 1, "\t"); t && n < max; t = strtok(nullptr, "\t")) words[n++] = t;
    return n;
}
