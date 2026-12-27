#include "flashcard_ui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

// 书页风: 左对齐的衬线大字, 细线分隔, 大量留白; 每页底部同一位置一条按键栏
static const int MARGIN = 32;
static const int KEYBAR_LINE_Y = 722;
static const int KEYBAR_TEXT_Y = 742;
static const int CONTENT_BOTTOM = 708;  // 正文不越过这里

// 字体是否收录了 text 的每个字 (Lora 系列只有拉丁字母, 缺字会画成 '?')
static bool fontCovers(const char* text, const FontDef& font) {
    const char* p = text;
    while (*p) {
        if (!font_find_glyph(font, Canvas480x800::nextUtf8Char(p))) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 小部件
// ---------------------------------------------------------------------------

void FlashcardUI::setDeckLabel(const char* label) {
    strncpy(_deck_label, label ? label : "", sizeof(_deck_label) - 1);
    _deck_label[sizeof(_deck_label) - 1] = '\0';
}

void FlashcardUI::drawSpeakerIcon(int x, int y) {
    // 16x16 小喇叭: 机身 + 喇叭口 + 两道声波
    _canvas.fillRect(x + 1, y + 5, 4, 6, true);
    for (int i = 0; i < 5; i++) _canvas.drawFastVLine(x + 5 + i, y + 5 - i, 6 + 2 * i, true);
    _canvas.drawFastVLine(x + 11, y + 6, 4, true);
    _canvas.drawPixel(x + 10, y + 5, true);
    _canvas.drawPixel(x + 10, y + 10, true);
    _canvas.drawFastVLine(x + 14, y + 4, 8, true);
    _canvas.drawPixel(x + 13, y + 3, true);
    _canvas.drawPixel(x + 13, y + 12, true);
}

// 四角星 (装饰用)
void FlashcardUI::drawStar(int cx, int cy, int r) {
    int xs[8], ys[8];
    for (int k = 0; k < 8; k++) {
        float a = (float)M_PI / 4 * k - (float)M_PI / 2;
        float rr = (k % 2 == 0) ? r : r * 0.28f;
        xs[k] = cx + (int)lroundf(rr * cosf(a));
        ys[k] = cy + (int)lroundf(rr * sinf(a));
    }
    _canvas.fillPolygon(xs, ys, 8, true);
}

// 标题下的一小段横线
void FlashcardUI::drawShortRule(int x, int y) { _canvas.drawFastHLine(x, y, 84, true); }

// 虚线: 3px 实 3px 空
void FlashcardUI::drawDashedLine(int x, int y, int w) {
    for (int i = 0; i < w; i += 6) _canvas.drawFastHLine(x + i, y, (i + 3 <= w) ? 3 : w - i, true);
}

void FlashcardUI::drawKeyBar(const char* left, const char* mid, const char* right) {
    _canvas.drawFastHLine(MARGIN, KEYBAR_LINE_Y, UI_WIDTH - 2 * MARGIN, true);
    if (_clock_warning) {
        _canvas.drawStringCentered(KEYBAR_LINE_Y - 26, "时钟未校准 · 请在设置里设时间", Font16, true);
    }
    if (left && *left) {
        int x = MARGIN;
        if (left[0] == '@') {  // 发音键: 先画小喇叭
            drawSpeakerIcon(x, KEYBAR_TEXT_Y + 2);
            x += 22;
            left++;
        }
        _canvas.drawString(x, KEYBAR_TEXT_Y, left, Font20, true);
    }
    if (mid && *mid) _canvas.drawStringCentered(KEYBAR_TEXT_Y, mid, Font20, true);
    if (right && *right) {
        int w = _canvas.measureStringWidth(right, Font20);
        _canvas.drawString(UI_WIDTH - MARGIN - w, KEYBAR_TEXT_Y, right, Font20, true);
    }
}

// 背单词页顶部: 左边词库名 + 这个词在第几盒 (6 个小圆点), 右边 "5 / 20"
void FlashcardUI::drawCardHeader(int box, int card_idx, int total_cards) {
    _canvas.drawString(MARGIN, 22, _deck_label, Font16, true);
    if (_exam || _practice || _repeat > 0 || _new_word) {
        // 当天没记住的词又回来了: 词库名右边一个黑底小标签 "再来一次 · 2"
        char tag[32];
        if (_exam) snprintf(tag, sizeof(tag), "★ 毕业考");
        else if (_practice && _repeat == 0) snprintf(tag, sizeof(tag), "练习 · 不改盒子");
        else if (_new_word && _repeat == 0) snprintf(tag, sizeof(tag), "新词");
        else if (_repeat > 1) snprintf(tag, sizeof(tag), "再来一次 · %d", _repeat);
        else snprintf(tag, sizeof(tag), "再来一次");
        int x = MARGIN + _canvas.measureStringWidth(_deck_label, Font16) + 14;
        int tw = _canvas.measureStringWidth(tag, Font16);
        _canvas.fillRoundRect(x, 18, tw + 16, 26, 6, true);
        _canvas.drawString(x + 8, 22, tag, Font16, false);
    }
    char cnt[24];
    snprintf(cnt, sizeof(cnt), "%d / %d", card_idx + 1, total_cards);
    int w = _canvas.measureStringWidth(cnt, Lora18);
    _canvas.drawString(UI_WIDTH - MARGIN - w, 20, cnt, Lora18, true);
    int filled = box >= LEITNER_MASTERED ? LEITNER_BOX_COUNT : box;
    for (int i = 0; i < LEITNER_BOX_COUNT; i++) {
        int cx = MARGIN + 3 + i * 11;
        if (i < filled) _canvas.fillRoundRect(cx - 3, 50, 7, 7, 3, true);
        else _canvas.drawRoundRect(cx - 3, 50, 7, 7, 3, true);
    }
}

void FlashcardUI::drawBrandFooter() {
    _canvas.drawString(MARGIN, 742, "汇记于欣", Font16, true);
    int w = _canvas.measureStringWidth("Huixin Cards", Lora18i);
    _canvas.drawString(UI_WIDTH - MARGIN - w, 740, "Huixin Cards", Lora18i, true);
}

// 单词标题: 由大到小选第一个放得下的字体, 都放不下就用 Lora34 折行
void FlashcardUI::drawWordHeadline(const char* word, int x, int y, int max_w, int* out_y) {
    static const FontDef* const fonts[] = {&Lora80, &Lora56, &Lora34};
    for (const FontDef* f : fonts) {
        if (fontCovers(word, *f) && _canvas.measureStringWidth(word, *f) <= max_w) {
            _canvas.drawString(x, y, word, *f, true);
            if (out_y) *out_y = y + f->height + f->height / 4;
            return;
        }
    }
    const FontDef& f = fontCovers(word, Lora34) ? Lora34 : SerifZh32;
    int end = _canvas.drawStringWrapped(x, y, max_w, 8, word, f, true, y + 3 * (f.height + 8));
    if (out_y) *out_y = end + 6;
}

// 中文释义: "n. 两难的处境" 或词典里的 "vi. 去, 走；vt. 对付；n. 尝试"
// 只有一个意思时用大字 (allow_big), 多个时每个词性一行, 最多三行
void FlashcardUI::drawSenses(const char* zh, int x, int y, int max_y, bool allow_big, int* out_y) {
    char pos[3][8], body[3][96];
    int n = 0;
    const char* p = zh ? zh : "";
    while (*p && n < 3) {
        // 一段到 '；' 或 ';' 为止
        const char* end = strstr(p, "；");
        const char* semi = strchr(p, ';');
        size_t len, skip;
        if (end && (!semi || end < semi)) { len = end - p; skip = 3; }
        else if (semi) { len = semi - p; skip = 1; }
        else { len = strlen(p); skip = 0; }
        char seg[128];
        if (len >= sizeof(seg)) len = sizeof(seg) - 1;
        memcpy(seg, p, len);
        seg[len] = '\0';
        p += len + skip;
        char* s = seg;
        while (*s == ' ') s++;
        if (!*s) continue;
        // 词性: 开头 1~5 个小写字母 + '.'
        pos[n][0] = '\0';
        int k = 0;
        while (k < 5 && s[k] >= 'a' && s[k] <= 'z') k++;
        if (k > 0 && s[k] == '.') {
            memcpy(pos[n], s, k + 1);
            pos[n][k + 1] = '\0';
            s += k + 1;
            while (*s == ' ') s++;
        }
        // "去, 走, 达到" 的英文逗号换成中文逗号, 看着顺
        char* o = body[n];
        size_t room = sizeof(body[n]) - 1;
        for (const char* q = s; *q && room > 3;) {
            if (*q == ',') {
                memcpy(o, "，", 3);
                o += 3;
                room -= 3;
                q++;
                while (*q == ' ') q++;
            } else {
                *o++ = *q++;
                room--;
            }
        }
        *o = '\0';
        n++;
    }
    bool any_pos = false;
    for (int i = 0; i < n; i++) any_pos |= pos[i][0] != '\0';
    const int text_x = any_pos ? x + 48 : x;
    const int max_w = UI_WIDTH - MARGIN - text_x;

    if (n == 1 && allow_big && _canvas.measureStringWidth(body[0], SerifZh32) <= max_w) {
        if (pos[0][0]) _canvas.drawString(x, y + 12, pos[0], Lora18i, true);
        _canvas.drawString(text_x, y, body[0], SerifZh32, true);
        *out_y = y + 50;
        return;
    }
    for (int i = 0; i < n && y + SerifZh24.height <= max_y; i++) {
        if (pos[i][0]) _canvas.drawString(x, y + 4, pos[i], Lora18i, true);
        y = _canvas.drawStringWrapped(text_x, y, max_w, 6, body[i], SerifZh24, true, max_y) + 10;
    }
    *out_y = y;
}

// ---------------------------------------------------------------------------
// 背单词
// ---------------------------------------------------------------------------

// 中→英 时正面只显示中文: 去掉词性
static const char* strip_pos(const char* zh, char* buf, size_t cap) {
    const char* s = zh;
    int k = 0;
    while (k < 5 && s[k] >= 'a' && s[k] <= 'z') k++;
    if (k > 0 && s[k] == '.') {
        s += k + 1;
        while (*s == ' ') s++;
    }
    snprintf(buf, cap, "%s", s);
    char* semi = strstr(buf, "；");
    if (semi) *semi = '\0';
    return buf;
}

void FlashcardUI::renderFront(const WordCard& card, const CardProgress& prog, int card_idx, int total_cards) {
    _canvas.clear(true);
    drawCardHeader(prog.box, card_idx, total_cards);

    int y;
    if (_exam) {
        // 毕业考: 不给英文, 看中文和例句填空, 自己想出这个词; 不看答案直接 "记住了" 才算毕业
        // 只给核心意思: 去掉词性, 截到第一个 "；" 或括号 (括号里的提示常带着这个词本身)
        char zh[96];
        strip_pos(card.zh, zh, sizeof(zh));
        static const char* const cut[] = {"；", "（", "("};
        for (const char* c : cut) {
            char* q = strstr(zh, c);
            if (q && q != zh) *q = 0;
        }
        _canvas.drawString(MARGIN + 2, 150, "最后一关：不看答案，想出这个词", Font20, true);
        y = _canvas.drawStringWrapped(MARGIN, 230, UI_WIDTH - 2 * MARGIN, 10, zh, SerifZh32, true, 400) + 18;
        drawShortRule(MARGIN + 4, y);
        if (card.ex_blank[0]) {
            const FontDef& ef = fontCovers(card.ex_blank, Lora22i) ? Lora22i : Font20;
            y = _canvas.drawStringWrapped(MARGIN + 2, y + 24, UI_WIDTH - 2 * MARGIN, 8, card.ex_blank, ef, true, 600);
        }
        drawKeyBar("@发音", "● 看答案", "▼ 想出来了");
        return;
    }
    if (_dir == DIR_ZH_TO_EN) {
        char zh[96];
        strip_pos(card.zh, zh, sizeof(zh));
        const FontDef& f = _canvas.measureStringWidth(zh, Font48) <= UI_WIDTH - 2 * MARGIN ? Font48 : SerifZh32;
        y = _canvas.drawStringWrapped(MARGIN, 260, UI_WIDTH - 2 * MARGIN, 10, zh, f, true, 420) + 16;
        drawShortRule(MARGIN + 4, y);
        _canvas.drawString(MARGIN + 2, y + 22, "想想英文怎么拼", Font24, true);
        _canvas.drawString(MARGIN + 2, y + 58, "听不出来就按发音键", Font20, true);
    } else {
        drawWordHeadline(card.en, MARGIN, 250, UI_WIDTH - 2 * MARGIN, &y);
        if (card.ipa[0]) {
            const FontDef& pf =
                fontCovers(card.ipa, Font32) && _canvas.measureStringWidth(card.ipa, Font32) <= UI_WIDTH - 2 * MARGIN
                    ? Font32 : Font24;
            _canvas.drawString(MARGIN + 4, y, card.ipa, pf, true);
            y += pf.height + 22;
        }
        drawShortRule(MARGIN + 4, y);
    }
    if (prog.box >= LEITNER_MASTERED) {
        const char* t = "★ 已掌握";
        int w = _canvas.measureStringWidth(t, Font16);
        _canvas.fillRoundRect(MARGIN, y + 22, w + 24, 28, 14, true);
        _canvas.drawString(MARGIN + 12, y + 28, t, Font16, false);
    }
    drawKeyBar("@发音", "● 看答案", _new_word ? "▼ 早就认识" : "▼ 记住了");
}

void FlashcardUI::renderBack(const WordCard& card, const CardProgress& prog, int card_idx, int total_cards) {
    _canvas.clear(true);
    drawCardHeader(prog.box, card_idx, total_cards);

    int y;
    const int max_w = UI_WIDTH - 2 * MARGIN;
    if (fontCovers(card.en, Lora56) && _canvas.measureStringWidth(card.en, Lora56) <= max_w) {
        _canvas.drawString(MARGIN, 76, card.en, Lora56, true);
        y = 76 + 74;
    } else {
        const FontDef& f = fontCovers(card.en, Lora34) ? Lora34 : SerifZh24;
        y = _canvas.drawStringWrapped(MARGIN, 84, max_w, 4, card.en, f, true, 84 + 2 * (f.height + 4)) + 8;
    }
    if (card.ipa[0]) {
        _canvas.drawString(MARGIN + 2, y, card.ipa, Font24, true);
        y += 40;
    }
    y += 8;
    drawSenses(card.zh, MARGIN, y, 400, true, &y);
    y += 6;
    drawDashedLine(MARGIN, y, max_w);
    y += 18;
    if (card.def_en[0] && y + 60 < CONTENT_BOTTOM) {
        _canvas.drawString(MARGIN, y, "MEANING", Lora14, true);
        y = _canvas.drawStringWrapped(MARGIN, y + 22, max_w, 8, card.def_en, Lora22, true, CONTENT_BOTTOM - 60) + 22;
    }
    if (card.ex[0] && y + 60 < CONTENT_BOTTOM) {
        _canvas.drawString(MARGIN, y, "EXAMPLE", Lora14, true);
        _canvas.drawStringWrapped(MARGIN, y + 22, max_w, 8, card.ex, Lora22i, true, CONTENT_BOTTOM);
    }
    if (_exam) drawKeyBar("▲ 没记住", "● 正面", "▼ 下次再考");  // 看了答案就不算毕业
    else drawKeyBar("▲ 没记住", "● 正面", "▼ 记住了");
}

// 一句话在纸条里居中: 按宽度折成最多 3 行, 优先在 "，" 后断开
static int quoteLines(Canvas480x800& cv, const char* q, int max_w, char lines[3][96]) {
    int n = 0;
    const char* p = q;
    while (*p && n < 3) {
        // 找能放下的最长前缀; 能在 "，" "。" 后断开就在那里断
        const char* s = p;
        const char* last_fit = p;
        const char* last_break = nullptr;
        char buf[96];
        while (*s) {
            const char* nx = s;
            Canvas480x800::nextUtf8Char(nx);
            size_t len = nx - p;
            if (len >= sizeof(buf)) break;
            memcpy(buf, p, len);
            buf[len] = '\0';
            if (cv.measureStringWidth(buf, SerifZh24) > max_w) break;
            last_fit = nx;
            if (!strncmp(s, "，", 3) || !strncmp(s, "。", 3) || !strncmp(s, "！", 3) || !strncmp(s, "？", 3))
                last_break = nx;
            s = nx;
        }
        const char* cut = (*last_fit == '\0' || !last_break) ? last_fit : last_break;
        if (cut == p) break;
        size_t len = cut - p;
        if (len >= 96) len = 95;
        memcpy(lines[n], p, len);
        lines[n][len] = '\0';
        n++;
        p = cut;
    }
    return n;
}

void FlashcardUI::renderDone(const int box_counts[8], const DonePageInfo& info) {
    _canvas.clear(true);
    char buf[96];

    if (info.nothing_today) {
        _canvas.drawString(MARGIN, 170, "今天没有", SerifZh32, true);
        _canvas.drawString(MARGIN, 212, "要背的词", Font48, true);
        drawShortRule(MARGIN + 4, 290);
        snprintf(buf, sizeof(buf), "明天有 %d 个复习", info.tomorrow_due);
        _canvas.drawString(MARGIN + 2, 312, buf, Font24, true);
        _canvas.drawString(MARGIN + 2, 350, info.more_new ? "想多学可以按中键，再学 5 个新词" : "新词都学过了，按中键提前复习 5 个", Font20, true);
        _canvas.drawString(MARGIN + 2, 384, "或者去查几个新词？", Font20, true);
    } else {
        _canvas.drawString(MARGIN, 40, info.title ? info.title : "搞定！", Font48, true);
        snprintf(buf, sizeof(buf), "今天 %d 个词全部背完 · 明天 %d 个复习", info.today_count, info.tomorrow_due);
        _canvas.drawString(MARGIN + 2, 116, buf, Font20, true);
        // 今天的进步: 只说好消息
        if (info.promoted_today > 0) {
            if (info.mastered_today > 0)
                snprintf(buf, sizeof(buf), "↑ 今天 %d 个词升级，%d 个彻底掌握！", info.promoted_today, info.mastered_today);
            else
                snprintf(buf, sizeof(buf), "↑ 今天 %d 个词升级了", info.promoted_today);
            _canvas.drawString(MARGIN + 2, 146, buf, Font20, true);
        }

        // 抽一句: 像幸运饼干里的小纸条
        if (info.quote && *info.quote) {
            char lines[3][96];
            int n = quoteLines(_canvas, info.quote, UI_WIDTH - 2 * MARGIN - 40, lines);
            int h = 30 + n * 32;
            int top = 186;
            _canvas.drawRect(MARGIN, top, UI_WIDTH - 2 * MARGIN, h, true);
            for (int x = MARGIN + 8; x < UI_WIDTH - MARGIN - 8; x += 10) {
                _canvas.drawFastHLine(x, top + 5, 4, true);
                _canvas.drawFastHLine(x, top + h - 6, 4, true);
            }
            for (int i = 0; i < n; i++) _canvas.drawStringCentered(top + 15 + i * 32, lines[i], SerifZh24, true);
        }

        // 总进度: 放在阶梯左上的空白里 —— 已经认识多少个、离背完整本还有多远
        if (info.total > 0) {
            const int top = 318;
            _canvas.drawString(MARGIN, top, "已经认识", Font16, true);
            snprintf(buf, sizeof(buf), "%d", info.seen);
            int w = _canvas.drawString(MARGIN, top + 20, buf, Lora34, true);
            snprintf(buf, sizeof(buf), "/ %d", info.total);
            _canvas.drawString(MARGIN + w + 6, top + 32, buf, Lora22, true);
            const int bw = 210, by = top + 66;
            _canvas.drawRect(MARGIN, by, bw, 12, true);
            int fill = (int)((long)(bw - 4) * info.seen / info.total);
            if (fill > 0) _canvas.fillRect(MARGIN + 2, by + 2, fill, 8, true);
        }

        // 升级圆点: 未学 → 盒 1..6 → 已掌握, 一级一级往上走
        static const char* const labels[8] = {"未学", "1", "2", "3", "4", "5", "6", "掌握"};
        int px[8], py[8];
        for (int i = 0; i < 8; i++) {
            px[i] = 62 + i * 51;
            py[i] = 362 + (7 - i) * 21;
        }
        for (int i = 0; i < 7; i++) {  // 虚线连起来
            for (int t = 0; t < 100; t += 8) {
                int x0 = px[i] + (px[i + 1] - px[i]) * t / 100, y0 = py[i] + (py[i + 1] - py[i]) * t / 100;
                int x1 = px[i] + (px[i + 1] - px[i]) * (t + 4) / 100, y1 = py[i] + (py[i + 1] - py[i]) * (t + 4) / 100;
                _canvas.drawLine(x0, y0, x1, y1, true);
            }
        }
        for (int i = 0; i < 8; i++) {
            int r = i == 7 ? 18 : 16;
            if (i == 7) {
                _canvas.fillRoundRect(px[i] - r, py[i] - r, 2 * r + 1, 2 * r + 1, r, true);
            } else {
                _canvas.fillRoundRect(px[i] - r, py[i] - r, 2 * r + 1, 2 * r + 1, r, false);
                _canvas.drawRoundRect(px[i] - r, py[i] - r, 2 * r + 1, 2 * r + 1, r, true);
                _canvas.drawRoundRect(px[i] - r + 1, py[i] - r + 1, 2 * r - 1, 2 * r - 1, r - 1, true);
            }
            snprintf(buf, sizeof(buf), "%d", box_counts[i]);
            int w = _canvas.measureStringWidth(buf, Lora18);
            _canvas.drawString(px[i] - w / 2, py[i] - 11, buf, Lora18, i != 7);
            w = _canvas.measureStringWidth(labels[i], Font16);
            _canvas.drawString(px[i] - w / 2, py[i] + r + 3, labels[i], Font16, true);
        }
        drawStar(px[7], py[7] - 38, 11);
    }

    // 本周打卡
    if (info.today_wd >= 0) {
        _canvas.drawFastHLine(MARGIN, 566, UI_WIDTH - 2 * MARGIN, true);
        snprintf(buf, sizeof(buf), "这周背了 %d 天", info.week_days);
        _canvas.drawString(MARGIN, 578, buf, SerifZh24, true);
        if (info.streak_note && *info.streak_note) {
            int w = _canvas.measureStringWidth(info.streak_note, Font16);
            _canvas.drawString(UI_WIDTH - MARGIN - w, 584, info.streak_note, Font16, true);
        }
        static const char* const wd[7] = {"一", "二", "三", "四", "五", "六", "日"};
        for (int i = 0; i < 7; i++) {
            int cx = 50 + i * 63, cy = 634;
            if (info.week_mask & (1 << i)) _canvas.fillRoundRect(cx - 12, cy - 12, 25, 25, 12, true);
            else {
                _canvas.drawRoundRect(cx - 12, cy - 12, 25, 25, 12, true);
                _canvas.drawRoundRect(cx - 11, cy - 11, 23, 23, 11, true);
            }
            if (i == info.today_wd) _canvas.drawRoundRect(cx - 18, cy - 18, 37, 37, 18, true);
            int w = _canvas.measureStringWidth(wd[i], Font16);
            _canvas.drawString(cx - w / 2, cy + 20, wd[i], Font16, true);
        }
    }
    _canvas.drawFastHLine(MARGIN, 682, UI_WIDTH - 2 * MARGIN, true);
    _canvas.drawString(MARGIN, 690, "长按中键 查单词  ·  长按发音键 设置", Font16, true);
    drawKeyBar(info.nothing_today ? "" : "▲ 再练今天的", info.more_new ? "● 再学 5 个" : "● 再背 5 个", "▼ 我的进度");
}

// 结束页往下翻: 我的进度 —— 总进度、今天的收获、攻下的难词、每一批词
void FlashcardUI::renderProgress(const ProgressPageInfo& info) {
    _canvas.clear(true);
    char buf[96];
    _canvas.drawString(MARGIN, 40, "我的进度", Font48, true);

    // 总进度: 大数字 + 进度条
    _canvas.drawString(MARGIN + 2, 118, "已经认识", Font20, true);
    snprintf(buf, sizeof(buf), "%d", info.seen);
    int w = _canvas.drawString(MARGIN, 140, buf, Num120, true);
    snprintf(buf, sizeof(buf), "/ %d 个词", info.total);
    _canvas.drawString(MARGIN + w + 10, 214, buf, SerifZh24, true);
    const int bw = UI_WIDTH - 2 * MARGIN;
    _canvas.drawRect(MARGIN, 272, bw, 16, true);
    int fill = info.total ? (int)((long)(bw - 4) * info.seen / info.total) : 0;
    if (fill > 0) _canvas.fillRect(MARGIN + 2, 274, fill, 12, true);
    snprintf(buf, sizeof(buf), "%d%%", info.total ? info.seen * 100 / info.total : 0);
    _canvas.drawString(MARGIN, 296, buf, Font16, true);
    snprintf(buf, sizeof(buf), "彻底掌握 %d 个", info.mastered);
    w = _canvas.measureStringWidth(buf, Font16);
    _canvas.drawString(UI_WIDTH - MARGIN - w, 296, buf, Font16, true);

    // 今天
    int y = 340;
    _canvas.drawFastHLine(MARGIN, y, bw, true);
    _canvas.drawString(MARGIN, y + 12, "今天", SerifZh24, true);
    snprintf(buf, sizeof(buf), "复习了 %d 个词，%d 个升级", info.reviewed_today, info.promoted_today);
    _canvas.drawString(MARGIN + 70, y + 16, buf, Font20, true);
    y += 50;
    if (info.relearn_total > 0) {
        if (info.relearn_fixed >= info.relearn_total)
            snprintf(buf, sizeof(buf), "错的 %d 个，重来后全都想起来了", info.relearn_total);
        else
            snprintf(buf, sizeof(buf), "错的 %d 个，重来后想起来 %d 个", info.relearn_total, info.relearn_fixed);
        _canvas.drawString(MARGIN + 70, y, buf, Font20, true);
        y += 36;
    }
    if (info.n_conquered > 0) {
        _canvas.drawString(MARGIN + 70, y, "终于记住了：", Font20, true);
        y += 32;
        int x = MARGIN + 70;
        for (int i = 0; i < info.n_conquered; i++) {
            const FontDef& f = fontCovers(info.conquered[i], Lora22i) ? Lora22i : Font20;
            int ww = _canvas.measureStringWidth(info.conquered[i], f);
            if (x + ww > UI_WIDTH - MARGIN) { x = MARGIN + 70; y += 32; }
            _canvas.drawString(x, y, info.conquered[i], f, true);
            x += ww + 12;
            if (i + 1 < info.n_conquered) { _canvas.drawString(x, y + 2, "·", Font20, true); x += 22; }
        }
        y += 40;
    }

    // 每一批词
    if (info.n_cats > 0) {
        y = y < 500 ? 500 : y + 6;
        _canvas.drawFastHLine(MARGIN, y, bw, true);
        _canvas.drawString(MARGIN, y + 12, "每一批", SerifZh24, true);
        y += 50;
        for (int i = 0; i < info.n_cats && y <= 690; i++, y += 30) {
            _canvas.drawString(MARGIN, y, info.cats[i].name, Font20, true);
            const int bx = MARGIN + 100, bl = 230;
            _canvas.drawRect(bx, y + 6, bl, 12, true);
            int f2 = info.cats[i].total ? (int)((long)(bl - 4) * info.cats[i].seen / info.cats[i].total) : 0;
            if (f2 > 0) _canvas.fillRect(bx + 2, y + 8, f2, 8, true);
            snprintf(buf, sizeof(buf), "%d/%d", info.cats[i].seen, info.cats[i].total);
            w = _canvas.measureStringWidth(buf, Font16);
            _canvas.drawString(UI_WIDTH - MARGIN - w, y + 3, buf, Font16, true);
        }
    }
    drawKeyBar("▲ 返回", "", "");
}

void FlashcardUI::renderMilestone(int days, const char* title, const char* line1, const char* line2,
                                  const char* line3) {
    _canvas.clear(true);
    const int cx = UI_WIDTH / 2, cy = 250;
    for (int k = 0; k < 18; k++) {
        float a = 2 * (float)M_PI * k / 18;
        drawStar(cx + (int)lroundf(150 * cosf(a)), cy + (int)lroundf(150 * sinf(a)), k % 2 ? 7 : 4);
    }
    char num[8];
    snprintf(num, sizeof(num), "%d", days);
    int w = _canvas.measureStringWidth(num, Num120);
    _canvas.drawString(cx - w / 2, cy - 96, num, Num120, true);
    _canvas.drawStringCentered(cy + 56, "天", SerifZh32, true);
    _canvas.drawStringCentered(440, title, Font48, true);
    if (line1) _canvas.drawStringCentered(520, line1, Font24, true);
    if (line2) _canvas.drawStringCentered(556, line2, Font24, true);
    if (line3) _canvas.drawStringCentered(608, line3, SerifZh24, true);
    drawKeyBar("", "● 继续", "");
}

// ---------------------------------------------------------------------------
// 开关机与系统页
// ---------------------------------------------------------------------------

void FlashcardUI::renderGreeting(const GreetingInfo& g) {
    _canvas.clear(true);
    const int ix = 64, iy = 196;
    if (g.icon == GREET_SUN) {
        for (int t = 0; t < 3; t++) _canvas.drawRoundRect(ix - 22 + t, iy - 22 + t, 45 - 2 * t, 45 - 2 * t, 22 - t, true);
        for (int k = 0; k < 8; k++) {
            float a = (float)M_PI / 4 * k;
            for (int t = -1; t <= 1; t++) {
                int x0 = ix + (int)lroundf(30 * cosf(a)), y0 = iy + (int)lroundf(30 * sinf(a));
                int x1 = ix + (int)lroundf(40 * cosf(a)), y1 = iy + (int)lroundf(40 * sinf(a));
                _canvas.drawLine(x0 + t, y0, x1 + t, y1, true);
                _canvas.drawLine(x0, y0 + t, x1, y1 + t, true);
            }
        }
    } else if (g.icon == GREET_MOON) {
        _canvas.fillRoundRect(ix - 26, iy - 26, 53, 53, 26, true);
        _canvas.fillRoundRect(ix - 12, iy - 32, 53, 53, 26, false);
        drawStar(ix + 34, iy - 22, 7);
        drawStar(ix + 20, iy + 26, 5);
    }
    if (g.small) _canvas.drawString(MARGIN, 262, g.small, Font24, true);
    if (g.big) _canvas.drawString(MARGIN, 300, g.big, Font48, true);
    drawShortRule(MARGIN + 4, 388);
    if (g.line1) _canvas.drawString(MARGIN + 2, 410, g.line1, Font24, true);
    if (g.line2) _canvas.drawString(MARGIN + 2, 446, g.line2, Font24, true);
    if (g.chip && *g.chip) {
        int w = _canvas.measureStringWidth(g.chip, Font16);
        _canvas.fillRoundRect(MARGIN, 506, w + 28, 34, 17, true);
        _canvas.drawString(MARGIN + 14, 514, g.chip, Font16, false);
    }
    drawBrandFooter();
}

void FlashcardUI::renderPowerOff(const char* en, const char* ipa, const char* example) {
    _canvas.clear(true);
    if (en && en[0]) {
        int y;
        drawWordHeadline(en, MARGIN, 220, UI_WIDTH - 2 * MARGIN, &y);
        if (ipa && ipa[0]) {
            const FontDef& pf =
                fontCovers(ipa, Font32) && _canvas.measureStringWidth(ipa, Font32) <= UI_WIDTH - 2 * MARGIN ? Font32
                                                                                                          : Font24;
            _canvas.drawString(MARGIN + 4, y, ipa, pf, true);
            y += pf.height + 22;
        }
        drawShortRule(MARGIN + 4, y);
        if (example && example[0]) {
            _canvas.drawString(MARGIN - 4, y + 18, "\xE2\x80\x9C", Lora56, true);  // “
            _canvas.drawStringWrapped(MARGIN + 4, y + 62, UI_WIDTH - 2 * MARGIN - 8, 12, example, Lora22i, true, 680);
        }
    } else {
        _canvas.drawString(MARGIN, 300, "晚安", Font48, true);
        drawShortRule(MARGIN + 4, 380);
    }
    drawBrandFooter();
}

void FlashcardUI::renderLowBattery() {
    _canvas.clear(true);
    // 空电池
    for (int t = 0; t < 3; t++) _canvas.drawRoundRect(MARGIN + t, 240 + t, 100 - 2 * t, 50 - 2 * t, 8, true);
    _canvas.fillRect(MARGIN + 100, 256, 8, 18, true);
    _canvas.fillRect(MARGIN + 8, 248, 12, 34, true);
    _canvas.drawString(MARGIN, 320, "没电啦", Font48, true);
    drawShortRule(MARGIN + 4, 400);
    _canvas.drawString(MARGIN + 2, 422, "插上充电线再继续", Font24, true);
    _canvas.drawString(MARGIN + 2, 458, "今天的进度都存好了", Font24, true);
    drawBrandFooter();
}

void FlashcardUI::renderError(const char* title, const char* detail) {
    _canvas.clear(true);
    _canvas.drawString(MARGIN, 250, "出了点问题", Font48, true);
    drawShortRule(MARGIN + 4, 330);
    _canvas.drawString(MARGIN + 2, 352, title ? title : "", Font24, true);
    int y = _canvas.drawStringWrapped(MARGIN + 2, 392, UI_WIDTH - 2 * MARGIN, 6, detail ? detail : "", Font20, true,
                                      520);
    _canvas.drawString(MARGIN + 2, y + 34, "把 TF 卡拿给姐姐看看，", Font20, true);
    _canvas.drawString(MARGIN + 2, y + 66, "修好后长按电源键关机，再开机。", Font20, true);
}

// 日期时间 (编辑时): 大字 年·月·日 / 时:分, 正在改的那一项反白
void FlashcardUI::drawDateTimeValue(const SettingsMenu& menu, int right, int y) {
    (void)right;
    const LocalDateTime& t = menu.time();
    char parts[5][8];
    snprintf(parts[0], sizeof(parts[0]), "%04d", t.year);
    snprintf(parts[1], sizeof(parts[1]), "%02d", t.month);
    snprintf(parts[2], sizeof(parts[2]), "%02d", t.day);
    snprintf(parts[3], sizeof(parts[3]), "%02d", t.hour);
    snprintf(parts[4], sizeof(parts[4]), "%02d", t.minute);
    static const char* const SEPS[5] = {" · ", " · ", "", " : ", ""};
    int x = MARGIN;
    for (int i = 0; i < 5; i++) {
        if (i == 3) {
            x = MARGIN;
            y += 80;
        }
        int w = _canvas.measureStringWidth(parts[i], Lora56);
        bool on = menu.editingTime() && i == menu.timeField();
        if (on) _canvas.fillRect(x - 6, y - 4, w + 12, Lora56.height + 6, true);
        _canvas.drawString(x, y, parts[i], Lora56, !on);
        x += w;
        if (SEPS[i][0]) x += _canvas.drawString(x, y, SEPS[i], Lora56, true);
    }
}

void FlashcardUI::renderMenu(const SettingsMenu& menu) {
    _canvas.clear(true);
    const UserSettings& s = menu.settings();
    _canvas.drawString(MARGIN, 46, "设置", Font48, true);

    if (menu.editingVolume()) {
        _canvas.drawString(MARGIN, 150, "音量", SerifZh32, true);
        char v[8];
        snprintf(v, sizeof(v), "%d", s.volume);
        int w = _canvas.drawString(MARGIN, 196, v, Num120, true);
        _canvas.drawString(MARGIN + w + 6, 280, "%", Lora34, true);
        int filled = (s.volume + 5) / 10;
        for (int i = 0; i < 10; i++) {
            int x = MARGIN + 2 + i * 42;
            if (i < filled) _canvas.fillRoundRect(x, 400, 32, 40, 6, true);
            else {
                _canvas.drawRoundRect(x, 400, 32, 40, 6, true);
                _canvas.drawRoundRect(x + 1, 401, 30, 38, 5, true);
            }
        }
        _canvas.drawString(MARGIN + 2, 470, "每次调整会播一声，听听合不合适", Font20, true);
        drawKeyBar("▲ 大声", "● 好了", "▼ 小声");
        return;
    }
    if (menu.editingTime()) {
        _canvas.drawString(MARGIN, 150, "日期时间", SerifZh32, true);
        drawDateTimeValue(menu, 0, 214);
        static const char* const names[5] = {"年", "月", "日", "时", "分"};
        char hint[32];
        snprintf(hint, sizeof(hint), "正在改：%s", names[menu.timeField()]);
        _canvas.drawString(MARGIN + 2, 400, hint, Font24, true);
        _canvas.drawString(MARGIN + 2, 440, "长按发音键 放弃", Font20, true);
        drawKeyBar("▲ 加", menu.timeField() == TIME_FIELD_MINUTE ? "● 保存" : "● 下一项", "▼ 减");
        return;
    }

    const int row_y0 = 140, row_h = 70;
    for (int i = 0; i < MENU_ITEM_COUNT; i++) {
        int ry = row_y0 + i * row_h;
        int ty = ry + (row_h - 24) / 2;
        if (i == menu.cursor()) {
            // 选中行: 粗线框 (不用大面积实心黑, 局刷时残影少)
            for (int t = 0; t < 3; t++) _canvas.drawRoundRect(20 + t, ry + 6 + t, UI_WIDTH - 40 - 2 * t, row_h - 12 - 2 * t, 12, true);
        } else if (i > 0 && i - 1 != menu.cursor()) {
            drawDashedLine(MARGIN, ry, UI_WIDTH - 2 * MARGIN);
        }
        const char* label = "";
        char value[40] = "";
        switch (i) {
            case MENU_DECK: label = "词库"; snprintf(value, sizeof(value), "%s", menu.deckLabel()); break;
            case MENU_NEW_PER_DAY:
                label = "每日新词";
                if (s.new_per_day == 0) snprintf(value, sizeof(value), "不限");
                else if (s.new_per_day == 255) snprintf(value, sizeof(value), "只复习");
                else snprintf(value, sizeof(value), "%d 个", s.new_per_day);
                break;
            case MENU_VOLUME: {
                label = "音量";
                int filled = (s.volume + 5) / 10;
                for (int k = 0; k < 10; k++) {
                    int cx = UI_WIDTH - 44 - (9 - k) * 15;
                    if (k < filled) _canvas.fillRoundRect(cx - 5, ty + 7, 11, 11, 5, true);
                    else _canvas.drawRoundRect(cx - 5, ty + 7, 11, 11, 5, true);
                }
                break;
            }
            case MENU_DIRECTION: label = "背卡方向"; snprintf(value, sizeof(value), "%s", s.dir == DIR_EN_TO_ZH ? "英 → 中" : "中 → 英"); break;
            case MENU_AUTO_SPEAK: label = "切卡自动发音"; snprintf(value, sizeof(value), "%s", s.auto_speak ? "开" : "关"); break;
            case MENU_DATETIME: {
                label = "日期时间";
                if (!menu.timeValid()) snprintf(value, sizeof(value), "未设置");
                else {
                    const LocalDateTime& t = menu.time();
                    snprintf(value, sizeof(value), "%04d-%02d-%02d  %02d:%02d", t.year, t.month, t.day, t.hour, t.minute);
                }
                break;
            }
            default: label = "保存并退出"; break;
        }
        _canvas.drawString(44, ty, label, Font24, true);
        if (value[0]) {
            int w = _canvas.measureStringWidth(value, Font24);
            _canvas.drawString(UI_WIDTH - 44 - w, ty, value, Font24, true);
        }
    }
    // 每日新词的预测: 换一个数字就跟着变
    if (menu.cursor() == MENU_NEW_PER_DAY && _fc1[0]) {
        const int fy = row_y0 + MENU_ITEM_COUNT * row_h + 8;
        _canvas.drawString(MARGIN, fy, _fc1, Font20, true);
        if (_fc2[0]) _canvas.drawString(MARGIN, fy + 30, _fc2, Font20, true);
    }
    drawKeyBar("▲ 上", "● 改", "▼ 下");
}
