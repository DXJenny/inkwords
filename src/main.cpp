#include <Arduino.h>
#include <esp_log.h>
#include "board_config.h"
#include "spell_types.h"
#include "axp2101_power.h"
#include "audio_es8311.h"
#include "word_player.h"
#include "settings_menu.h"
#include "settings_store.h"
#include "power_policy.h"
#include <esp_sleep.h>
#include <driver/gpio.h>
#include "epd_3in97.h"
#include "input_dial.h"
#include "canvas_480x800.h"
#include "flashcard_ui.h"
#include "sdcard_bsp.h"
#include <soc/usb_serial_jtag_struct.h>
#include "deck_loader.h"
#include "serial_fs.h"
#include "review_input.h"
#include "rtc_pcf85063.h"
#include "leitner.h"
#include "device_log.h"
#include "dict_lookup.h"
#include "lookup_config.h"
#include "lookup_deck.h"
#include "asr_client.h"
#include "study_log.h"
#include "study_day.h"
#include <stdio.h>
#include <esp_heap_caps.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

static const char* TAG = "SPELL_MAIN";


// 状态与数据模型: 词库从 TF 卡加载到 PSRAM
static Deck s_deck;
static CardProgress* s_progress = nullptr;   // 按 s_deck.cards 下标, 加载词库时从全局进度表取
// 全局进度表: 按单词在各词库间共享, 连同当日状态 (学习日, 今日新词数) 存于 userdata/progress.json
#define PROGRESS_PATH SPELL_ROOT_DIR "/userdata/progress.json"
#define PROGRESS_MAX_WORDS 8192
static ProgressStore s_store = {nullptr, 0, 0, {0, 0}};
static StudyState& s_state = s_store.state;
static int* s_candidates = nullptr;          // 当前分类下的卡片下标
static int s_cand_count = 0;
static int* s_queue = nullptr;               // 本轮要过的卡片下标 (到期 + 新词, 或"再过一遍全部")
static int s_total = 0;                      // 本轮张数
static int s_current_index = 0;              // s_queue 中的位置
static int s_queue_cap = 0;                  // s_queue / s_qrep 的容量 (错的词会插回队列, 比卡片数大)
static uint8_t* s_qrep = nullptr;            // 与 s_queue 对应: 0 = 今天第一次见, n = 没记住后的第 n 次重来
static uint8_t* s_retry = nullptr;           // 按卡片下标: 今天已重来几次
#define RELEARN_GAP 5                         // 没记住的词隔几张再出现
#define RELEARN_MAX 3                         // 一个词一天最多重来几次
#define AUTO_OFF_MS (10UL * 60UL * 1000UL)    // 用电池时 10 分钟没操作自动关机
#define MORE_WORDS 5                          // 完成页 "再学 5 个"
#define FORECAST_PASS_RATE 0.7f               // 设置页预测用的第一次答对率 (按日志约 70%)
#define FORECAST_SEC_PER_CARD 12              // 预测用: 平均一张卡几秒
static bool s_practice = false;              // "再练今天的": 只练不评分

// 今天的收获 (完成页 / 我的进度页用), 存在 userdata/today.txt, 关机再开同一天还在
struct TodayStats {
    int32_t day;
    int     reviewed, promoted, mastered, relearn_total, relearn_fixed;
    char    conquered[4][48];
    int     n_conquered;
};
static TodayStats s_ts = {};
#define TODAY_STATS_PATH SPELL_ROOT_DIR "/userdata/today.txt"
static char s_last_en[48] = "";              // 最后评过分的单词, 关机页显示
static char s_last_ipa[48] = "";
static uint8_t s_last_box = 0;
static int32_t s_today = 0;                  // 当前学习日 (RTC 无效时沿用上次的)
static bool s_rtc_valid = false;
static bool s_day_pending = false;           // 已换天, 评完当前这张再换成新一天的队列
static char s_error_title[32];
static char s_error_detail[160];
static ui_view_state_t s_view_state = VIEW_CARD_FRONT;

// 背过单词的日子: 本周打卡 / 连续天数 / 里程碑 (userdata/study_log.txt)
#define STUDY_LOG_PATH SPELL_ROOT_DIR "/userdata/study_log.txt"
static StudyLog s_log;
// 背完页: 进完成页时抽好标题和一句话, 之后重画 (电量变化等) 保持不变
static const char* s_done_title = nullptr;
static char s_done_quote[160] = "";
static int s_round_count = 0;         // 这一轮背了几个 (0 表示今天本来就没有要背的)
static int s_milestone_idx = -1;      // 正在庆祝的里程碑
// 连续局刷达到该次数后执行一次全刷消除残影
#define FULL_REFRESH_EVERY 30
static uint32_t s_partial_count = 0;

// 用户设置与设置菜单 (长按 BOOT 打开, 退出时保存到 NVS)
static UserSettings s_settings;
static SettingsMenu s_menu;
static ui_view_state_t s_menu_return_state = VIEW_CARD_FRONT;

// 无操作超过该时长后墨水屏进入深度休眠 (画面保持, 下次刷新自动唤醒)
#define EPD_IDLE_SLEEP_MS 60000
static uint32_t s_last_activity_ms = 0;

// 定期检查电量与充电状态, 有变化才刷新屏幕
#define POWER_POLL_MS 60000
static uint32_t s_last_power_poll_ms = 0;
static bool s_usb_powered = false;   // 随电量轮询更新, 决定是否允许浅睡眠
static int  s_shown_battery = -1;
static bool s_shown_charging = false;

// 硬件与画布实例
static Epd3in97& s_epd = Epd3in97::getInstance();
static Axp2101Power& s_pmic = Axp2101Power::getInstance();
static InputDial& s_dial = InputDial::getInstance();
static AudioEs8311& s_audio = AudioEs8311::getInstance();
static WordPlayer& s_player = WordPlayer::getInstance();
static Canvas480x800* s_canvas = nullptr;
static FlashcardUI* s_ui = nullptr;

static const WordCard& currentCard() { return s_deck.cards[s_queue[s_current_index]]; }
static CardProgress& currentProgress() { return s_progress[s_queue[s_current_index]]; }

static void speakCurrentWord() {
    if (s_total == 0) return;
    if (!s_player.play(currentCard().audio)) {
        Serial.printf("  无发音音频: %s\n", currentCard().en);
    }
}

// 切到新卡正面时按设置自动发音 (先发起播放, 与刷屏并行)
static void autoSpeakNewCard() {
    if (s_settings.auto_speak && s_view_state == VIEW_CARD_FRONT) {
        speakCurrentWord();
    }
}

static void syncBatteryToUi() {
    s_shown_battery = s_pmic.getBatteryPercent();
    s_shown_charging = s_pmic.isCharging();
    s_ui->setBattery(s_shown_battery, s_shown_charging);
}

// 明天能学的新词数: 受每日额度限制
static int newWordsFor(int unseen) {
    int limit = s_settings.new_per_day;
    if (limit == NEW_PER_DAY_REVIEW_ONLY) return 0;
    return (limit == NEW_PER_DAY_UNLIMITED || unseen < limit) ? unseen : limit;
}

static void lookupRender();  // 查单词页面, 见下方 "查单词" 一节
static void lookupBootCheck();  // 开机时把外面记下的词查掉
static void bootClockSync();    // 开机时钟无效时联网对时
static bool syncClockFromNetwork(int utc_offset);  // 连上 Wi-Fi 后联网对时
static void renderDonePage(const int* box_counts);
static void renderMilestonePage();
static void renderProgressPage();
static void updateMenuForecast();
static void enterDoneState(bool allow_milestone);

// 重新绘制并刷新屏幕
static void updateDisplay(bool force_full_refresh = false) {
    if (!s_ui) return;

    // 同步电池电量、充电状态与背卡方向
    syncBatteryToUi();
    s_ui->setDirection(s_settings.dir);
    s_ui->setClockWarning(!s_rtc_valid && s_view_state != VIEW_ERROR);

    // 统计各盒子卡片数 ([0] 为未学)
    int box_counts[8];
    study_count_boxes(s_progress, s_candidates, s_cand_count, box_counts);

    // 防御性边界约束
    if (s_current_index < 0) s_current_index = 0;
    if (s_current_index >= s_total) s_current_index = s_total - 1;

    const bool on_card = s_total && (s_view_state == VIEW_CARD_FRONT || s_view_state == VIEW_CARD_BACK);
    const int rep_n = (s_qrep && on_card) ? s_qrep[s_current_index] : 0;
    s_ui->setRepeat(rep_n);
    s_ui->setPractice(on_card && s_practice);
    s_ui->setExam(on_card && !s_practice && rep_n == 0 && currentProgress().box == LEITNER_BOX_COUNT &&
                  currentProgress().seen);
    s_ui->setNewWord(on_card && !s_practice && rep_n == 0 && !currentProgress().seen);
    if (s_view_state == VIEW_ERROR) {
        s_ui->renderError(s_error_title, s_error_detail);
    } else if (s_view_state == VIEW_CARD_FRONT) {
        s_ui->renderFront(currentCard(), currentProgress(), s_current_index, s_total);
    } else if (s_view_state == VIEW_CARD_BACK) {
        s_ui->renderBack(currentCard(), currentProgress(), s_current_index, s_total);
    } else if (s_view_state == VIEW_DONE_STATE) {
        renderDonePage(box_counts);
    } else if (s_view_state == VIEW_MILESTONE) {
        renderMilestonePage();
    } else if (s_view_state == VIEW_PROGRESS) {
        renderProgressPage();
    } else if (s_view_state == VIEW_MENU_MODAL) {
        updateMenuForecast();
        s_ui->renderMenu(s_menu);
    } else if (s_view_state == VIEW_LOOKUP) {
        lookupRender();
    }

    // 周期性全刷消除墨水屏残影 (连续局刷 FULL_REFRESH_EVERY 次后全刷一次，任何全刷都重新计数)
    if (force_full_refresh || s_partial_count >= FULL_REFRESH_EVERY) {
        Serial.printf("[UI] 执行全局全刷消除残影 (此前连续局刷 %lu 次)...\n", s_partial_count);
        s_epd.displayFull();
        s_partial_count = 0;
    } else {
        s_partial_count++;
        Serial.printf("[UI] 执行真正无闪烁局部刷新 (#%lu/%d)...\n", s_partial_count, FULL_REFRESH_EVERY);
        s_epd.displayPart();
    }
}

static void setError(const char* title, const char* detail) {
    copy_utf8(s_error_title, sizeof(s_error_title), title);
    copy_utf8(s_error_detail, sizeof(s_error_detail), detail);
    LOGE("DECK", "%s - %s", title, detail);
}

// manifest.json 中的全部词库 (设置菜单的切换列表)
static DeckEntry s_decks[MAX_DECKS];
static int s_deck_count = 0;

// 当前学习日; RTC 无效 (未对时/电池耗尽) 时沿用进度文件里上次的学习日, 日期不前进
static int32_t readToday() {
    LocalDateTime dt;
    s_rtc_valid = rtc_read(dt);
    return s_rtc_valid ? study_day(datetime_to_epoch(dt)) : s_state.day;
}

// 重建本轮队列并回到第 1 张; review_all 为"再过一遍全部词"
static void rebuildQueue(bool review_all) {
    uint32_t seed = esp_random();
    s_total = review_all ? study_build_all(s_candidates, s_cand_count, seed, s_queue)
                         : study_build_queue(s_progress, s_candidates, s_cand_count, s_today,
                                             s_settings.new_per_day, s_state, seed, s_queue);
    s_current_index = 0;
    s_practice = false;
    if (s_qrep) memset(s_qrep, 0, s_queue_cap);
    if (s_retry) memset(s_retry, 0, s_deck.count);
}

// 没记住: 隔 RELEARN_GAP 张再出现一次 (只是当天补练, 不改盒子); 一天最多 RELEARN_MAX 次
static void scheduleRetry(int card) {
    if (!s_qrep || !s_retry || s_total >= s_queue_cap) return;
    if ((s_retry[card] & 0x7F) >= RELEARN_MAX) {
        LOGI("REV", "%s 今天已重来 %d 次, 明天再见", s_deck.cards[card].en, RELEARN_MAX);
        return;
    }
    int pos = s_current_index + 1 + RELEARN_GAP;
    if (pos > s_total) pos = s_total;
    memmove(s_queue + pos + 1, s_queue + pos, (s_total - pos) * sizeof(int));
    memmove(s_qrep + pos + 1, s_qrep + pos, s_total - pos);
    s_queue[pos] = card;
    s_retry[card] = (s_retry[card] & 0x80) | ((s_retry[card] & 0x7F) + 1);
    s_qrep[pos] = s_retry[card] & 0x7F;
    s_total++;
}

// "早就认识" 不占当日新词名额: 往队尾补一个还没学过、也不在队列里的新词
static void topUpNewWord() {
    if (s_total >= s_queue_cap) return;
    for (int i = 0; i < s_cand_count; i++) {
        const int c = s_candidates[i];
        if (s_progress[c].seen) continue;
        bool queued = false;
        for (int j = s_current_index + 1; j < s_total && !queued; j++) queued = s_queue[j] == c;
        if (queued) continue;
        s_queue[s_total] = c;
        if (s_qrep) s_qrep[s_total] = 0;
        s_total++;
        LOGI("REV", "补一个新词 %s", s_deck.cards[c].en);
        return;
    }
}

