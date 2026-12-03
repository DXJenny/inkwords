#include "flashcard_ui.h"
#include <stdio.h>
#include <string.h>

// 查单词的各个页面. 汉字用 Font24 / Font48 (Font48 缺字时退回 Font24), 拉丁字母可用 Font32 / Font64

static bool covers(const char* text, const FontDef& font) {
    const char* p = text;
    while (*p) {
        if (!font_find_glyph(font, Canvas480x800::nextUtf8Char(p))) return false;
    }
    return true;
}

// 居中标题: 优先 big, 缺字或放不下时退回 small
static void centeredFit(Canvas480x800& cv, int y, const char* text, const FontDef& big, const FontDef& small,
                        int max_w = UI_WIDTH - 48) {
    if (covers(text, big) && cv.measureStringWidth(text, big) <= max_w) cv.drawStringCentered(y, text, big, true);
    else cv.drawStringCentered(y + (big.height - small.height) / 2, text, small, true);
}

void FlashcardUI::drawLookupHeader() {
    const char* label = " 查单词 ";
    int w = _canvas.measureStringWidth(label, Font16);
    _canvas.fillRoundRect(16, 12, w + 10, 22, 11, true);
    _canvas.drawString(21, 15, label, Font16, false);
    int bat = _battery_percent > 100 ? 100 : _battery_percent;
    char bat_buf[16];
    if (bat < 0) { snprintf(bat_buf, sizeof(bat_buf), "--%%"); bat = 0; }
    else snprintf(bat_buf, sizeof(bat_buf), "%d%%", bat);
    int bw = _canvas.measureStringWidth(bat_buf, Font16);
    int icon_x = UI_WIDTH - 16 - 24;
    _canvas.drawString(icon_x - 6 - bw, 15, bat_buf, Font16, true);
    drawBattery(icon_x, 17, bat, _charging);
    _canvas.drawFastHLine(16, 42, UI_WIDTH - 32, true);
}

// 麦克风图标: 圆 (半径 64) 里一个话筒
void FlashcardUI::drawMicIcon(int cx, int cy, bool filled) {
    const bool ink = !filled;  // 实心圆里画白色话筒
    if (filled) {
        _canvas.fillRoundRect(cx - 64, cy - 64, 128, 128, 64, true);
    } else {
        _canvas.drawRoundRect(cx - 64, cy - 64, 128, 128, 64, true);
        _canvas.drawRoundRect(cx - 63, cy - 63, 126, 126, 63, true);
    }
    _canvas.fillRoundRect(cx - 14, cy - 40, 28, 50, 14, ink);  // 话筒头
    for (int t = 0; t < 3; t++) {  // 托架: U 形
        _canvas.drawFastVLine(cx - 24 - t, cy - 6, 14, ink);
        _canvas.drawFastVLine(cx + 24 + t, cy - 6, 14, ink);
    }
    for (int t = 0; t < 3; t++) _canvas.drawRoundRect(cx - 26 + t, cy - 10 + t, 52 - 2 * t, 34 - 2 * t, 18, ink);
    _canvas.fillRect(cx - 27, cy - 12, 54, 14, !ink);   // 去掉 U 形上半
    _canvas.fillRoundRect(cx - 14, cy - 40, 28, 50, 14, ink);
    _canvas.fillRect(cx - 2, cy + 24, 5, 14, ink);       // 立杆
    _canvas.fillRect(cx - 16, cy + 37, 33, 5, ink);      // 底座
}

