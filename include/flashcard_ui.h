#ifndef FLASHCARD_UI_H
#define FLASHCARD_UI_H

#include "canvas_480x800.h"
#include "spell_types.h"
#include "settings_menu.h"
#include "dict_lookup.h"

/**
 * @file flashcard_ui.h
 * @brief 墨词 InkWords: 480x800 墨水屏单词卡界面
 */

class FlashcardUI {
public:
    FlashcardUI(Canvas480x800& canvas)
        : _canvas(canvas), _battery_percent(100), _charging(false), _dir(DIR_EN_TO_ZH), _clock_warning(false) {
        setDeckLabel("");
    }

    // 状态栏左上角的词库标签, 如 "SPBCN R1"
    void setDeckLabel(const char* label);

    // 背卡方向: 英→中 正面显示英文+音标; 中→英 正面显示中文释义, 听发音回想拼写
    void setDirection(review_dir_t dir) { _dir = dir; }

    // 更新电池电量 (0 ~ 100%, 负数表示未知) 与充电状态 (充电中在电池图标内画闪电)
    void setBattery(int percent, bool charging = false) {
        _battery_percent = percent;
        _charging = charging;
    }

    // 渲染卡片正面 (英文单词、音标、分类标签、Leitner当前盒进度、翻面操作提示)
    void renderFront(const WordCard& card, const CardProgress& prog, int card_idx, int total_cards);

    // 渲染卡片背面 (揭晓答案: 英文、音标、中文释义、英文定义、例句、评定操作条)
    void renderBack(const WordCard& card, const CardProgress& prog, int card_idx, int total_cards);

    // 渲染今日完成页: 盒子分布 (box_counts[0] 为未学, [1..5] 为各盒), 以及明天到期的复习卡数 / 可学的新词数
    void renderDone(int total_cards, const int box_counts[8], int tomorrow_due, int tomorrow_new);

    // RTC 未对时: 页面底部提示在设置里设时间
    void setClockWarning(bool on) { _clock_warning = on; }

    // 渲染设置菜单 (音量 / 背卡方向 / 切卡自动发音 / 退出)
    void renderMenu(const SettingsMenu& menu);

    // 渲染关机页 (断电后墨水屏保留此画面)
    void renderPowerOff();
    // 关机页卡片显示指定单词 (en 为空时显示默认的 spell); box: 1~5
    void renderPowerOff(const char* en, const char* ipa, int box);

    // 渲染错误页 (如未检测到 TF 卡 / 词库读取失败), detail 自动换行
    void renderError(const char* title, const char* detail);

    // ---- 查单词 (lookup_ui.cpp) ----
    // 首页: 怎么说; wifi_ok 为 false 时提示还没连网
    void renderLookupHome(bool wifi_ok, int pending = 0);
    // 录音中: 剩余秒数
    void renderLookupListening(int seconds_left);
    // 等待中 (连网 / 识别), title 如 "识别中"
    void renderLookupBusy(const char* title, const char* detail);
    // 候选词列表: heard 为识别到的文字; words/hints 各 n 个 (hint 为简短中文), sel 为当前选中
    void renderLookupCandidates(const char* heard, const char* const* words, const char* const* hints, int n, int sel,
                                const char* label = "听到", const char* foot1 = nullptr, const char* foot2 = nullptr);
    // 查词结果: form_of 非空表示查的是变形 (如 went 是 go 的变形); status 为底部按钮文字
    void renderLookupResult(const DictEntry& e, const char* form_of, const char* status);
    // 提示页 (没听清 / 没连网 / 没找到); detail 用 '\n' 分行
    void renderLookupMessage(const char* title, const char* detail);
    // 没网时转盘拼字母: typed 已拼好的字母, cur 转盘当前字母, words/hints 以 typed 开头的常用词
    void renderLookupSpell(const char* typed, char cur, const char* const* words, const char* const* hints, int n,
                           bool offline);

private:
    Canvas480x800& _canvas;
    int            _battery_percent;
    bool           _charging;
    review_dir_t   _dir;
    char           _deck_label[20];
    bool           _clock_warning;

    // 页面最底部一行: 平时是操作提示, 未对时时换成对时提示
    void drawFooter(int y, const char* normal);

    void drawHeader(const char* deck_id, int box, int card_idx, int total_cards);
    void drawBattery(int x, int y, int percent, bool charging);
    void drawMiniBoxProgress(int x, int y, int active_box);
    void drawSpeakerIcon(int x, int y);
    void drawOutlineButton(int x, int y, int w, int h, int r, int thickness);
    void drawVolumeBar(int x, int y, int volume);
    void drawDateTimeValue(const SettingsMenu& menu, int right, int y);
    void drawHeadline(const char* text, int y, bool large = false);
    void drawTiltedCard(int cx, int cy, int w, int h, float degrees);
    void drawLookupHeader();
    void drawMicIcon(int cx, int cy, bool filled);
};

#endif // FLASHCARD_UI_H