// ---- 今天的收获 ----
static void saveTodayStats() {
    char buf[320];
    int n = snprintf(buf, sizeof(buf), "%ld %d %d %d %d %d\n", (long)s_ts.day, s_ts.reviewed, s_ts.promoted,
                     s_ts.mastered, s_ts.relearn_total, s_ts.relearn_fixed);
    for (int i = 0; i < s_ts.n_conquered && n < (int)sizeof(buf) - 50; i++)
        n += snprintf(buf + n, sizeof(buf) - n, "%s\n", s_ts.conquered[i]);
    if (!sdcard_write_file(TODAY_STATS_PATH, buf, n)) LOGE("DECK", "%s 写入失败", TODAY_STATS_PATH);
}

static void loadTodayStats() {
    memset(&s_ts, 0, sizeof(s_ts));
    size_t len = 0;
    char* txt = sdcard_read_file(TODAY_STATS_PATH, &len);
    if (!txt) return;
    long day = 0;
    int off = 0;
    if (sscanf(txt, "%ld %d %d %d %d %d%n", &day, &s_ts.reviewed, &s_ts.promoted, &s_ts.mastered,
               &s_ts.relearn_total, &s_ts.relearn_fixed, &off) == 6 && day == s_today) {
        s_ts.day = (int32_t)day;
        char* line = strtok(txt + off, "\r\n");
        while (line && s_ts.n_conquered < 4) {
            if (*line) snprintf(s_ts.conquered[s_ts.n_conquered++], 48, "%s", line);
            line = strtok(nullptr, "\r\n");
        }
    } else {
        memset(&s_ts, 0, sizeof(s_ts));
    }
    free(txt);
}

static void todayStatsTouch() {
    if (s_ts.day != s_today) {
        memset(&s_ts, 0, sizeof(s_ts));
        s_ts.day = s_today;
    }
}

// 当天学过的词: 到期日正好是 "今天 + 这一盒的间隔" (今天评过分才会这样)
static bool gradedToday(const CardProgress& p) {
    return p.seen && p.box >= 1 && p.box <= LEITNER_BOX_COUNT && p.due_day == s_today + LEITNER_BOX_DAYS[p.box];
}

// 开始一小轮 (再练今天的 / 再学 5 个): 用给定的卡片列表
static void startMiniRound(int n, bool practice) {
    s_total = n;
    s_current_index = 0;
    s_practice = practice;
    if (s_qrep) memset(s_qrep, 0, s_queue_cap);
    if (s_retry) memset(s_retry, 0, s_deck.count);
}

// 当前卡评分后记入全局进度表并整份写回 TF 卡, 返回耗时 ms
static void writeStore();
static uint32_t saveProgress() {
    uint32_t t0 = millis();
    if (!store_put(s_store, currentCard().en, currentProgress())) {
        LOGE("DECK", "进度表已满 (%d 词), %s 未记录", s_store.capacity, currentCard().en);
    }
    writeStore();
    return millis() - t0;
}

// 全局进度表整份写回 TF 卡
static void writeStore() {
    size_t cap = store_json_capacity(s_store);
    char* buf = (char*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!buf) {
        LOGE("DECK", "内存不足, 进度未写入");
        return;
    }
    size_t n = store_serialize(s_store, buf, cap);
    if (!n || !sdcard_write_file(PROGRESS_PATH, buf, n)) LOGE("DECK", "%s 写入失败", PROGRESS_PATH);
    free(buf);
}

// 开机读入全局进度表; 缺失则从空表开始, 损坏则记日志后从空表开始
static bool loadProgressStore() {
    s_store.items = (WordProgress*)heap_caps_calloc(PROGRESS_MAX_WORDS, sizeof(WordProgress), MALLOC_CAP_SPIRAM);
    if (!s_store.items) return false;
    s_store.capacity = PROGRESS_MAX_WORDS;
    size_t len = 0;
    char* buf = sdcard_read_file(PROGRESS_PATH, &len);
    if (!store_parse(buf, len, s_store) && buf) LOGE("DECK", "%s 损坏, 进度从头开始", PROGRESS_PATH);
    free(buf);
    LOGI("DECK", "进度表: %d 个词, 学习日 %ld, 今日新词 %d", s_store.count, (long)s_state.day, s_state.new_today);
    return true;
}