void FlashcardUI::renderLookupHome(bool wifi_ok, int pending) {
    _canvas.clear(true);
    drawLookupHeader();
    drawMicIcon(UI_WIDTH / 2, 190, false);
    centeredFit(_canvas, 300, "按 BOOT 键  说出单词", Font48, Font24);
    _canvas.drawStringCentered(370, "说完再按一下 BOOT", Font24, true);

    // 念字母示例
    drawOutlineButton(48, 440, UI_WIDTH - 96, 150, 18, 2);
    _canvas.drawStringCentered(462, "不会读的词, 就一个一个念字母", Font24, true);
    _canvas.drawStringCentered(512, "W - O - N - D - E - R", Font32, true);
    _canvas.drawDottedHLine(80, 560, UI_WIDTH - 160, 5, true);

    if (wifi_ok) {
        _canvas.drawStringCentered(620, "Wi-Fi 已连接", Font24, true);
    } else {
        _canvas.drawStringCentered(606, "现在没有网 · 说的词会先记下来", Font24, true);
        char pb[64];
        if (pending > 0) snprintf(pb, sizeof(pb), "已记下 %d 个 · 回家连上 Wi-Fi 自动查", pending);
        else snprintf(pb, sizeof(pb), "回家连上 Wi-Fi 后自动帮你查");
        _canvas.drawStringCentered(644, pb, Font24, true);
    }
    _canvas.drawFastHLine(16, 712, UI_WIDTH - 32, true);
    _canvas.drawStringCentered(730, "长按中键  回到背单词", Font24, true);
}

void FlashcardUI::renderLookupListening(int seconds_left) {
    _canvas.clear(true);
    drawLookupHeader();
    drawMicIcon(UI_WIDTH / 2, 230, true);
    centeredFit(_canvas, 350, "正在听...", Font48, Font24);
    _canvas.drawStringCentered(420, "说完按一下 BOOT 结束", Font24, true);
    // 剩余时间: 一格一秒
    const int segs = 6, sw = 40, gap = 10;
    int x0 = (UI_WIDTH - (segs * sw + (segs - 1) * gap)) / 2;
    for (int i = 0; i < segs; i++) {
        if (i < seconds_left) _canvas.fillRoundRect(x0 + i * (sw + gap), 490, sw, 12, 6, true);
        else _canvas.drawRoundRect(x0 + i * (sw + gap), 490, sw, 12, 6, true);
    }
    _canvas.drawFastHLine(16, 712, UI_WIDTH - 32, true);
    _canvas.drawStringCentered(730, "长按中键  回到背单词", Font24, true);
}

void FlashcardUI::renderLookupBusy(const char* title, const char* detail) {
    _canvas.clear(true);
    drawLookupHeader();
    // 三个点表示等待
    for (int i = 0; i < 3; i++) _canvas.fillRoundRect(UI_WIDTH / 2 - 50 + i * 40, 250, 20, 20, 10, true);
    centeredFit(_canvas, 330, title, Font48, Font24);
    if (detail && *detail) _canvas.drawStringCentered(400, detail, Font24, true);
}

void FlashcardUI::renderLookupCandidates(const char* heard, const char* const* words, const char* const* hints, int n,
                                         int sel, const char* label, const char* foot1, const char* foot2) {
    _canvas.clear(true);
    drawLookupHeader();
    char buf[96];
    snprintf(buf, sizeof(buf), "%s: %s", label ? label : "听到", heard ? heard : "");
    _canvas.drawStringCentered(64, buf, Font24, true);
    _canvas.drawDottedHLine(34, 106, UI_WIDTH - 68, 5, true);

    const int row_h = 96, top = 126;
    for (int i = 0; i < n; i++) {
        int y = top + i * row_h;
        bool on = i == sel;
        if (on) _canvas.fillRoundRect(24, y, UI_WIDTH - 48, row_h - 12, 14, true);
        else _canvas.drawRoundRect(24, y, UI_WIDTH - 48, row_h - 12, 14, true);
        const FontDef& wf = covers(words[i], Font32) && _canvas.measureStringWidth(words[i], Font32) <= UI_WIDTH - 96
                                ? Font32 : Font24;
        _canvas.drawString(44, y + 8, words[i], wf, !on);
        if (hints && hints[i] && *hints[i]) {
            char h[64];
            snprintf(h, sizeof(h), "%s", hints[i]);
            // 一行放不下就截短
            while (strlen(h) > 3 && _canvas.measureStringWidth(h, Font24) > UI_WIDTH - 96) {
                size_t l = strlen(h) - 1;
                while (l > 0 && ((unsigned char)h[l] & 0xC0) == 0x80) l--;
                h[l] = '\0';
            }
            _canvas.drawString(44, y + 50, h, Font24, !on);
        }
    }
    _canvas.drawFastHLine(16, 712, UI_WIDTH - 32, true);
    _canvas.drawStringCentered(722, foot1 ? foot1 : "上下拨 选择 · 中键 查看", Font24, true);
    _canvas.drawStringCentered(756, foot2 ? foot2 : "BOOT 重说 · 长按中键 回去背词", Font24, true);
}

