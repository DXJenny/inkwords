#ifndef FLASHCARD_UI_H
#define FLASHCARD_UI_H

#include <stdio.h>
#include "canvas_480x800.h"
#include "spell_types.h"
#include "settings_menu.h"
#include "dict_lookup.h"

/**
 * @file flashcard_ui.h
 * @brief 汇记于欣 Huixin Cards: 480x800 墨水屏界面 (书页风: 衬线大字 + 留白, 底部统一按键栏)
 */

// 背完页要显示的内容
struct DonePageInfo {
    const char* title;        // 如 "搞定！"; 今天本来就没有要背的词时由 nothing_today 决定标题
    bool        nothing_today;
    int         today_count;  // 今天背了几个
    int         tomorrow_due;
    int         tomorrow_new;
    const char* quote;        // 抽到的一句话 (可为空)
    uint8_t     week_mask;    // 本周哪几天背过: bit0 = 周一 ... bit6 = 周日
    int         today_wd;     // 今天星期几: 0 = 周一; -1 表示时钟无效 (不画本周打卡)
    int         week_days;    // 本周背了几天
    const char* streak_note;  // 右侧小字, 如 "再坚持 2 天到 30 天" (可为空)
    int         seen;           // 已经认识 (学过) 的词数
    int         total;          // 词库总词数
    int         promoted_today; // 今天升了盒的词数
    int         mastered_today; // 今天升到 "掌握" 的词数
    bool        more_new;       // 还有没学过的词: "再学 5 个"; 没有了: "再背 5 个" (提前复习)
};

// 结束页往下翻的 "我的进度" 页
struct ProgressPageInfo {
    int         seen, total, mastered;
    int         reviewed_today;    // 今天过了几个词 (不算重来)
    int         promoted_today;
    int         relearn_total;     // 今天没记住的词数
    int         relearn_fixed;     // 其中重来后想起来的
    const char* conquered[4];      // 以前没记住、今天一次就记住的词 (最多 4 个)
    int         n_conquered;
    struct Cat { const char* name; int seen, total; } cats[5];  // 每一批词 (按分类), 最近的在前
    int         n_cats;
};

// 开机问候
enum GreetIcon { GREET_NONE, GREET_SUN, GREET_MOON };
struct GreetingInfo {
    GreetIcon   icon;
    const char* small;  // 上面一行小字, 如 "早呀，"
    const char* big;    // 大字, 如 "汇欣"
    const char* line1;
    const char* line2;
    const char* chip;   // 黑底小标签, 如 "连续第 5 天见面啦" (可为空)
};

class FlashcardUI {
public:
    FlashcardUI(Canvas480x800& canvas)
        : _canvas(canvas), _battery_percent(100), _charging(false), _dir(DIR_EN_TO_ZH), _clock_warning(false) {
        setDeckLabel("");
    }

    // 状态栏左上角的词库名, 如 "来自练习"
    void setDeckLabel(const char* label);

    // 背卡方向: 英→中 正面显示英文+音标; 中→英 正面显示中文释义, 听发音回想拼写
    void setDirection(review_dir_t dir) { _dir = dir; }

    // 更新电池电量 (0 ~ 100%, 负数表示未知) 与充电状态
    void setBattery(int percent, bool charging = false) {
        _battery_percent = percent;
        _charging = charging;
    }

    // RTC 未对时: 页面底部提示在设置里设时间
    void setClockWarning(bool on) { _clock_warning = on; }

    // 当天没记住、重来的第几次 (0 = 正常的一张); 卡片左上角显示 "再来一次"
    void setRepeat(int n) { _repeat = n; }

    // 毕业考: 第 6 盒到期的词, 正面改成 "看中文 + 例句填空, 想英文", 左上角标 "毕业考"
    void setExam(bool on) { _exam = on; }

    // "再练今天的": 只练不评分, 左上角标 "练习"
    void setPractice(bool on) { _practice = on; }

    // 第一次见的新词: 左上角标 "新词", 正面右键改成 "▼ 早就认识"
    void setNewWord(bool on) { _new_word = on; }