// 加载 s_decks[idx] 到新 Deck 并读取它的进度, 成功后替换当前词库。
// 失败时当前词库保持不变, 错误写入 title/detail
static bool loadDeckAt(int idx, const char** title, char* detail, size_t detail_len) {
    const DeckEntry& e = s_decks[idx];
    *title = "词库读取失败";
    char path[96], err[96];
    snprintf(path, sizeof(path), SPELL_ROOT_DIR "/decks/%s", e.file);
    size_t len = 0;
    char* buf = sdcard_read_file(path, &len);
    if (!buf) {
        snprintf(detail, detail_len, "decks/%s 缺失或无法读取", e.file);
        return false;
    }
    Deck deck;
    bool ok = deck_parse(buf, len, deck, err, sizeof(err));
    free(buf);
    if (!ok) {
        snprintf(detail, detail_len, "decks/%s: %s", e.file, err);
        return false;
    }
    if (strcmp(e.id, LOOKUP_DECK_ID) != 0) {
        // 查过的词每天混进正在背的词库里 (同一个词不重复)
        size_t ll = 0;
        char* lk = sdcard_read_file(SPELL_ROOT_DIR "/decks/" LOOKUP_DECK_FILE, &ll);
        if (lk) {
            Deck extra;
            char e2[96];
            if (deck_parse(lk, ll, extra, e2, sizeof(e2))) {
                int added = deck_merge(deck, extra);
                LOGI("DECK", "查过的词混进来 %d 个", added);
                deck_free(extra);
            }
            free(lk);
        }
    }
    int* cand = (int*)heap_caps_malloc(deck.count * sizeof(int), MALLOC_CAP_SPIRAM);
    const int qcap = deck.count * (RELEARN_MAX + 1) + 8;
    int* queue = (int*)heap_caps_malloc(qcap * sizeof(int), MALLOC_CAP_SPIRAM);
    uint8_t* qrep = (uint8_t*)heap_caps_calloc(qcap, 1, MALLOC_CAP_SPIRAM);
    uint8_t* retry = (uint8_t*)heap_caps_calloc(deck.count + 1, 1, MALLOC_CAP_SPIRAM);
    CardProgress* progress = (CardProgress*)heap_caps_calloc(deck.count, sizeof(CardProgress), MALLOC_CAP_SPIRAM);
    if (!cand || !queue || !progress || !qrep || !retry) {
        free(cand);
        free(queue);
        free(qrep);
        free(retry);
        free(progress);
        deck_free(deck);
        snprintf(detail, detail_len, "内存不足");
        return false;
    }
    if (strcmp(deck.id, e.id) != 0) {
        LOGW("DECK", "%s 内的 id 为 \"%s\", 与 manifest 的 \"%s\" 不一致", e.file, deck.id, e.id);
    }
    store_load_deck(s_store, deck, progress);

    deck_free(s_deck);
    free(s_candidates);
    free(s_queue);
    free(s_qrep);
    free(s_retry);
    free(s_progress);
    s_deck = deck;
    s_candidates = cand;
    s_queue = queue;
    s_qrep = qrep;
    s_retry = retry;
    s_queue_cap = qcap;
    s_progress = progress;
    int filtered = deck_filter(s_deck, s_settings.cat_filter, s_candidates);
    if (filtered == s_deck.count && strcmp(s_settings.cat_filter, "all") != 0) {
        LOGW("DECK", "分类 %s 无卡片, 显示全部", s_settings.cat_filter);
    }
    s_cand_count = study_unique_words(s_deck, s_candidates, filtered);  // 重复的词只留第一张
    copy_utf8(s_settings.deck_id, sizeof(s_settings.deck_id), e.id);
    s_ui->setDeckLabel(e.label);
    s_today = readToday();
    study_roll_day(s_state, s_today);
    s_day_pending = false;
    rebuildQueue(false);
    LOGI("DECK", "已加载 %s (%s): %d 张, 跳过 %d 张, 分类 %s -> %d 个词; 学习日 %ld, 今日新词 %d, 本轮 %d 张; PSRAM 剩余 %u KB",
                  e.id, s_deck.name, s_deck.count, s_deck.skipped, s_settings.cat_filter, s_cand_count,
                  (long)s_today, s_state.new_today, s_total,
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return true;
}

// 开机: 读 settings.json 选词库 -> manifest.json 列出词库 -> 加载。失败时写入错误页信息
static bool loadDeckAtBoot() {
    if (!sdcard_is_mounted()) {
        setError("未检测到 TF 卡", "请插入装有 spell 文件夹的 TF 卡");
        return false;
    }

    size_t len = 0;
    char* buf = sdcard_read_file(SPELL_ROOT_DIR "/userdata/settings.json", &len);
    if (!buf) LOGW("DECK", "userdata/settings.json 缺失, 使用默认词库");
    selection_parse(buf, len, s_settings);
    free(buf);

    buf = sdcard_read_file(SPELL_ROOT_DIR "/decks/manifest.json", &len);
    s_deck_count = buf ? manifest_list(buf, len, s_decks, MAX_DECKS) : 0;
    free(buf);
    if (s_deck_count == 0) {
        setError("词库读取失败", "decks/manifest.json 缺失或损坏");
        return false;
    }
    {   // "查过的词" 只在板子上生成, 新的词库包会覆盖 manifest, 这里补回列表
        size_t ll = 0;
        char* lk = sdcard_read_file(SPELL_ROOT_DIR "/decks/" LOOKUP_DECK_FILE, &ll);
        if (lk) s_deck_count = lookup_deck_ensure_listed(s_decks, s_deck_count, MAX_DECKS);
        free(lk);
    }
    if (!loadProgressStore()) {
        setError("内存不足", "无法分配进度表");
        return false;
    }
    int idx = deck_index(s_decks, s_deck_count, s_settings.deck_id);
    if (s_settings.deck_id[0] && strcmp(s_decks[idx].id, s_settings.deck_id) != 0) {
        LOGW("DECK", "词库 %s 不在 manifest 中, 改用 %s", s_settings.deck_id, s_decks[idx].id);
    }

    const char* title;
    char detail[160];
    if (!loadDeckAt(idx, &title, detail, sizeof(detail))) {
        setError(title, detail);
        return false;
    }
    return true;
}

// 设置菜单里换了词库: 加载新词库并写回 settings.json; 失败则保留原词库
static bool switchDeck(const char* id) {
    int idx = deck_index(s_decks, s_deck_count, id);
    if (idx < 0) return false;
    const char* title;
    char detail[160];
    char old_cat[sizeof(s_settings.cat_filter)];
    memcpy(old_cat, s_settings.cat_filter, sizeof(old_cat));
    copy_utf8(s_settings.cat_filter, sizeof(s_settings.cat_filter), "all");  // 各词库分类不同
    if (!loadDeckAt(idx, &title, detail, sizeof(detail))) {
        memcpy(s_settings.cat_filter, old_cat, sizeof(old_cat));
        LOGE("DECK", "切换到 %s 失败, 保留原词库: %s", id, detail);
        return false;
    }
    char json[96];
    size_t n = selection_serialize(s_settings, json, sizeof(json));
    if (!n || !sdcard_write_file(SPELL_ROOT_DIR "/userdata/settings.json", json, n)) {
        LOGE("DECK", "settings.json 写入失败, 下次开机将回到原词库");
    }
    return true;
}

// ============================================================================
// 背完页 / 里程碑 / 开机问候 / 关机页用到的小工具
// ============================================================================
static void saveStudyLog() {
    size_t cap = 16 + (size_t)s_log.n * 12;
    char* buf = (char*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    size_t n = study_log_serialize(s_log, buf, cap);
    if (!n || !sdcard_write_file(STUDY_LOG_PATH, buf, n)) LOGE("LOG", "%s 写入失败", STUDY_LOG_PATH);
    free(buf);
}

static void loadStudyLog() {
    size_t len = 0;
    char* buf = sdcard_read_file(STUDY_LOG_PATH, &len);
    study_log_parse(buf, len, s_log);
    free(buf);
    LOGI("LOG", "背过 %d 天", s_log.n);
}

// 抽一句: TF 卡 spell/config/quotes.txt 一行一句 (可以自己加), 没有就用内置的
static const char* const BUILTIN_QUOTES[] = {
    "每天多认识几个词，书里的世界就大一点。",
    "记不住没关系，明天它还会来找你。",
    "今天的你，比昨天多懂了一点点。",
    "慢慢来，一直在走就好。",
    "一个词一个词地攒，总有一天会读懂整本书。",
    "忘了又记住的词，才是真正属于你的词。",
    "今天也认真了，给自己点个赞。",
    "不用一口气背完，每天来坐坐就好。",
    "读书的时候遇到它，你会笑出来的。",
    "坚持本身，就是很厉害的事。",
    "今天背的词，会在某本书里等你。",
    "累了就休息，明天见。",
    "你在一点一点变厉害。",
    "小小的进步，也是进步。",
    "下次见到它，你就认识啦。",
    "好记性不如每天来一下。",
    "今天份的努力，已经存好了。",
    "背单词像种花，要每天浇一点水。",
    "认识的词越多，故事就越好看。",
    "给今天的自己一朵小红花。",
};
static char* s_quotes_buf = nullptr;
static const char* s_quotes[120];
static int s_quote_count = 0;

static void loadQuotes() {
    size_t len = 0;
    s_quotes_buf = sdcard_read_file(SPELL_ROOT_DIR "/config/quotes.txt", &len);
    s_quote_count = 0;
    if (s_quotes_buf) {
        char* p = s_quotes_buf;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        while (*p && s_quote_count < 120) {
            char* e = strchr(p, '\n');
            if (e) *e = '\0';
            size_t l = strlen(p);
            while (l && (p[l - 1] == '\r' || p[l - 1] == ' ')) p[--l] = '\0';
            if (l && p[0] != '#') s_quotes[s_quote_count++] = p;
            if (!e) break;
            p = e + 1;
        }
    }
    if (s_quote_count == 0) {
        for (const char* q : BUILTIN_QUOTES) s_quotes[s_quote_count++] = q;
    }
    LOGI("LOG", "鼓励的话 %d 句", s_quote_count);
}

static const char* const DONE_TITLES[] = {"搞定！", "漂亮，全背完了！", "今天的份，完成！", "收工啦！", "全部拿下！",
                                          "又进步了一点！"};

// 进完成页: 抽标题和一句话; 有没庆祝过的里程碑时先显示里程碑页
static void enterDoneState(bool allow_milestone) {
    s_round_count = 0;
    for (int i = 0; i < s_total; i++) s_round_count += (s_qrep && s_qrep[i]) ? 0 : 1;
    s_done_title = DONE_TITLES[esp_random() % (sizeof(DONE_TITLES) / sizeof(DONE_TITLES[0]))];
    copy_utf8(s_done_quote, sizeof(s_done_quote), s_quote_count ? s_quotes[esp_random() % s_quote_count] : "");
    s_view_state = VIEW_DONE_STATE;
    if (allow_milestone && s_total > 0) {
        s_milestone_idx = study_log_pending_milestone(s_log);
        if (s_milestone_idx >= 0) s_view_state = VIEW_MILESTONE;
    }
}

static void renderDonePage(const int* box_counts) {
    DonePageInfo info;
    memset(&info, 0, sizeof(info));
    info.title = s_done_title ? s_done_title : DONE_TITLES[0];
    // 今天一共背了几个: 关机再开、再学 5 个、再练一遍都算在一起 (以今天的收获记录为准)
    const int reviewed = s_ts.day == s_today ? s_ts.reviewed : 0;
    info.nothing_today = s_round_count == 0 && reviewed == 0;
    info.today_count = reviewed > s_round_count ? reviewed : s_round_count;
    info.tomorrow_due = study_count_due(s_progress, s_candidates, s_cand_count, s_today + 1);
    info.tomorrow_new = newWordsFor(study_count_unseen(s_progress, s_candidates, s_cand_count));
    info.quote = s_done_quote;
    info.today_wd = s_rtc_valid ? study_weekday(s_today) : -1;
    info.week_mask = study_log_week_mask(s_log, s_today);
    for (int i = 0; i < 7; i++) info.week_days += (info.week_mask >> i) & 1;
    char note[48] = "";
    int next = study_log_next_milestone(s_log);
    int streak = study_log_streak(s_log, s_today);
    if (next && next - s_log.n <= 7) snprintf(note, sizeof(note), "再背 %d 天就满 %d 天", next - s_log.n, next);
    else if (streak >= 2) snprintf(note, sizeof(note), "已经连续 %d 天", streak);
    info.streak_note = note;
    info.total = s_cand_count;
    info.seen = s_cand_count - study_count_unseen(s_progress, s_candidates, s_cand_count);
    info.more_new = info.seen < info.total;
    if (s_ts.day == s_today) {
        info.promoted_today = s_ts.promoted;
        info.mastered_today = s_ts.mastered;
    }
    s_ui->renderDone(box_counts, info);
}

// 我的进度: 总进度、今天的收获、每一批词 (按分类, 最近的在前, 多的合成 "更早")
static void renderProgressPage() {
    ProgressPageInfo pi;
    memset(&pi, 0, sizeof(pi));
    pi.total = s_cand_count;
    int bc[8];
    study_count_boxes(s_progress, s_candidates, s_cand_count, bc);
    pi.seen = s_cand_count - bc[0];
    pi.mastered = bc[7];
    if (s_ts.day == s_today) {
        pi.reviewed_today = s_ts.reviewed;
        pi.promoted_today = s_ts.promoted;
        pi.relearn_total = s_ts.relearn_total;
        pi.relearn_fixed = s_ts.relearn_fixed;
        for (int i = 0; i < s_ts.n_conquered; i++) pi.conquered[i] = s_ts.conquered[i];
        pi.n_conquered = s_ts.n_conquered;
    }
    // 统计每个分类
    enum { MAXC = 24 };
    static char names[MAXC][20];
    int seen[MAXC] = {0}, tot[MAXC] = {0}, nc = 0;
    for (int i = 0; i < s_cand_count; i++) {
        const WordCard& c = s_deck.cards[s_candidates[i]];
        const char* name = c.cat[0] ? c.cat : "其他";
        int k = 0;
        while (k < nc && strcmp(names[k], name) != 0) k++;
        if (k == nc) {
            if (nc == MAXC) continue;
            snprintf(names[nc++], sizeof(names[0]), "%s", name);
        }
        tot[k]++;
        if (s_progress[s_candidates[i]].seen) seen[k]++;
    }
    int order[MAXC];
    for (int i = 0; i < nc; i++) order[i] = i;
    for (int i = 1; i < nc; i++)  // 名字大的 (日期新的) 在前
        for (int j = i; j > 0 && strcmp(names[order[j]], names[order[j - 1]]) > 0; j--) {
            int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
        }
    const int show = nc <= 4 ? nc : 3;
    for (int i = 0; i < show; i++) pi.cats[i] = {names[order[i]], seen[order[i]], tot[order[i]]};
    pi.n_cats = show;
    if (nc > 4) {
        int a = 0, b = 0;
        for (int i = 3; i < nc; i++) { a += seen[order[i]]; b += tot[order[i]]; }
        pi.cats[3] = {"更早", a, b};
        pi.n_cats = 4;
    }
    s_ui->renderProgress(pi);
}

// 设置页 "每日新词" 的预测: 按菜单里正在选的数字算
static void updateMenuForecast() {
    if (s_menu.cursor() != MENU_NEW_PER_DAY || !s_progress) {
        s_ui->setMenuForecast("", "");
        return;
    }
    const int npd = s_menu.settings().new_per_day;
    StudyForecast f = study_forecast(s_progress, s_candidates, s_cand_count, s_today, npd, FORECAST_PASS_RATE);
    const int unseen = study_count_unseen(s_progress, s_candidates, s_cand_count);
    char l1[96], l2[96];
    if (f.days_to_all_seen == 0) {
        snprintf(l1, sizeof(l1), "这个词库的新词都学过了");
    } else if (f.days_to_all_seen < 0) {
        snprintf(l1, sizeof(l1), "只复习学过的词，还有 %d 个新词先不学", unseen);
    } else if (s_rtc_valid) {
        LocalDateTime d;
        epoch_to_datetime((int64_t)(s_today + f.days_to_all_seen) * 86400 + 12 * 3600, d);
        snprintf(l1, sizeof(l1), "约 %d 天学完剩下 %d 个新词（%d 月 %d 日）", f.days_to_all_seen, unseen, d.month,
                 d.day);
    } else {
        snprintf(l1, sizeof(l1), "约 %d 天学完剩下 %d 个新词", f.days_to_all_seen, unseen);
    }
    int cards = (int)(f.cards_per_day + 5) / 10 * 10;
    int mins = (int)(f.cards_per_day * FORECAST_SEC_PER_CARD / 60 + 2.5f) / 5 * 5;
    if (mins < 5) mins = 5;
    snprintf(l2, sizeof(l2), "未来一个月每天约 %d 张卡，%d 分钟左右", cards < 10 ? 10 : cards, mins);
    s_ui->setMenuForecast(l1, l2);
}

static void renderMilestonePage() {
    static const char* const TITLES[] = {"一周啦！", "两周啦！", "一个月啦！", "两个月啦！", "一百天！",
                                         "半年啦！", "一年啦！", "五百天！", "两年啦！", "一千天！"};
    static const char* const LINE3[] = {"这不是运气，是你每天的一点点。", "坚持本身，就是很厉害的事。",
                                        "慢慢来，一直在走就好。"};
    int i = s_milestone_idx < 0 ? 0 : s_milestone_idx;
    char l1[64] = "", l2[64];
    if (s_log.n > 0) {
        LocalDateTime dt;
        epoch_to_datetime((int64_t)s_log.days[0] * 86400 + 5 * 3600, dt);  // 学习日以凌晨 4 点为界
        snprintf(l1, sizeof(l1), "从 %d 月 %d 日到今天，", dt.month, dt.day);
    }
    snprintf(l2, sizeof(l2), "你一共背过 %d 个词。", s_store.count);  // 进度表里都是评过分的词
    s_ui->renderMilestone(study_log_milestone(i), TITLES[i], l1, l2, LINE3[i % 3]);
}

// 开机问候: 按时间段说话, 每次随机一种说法
static void showGreeting() {
    LocalDateTime now;
    bool ok = rtc_read(now);
    int h = ok ? now.hour : 12;
    int wd = ok ? study_weekday(s_today) : 0;
    int due = s_total;
    int fresh = 0;
    for (int i = 0; i < s_total; i++) fresh += s_progress[s_queue[i]].seen ? 0 : 1;
    char line1[64], line2[64], chip[64] = "";
    GreetingInfo g;
    memset(&g, 0, sizeof(g));
    uint32_t r = esp_random();
    if (h >= 22 || h < 5) {
        g.icon = GREET_MOON;
        g.small = "汇欣，";
        g.big = (r & 1) ? "还没睡呀？" : "夜深啦";
    } else if (h < 11) {
        g.icon = GREET_SUN;
        static const char* const S[] = {"早呀，", "早上好，", "新的一天，"};
        g.small = wd >= 5 ? "周末早呀，" : S[r % 3];
        g.big = "汇欣";
    } else if (h < 14) {
        g.icon = GREET_SUN;
        g.small = "中午好，";
        g.big = "汇欣";
    } else if (h < 18) {
        g.icon = GREET_SUN;
        g.small = (r & 1) ? "下午好呀，" : "来几个词提提神？";
        g.big = "汇欣";
    } else {
        g.icon = GREET_MOON;
        g.small = (r & 1) ? "晚上好，" : "今天辛苦啦，";
        g.big = "汇欣";
    }
    if (due == 0) {
        snprintf(line1, sizeof(line1), "今天的词都背完啦");
        snprintf(line2, sizeof(line2), "想查词就长按中键");
    } else if (h >= 22 || h < 5) {
        snprintf(line1, sizeof(line1), "今天还剩 %d 个", due);
        snprintf(line2, sizeof(line2), "背完就去睡觉吧");
    } else {
        snprintf(line1, sizeof(line1), "今天有 %d 个词在等你", due);
        if (fresh > 0) snprintf(line2, sizeof(line2), "先来 %d 个新朋友", fresh);
        else snprintf(line2, sizeof(line2), "都是老朋友，复习一下");
    }
    g.line1 = line1;
    g.line2 = line2;
    int streak = study_log_streak(s_log, s_today);
    if (!study_log_has(s_log, s_today)) streak += 1;  // 今天来了就算见面
    if (streak >= 2) {
        int next = study_log_next_milestone(s_log);
        if (next && next - s_log.n == 1 && !study_log_has(s_log, s_today))
            snprintf(chip, sizeof(chip), "连续第 %d 天 · 今天背完满 %d 天", streak, next);
        else snprintf(chip, sizeof(chip), "连续第 %d 天见面啦", streak);
    }
    g.chip = chip;
    s_ui->renderGreeting(g);
    s_epd.displayFull();
    // 停 2.5 秒; 按任意键直接开始
    uint32_t t0 = millis();
    while (millis() - t0 < 2500) {
        if (s_dial.poll() != EVT_NONE) break;
        delay(20);
    }
}

// 关机页: 从第一盒里随便挑一个词 (有例句的优先); 第一盒是空的就用最后背的那个
static void pickPowerOffWord(const char** en, const char** ipa, const char** ex) {
    *en = s_last_en;
    *ipa = s_last_ipa;
    *ex = "";
    if (s_deck.count > 0 && s_progress) {
        int pick = -1, seen_ex = 0, seen_any = 0;
        uint32_t r = esp_random();
        for (int i = 0; i < s_deck.count; i++) {
            const CardProgress& p = s_progress[i];
            if (!p.seen || p.box != 1) continue;
            bool has_ex = s_deck.cards[i].ex[0] != '\0';
            // 蓄水池抽样: 有例句的优先
            if (has_ex) {
                if (r % (uint32_t)(++seen_ex) == 0 || pick < 0 || s_deck.cards[pick].ex[0] == '\0') pick = i;
            } else if (seen_ex == 0) {
                if (r % (uint32_t)(++seen_any) == 0 || pick < 0) pick = i;
            }
            r = r * 1103515245u + 12345u;
        }
        if (pick >= 0) {
            *en = s_deck.cards[pick].en;
            *ipa = s_deck.cards[pick].ipa;
            *ex = s_deck.cards[pick].ex;
            return;
        }
    }
    if (!(*en)[0] && s_total > 0 && s_current_index < s_total) {
        *en = currentCard().en;
        *ipa = currentCard().ipa;
        *ex = currentCard().ex;
        return;
    }
    // 最后背的那个词: 在词库里找例句
    for (int i = 0; i < s_deck.count && (*en)[0]; i++)
        if (strcmp(s_deck.cards[i].en, *en) == 0) *ex = s_deck.cards[i].ex;
}

void setup() {
    Serial.setRxBufferSize(16384);  // tools/sdsync.py 传文件
    Serial.begin(115200);
    delay(1000);

    Serial.println("\n=======================================================");
    Serial.println("  墨词 InkWords (480x800 竖屏墨水屏) 启动");
    Serial.println("=======================================================");

    // 1. 初始化 AXP2101 电源芯片 (开启墨水屏与外设 3.3V 供电)
    Serial.println("[1/4] 初始化 AXP2101 电源...");
    bool pmic_ok = s_pmic.begin(I2C_MASTER_SDA_PIN, I2C_MASTER_SCL_PIN);
    if (!pmic_ok) {
        Serial.println("警告: AXP2101 初始化失败，尝试继续...");
    } else {
        Serial.printf("AXP2101 启动成功! 电池电量: %d%%\n", s_pmic.getBatteryPercent());
        s_pmic.dumpStatus();
    }

    bool rtc_found = rtc_begin();

    // 1a. 挂载 TF 卡 (依赖 AXP2101 已打开外设供电)
    if (sdcard_mount()) {
        sdcard_list_dir(SPELL_ROOT_DIR "/decks");
    }
    log_begin();  // 持久日志 (TF 卡 spell/logs/device.log), 记录开机原因
    {
        LocalDateTime now;
        bool rtc_ok = rtc_read(now);
        LOGI("BOOT", "电池 %d%%, USB %s, TF 卡 %s (%u-bit, %lu MB), RTC %s", s_pmic.getBatteryPercent(),
             s_pmic.isVbusPresent() ? "插着" : "未插", sdcard_is_mounted() ? "已挂载" : "未挂载",
             sdcard_bus_width(), (unsigned long)sdcard_size_mb(), rtc_ok ? "正常" : "无效");
        if (!pmic_ok) LOGE("BOOT", "AXP2101 电源芯片初始化失败");
        if (!rtc_found) LOGE("BOOT", "PCF85063 RTC 未检测到");
    }

    // 1b. 初始化 ES8311 音频 (与 AXP2101 共用 I2C 总线)
    settings_load(s_settings);
    Serial.printf("设置: 音量 %d%%, 方向 %s, 自动发音 %s\n", s_settings.volume,
                  s_settings.dir == DIR_EN_TO_ZH ? "英->中" : "中->英", s_settings.auto_speak ? "开" : "关");
    if (s_audio.begin(AUDIO_SAMPLE_RATE) && s_player.begin(s_audio)) {
        s_audio.setVolume(s_settings.volume);
        Serial.println("ES8311 音频与发音任务初始化成功");
    } else {
        LOGE("AUDIO", "ES8311 音频初始化失败, 发音不可用");
    }

    // 2. 初始化输入按键与三向拨轮
    Serial.println("[2/4] 初始化三向拨轮与 BOOT 键...");
    s_dial.begin();

    // 3. 初始化 SSD1677 墨水屏
    Serial.println("[3/4] 初始化 3.97寸 800x480 SSD1677 墨水屏底层 SPI...");
    if (!s_epd.begin()) {
        LOGE("EPD", "墨水屏显存分配或 SPI 初始化失败");
        while (1) delay(1000);
    }

    // 4. 构建 480x800 竖屏画布与 UI 引擎
    Serial.println("[4/4] 构建 480x800 竖屏画布...");
    // 旋转度数: 3 (270° 旋转，相对原 90° 旋转 180 度)
    s_canvas = new Canvas480x800(s_epd.getBuffer(), 3);
    s_ui = new FlashcardUI(*s_canvas);
    s_ui->setDirection(s_settings.dir);

    // 5. 从 TF 卡加载词库与进度, 排出今天的队列 (没有要过的卡就直接显示完成页)
    loadStudyLog();
    loadQuotes();
    if (!loadDeckAtBoot()) s_view_state = VIEW_ERROR;
    else if (s_total == 0) enterDoneState(false);
    loadTodayStats();

    Serial.println("\n[UI] 绘制第一张卡片正面并执行全刷...");
    s_epd.clearBuffer(0xFF);
    syncBatteryToUi();
    s_usb_powered = s_pmic.isVbusPresent();
    if (s_view_state != VIEW_ERROR) showGreeting();  // 开机问候, 停 2.5 秒
    updateDisplay(true);
    s_last_activity_ms = millis();
    if (s_view_state != VIEW_ERROR) {
        bootClockSync();
        lookupBootCheck();
    }

    Serial.println("=======================================================");
    Serial.println("  交互指南:");
    Serial.println("   - 【拨轮中键按压】: 正面翻到背面 / 背面翻回正面");
    Serial.println("   - 【拨轮向上拨动】: 正面 看答案; 背面 没记住 (回盒 1)");
    Serial.println("   - 【拨轮向下拨动】: 记住了 (升一盒), 正面也可直接评");
    Serial.println("   - 【短按 BOOT 键】: 触发发音");
    Serial.println("   - 【长按 BOOT 键】: 打开设置 (音量 / 背卡方向 / 切卡自动发音), 退出时全刷消除残影");
    Serial.println("   - 【长按电源键 2 秒】: 关机");
    Serial.println("=======================================================\n");
}

// 评分后切到下一张, 最后一张之后进入完成页; 期间换了天就换成新一天的队列
static void advanceCard() {
    s_current_index++;
    if (s_day_pending) {
        s_day_pending = false;
        rebuildQueue(false);
        LOGI("DAY", "换成新一天的队列: 学习日 %ld, 本轮 %d 张", (long)s_today, s_total);
    }
    if (s_current_index >= s_total) {
        enterDoneState(true);
    } else {
        s_view_state = VIEW_CARD_FRONT;
        autoSpeakNewCard();
    }
    updateDisplay(false);
}

static void handleReviewAction(review_action_t action) {
    switch (action) {
        case REVIEW_SHOW_BACK:
            s_view_state = VIEW_CARD_BACK;
            Serial.printf("  翻面: [%s] -> 查看答案\n", currentCard().en);
            updateDisplay(false);
            break;
        case REVIEW_SHOW_FRONT:
            s_view_state = VIEW_CARD_FRONT;
            updateDisplay(false);
            break;
        case REVIEW_REMEMBERED:
        case REVIEW_FORGOT: {
            bool remembered = action == REVIEW_REMEMBERED;
            const int card = s_queue[s_current_index];
            const int rep = s_qrep ? s_qrep[s_current_index] : 0;
            snprintf(s_last_en, sizeof(s_last_en), "%s", currentCard().en);
            snprintf(s_last_ipa, sizeof(s_last_ipa), "%s", currentCard().ipa);
            if (s_practice) {
                LOGI("REV", "练习 %s %s", remembered ? "记住了" : "没记住", currentCard().en);
            } else if (rep == 0) {
                const CardProgress before = currentProgress();
                const bool peeked = s_view_state != VIEW_CARD_FRONT;
                const bool known = study_grade(currentProgress(), remembered, s_today, s_state, peeked);
                const CardProgress& after = currentProgress();
                if (known) {
                    LOGI("REV", "早就认识 %s -> 盒 %d, %d 天后毕业考", currentCard().en, after.box, KNOWN_EXAM_DAYS);
                    topUpNewWord();  // 不占新词名额: 补一个新词到队尾
                }
                todayStatsTouch();
                s_ts.reviewed++;
                if (after.box > before.box && before.seen) s_ts.promoted++;
                if (after.box == LEITNER_MASTERED && before.box != LEITNER_MASTERED) {
                    s_ts.mastered++;
                    LOGI("REV", "毕业! %s 彻底掌握", currentCard().en);
                }
                if (!remembered) s_ts.relearn_total++;
                // 终于记住了: 以前没记住过至少 2 次, 上次也没记住 (在盒 1), 这次一次就对
                if (remembered && before.seen && before.box == 1 && before.lapses >= 2 && s_ts.n_conquered < 4)
                    snprintf(s_ts.conquered[s_ts.n_conquered++], 48, "%s", currentCard().en);
                saveTodayStats();
                s_last_box = currentProgress().box;
                uint32_t save_ms = saveProgress();
                if (study_log_mark(s_log, s_today)) saveStudyLog();  // 今天第一次评分: 记下今天背过
                LOGI("REV", "%s %s -> 盒 %d, 学习日 %ld 到期 (%s, 写进度 %lu ms)", remembered ? "记住了" : "没记住",
                              currentCard().en, currentProgress().box, (long)currentProgress().due_day,
                              s_view_state == VIEW_CARD_FRONT ? "正面直接评" : "看过答案", (unsigned long)save_ms);
            } else {
                // 当天重来: 只是补练, 不改盒子和到期日
                LOGI("REV", "重来第 %d 次 %s %s (%s)", rep, remembered ? "记住了" : "还没记住", currentCard().en,
                              s_view_state == VIEW_CARD_FRONT ? "正面直接评" : "看过答案");
                if (remembered && s_retry && !(s_retry[card] & 0x80)) {  // 每个词只算一次 "重来后想起来"
                    s_retry[card] |= 0x80;
                    todayStatsTouch();
                    s_ts.relearn_fixed++;
                    saveTodayStats();
                }
            }
            if (!remembered) scheduleRetry(card);
            advanceCard();
            break;
        }
        case REVIEW_PRACTICE: {  // 今天背过的词再练一遍, 不评分
            int n = 0;
            for (int i = 0; i < s_cand_count; i++)
                if (gradedToday(s_progress[s_candidates[i]])) s_queue[n++] = s_candidates[i];
            for (int i = n - 1; i > 0; i--) {  // 打乱
                int j = (int)(esp_random() % (uint32_t)(i + 1));
                int t = s_queue[i]; s_queue[i] = s_queue[j]; s_queue[j] = t;
            }
            startMiniRound(n, true);
            LOGI("REV", "再练今天的: %d 个", n);
            if (n) {
                s_view_state = VIEW_CARD_FRONT;
                autoSpeakNewCard();
            }
            updateDisplay(true);
            break;
        }
        case REVIEW_MORE: {  // 再学 5 个新词; 新词学完了就提前复习 5 个最快到期的
            int n = 0;
            for (int i = 0; i < s_cand_count && n < MORE_WORDS; i++)
                if (!s_progress[s_candidates[i]].seen) s_queue[n++] = s_candidates[i];
            if (n == 0) {
                for (int k = 0; k < MORE_WORDS; k++) {
                    int best = -1;
                    for (int i = 0; i < s_cand_count; i++) {
                        const int c = s_candidates[i];
                        const CardProgress& p = s_progress[c];
                        if (!p.seen || p.box > LEITNER_BOX_COUNT || p.due_day <= s_today) continue;
                        bool used = false;
                        for (int j = 0; j < n && !used; j++) used = s_queue[j] == c;
                        if (!used && (best < 0 || p.due_day < s_progress[best].due_day)) best = c;
                    }
                    if (best < 0) break;
                    s_queue[n++] = best;
                }
            }
            startMiniRound(n, false);
            LOGI("REV", "再学 %d 个", n);
            if (n) {
                s_view_state = VIEW_CARD_FRONT;
                autoSpeakNewCard();
            }
            updateDisplay(true);
            break;
        }
        case REVIEW_PROGRESS:
            s_view_state = VIEW_PROGRESS;
            updateDisplay(false);
            break;
        case REVIEW_BACK_TO_DONE:
            s_view_state = VIEW_DONE_STATE;
            updateDisplay(false);
            break;
        default:
            break;
    }
}

// 退出菜单: 音量/方向/自动发音存 NVS; 换了词库则加载新词库并从第 1 张正面开始
static void applyMenuSettings() {
    char old_deck[sizeof(s_settings.deck_id)];
    memcpy(old_deck, s_settings.deck_id, sizeof(old_deck));
    uint8_t old_new_per_day = s_settings.new_per_day;
    s_settings = s_menu.settings();
    settings_save(s_settings);
    s_audio.setVolume(s_settings.volume);
    LOGI("MENU", "已保存: 音量 %d%%, 方向 %d, 自动发音 %d, 每日新词 %d", s_settings.volume, s_settings.dir,
         s_settings.auto_speak, s_settings.new_per_day);

    s_view_state = s_menu_return_state;
    if (s_settings.new_per_day != old_new_per_day && strcmp(old_deck, s_settings.deck_id) == 0) {
        // 改了每日新词: 按新额度重排今天的队列 (今天已学的新词不退回)
        rebuildQueue(false);
        s_view_state = s_total ? VIEW_CARD_FRONT : VIEW_DONE_STATE;
        LOGI("DECK", "每日新词 %d, 本轮 %d 张", s_settings.new_per_day, s_total);
    }
    if (strcmp(old_deck, s_settings.deck_id) != 0) {
        char wanted[sizeof(s_settings.deck_id)];
        memcpy(wanted, s_settings.deck_id, sizeof(wanted));
        memcpy(s_settings.deck_id, old_deck, sizeof(old_deck));
        if (switchDeck(wanted)) s_view_state = s_total ? VIEW_CARD_FRONT : VIEW_DONE_STATE;
    }
}

static void checkDayChange();

static void handleMenuEvent(input_event_t evt) {
    if (evt == EVT_BOOT_CLICK) {
        speakCurrentWord();
        return;
    }
    switch (s_menu.handle(evt)) {
        case MENU_ACT_REDRAW:
            updateDisplay(false);
            break;
        case MENU_ACT_VOLUME_CHANGED:
            // 先用新音量试听, 再刷新菜单 (播放在后台任务, 与刷屏并行)
            s_audio.setVolume(s_menu.settings().volume);
            speakCurrentWord();
            updateDisplay(false);
            break;
        case MENU_ACT_EXIT:
            applyMenuSettings();
            updateDisplay(true);  // 退出菜单时全刷, 兼作手动清除残影
            break;
        case MENU_ACT_TIME_SET: {
            const LocalDateTime& t = s_menu.time();
            if (rtc_write(t)) {
                LOGI("RTC", "手动设时间 %04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.minute);
            } else {
                LOGE("RTC", "手动设时间写入失败");
            }
            checkDayChange();  // 跨天则换队列; 同时刷新 RTC 有效标记 (底部对时提示)
            updateDisplay(false);
            break;
        }
        default:
            break;
    }
}


// ============================================================================
// 查单词: 长按拨轮中键进入/退出; 发音键录音 -> 阿里云百炼识别 -> 离线词典 (spell/dict)
// 查到的词加进 "查过的词", 每天背单词时自动混进来
// ============================================================================
#define LOOKUP_MAX_SECONDS 6
#define LOOKUP_IDLE_EXIT_MS 120000  // 查词页 2 分钟没操作: 回背单词并关 Wi-Fi
#define LOOKUP_REVIEW_MAX 12
struct LookupReview {
    char heard[64];
    int cand[DICT_MAX_CANDS];
    int ncand;
};
enum LookupStage { LK_HOME, LK_LISTEN, LK_BUSY, LK_CANDS, LK_RESULT, LK_MSG, LK_SUMMARY, LK_BROWSE };
static struct {
    LookupStage stage = LK_HOME;
    ui_view_state_t return_state = VIEW_CARD_FRONT;
    bool cfg_ok = false;
    LookupConfig cfg;
    DictIndex dict = {nullptr, 0};
    char busy_title[32];
    char busy_detail[96];
    char msg_title[40];
    char msg_detail[200];
    char msg_left[40];
    char msg_right[40];
    int cand[DICT_MAX_CANDS];
    int ncand = 0;
    int sel = 0;
    DictEntry cand_entry[DICT_MAX_CANDS];
    char cand_hint[DICT_MAX_CANDS][96];
    DictEntry result;
    char form_of[DICT_WORD_MAX];
    char status[64];
    bool result_actionable = false;
    bool deck_changed = false;
    int pending = 0;                         // TF 卡里等着回家查的录音个数
    LookupReview review[LOOKUP_REVIEW_MAX];  // 回家查完拿不准、要她自己选的
    int nreview = 0;
    int review_pos = 0;
    bool reviewing = false;
    int added_idx[LOOKUP_REVIEW_MAX];        // 回家查好、直接加进去的词 (词典下标), 可以一个个看
    char added_word[LOOKUP_REVIEW_MAX][DICT_WORD_MAX];
    char added_mean[LOOKUP_REVIEW_MAX][48];
    int nadded = 0;
    int browse_pos = 0;
    int unclear = 0;
    char zh_term[32];                        // 说中文查英文时命中的中文词, 候选页上方显示
} s_lk;

static const char* const EXTRAS_NORMAL[] = {"都不是，重新说"};
static const char* const EXTRAS_REVIEW[] = {"都不是，重新说", "跳过"};

static bool lookupReviewLeft() { return s_lk.review_pos < s_lk.nreview; }

static bool lookupReadEntry(int i, DictEntry& e);

static void lookupRender() {
    switch (s_lk.stage) {
        case LK_HOME:
            s_ui->renderLookupHome(wifi_is_connected(), s_lk.pending);
            break;
        case LK_LISTEN:
            s_ui->renderLookupListening();
            break;
        case LK_BUSY:
            s_ui->renderLookupBusy(s_lk.busy_title, s_lk.busy_detail);
            break;
        case LK_CANDS: {
            const char* words[DICT_MAX_CANDS];
            const char* hints[DICT_MAX_CANDS];
            for (int i = 0; i < s_lk.ncand; i++) {
                words[i] = s_lk.cand_entry[i].word;
                hints[i] = s_lk.cand_hint[i];
            }
            char badge[64] = "";
            if (s_lk.reviewing) snprintf(badge, sizeof(badge), "外面记下的 · %d/%d", s_lk.review_pos + 1, s_lk.nreview);
            else if (s_lk.zh_term[0]) snprintf(badge, sizeof(badge), "“%s” 的英文", s_lk.zh_term);
            s_ui->renderLookupCandidates(words, hints, s_lk.ncand, s_lk.reviewing ? EXTRAS_REVIEW : EXTRAS_NORMAL,
                                         s_lk.reviewing ? 2 : 1, s_lk.sel, badge);
            break;
        }
        case LK_RESULT:
            s_ui->renderLookupResult(s_lk.result, s_lk.form_of, nullptr, s_lk.status, s_lk.result_actionable,
                                     "发音键 再查", "", lookupReviewLeft() ? "▼ 继续选" : "长按中键 回去");
            break;
        case LK_MSG:
            s_ui->renderLookupMessage(s_lk.msg_title, s_lk.msg_detail, s_lk.msg_left, s_lk.msg_right);
            break;
        case LK_SUMMARY: {
            const char* w[LOOKUP_REVIEW_MAX];
            const char* m[LOOKUP_REVIEW_MAX];
            for (int i = 0; i < s_lk.nadded; i++) {
                w[i] = s_lk.added_word[i];
                m[i] = s_lk.added_mean[i];
            }
            s_ui->renderLookupSummary(w, m, s_lk.nadded, s_lk.nreview - s_lk.review_pos, s_lk.unclear);
            break;
        }
        case LK_BROWSE: {
            DictEntry e;
            if (!lookupReadEntry(s_lk.added_idx[s_lk.browse_pos], e)) memset(&e, 0, sizeof(e));
            char badge[40];
            snprintf(badge, sizeof(badge), "外面记下的 · %d/%d", s_lk.browse_pos + 1, s_lk.nadded);
            bool last = s_lk.browse_pos + 1 >= s_lk.nadded;
            s_ui->renderLookupResult(e, nullptr, badge, nullptr, false, s_lk.browse_pos > 0 ? "▲ 上一个" : "", "",
                                     !last ? "▼ 下一个" : (lookupReviewLeft() ? "▼ 去选拿不准的" : "▼ 看完了"));
            break;
        }
    }
}

static void lookupBusy(const char* title, const char* detail) {
    copy_utf8(s_lk.busy_title, sizeof(s_lk.busy_title), title);
    copy_utf8(s_lk.busy_detail, sizeof(s_lk.busy_detail), detail ? detail : "");
    s_lk.stage = LK_BUSY;
    updateDisplay(false);
}

// 提示页; left 为空时默认 "发音键 再说一次"
static void lookupMsg(const char* title, const char* detail, const char* left = nullptr,
                      const char* right = "长按中键 回去") {
    copy_utf8(s_lk.msg_title, sizeof(s_lk.msg_title), title);
    copy_utf8(s_lk.msg_detail, sizeof(s_lk.msg_detail), detail ? detail : "");
    copy_utf8(s_lk.msg_left, sizeof(s_lk.msg_left), left ? left : "发音键 再说一次");
    copy_utf8(s_lk.msg_right, sizeof(s_lk.msg_right), right ? right : "");
    s_lk.stage = LK_MSG;
    updateDisplay(false);
}

// 从 dict.dat 读第 i 条
static bool lookupReadEntry(int i, DictEntry& e) {
    if (i < 0) return false;
    FILE* f = fopen(SPELL_ROOT_DIR "/dict/dict.dat", "rb");
    if (!f) return false;
    char line[1024];
    bool ok = fseek(f, (long)dict_offset_at(s_lk.dict, i), SEEK_SET) == 0 && fgets(line, sizeof(line), f) != nullptr;
    fclose(f);
    return ok && dict_parse_line(line, e);
}

// 中文反查: zh.idx 不读进内存, 二分查找时直接从 TF 卡读 32 字节记录
static FILE* s_zh_idx = nullptr;
static int s_zh_count = -1;  // -1 还没打开过, 0 没有这个文件 (旧的 TF 卡包)
static bool zhReadRec(void*, int i, uint8_t* rec) {
    return s_zh_idx && fseek(s_zh_idx, (long)i * ZH_REC_SIZE, SEEK_SET) == 0 &&
           fread(rec, 1, ZH_REC_SIZE, s_zh_idx) == ZH_REC_SIZE;
}
static bool zhOpen() {
    if (s_zh_count < 0) {
        s_zh_idx = fopen(SPELL_ROOT_DIR "/dict/zh.idx", "rb");
        s_zh_count = 0;
        if (s_zh_idx && fseek(s_zh_idx, 0, SEEK_END) == 0) s_zh_count = (int)(ftell(s_zh_idx) / ZH_REC_SIZE);
        LOGI("LOOKUP", "中文反查 %d 条", s_zh_count);
    }
    return s_zh_count > 0;
}

// 说的是中文: 查出英文词, 结果放进 s_lk.cand (词典下标); q 写成命中的中文词
static int lookupChinese(const char* text, char* q, size_t q_len) {
    s_lk.ncand = 0;
    char clean[96];
    if (!zh_clean_query(text, clean, sizeof(clean)) || !zhOpen()) return 0;
    ZhIndex z = {s_zh_count, zhReadRec, nullptr};
    uint32_t off = 0;
    uint32_t t0 = millis();
    if (!zh_match(z, clean, q, q_len, &off)) {
        LOGI("LOOKUP", "中文 \"%s\" 没查到 (%lu ms)", clean, (unsigned long)(millis() - t0));
        return 0;
    }
    FILE* f = fopen(SPELL_ROOT_DIR "/dict/zh.dat", "rb");
    if (!f) return 0;
    char line[256];
    bool ok = fseek(f, (long)off, SEEK_SET) == 0 && fgets(line, sizeof(line), f) != nullptr;
    fclose(f);
    if (!ok) return 0;
    char* words[ZH_MAX_WORDS];
    int n = zh_parse_line(line, words, ZH_MAX_WORDS);
    for (int i = 0; i < n && s_lk.ncand < DICT_MAX_CANDS; i++) {
        int at = dict_find(s_lk.dict, words[i]);
        if (at >= 0) s_lk.cand[s_lk.ncand++] = at;
    }
    LOGI("LOOKUP", "中文 \"%s\" -> %s, %d 个英文 (%lu ms)", clean, q, s_lk.ncand, (unsigned long)(millis() - t0));
    return s_lk.ncand;
}

static bool lookupLoadDict() {
    if (s_lk.dict.data) return true;
    size_t len = 0;
    char* buf = sdcard_read_file(SPELL_ROOT_DIR "/dict/dict.idx", &len);
    if (!buf || len < DICT_REC_SIZE) {
        free(buf);
        return false;
    }
    s_lk.dict.data = (const uint8_t*)buf;
    s_lk.dict.count = (int)(len / DICT_REC_SIZE);
    LOGI("LOOKUP", "词典 %d 条, PSRAM 剩余 %u KB", s_lk.dict.count,
         (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return true;
}

// 释义的第一段: "vi. 去, 走, 达到；vt. ..." -> "v. 去，走，达到" (with_pos) 或 "去，走" (只取前两个意思)
static void lookupFirstSense(const char* zh, char* out, size_t cap, bool with_pos) {
    char seg[128];
    const char* end = strstr(zh, "；");
    size_t len = end ? (size_t)(end - zh) : strlen(zh);
    if (len >= sizeof(seg)) len = sizeof(seg) - 1;
    memcpy(seg, zh, len);
    seg[len] = '\0';
    const char* s = seg;
    char pos[8] = "";
    int k = 0;
    while (k < 5 && s[k] >= 'a' && s[k] <= 'z') k++;
    if (k > 0 && s[k] == '.') {
        memcpy(pos, s, k + 1);
        pos[k + 1] = '\0';
        s += k + 1;
        while (*s == ' ') s++;
    }
    size_t o = 0;
    if (with_pos && pos[0]) o = snprintf(out, cap, "%s ", pos);
    int commas = 0;
    for (; *s && o + 4 < cap; s++) {
        if (*s == ',') {
            if (!with_pos && ++commas >= 2) break;
            memcpy(out + o, "，", 3);
            o += 3;
            while (s[1] == ' ') s++;
        } else {
            out[o++] = *s;
        }
    }
    out[o] = '\0';
}

// ---- 没网时先录音, 回家再查 ----
// 录音存在 TF 卡 spell/userdata/pending/p0001_24000.pcm (16 位单声道, 文件名里是采样率)
#define PENDING_DIR SPELL_ROOT_DIR "/userdata/pending"
#define PENDING_MAX 40

static int pendingList(char names[][24], int max) {
    DIR* d = opendir(PENDING_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent* de;
    while ((de = readdir(d)) != nullptr) {
        const char* nm = de->d_name;
        size_t l = strlen(nm);
        if (nm[0] != 'p' || l < 6 || l >= 24 || strcmp(nm + l - 4, ".pcm") != 0) continue;
        if (n < max) {
            copy_utf8(names[n], 24, nm);
            n++;
        }
    }
    closedir(d);
    for (int i = 1; i < n; i++)  // 按文件名排序 (编号就是先后)
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) {
            char t[24];
            memcpy(t, names[j], 24);
            memcpy(names[j], names[j - 1], 24);
            memcpy(names[j - 1], t, 24);
        }
    return n;
}

static int pendingCount() {
    static char names[PENDING_MAX][24];
    return pendingList(names, PENDING_MAX);
}

static bool pendingSave(const int16_t* pcm, size_t frames, uint32_t rate) {
    static char names[PENDING_MAX][24];
    int n = pendingList(names, PENDING_MAX);
    if (n >= PENDING_MAX) return false;
    int seq = 0;
    for (int i = 0; i < n; i++) {
        int s = atoi(names[i] + 1);
        if (s > seq) seq = s;
    }
    mkdir(SPELL_ROOT_DIR "/userdata", 0775);
    mkdir(PENDING_DIR, 0775);
    char path[96];
    snprintf(path, sizeof(path), PENDING_DIR "/p%04d_%u.pcm", seq + 1, (unsigned)rate);
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    size_t put = fwrite(pcm, sizeof(int16_t), frames, f);
    fclose(f);
    if (put != frames) {
        unlink(path);
        return false;
    }
    LOGI("LOOKUP", "没网, 录音存到 %s (%u 帧)", path, (unsigned)frames);
    return true;
}

// ---- 录音与识别 ----
enum RecResult { REC_OK, REC_ABORT, REC_SILENT, REC_NOMEM };

// 录一段话 (最多 6 秒, 发音键提前结束), 返回单声道 PCM (调用者 free)。
// 刷屏在录音前完成, 录音期间不刷屏 (避免丢音)
static RecResult lookupRecord(int16_t** out, size_t* out_frames) {
    const uint32_t rate = s_audio.sampleRate();
    const size_t max_frames = (size_t)rate * LOOKUP_MAX_SECONDS;
    int16_t* buf = (int16_t*)heap_caps_malloc(max_frames * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!buf || !s_audio.isReady()) {
        free(buf);
        return REC_NOMEM;
    }
    s_lk.stage = LK_LISTEN;
    updateDisplay(false);

    s_audio.flushInput();
    size_t frames = 0;
    uint32_t t0 = millis();
    bool aborted = false;
    while (frames < max_frames) {
        size_t want = max_frames - frames < 240 ? max_frames - frames : 240;
        frames += s_audio.readStereo(buf + frames * 2, want, 100);
        input_event_t ev = s_dial.poll();
        if (ev == EVT_BOOT_CLICK && millis() - t0 > 400) break;
        if (ev == EVT_DIAL_LONG_PRESS || ev == EVT_PWR_LONG_PRESS) {
            aborted = true;
            break;
        }
    }
    s_last_activity_ms = millis();
    LOGI("LOOKUP", "录音 %u 帧 (%.1f 秒)", (unsigned)frames, frames / (float)rate);
    if (aborted) {
        free(buf);
        return REC_ABORT;
    }
    // 取能量大的那个声道, 就地写成单声道, 再把音量拉到合适
    double el = 0, er = 0;
    for (size_t i = 0; i < frames; i++) {
        el += (double)buf[2 * i] * buf[2 * i];
        er += (double)buf[2 * i + 1] * buf[2 * i + 1];
    }
    int ch = er > el ? 1 : 0;
    int peak = 0;
    for (size_t i = 0; i < frames; i++) {
        buf[i] = buf[2 * i + ch];
        int a = buf[i] < 0 ? -buf[i] : buf[i];
        if (a > peak) peak = a;
    }
    if (peak < 200) {
        free(buf);
        return REC_SILENT;
    }
    float gain = 20000.0f / peak;
    if (gain > 8.0f) gain = 8.0f;
    if (gain > 1.0f)
        for (size_t i = 0; i < frames; i++) buf[i] = (int16_t)(buf[i] * gain);
    *out = buf;
    *out_frames = frames;
    return REC_OK;
}

enum AsrResult { ASR_FOUND, ASR_NET_FAIL, ASR_UNCLEAR, ASR_NOT_FOUND };

// 识别并查词典: 结果在 s_lk.cand / ncand (词典下标), text 是听到的原文, q 是查询词
static AsrResult lookupRecognize(const int16_t* pcm, size_t frames, uint32_t rate, char* text, size_t text_len,
                                 char* q, size_t q_len, char* err, size_t err_len) {
    s_lk.ncand = 0;
    s_lk.zh_term[0] = '\0';
    if (!asr_recognize(s_lk.cfg.asr_host, s_lk.cfg.api_key, pcm, frames, (int)rate, text, text_len, err, err_len))
        return ASR_NET_FAIL;
    if (text_is_chinese(text)) {  // 说的是中文: 查英文怎么说
        if (lookupChinese(text, q, q_len) == 0) return ASR_NOT_FOUND;
        copy_utf8(s_lk.zh_term, sizeof(s_lk.zh_term), q);
        return ASR_FOUND;
    }
    if (!asr_to_query(text, q, q_len, &s_lk.dict)) return ASR_UNCLEAR;
    s_lk.ncand = dict_suggest(s_lk.dict, q, s_lk.cand, DICT_MAX_CANDS);
    return s_lk.ncand > 0 ? ASR_FOUND : ASR_NOT_FOUND;
}

// 把 s_lk.cand 读成候选列表 (词 + 第一个意思)
static int lookupLoadCands() {
    int got = 0;
    for (int i = 0; i < s_lk.ncand; i++) {
        DictEntry& e = s_lk.cand_entry[got];
        if (!lookupReadEntry(s_lk.cand[i], e)) continue;
        if (e.lemma[0]) snprintf(s_lk.cand_hint[got], sizeof(s_lk.cand_hint[got]), "→ %s 的变形", e.lemma);
        else lookupFirstSense(e.zh, s_lk.cand_hint[got], sizeof(s_lk.cand_hint[got]), true);
        s_lk.cand[got] = s_lk.cand[i];
        got++;
    }
    s_lk.ncand = got;
    return got;
}

// 变形词换成原形 (went -> go); 返回原形在词典里的下标 (找不到返回 -1)
static int lookupResolveLemma(DictEntry& e) {
    if (!e.lemma[0]) return dict_find(s_lk.dict, e.word);
    int at = dict_find(s_lk.dict, e.lemma);
    DictEntry base;
    if (at >= 0 && lookupReadEntry(at, base) && !base.lemma[0]) {
        e = base;
        return at;
    }
    return -1;
}

// 把词放进背单词: 已掌握的放回盒 1; 没学过的加进 "查过的词"
enum AddResult { ADD_FAIL, ADD_NEW, ADD_ALREADY_LIST, ADD_BACK_TO_BOX1, ADD_STUDYING };
static AddResult lookupAddWord(const DictEntry& e) {
    CardProgress p;
    if (store_get(s_store, e.word, p)) {
        if (p.box < LEITNER_MASTERED) return ADD_STUDYING;
        p.box = 1;
        p.due_day = s_today;
        p.seen = true;
        store_put(s_store, e.word, p);
        writeStore();
        LOGI("LOOKUP", "%s 已掌握 -> 放回盒 1", e.word);
        return ADD_BACK_TO_BOX1;
    }
    char cat[8] = "";
    LocalDateTime now;
    if (rtc_read(now)) snprintf(cat, sizeof(cat), "%02d-%02d", now.month, now.day);
    size_t len = 0;
    char* old = sdcard_read_file(SPELL_ROOT_DIR "/decks/" LOOKUP_DECK_FILE, &len);
    size_t cap = len + 2048;
    char* out = (char*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    bool added = false;
    size_t n = out ? lookup_deck_add(old, len, e, cat, out, cap, &added) : 0;
    free(old);
    AddResult r = ADD_FAIL;
    if (n && (!added || sdcard_write_file(SPELL_ROOT_DIR "/decks/" LOOKUP_DECK_FILE, out, n))) {
        s_deck_count = lookup_deck_ensure_listed(s_decks, s_deck_count, MAX_DECKS);
        s_lk.deck_changed |= added;
        r = added ? ADD_NEW : ADD_ALREADY_LIST;
        LOGI("LOOKUP", "%s %s", e.word, added ? "已加入查过的词" : "已在查过的词里");
    } else {
        LOGE("LOOKUP", "写 decks/%s 失败", LOOKUP_DECK_FILE);
    }
    free(out);
    return r;
}

// 结果页按中键
static void lookupConfirmResult() {
    if (!s_lk.result_actionable) return;
    s_lk.result_actionable = false;
    switch (lookupAddWord(s_lk.result)) {
        case ADD_NEW: copy_utf8(s_lk.status, sizeof(s_lk.status), "已加进背单词"); break;
        case ADD_ALREADY_LIST: copy_utf8(s_lk.status, sizeof(s_lk.status), "已经在背了"); break;
        case ADD_BACK_TO_BOX1: copy_utf8(s_lk.status, sizeof(s_lk.status), "放回盒 1 · 今天复习"); break;
        case ADD_STUDYING: copy_utf8(s_lk.status, sizeof(s_lk.status), "已经在背了"); break;
        default: copy_utf8(s_lk.status, sizeof(s_lk.status), "保存失败 · 请检查 TF 卡"); break;
    }
    updateDisplay(false);
}

// 选中候选词 i 并显示释义; 变形 (went) 显示原形 (go) 的释义
static void lookupOpenResult(int i) {
    s_lk.sel = i;
    DictEntry e = s_lk.cand_entry[i];
    s_lk.form_of[0] = '\0';
    if (e.lemma[0]) {
        DictEntry base = e;
        lookupResolveLemma(base);
        if (!base.lemma[0]) {
            copy_utf8(s_lk.form_of, sizeof(s_lk.form_of), e.word);
            e = base;
        }
    }
    s_lk.result = e;
    CardProgress p;
    s_lk.result_actionable = true;
    if (store_get(s_store, e.word, p)) {
        if (p.box >= LEITNER_MASTERED) {
            copy_utf8(s_lk.status, sizeof(s_lk.status), "已掌握 · 按中键放回盒 1");
        } else {
            snprintf(s_lk.status, sizeof(s_lk.status), "已经在背了 · 盒 %d", p.box);
            s_lk.result_actionable = false;
        }
    } else {
        copy_utf8(s_lk.status, sizeof(s_lk.status), "● 加入背单词");
    }
    s_lk.stage = LK_RESULT;
    updateDisplay(false);
}

// ---- 回家后: 把外面录下的一个个查掉 ----
// 听得清的直接加进背单词 (查好了页面能一个个看); 拿不准的留给她选
static void lookupStartReview() {
    if (!lookupReviewLeft()) {
        s_lk.nreview = 0;
        s_lk.review_pos = 0;
        s_lk.reviewing = false;
        lookupMsg("都处理好了", "新词明天会出现在背单词里", "发音键 再查");
        return;
    }
    LookupReview& rv = s_lk.review[s_lk.review_pos];
    s_lk.ncand = rv.ncand;
    memcpy(s_lk.cand, rv.cand, sizeof(int) * rv.ncand);
    if (lookupLoadCands() == 0) {
        s_lk.review_pos++;
        lookupStartReview();
        return;
    }
    s_lk.sel = 0;
    s_lk.reviewing = true;
    s_lk.stage = LK_CANDS;
    updateDisplay(false);
}

// 返回 true 表示处理过 (屏幕已显示结果)
static bool lookupProcessPending() {
    static char names[PENDING_MAX][24];
    int n = pendingList(names, PENDING_MAX);
    if (n == 0 || !s_lk.cfg_ok || !wifi_is_connected()) return false;
    char detail[64];
    snprintf(detail, sizeof(detail), "共 %d 个，每个几秒钟", n);
    lookupBusy("在查外面记下的词", detail);

    int left = 0;
    char last_err[128] = "";
    s_lk.nreview = 0;
    s_lk.review_pos = 0;
    s_lk.nadded = 0;
    s_lk.browse_pos = 0;
    s_lk.unclear = 0;
    for (int i = 0; i < n; i++) {
        char path[96];
        snprintf(path, sizeof(path), PENDING_DIR "/%s", names[i]);
        const char* us = strchr(names[i], '_');
        uint32_t rate = us ? (uint32_t)atoi(us + 1) : 24000;
        size_t bytes = 0;
        char* raw = sdcard_read_file(path, &bytes);
        if (!raw || bytes < 2 || rate < 8000) {
            free(raw);
            unlink(path);
            continue;
        }
        char text[256], q[64], err[128];
        AsrResult r = lookupRecognize((const int16_t*)raw, bytes / 2, rate, text, sizeof(text), q, sizeof(q), err,
                                      sizeof(err));
        free(raw);
        s_last_activity_ms = millis();
        if (r == ASR_NET_FAIL) {
            left = n - i;
            copy_utf8(last_err, sizeof(last_err), err);
            LOGW("LOOKUP", "回家查词: 识别失败 (%s), 剩 %d 个", err, left);
            break;
        }
        unlink(path);
        if (r != ASR_FOUND) {
            s_lk.unclear++;
            continue;
        }
        DictEntry e;
        bool exact = lookupReadEntry(s_lk.cand[0], e) && strcmp(e.word, q) == 0;
        if (exact) {
            int at = lookupResolveLemma(e);
            if (lookupAddWord(e) != ADD_FAIL && s_lk.nadded < LOOKUP_REVIEW_MAX) {
                bool dup = false;
                for (int k = 0; k < s_lk.nadded; k++) dup |= strcmp(s_lk.added_word[k], e.word) == 0;
                if (!dup) {
                    s_lk.added_idx[s_lk.nadded] = at;
                    copy_utf8(s_lk.added_word[s_lk.nadded], DICT_WORD_MAX, e.word);
                    lookupFirstSense(e.zh, s_lk.added_mean[s_lk.nadded], 48, false);
                    s_lk.nadded++;
                }
            }
        } else if (s_lk.nreview < LOOKUP_REVIEW_MAX) {
            LookupReview& rv = s_lk.review[s_lk.nreview++];
            copy_utf8(rv.heard, sizeof(rv.heard), text);
            rv.ncand = s_lk.ncand;
            memcpy(rv.cand, s_lk.cand, sizeof(int) * s_lk.ncand);
        }
    }
    s_lk.pending = pendingCount();
    if (s_lk.nadded == 0 && s_lk.nreview == 0) {
        char d[160];
        size_t k = 0;
        if (s_lk.unclear) k += snprintf(d + k, sizeof(d) - k, "%d 个没听清，已经删掉了\n", s_lk.unclear);
        if (left) snprintf(d + k, sizeof(d) - k, "%s\n还剩 %d 个，下次再查", last_err, left);
        lookupMsg("外面记下的词", d, "发音键 查新词");
        return true;
    }
    s_lk.stage = LK_SUMMARY;
    updateDisplay(false);
    return true;
}

static void lookupEnter() {
    if (s_view_state != VIEW_LOOKUP) s_lk.return_state = s_view_state;
    s_view_state = VIEW_LOOKUP;
    s_lk.ncand = 0;
    s_lk.reviewing = false;
    if (!s_lk.dict.data) {
        lookupBusy("正在打开词典", "第一次要几秒钟");
        if (!lookupLoadDict()) {
            lookupMsg("没有找到词典", "TF 卡里缺少 spell/dict 文件夹\n请把新的词库包拷进 TF 卡", "");
            return;
        }
    }
    size_t len = 0;
    char* txt = sdcard_read_file(LOOKUP_CONFIG_PATH, &len);
    s_lk.cfg_ok = lookup_config_parse(txt, len, s_lk.cfg);
    free(txt);
    if (!s_lk.cfg_ok) {
        lookupMsg("还没设置好", "请在 TF 卡的 spell/config/lookup.txt\n填写 Wi-Fi 名称、密码和 API Key", "");
        return;
    }
    if (!wifi_is_connected()) {
        lookupBusy("正在连接 Wi-Fi", s_lk.cfg.wifi_ssid);
        wifi_connect(s_lk.cfg.wifi_ssid, s_lk.cfg.wifi_password, 15000);
    }
    syncClockFromNetwork(s_lk.cfg.utc_offset);
    s_lk.pending = pendingCount();
    if (lookupProcessPending()) return;
    s_lk.stage = LK_HOME;
    updateDisplay(false);
}

// 连上 Wi-Fi 后用网络时间校准板上的时钟 (每次开机最多一次); 电池耗尽丢了时间也能自己找回来
static bool s_ntp_synced = false;
static bool syncClockFromNetwork(int utc_offset) {
    if (s_ntp_synced || !wifi_is_connected()) return s_ntp_synced;
    configTime((long)utc_offset * 3600L, 0, "ntp.aliyun.com", "ntp.tencent.com", "pool.ntp.org");
    struct tm tmv;
    if (!getLocalTime(&tmv, 6000) || tmv.tm_year + 1900 < 2025) {
        LOGW("RTC", "联网对时失败");
        return false;
    }
    LocalDateTime t = {tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec};
    if (!rtc_write(t)) {
        LOGE("RTC", "联网对时: 写入时钟失败");
        return false;
    }
    s_ntp_synced = true;
    LOGI("RTC", "联网对时 %04d-%02d-%02d %02d:%02d:%02d (UTC%+d)", t.year, t.month, t.day, t.hour, t.minute,
         t.second, utc_offset);
    checkDayChange();  // 跨天则换队列; 同时刷新时钟有效标记 (底部对时提示)
    return true;
}

// 开机时钟无效 (电池耗尽过) 时: 连一下家里的 Wi-Fi 对时, 再关掉
static void bootClockSync() {
    if (s_rtc_valid) return;
    size_t len = 0;
    char* txt = sdcard_read_file(LOOKUP_CONFIG_PATH, &len);
    LookupConfig cfg;
    bool ok = lookup_config_parse(txt, len, cfg);
    free(txt);
    if (!ok) return;
    if (wifi_connect(cfg.wifi_ssid, cfg.wifi_password, 10000) && syncClockFromNetwork(cfg.utc_offset)) {
        updateDisplay(false);
    }
    if (pendingCount() == 0) wifi_off();  // 有待查的词就留着 Wi-Fi 给下面去查
}

// 开机时: 有外面记下的词, 而且连得上家里的 Wi-Fi, 就直接去查
static void lookupBootCheck() {
    if (pendingCount() == 0) return;
    size_t len = 0;
    char* txt = sdcard_read_file(LOOKUP_CONFIG_PATH, &len);
    LookupConfig cfg;
    bool ok = lookup_config_parse(txt, len, cfg);
    free(txt);
    if (!ok) return;
    if (!wifi_connect(cfg.wifi_ssid, cfg.wifi_password, 10000)) {
        wifi_off();
        LOGI("LOOKUP", "开机: 有待查的词, 但没连上 Wi-Fi");
        return;
    }
    syncClockFromNetwork(cfg.utc_offset);
    lookupEnter();
}

static void lookupExit() {
    wifi_off();
    s_lk.reviewing = false;
    s_lk.nreview = 0;
    s_lk.review_pos = 0;
    s_lk.nadded = 0;
    if (s_lk.deck_changed) {
        s_lk.deck_changed = false;
        switchDeck(s_settings.deck_id);  // 新查的词混进今天的背单词
        s_lk.return_state = s_total ? VIEW_CARD_FRONT : VIEW_DONE_STATE;
    } else if (s_progress) {
        store_load_deck(s_store, s_deck, s_progress);  // 查词时可能改了进度 (放回盒 1)
    }
    s_view_state = s_lk.return_state;
    if (s_view_state == VIEW_CARD_FRONT || s_view_state == VIEW_CARD_BACK) {
        if (s_total == 0 || s_current_index >= s_total) s_view_state = VIEW_DONE_STATE;
    }
    if (s_view_state == VIEW_DONE_STATE) enterDoneState(false);
    updateDisplay(true);
}

// 录音 -> (有网) 识别 -> 查词典; (没网) 存起来回家再查
static void lookupListen() {
    if (!s_lk.cfg_ok) {
        lookupEnter();
        return;
    }
    s_lk.reviewing = false;
    if (!wifi_is_connected()) {
        // 在外面: 只花几秒试一下, 连不上就先录下来
        lookupBusy("正在连接 Wi-Fi", s_lk.cfg.wifi_ssid);
        wifi_connect(s_lk.cfg.wifi_ssid, s_lk.cfg.wifi_password, 5000);
    }
    const bool online = wifi_is_connected();
    if (online) syncClockFromNetwork(s_lk.cfg.utc_offset);
    const uint32_t rate = s_audio.sampleRate();
    int16_t* buf = nullptr;
    size_t frames = 0;
    switch (lookupRecord(&buf, &frames)) {
        case REC_ABORT: lookupExit(); return;
        case REC_NOMEM: lookupMsg("没法录音", "内存不足或音频芯片没有启动"); return;
        case REC_SILENT: lookupMsg("没听到声音", "靠近一点，再按发音键说一次"); return;
        case REC_OK: break;
    }

    if (!online) {
        bool saved = pendingSave(buf, frames, rate);
        free(buf);
        s_lk.pending = pendingCount();
        char d[200];
        if (saved)
            snprintf(d, sizeof(d), "现在没有网\n回家连上 Wi-Fi 会自动帮你查\n已经记下 %d 个词", s_lk.pending);
        else
            snprintf(d, sizeof(d), "已经记了 %d 个，存不下了\n回家查完再记", s_lk.pending);
        lookupMsg(saved ? "已记下" : "记不下了", d, "发音键 再记一个");
        return;
    }

    lookupBusy("识别中", "马上就好");
    char text[256], q[64], err[128];
    AsrResult r = lookupRecognize(buf, frames, rate, text, sizeof(text), q, sizeof(q), err, sizeof(err));
    if (r == ASR_NET_FAIL) {
        // 网络不好: 也存起来, 回头再查
        bool saved = pendingSave(buf, frames, rate);
        free(buf);
        char d[200];
        snprintf(d, sizeof(d), "%s\n%s", err, saved ? "已经先记下，下次有网时自动再查" : "");
        lookupMsg("识别失败", d);
        return;
    }
    free(buf);
    s_last_activity_ms = millis();
    if (r == ASR_UNCLEAR) {
        lookupMsg("没听清", "再按发音键说一次\n不会读就一个一个念字母");
        return;
    }
    if (r == ASR_NOT_FOUND) {
        char d[200];
        if (text_is_chinese(text)) snprintf(d, sizeof(d), "听到的是 “%s”\n换个说法试试，或者直接说英文", text);
        else snprintf(d, sizeof(d), "听到的是 “%s”\n可以再说一次，或者念字母", text);
        lookupMsg("没找到这个词", d);
        return;
    }
    if (lookupLoadCands() == 0) {
        lookupMsg("词典读取失败", "请检查 TF 卡里的 spell/dict 文件夹", "");
        return;
    }
    s_lk.sel = 0;
    // 第一个候选就是听到的词: 直接显示释义 (上拨可回到候选列表)
    if (strcmp(s_lk.cand_entry[0].word, q) == 0) lookupOpenResult(0);
    else {
        s_lk.stage = LK_CANDS;
        updateDisplay(false);
    }
}

static void lookupHandle(input_event_t evt) {
    if (evt == EVT_DIAL_LONG_PRESS) {
        lookupExit();
        return;
    }
    switch (s_lk.stage) {
        case LK_SUMMARY:
            if (evt == EVT_DIAL_CONFIRM) {
                if (s_lk.nadded > 0) {
                    s_lk.browse_pos = 0;
                    s_lk.stage = LK_BROWSE;
                    updateDisplay(false);
                } else {
                    lookupStartReview();
                }
            } else if (evt == EVT_BOOT_CLICK) {
                lookupListen();
            }
            return;
        case LK_BROWSE:
            if (evt == EVT_DIAL_UP && s_lk.browse_pos > 0) {
                s_lk.browse_pos--;
                updateDisplay(false);
            } else if (evt == EVT_DIAL_DOWN || evt == EVT_DIAL_CONFIRM) {
                if (s_lk.browse_pos + 1 < s_lk.nadded) {
                    s_lk.browse_pos++;
                    updateDisplay(false);
                } else {
                    lookupStartReview();
                }
            } else if (evt == EVT_BOOT_CLICK) {
                lookupListen();
            }
            return;
        case LK_CANDS: {
            const int n_extra = s_lk.reviewing ? 2 : 1;
            const int total = s_lk.ncand + n_extra;
            if (evt == EVT_DIAL_UP) {
                s_lk.sel = (s_lk.sel + total - 1) % total;
                updateDisplay(false);
            } else if (evt == EVT_DIAL_DOWN) {
                s_lk.sel = (s_lk.sel + 1) % total;
                updateDisplay(false);
            } else if (evt == EVT_BOOT_CLICK || (evt == EVT_DIAL_CONFIRM && s_lk.sel == s_lk.ncand)) {
                // 都不是, 重新说 (回家选词时这一个就算过了)
                if (s_lk.reviewing) s_lk.review_pos++;
                lookupListen();
            } else if (evt == EVT_DIAL_CONFIRM && s_lk.sel > s_lk.ncand) {
                s_lk.review_pos++;  // 跳过
                lookupStartReview();
            } else if (evt == EVT_DIAL_CONFIRM) {
                if (s_lk.reviewing) {
                    DictEntry e = s_lk.cand_entry[s_lk.sel];
                    lookupResolveLemma(e);
                    lookupAddWord(e);
                    s_lk.review_pos++;
                    lookupStartReview();
                } else {
                    lookupOpenResult(s_lk.sel);
                }
            }
            return;
        }
        case LK_RESULT:
            if (evt == EVT_DIAL_CONFIRM) lookupConfirmResult();
            else if (evt == EVT_DIAL_UP && s_lk.ncand > 1) {
                s_lk.stage = LK_CANDS;
                updateDisplay(false);
            } else if (evt == EVT_DIAL_DOWN && lookupReviewLeft()) {
                lookupStartReview();
            } else if (evt == EVT_BOOT_CLICK) {
                lookupListen();
            }
            return;
        case LK_MSG:
            if (evt == EVT_DIAL_CONFIRM && lookupReviewLeft()) lookupStartReview();
            else if (evt == EVT_BOOT_CLICK) lookupListen();
            return;
        default:
            if (evt == EVT_BOOT_CLICK) lookupListen();
            return;
    }
}
// 电源键长按关机: 全刷关机页 (断电后画面保留) -> 屏幕休眠 -> AXP2101 软关机
static void powerOffDevice(bool auto_off = false) {
    if (s_view_state == VIEW_MENU_MODAL) applyMenuSettings();
    const char *off_en, *off_ipa, *off_ex;
    pickPowerOffWord(&off_en, &off_ipa, &off_ex);
    uint32_t t0 = millis();
    s_ui->renderPowerOff(off_en, off_ipa, off_ex);
    uint32_t render_ms = millis() - t0;
    s_epd.displayFull();
    s_epd.sleep();
    Serial.flush();
    LOGI("PWR", "%s (关机页绘制 %lu ms)", auto_off ? "10 分钟没操作, 自动关机" : "长按电源键关机",
         (unsigned long)render_ms);
    s_pmic.powerOff();

    // 仍在运行说明未断电 (插着 USB 等外部供电时可能如此): 恢复当前页面继续使用
    delay(3000);
    LOGW("PWR", "软关机未生效 (可能有外部供电), 恢复显示");
    updateDisplay(true);
}

// ---------------------------------------------------------------------------
// MCU 浅睡眠: 屏幕已休眠且用电池时进入; 拨轮/BOOT 按下 (低电平) 或定时器唤醒
// RAM/PSRAM 保持, 醒来后从原处继续 (停在同一张卡)
// ---------------------------------------------------------------------------
static const int WAKE_PINS[] = {DIAL_UP_PIN, DIAL_CONFIRM_PIN, DIAL_DOWN_PIN, BTN_BOOT_PIN};

static bool anyButtonPressed() {
    for (int pin : WAKE_PINS) {
        if (digitalRead(pin) == LOW) return true;
    }
    return digitalRead(BTN_PWR_PIN) == HIGH;
}

// 最近一次浅睡眠的结果 (醒来瞬间 USB 串口可能尚未重连, 日志会丢, 用 'i' 命令查询)
static uint32_t s_sleep_count = 0;
static uint32_t s_last_sleep_ms = 0;
static esp_sleep_wakeup_cause_t s_last_wake_cause = ESP_SLEEP_WAKEUP_UNDEFINED;

static const char* wakeCauseName(esp_sleep_wakeup_cause_t cause) {
    switch (cause) {
        case ESP_SLEEP_WAKEUP_GPIO:  return "按键";
        case ESP_SLEEP_WAKEUP_TIMER: return "定时器";
        default:                     return "其他";
    }
}

// 每分钟随电量轮询检查学习日 (凌晨 4 点换天, 或刚对过时):
// 停在完成页就直接开始新一天; 正在背卡则评完当前这张再换队列
static void checkDayChange() {
    if (s_view_state == VIEW_ERROR) return;
    int32_t today = readToday();
    if (today == s_today) return;
    LOGI("DAY", "学习日 %ld -> %ld (%s)", (long)s_today, (long)today,
         s_view_state == VIEW_DONE_STATE ? "在完成页, 直接开始" : "评完当前这张再换");
    s_today = today;
    study_roll_day(s_state, today);
    if (s_view_state == VIEW_DONE_STATE) {
        rebuildQueue(false);
        if (s_total) {
            s_view_state = VIEW_CARD_FRONT;
            autoSpeakNewCard();
            updateDisplay(true);
        }
    } else {
        s_day_pending = true;
    }
}

// 实测: 用电池浅睡眠过之后再插 USB, 电脑不会识别出 USB 串口 (插拔也不行, 只能重启)。
// 检测到刚插上 USB 时拉低再放开 D+ 上拉, 让电脑重新枚举
static void reattachUsb() {
    USB_SERIAL_JTAG.conf0.pad_pull_override = 1;
    USB_SERIAL_JTAG.conf0.dp_pullup = 0;
    delay(20);
    USB_SERIAL_JTAG.conf0.dp_pullup = 1;
    USB_SERIAL_JTAG.conf0.pad_pull_override = 0;
    LOGI("USB", "插上 USB, 重新连接 USB 串口");
}

static void enterLightSleep(uint32_t timer_ms) {
    for (int pin : WAKE_PINS) gpio_wakeup_enable((gpio_num_t)pin, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_PWR_PIN, GPIO_INTR_HIGH_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup((uint64_t)timer_ms * 1000ULL);
    Serial.println("[SLEEP] MCU 进入浅睡眠");
    Serial.flush();

    uint32_t t0 = millis();
    esp_light_sleep_start();
    s_last_wake_cause = esp_sleep_get_wakeup_cause();
    s_last_sleep_ms = millis() - t0;
    s_sleep_count++;

    for (int pin : WAKE_PINS) gpio_wakeup_disable((gpio_num_t)pin);
    gpio_wakeup_disable((gpio_num_t)BTN_PWR_PIN);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    Serial.printf("[SLEEP] 唤醒: %s, 睡了 %lu ms\n", wakeCauseName(s_last_wake_cause),
                  (unsigned long)s_last_sleep_ms);
}

static input_event_t s_serial_evt = EVT_NONE;  // 串口模拟的按键

void loop() {
    // 串口调试命令: 'p' 电源寄存器; 't' 1kHz 测试音; 'w' 播放当前单词; 's' 浅睡 5 秒; 'i' 睡眠统计; 'd' TF 卡状态; 'U/C/D/B/L' 模拟按键; '#...' TF 卡文件传输
    if (Serial.available()) {
        int cmd = Serial.read();
        // 'U' 'C' 'D' 'B' 'L' 模拟拨轮上拨/中键/下拨/BOOT 单击/BOOT 长按 (上板自动测试用)
        if (cmd == 'U') s_serial_evt = EVT_DIAL_UP;
        if (cmd == 'C') s_serial_evt = EVT_DIAL_CONFIRM;
        if (cmd == 'D') s_serial_evt = EVT_DIAL_DOWN;
        if (cmd == 'B') s_serial_evt = EVT_BOOT_CLICK;
        if (cmd == 'L') s_serial_evt = EVT_BOOT_LONG_PRESS;
        if (cmd == '#') serial_fs_handle_command();  // TF 卡文件传输, 见 serial_fs.h
        if (cmd == 'p') s_pmic.dumpStatus();
        if (cmd == 't') s_audio.playTone(1000, 500);
        if (cmd == 'w') speakCurrentWord();
        if (cmd == 's') enterLightSleep(5000);  // 调试: 强制浅睡眠 5 秒 (插 USB 时也执行)
        if (cmd == 'g') {  // 调试: 只在画布上画关机页并计时, 不关机, 然后全刷恢复当前页面
            uint32_t t0 = millis();
            const char *e1, *e2, *e3;
            pickPowerOffWord(&e1, &e2, &e3);
            s_ui->renderPowerOff(e1, e2, e3);
            Serial.printf("[UI] 关机页绘制 %lu ms\n", (unsigned long)(millis() - t0));
            updateDisplay(true);
        }
        if (cmd == 'd') {
            Serial.printf("[SD] %s, %u-bit, %lu MB\n", sdcard_is_mounted() ? "已挂载" : "未挂载",
                          sdcard_bus_width(), (unsigned long)sdcard_size_mb());
            sdcard_list_dir(SPELL_ROOT_DIR);
            sdcard_list_dir(SPELL_ROOT_DIR "/decks");
            LocalDateTime now;
            if (rtc_read(now)) {
                Serial.printf("[RTC] %04d-%02d-%02d %02d:%02d:%02d, 学习日 %ld\n", now.year, now.month, now.day,
                              now.hour, now.minute, now.second, (long)study_day(datetime_to_epoch(now)));
            } else {
                Serial.println("[RTC] 时间无效 (未对时)");
            }
            size_t sl = 0;
            char* sj = sdcard_read_file(SPELL_ROOT_DIR "/userdata/settings.json", &sl);
            Serial.printf("[SD] settings.json: %s\n", sj ? sj : "(无)");
            free(sj);
            if (s_view_state == VIEW_ERROR) {
                Serial.printf("[DECK] 错误: %s - %s\n", s_error_title, s_error_detail);
            } else {
                Serial.printf("[DECK] %s (%s): %d 张, 分类 %s -> %d 张; 学习日 %ld%s, 今日新词 %d/%d, 本轮第 %d/%d 张 %s%s\n",
                              s_deck.id, s_deck.name, s_deck.count, s_settings.cat_filter, s_cand_count,
                              (long)s_today, s_rtc_valid ? "" : " (RTC 无效)", s_state.new_today,
                              s_settings.new_per_day, s_current_index + 1, s_total,
                              s_total && s_current_index < s_total ? currentCard().en : "-",
                              s_day_pending ? ", 待换天" : "");
            }
        }
        if (cmd == 'i') {
            Serial.printf("[SLEEP] 共 %lu 次, 最近一次: %s 唤醒, 睡了 %lu ms\n", (unsigned long)s_sleep_count,
                          wakeCauseName(s_last_wake_cause), (unsigned long)s_last_sleep_ms);
        }
    }

    input_event_t evt = s_dial.poll();
    if (s_serial_evt != EVT_NONE) {
        evt = s_serial_evt;
        s_serial_evt = EVT_NONE;
    }

    if (evt != EVT_NONE) {
        s_last_activity_ms = millis();
        if (evt == EVT_PWR_LONG_PRESS) {
            powerOffDevice();
        } else if (s_view_state == VIEW_ERROR) {
            // 错误页只响应电源键
        } else if (s_view_state == VIEW_MENU_MODAL) {
            handleMenuEvent(evt);
        } else if (s_view_state == VIEW_LOOKUP) {
            lookupHandle(evt);
        } else if (s_view_state == VIEW_MILESTONE) {
            if (evt == EVT_DIAL_CONFIRM || evt == EVT_DIAL_DOWN) {  // 庆祝完 -> 完成页
                if (s_milestone_idx >= 0) s_log.shown |= 1u << s_milestone_idx;
                saveStudyLog();
                s_view_state = VIEW_DONE_STATE;
                updateDisplay(false);
            }
        } else switch (evt) {
            case EVT_DIAL_UP:
            case EVT_DIAL_CONFIRM:
            case EVT_DIAL_DOWN:
                handleReviewAction(review_action(s_view_state, evt));
                break;

            case EVT_BOOT_CLICK:
                Serial.printf("[EVENT] 短按 BOOT 键 -> 发音: %s (%s)\n",
                              currentCard().en, currentCard().ipa);
                speakCurrentWord();
                break;

            case EVT_DIAL_LONG_PRESS:
                Serial.println("[EVENT] 长按中键 -> 查单词");
                lookupEnter();
                break;

            case EVT_BOOT_LONG_PRESS: {
                Serial.println("[EVENT] 长按 BOOT 键 -> 打开设置");
                LocalDateTime now;
                bool clock_ok = rtc_read(now);
                s_menu.open(s_settings, s_decks, s_deck_count, clock_ok ? &now : nullptr);
                s_menu_return_state = s_view_state;
                s_view_state = VIEW_MENU_MODAL;
                updateDisplay(false);
                break;
            }

            default:
                break;
        }
    }

    if (millis() - s_last_power_poll_ms >= POWER_POLL_MS) {
        s_last_power_poll_ms = millis();
        bool was_usb = s_usb_powered;
        s_usb_powered = s_pmic.isVbusPresent();
        if (s_usb_powered && !was_usb) reattachUsb();
        checkDayChange();
        int pct = s_pmic.getBatteryPercent();
        bool charging = s_pmic.isCharging();
        if (pct >= 0 && pct <= 2 && !charging && !s_usb_powered) {
            // 快没电了: 存好进度, 显示没电页再关机 (断电后画面保留)
            LOGW("PWR", "电量 %d%%, 自动关机", pct);
            if (s_view_state == VIEW_MENU_MODAL) applyMenuSettings();
            s_ui->renderLowBattery();
            s_epd.displayFull();
            s_epd.sleep();
            Serial.flush();
            s_pmic.powerOff();
            delay(3000);
        }
        if (pct != s_shown_battery || charging != s_shown_charging) {
            LOGI("PWR", "电量 %d%% -> %d%%, 充电 %d -> %d", s_shown_battery, pct, s_shown_charging, charging);
            updateDisplay(false);
        }
    }

    // 查词页 2 分钟没操作: 回背单词, 关掉 Wi-Fi 省电
    if (s_view_state == VIEW_LOOKUP && millis() - s_last_activity_ms > LOOKUP_IDLE_EXIT_MS) {
        LOGI("LOOKUP", "2 分钟没操作, 回到背单词");
        lookupExit();
        s_last_activity_ms = millis();
    }

    // 用电池时 10 分钟没操作: 自动关机 (进度每张都已存好; 插着 USB 时不关)
    if (s_view_state != VIEW_LOOKUP && !s_usb_powered && millis() - s_last_activity_ms > AUTO_OFF_MS) {
        powerOffDevice(true);
        s_last_activity_ms = millis();
    }

    if (!s_epd.isAsleep() && millis() - s_last_activity_ms > EPD_IDLE_SLEEP_MS) {
        s_epd.sleep();
    }

    LightSleepInputs sleep_in = {s_epd.isAsleep(), s_usb_powered, anyButtonPressed(), s_player.isPlaying()};
    if (s_view_state != VIEW_LOOKUP && should_light_sleep(sleep_in)) {  // 查词时保持 Wi-Fi
        // 定时醒来一次, 让电量轮询照常执行 (状态变化时刷新状态栏)
        enterLightSleep(POWER_POLL_MS);
        return;
    }

    delay(2);
}