void FlashcardUI::renderLookupResult(const DictEntry& e, const char* form_of, const char* status) {
    _canvas.clear(true);
    drawLookupHeader();
    _canvas.drawRoundRect(16, 54, UI_WIDTH - 32, 560, 16, true);
    _canvas.drawRoundRect(17, 55, UI_WIDTH - 34, 558, 15, true);

    int y = 76;
    if (form_of && *form_of) {
        char note[96];
        snprintf(note, sizeof(note), " %s 是 %s 的变形 ", form_of, e.word);
        int w = _canvas.measureStringWidth(note, Font16);
        _canvas.drawRoundRect((UI_WIDTH - w - 10) / 2, y, w + 10, 24, 12, true);
        _canvas.drawStringCentered(y + 4, note, Font16, true);
    }
    y = 120;
    drawHeadline(e.word, y + 40, true);
    if (e.ipa[0]) {
        const FontDef& pf =
            covers(e.ipa, Font32) && _canvas.measureStringWidth(e.ipa, Font32) <= UI_WIDTH - 68 ? Font32 : Font24;
        _canvas.drawStringCentered(y + 116, e.ipa, pf, true);
    }
    _canvas.drawDottedHLine(34, y + 166, UI_WIDTH - 68, 5, true);

    y += 184;
    _canvas.drawString(34, y, "◆ 中文释义", Font24, true);
    y = _canvas.drawStringWrapped(34, y + 34, UI_WIDTH - 68, 6, e.zh, Font24, true, y + 34 + 4 * 30) + 14;
    if (e.ex_en[0] && y < 500) {
        // 有例句就显示例句 (英文 + 中文), 没有才显示英文释义
        _canvas.drawString(34, y, "◆ 例句", Font24, true);
        y = _canvas.drawStringWrapped(34, y + 34, UI_WIDTH - 68, 4, e.ex_en, Font24, true, 560) + 6;
        if (e.ex_zh[0] && y < 580) _canvas.drawStringWrapped(34, y, UI_WIDTH - 68, 4, e.ex_zh, Font24, true, 600);
    } else if (e.def[0] && y < 520) {
        _canvas.drawString(34, y, "◆ English", Font24, true);
        _canvas.drawStringWrapped(34, y + 34, UI_WIDTH - 68, 4, e.def, Font20, true, 600);
    }

    drawOutlineButton(60, 632, UI_WIDTH - 120, 56, 28, 2);
    _canvas.drawStringCentered(648, status ? status : "", Font24, true);
    _canvas.drawStringCentered(730, "BOOT 再查一个 · 长按中键 回去背词", Font24, true);
}

void FlashcardUI::renderLookupMessage(const char* title, const char* detail) {
    _canvas.clear(true);
    drawLookupHeader();
    centeredFit(_canvas, 260, title, Font48, Font24);
    _canvas.drawDottedHLine(170, 340, UI_WIDTH - 340, 5, true);
    // detail 用 '\n' 分行, 每行居中
    if (detail && *detail) {
        char line[96];
        int y = 372;
        const char* p = detail;
        while (*p && y < 640) {
            const char* e = strchr(p, '\n');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (l >= sizeof(line)) l = sizeof(line) - 1;
            memcpy(line, p, l);
            line[l] = '\0';
            _canvas.drawStringCentered(y, line, Font24, true);
            y += 40;
            p += l + (e ? 1 : 0);
        }
    }
    _canvas.drawFastHLine(16, 712, UI_WIDTH - 32, true);
    _canvas.drawStringCentered(730, "BOOT 再说一次 · 长按中键 回去背词", Font24, true);
}

