#include "flashcard_ui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

// 查单词的各个页面 (书页风, 与背单词页同一套字体和按键栏)
static const int MARGIN = 32;

void FlashcardUI::drawLookupHeader() {
    _canvas.drawString(MARGIN, 22, "查单词", Font16, true);
    int bat = _battery_percent > 100 ? 100 : _battery_percent;
    char b[12];
    if (bat < 0) snprintf(b, sizeof(b), "--%%");
    else snprintf(b, sizeof(b), "%d%%", bat);
    int w = _canvas.measureStringWidth(b, Lora18);
    _canvas.drawString(UI_WIDTH - MARGIN - w, 20, b, Lora18, true);
}

// 话筒: (cx, cy) 为话筒头底部中心; filled 时画成白色 (放在黑底圆里)
void FlashcardUI::drawMicIcon(int cx, int cy, bool filled, int scale_pct) {
    const bool ink = !filled;
    const float s = scale_pct / 100.0f;
    const int w = (int)(30 * s), h = (int)(54 * s);
    _canvas.fillRoundRect(cx - w / 2, cy - h, w, h, w / 2, ink);
    for (int k = 0; k < 3; k++) {  // 网罩三道短线
        int y = cy - h + (int)(14 * s) + k * (int)(10 * s);
        _canvas.drawFastHLine(cx - w / 2 + 4, y, w / 2 - 6, !ink);
        _canvas.drawFastHLine(cx - w / 2 + 4, y + 1, w / 2 - 6, !ink);
    }
    // U 形托架: 下半圆弧, 粗 4px
    const float r = w / 2 + 12 * s;
    const int acy = cy - (int)(4 * s);
    for (int deg = 10; deg <= 170; deg += 2) {
        float a = deg * (float)M_PI / 180.0f;
        int x = cx + (int)lroundf(r * cosf(a)), y = acy + (int)lroundf(r * sinf(a));
        _canvas.fillRect(x - 2, y - 2, 4, 4, ink);
    }
    int stem_top = acy + (int)r;
    _canvas.fillRect(cx - 2, stem_top, 4, (int)(14 * s), ink);
    _canvas.fillRoundRect(cx - (int)(16 * s), stem_top + (int)(12 * s), (int)(32 * s), 5, 2, ink);
}

void FlashcardUI::renderLookupHome(bool wifi_ok, int pending) {
    _canvas.clear(true);
    drawLookupHeader();
    const int cx = UI_WIDTH / 2, cy = 214;
    _canvas.drawRoundRect(cx - 92, cy - 92, 185, 185, 92, true);
    _canvas.drawRoundRect(cx - 91, cy - 91, 183, 183, 91, true);
    drawMicIcon(cx, cy + 8, false, 135);
    _canvas.drawStringCentered(338, "想查哪个词？", Font48, true);

    // "按 发音键 说给我听", 发音键加粗下划线
    const char* a = "按 ";
    const char* k = "发音键";
    const char* c = " 说给我听";
    int wa = _canvas.measureStringWidth(a, Font24), wk = _canvas.measureStringWidth(k, Font24),
        wc = _canvas.measureStringWidth(c, Font24);
    int x = (UI_WIDTH - wa - wk - wc) / 2;
    _canvas.drawString(x, 414, a, Font24, true);
    _canvas.drawString(x + wa, 414, k, Font24, true);
    _canvas.drawString(x + wa + 1, 414, k, Font24, true);  // 加粗
    _canvas.fillRect(x + wa, 442, wk + 1, 2, true);
    _canvas.drawString(x + wa + wk, 414, c, Font24, true);

    _canvas.drawFastHLine(cx - 40, 480, 80, true);
    _canvas.drawStringCentered(500, "不会读？一个一个念字母", Font20, true);
    _canvas.drawStringCentered(532, "W · O · N · D · E · R", Lora22i, true);

    if (!wifi_ok) {
        char pb[64];
        if (pending > 0) snprintf(pb, sizeof(pb), "没有网 · 已记下 %d 个，回家自动查", pending);
        else snprintf(pb, sizeof(pb), "没有网 · 说的词先记下来，回家自动查");
        _canvas.drawStringCentered(620, pb, Font20, true);
    }
    drawKeyBar("", "长按中键 回去背单词", "");
}

void FlashcardUI::renderLookupListening() {
    _canvas.clear(true);
    drawLookupHeader();
    const int cx = UI_WIDTH / 2, cy = 250;
    static const int rings[2] = {108, 130};
    for (int r : rings) {  // 两圈点, 像声波
        for (int deg = 0; deg < 360; deg += 6) {
            float a = deg * (float)M_PI / 180.0f;
            _canvas.drawPixel(cx + (int)lroundf(r * cosf(a)), cy + (int)lroundf(r * sinf(a)), true);
        }
    }
    _canvas.fillRoundRect(cx - 84, cy - 84, 169, 169, 84, true);
    drawMicIcon(cx, cy + 14, true, 125);
    _canvas.drawStringCentered(410, "我在听…", Font48, true);
    _canvas.drawStringCentered(484, "说完按一下发音键", Font24, true);
    drawKeyBar("", "长按中键 取消", "");
}