    // 设置页光标在 "每日新词" 时, 列表下方显示的两行预测 (空串不显示)
    void setMenuForecast(const char* line1, const char* line2) {
        snprintf(_fc1, sizeof(_fc1), "%s", line1 ? line1 : "");
        snprintf(_fc2, sizeof(_fc2), "%s", line2 ? line2 : "");
    }

    // 结束页往下翻: 我的进度
    void renderProgress(const ProgressPageInfo& info);

    // ---- 背单词 ----
    void renderFront(const WordCard& card, const CardProgress& prog, int card_idx, int total_cards);
    void renderBack(const WordCard& card, const CardProgress& prog, int card_idx, int total_cards);
    // 背完页: 升级圆点 (box_counts[0] 未学, [1..6] 各盒, [7] 已掌握) + 抽一句 + 本周打卡
    void renderDone(const int box_counts[8], const DonePageInfo& info);
    // 累计天数里程碑: days 如 30; title 如 "一个月啦！"; lines 最多 3 行
    void renderMilestone(int days, const char* title, const char* line1, const char* line2, const char* line3);

    // ---- 开关机与系统页 ----
    void renderGreeting(const GreetingInfo& g);
    // 关机页: 一个单词 + 音标 + 英文例句 (不写中文, 留给她自己回想); en 为空时只显示署名
    void renderPowerOff(const char* en, const char* ipa, const char* example);
    void renderLowBattery();
    void renderError(const char* title, const char* detail);
    void renderMenu(const SettingsMenu& menu);

    // ---- 查单词 (lookup_ui.cpp) ----
    void renderLookupHome(bool wifi_ok, int pending);
    void renderLookupListening();
    // 等待中 (打开词典 / 连网 / 识别)
    void renderLookupBusy(const char* title, const char* detail);
    // 选词: words/hints 各 n 个, 后面跟 n_extra 个文字选项 (如 "都不是，重新说"), sel 为当前选中 (0 .. n+n_extra-1)
    // badge 非空时在标题上方显示 (如 "外面记下的 · 1/2")
    void renderLookupCandidates(const char* const* words, const char* const* hints, int n, const char* const* extras,
                                int n_extra, int sel, const char* badge);
    // 查词结果: form_of 非空表示查的是变形 (went → go); badge 如 "外面记下的 · 1/3";
    // status 为按钮文字 (空则不画); filled 为 true 时按钮实心 (可以按); keys 为底部三格
    void renderLookupResult(const DictEntry& e, const char* form_of, const char* badge, const char* status,
                            bool filled, const char* key_left, const char* key_mid, const char* key_right);
    // 提示页: detail 用 '\n' 分行; key_left / key_right 为底部按键栏左右两格
    void renderLookupMessage(const char* title, const char* detail, const char* key_left, const char* key_right);
    // 回家查好了: 词 + 一个主要意思; n_review 为还要她选的个数
    void renderLookupSummary(const char* const* words, const char* const* meanings, int n, int n_review,
                             int n_unclear);

private:
    Canvas480x800& _canvas;
    int            _battery_percent;
    bool           _charging;
    review_dir_t   _dir;
    char           _deck_label[20];
    bool           _clock_warning;
    int _repeat = 0;
    bool _exam = false;
    bool _practice = false;
    bool _new_word = false;
    char _fc1[96] = "";
    char _fc2[96] = "";

    // 底部按键栏: 三格对应拨轮 上 / 按 / 下; left 以 "@" 开头时在前面画小喇叭 (发音键)
    void drawKeyBar(const char* left, const char* mid, const char* right);
    void drawCardHeader(int box, int card_idx, int total_cards);
    void drawLookupHeader();
    void drawBrandFooter();
    void drawSpeakerIcon(int x, int y);
    void drawMicIcon(int cx, int cy, bool filled, int scale_pct);
    void drawStar(int cx, int cy, int r);
    void drawShortRule(int x, int y);
    void drawDashedLine(int x, int y, int w);
    void drawSenses(const char* zh, int x, int y, int max_y, bool allow_big, int* out_y);
    void drawWordHeadline(const char* word, int x, int y, int max_w, int* out_y);
    void drawDateTimeValue(const SettingsMenu& menu, int right, int y);
};

#endif // FLASHCARD_UI_H