void FlashcardUI::renderLookupSpell(const char* typed, char cur, const char* const* words, const char* const* hints,
                                    int n, bool offline) {
    _canvas.clear(true);
    drawLookupHeader();
    _canvas.drawStringCentered(58, offline ? "没有网 · 用转盘拼字母" : "转盘拼字母", Font24, true);

    // 已拼的字母 + 光标
    char shown[64];
    size_t tl = strlen(typed);
    size_t k = 0;
    for (size_t i = 0; i < tl && k + 3 < sizeof(shown); i++) {
        shown[k++] = (char)(typed[i] - 32 * (typed[i] >= 'a' && typed[i] <= 'z'));
        shown[k++] = ' ';
    }
    shown[k++] = '_';
    shown[k] = '\0';
    _canvas.drawRoundRect(24, 100, UI_WIDTH - 48, 92, 16, true);
    _canvas.drawRoundRect(25, 101, UI_WIDTH - 50, 90, 15, true);
    const FontDef& tf = _canvas.measureStringWidth(shown, Font64) <= UI_WIDTH - 80 ? Font64 : Font32;
    _canvas.drawStringCentered(146 - tf.height / 2, shown, tf, true);

    // 字母转盘: 当前字母放大反白, 两边各 3 个
    const int cy = 214, cell = 58, big = 92;
    int cx = UI_WIDTH / 2;
    _canvas.fillRoundRect(cx - big / 2, cy, big, big, 18, true);
    char one[2] = {(char)(cur - 32 * (cur >= 'a' && cur <= 'z')), 0};
    _canvas.drawString(cx - _canvas.measureStringWidth(one, Font64) / 2, cy + (big - Font64.height) / 2, one, Font64,
                       false);
    for (int s = 1; s <= 3; s++) {
        for (int dir = -1; dir <= 1; dir += 2) {
            int idx = ((cur - 'a') + dir * s + 26) % 26;
            char c[2] = {(char)('A' + idx), 0};
            int x = cx + dir * (big / 2 + 8 + (s - 1) * (cell + 4) + cell / 2);
            const FontDef& f = s == 1 ? Font32 : Font24;
            _canvas.drawString(x - _canvas.measureStringWidth(c, f) / 2, cy + (big - f.height) / 2, c, f, true);
        }
    }
    // 上下小三角: 表示拨轮可转
    int tx[3] = {cx - 10, cx + 10, cx}, ty1[3] = {cy - 4, cy - 4, cy - 14}, ty2[3] = {cy + big + 4, cy + big + 4, cy + big + 14};
    (void)ty1;
    _canvas.fillPolygon(tx, ty2, 3, true);

    // 候选词
    int y = 336;
    _canvas.drawString(34, y, n > 0 ? "◆ 可能是" : "◆ 再多拼几个字母", Font24, true);
    _canvas.drawDottedHLine(34, y + 34, UI_WIDTH - 68, 5, true);
    y += 46;
    for (int i = 0; i < n && y < 640; i++) {
        _canvas.drawString(40, y, words[i], Font32, true);
        int ww = _canvas.measureStringWidth(words[i], Font32);
        if (hints && hints[i] && *hints[i]) {
            char h[64];
            snprintf(h, sizeof(h), "%s", hints[i]);
            int room = UI_WIDTH - 40 - ww - 20 - 34;
            while (strlen(h) > 3 && _canvas.measureStringWidth(h, Font24) > room) {
                size_t l = strlen(h) - 1;
                while (l > 0 && ((unsigned char)h[l] & 0xC0) == 0x80) l--;
                h[l] = '\0';
            }
            _canvas.drawString(40 + ww + 20, y + 6, h, Font24, true);
        }
        y += 52;
    }

    _canvas.drawFastHLine(16, 676, UI_WIDTH - 32, true);
    _canvas.drawStringCentered(688, "上下拨 换字母 · 按中键 加上这个字母", Font24, true);
    _canvas.drawStringCentered(722, "BOOT 删一个 · 长按中键 去选词", Font24, true);
    _canvas.drawStringCentered(756, offline ? "有网时还是可以用说的" : "", Font16, true);
}