void FlashcardUI::renderLookupBusy(const char* title, const char* detail) {
    _canvas.clear(true);
    drawLookupHeader();
    for (int i = 0; i < 3; i++) _canvas.fillRoundRect(UI_WIDTH / 2 - 44 + i * 36 - 8, 292, 17, 17, 8, true);
    _canvas.drawStringCentered(340, title, Font48, true);
    if (detail && *detail) _canvas.drawStringCentered(414, detail, Font20, true);
}

static void drawBadge(Canvas480x800& cv, int x, int y, const char* t) {
    int w = cv.measureStringWidth(t, Font16);
    cv.drawRoundRect(x, y, w + 24, 28, 14, true);
    cv.drawString(x + 12, y + 5, t, Font16, true);
}

void FlashcardUI::renderLookupCandidates(const char* const* words, const char* const* hints, int n,
                                         const char* const* extras, int n_extra, int sel, const char* badge) {
    _canvas.clear(true);
    drawLookupHeader();
    int top = 72;
    if (badge && *badge) {
        drawBadge(_canvas, MARGIN, 64, badge);
        top = 104;
    }
    _canvas.drawString(MARGIN, top, "你说的是", SerifZh32, true);
    _canvas.drawString(MARGIN, top + 42, "哪一个？", Font48, true);

    int y = top + 130;
    const int total = n + n_extra;
    const int row_h = n > 3 ? 86 : 100;
    for (int i = 0; i < total && y + 60 < 712; i++) {
        bool on = i == sel;
        bool is_word = i < n;
        int h = is_word ? row_h - 12 : 52;
        if (on) {
            for (int t = 0; t < 3; t++) _canvas.drawRoundRect(20 + t, y - 8 + t, UI_WIDTH - 40 - 2 * t, h - 2 * t, 12, true);
            _canvas.fillRoundRect(UI_WIDTH - 56, y + h / 2 - 15, 14, 14, 7, true);  // ● 选中
        }
        if (is_word) {
            const FontDef& wf = _canvas.measureStringWidth(words[i], Lora34) <= UI_WIDTH - 120 ? Lora34 : Lora22;
            _canvas.drawString(40, y - 2, words[i], wf, true);
            if (hints && hints[i] && *hints[i]) {
                char hb[64];
                snprintf(hb, sizeof(hb), "%s", hints[i]);
                while (strlen(hb) > 3 && _canvas.measureStringWidth(hb, Font20) > UI_WIDTH - 130) {
                    size_t l = strlen(hb) - 1;
                    while (l > 0 && ((unsigned char)hb[l] & 0xC0) == 0x80) l--;
                    hb[l] = '\0';
                }
                _canvas.drawString(40, y + 44, hb, Font20, true);
            }
        } else {
            _canvas.drawString(40, y + 4, extras[i - n], SerifZh24, true);
        }
        y += is_word ? row_h : 60;
        if (i < total - 1 && !on && i + 1 != sel) {
            for (int x = MARGIN; x < UI_WIDTH - MARGIN; x += 6) _canvas.drawFastHLine(x, y - 14, 3, true);
        }
    }
    drawKeyBar("▲", "● 就是它", "▼");
}

void FlashcardUI::renderLookupResult(const DictEntry& e, const char* form_of, const char* badge, const char* status,
                                     bool filled, const char* key_left, const char* key_mid, const char* key_right) {
    _canvas.clear(true);
    drawLookupHeader();
    int y = 72;
    char tag[96] = "";
    if (form_of && *form_of) snprintf(tag, sizeof(tag), "%s 是 %s 的变形", form_of, e.word);
    if (badge && *badge) {
        drawBadge(_canvas, MARGIN, 64, badge);
        if (tag[0]) {
            int bw = _canvas.measureStringWidth(badge, Font16) + 32;
            drawBadge(_canvas, MARGIN + bw, 64, tag);
        }
        y = 104;
    } else if (tag[0]) {
        drawBadge(_canvas, MARGIN, 64, tag);
        y = 104;
    }
    const int max_w = UI_WIDTH - 2 * MARGIN;
    if (_canvas.measureStringWidth(e.word, Lora56) <= max_w) {
        _canvas.drawString(MARGIN, y, e.word, Lora56, true);
        y += 74;
    } else {
        y = _canvas.drawStringWrapped(MARGIN, y + 6, max_w, 4, e.word, Lora34, true, y + 90) + 8;
    }
    if (e.ipa[0]) {
        _canvas.drawString(MARGIN + 2, y, e.ipa, Font24, true);
        y += 40;
    }
    y += 6;
    drawSenses(e.zh, MARGIN, y, 400, false, &y);
    y += 4;
    drawDashedLine(MARGIN, y, max_w);
    y += 18;
    const int bottom = status && *status ? 584 : 700;
    if (e.ex_en[0]) {
        _canvas.drawString(MARGIN, y, "EXAMPLE", Lora14, true);
        y = _canvas.drawStringWrapped(MARGIN, y + 22, max_w, 8, e.ex_en, Lora22i, true, bottom - 30) + 8;
        if (e.ex_zh[0]) _canvas.drawStringWrapped(MARGIN, y, max_w, 6, e.ex_zh, SerifZh24, true, bottom);
    } else if (e.def[0]) {
        _canvas.drawString(MARGIN, y, "MEANING", Lora14, true);
        _canvas.drawStringWrapped(MARGIN, y + 22, max_w, 8, e.def, Lora22, true, bottom);
    }
    if (status && *status) {
        if (filled) {
            _canvas.fillRoundRect(MARGIN, 600, max_w, 56, 28, true);
            _canvas.drawStringCentered(614, status, Font24, false);
        } else {
            for (int t = 0; t < 2; t++) _canvas.drawRoundRect(MARGIN + t, 600 + t, max_w - 2 * t, 56 - 2 * t, 28 - t, true);
            _canvas.drawStringCentered(614, status, Font24, true);
        }
    }
    drawKeyBar(key_left, key_mid, key_right);
}

void FlashcardUI::renderLookupMessage(const char* title, const char* detail, const char* key_left,
                                      const char* key_right) {
    _canvas.clear(true);
    drawLookupHeader();
    const FontDef& tf = _canvas.measureStringWidth(title, Font48) <= UI_WIDTH - 2 * MARGIN ? Font48 : SerifZh32;
    _canvas.drawString(MARGIN, 250, title, tf, true);
    drawShortRule(MARGIN + 4, 330);
    if (detail && *detail) {
        char line[96];
        int y = 352;
        const char* p = detail;
        while (*p && y < 660) {
            const char* e = strchr(p, '\n');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (l >= sizeof(line)) l = sizeof(line) - 1;
            memcpy(line, p, l);
            line[l] = '\0';
            y = _canvas.drawStringWrapped(MARGIN + 2, y, UI_WIDTH - 2 * MARGIN, 6, line, Font24, true, 680) + 12;
            p += l + (e ? 1 : 0);
        }
    }
    drawKeyBar(key_left, "", key_right);
}

void FlashcardUI::renderLookupSummary(const char* const* words, const char* const* meanings, int n, int n_review,
                                      int n_unclear) {
    _canvas.clear(true);
    drawLookupHeader();
    _canvas.drawString(MARGIN, 76, "外面记下的词", SerifZh32, true);
    _canvas.drawString(MARGIN, 118, n > 0 ? "查好了" : "看一看", Font48, true);
    drawShortRule(MARGIN + 4, 196);
    char buf[64];
    int y = 214;
    if (n > 0) {
        snprintf(buf, sizeof(buf), "已加进背单词 %d 个", n);
        _canvas.drawString(MARGIN + 2, y, buf, Font20, true);
        y += 40;
    }
    const int show = n > 5 ? 5 : n;
    for (int i = 0; i < show; i++) {
        _canvas.drawString(MARGIN, y, words[i], Lora34, true);
        if (meanings && meanings[i] && *meanings[i]) {
            char m[48];
            snprintf(m, sizeof(m), "%s", meanings[i]);
            while (strlen(m) > 3 && _canvas.measureStringWidth(m, SerifZh24) > 200) {
                size_t l = strlen(m) - 1;
                while (l > 0 && ((unsigned char)m[l] & 0xC0) == 0x80) l--;
                m[l] = '\0';
            }
            int w = _canvas.measureStringWidth(m, SerifZh24);
            _canvas.drawString(UI_WIDTH - MARGIN - w, y + 8, m, SerifZh24, true);
        }
        y += 54;
        drawDashedLine(MARGIN, y - 8, UI_WIDTH - 2 * MARGIN);
    }
    if (n > show) {
        snprintf(buf, sizeof(buf), "还有 %d 个，按中键一个个看", n - show);
        _canvas.drawString(MARGIN + 2, y + 4, buf, Font20, true);
        y += 32;
    }
    if (n_review > 0) {
        snprintf(buf, sizeof(buf), "还有 %d 个拿不准，%s", n_review, n > 0 ? "看完再选" : "要你选一下");
        _canvas.drawString(MARGIN + 2, y + 8, buf, Font20, true);
        y += 32;
    }
    if (n_unclear > 0) {
        snprintf(buf, sizeof(buf), "%d 个没听清，已经删掉了", n_unclear);
        _canvas.drawString(MARGIN + 2, y + 8, buf, Font20, true);
    }
    if (n > 0 || n_review > 0) {
        _canvas.fillRoundRect(MARGIN, 600, UI_WIDTH - 2 * MARGIN, 56, 28, true);
        _canvas.drawStringCentered(614, n > 0 ? "● 一个个看" : "● 去选", Font24, false);
    }
    drawKeyBar("", "", "长按中键 回去");
}
