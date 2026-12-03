#ifndef STUDY_LOG_H
#define STUDY_LOG_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file study_log.h
 * @brief 背过单词的日子 (TF 卡 userdata/study_log.txt): 本周打卡、连续天数、累计天数里程碑
 *        纯逻辑, 可在主机上测试
 */

#define STUDY_LOG_MAX 2000

struct StudyLog {
    int32_t  days[STUDY_LOG_MAX];  // 背过的学习日, 升序, 不重复
    int      n;
    uint32_t shown;                // 已经庆祝过的里程碑 (bit i 对应 study_log_milestone(i))
};

// 文本格式: 第一行 "shown <十进制>", 之后每行一个学习日
bool   study_log_parse(const char* text, size_t len, StudyLog& log);
size_t study_log_serialize(const StudyLog& log, char* out, size_t cap);

// 记下今天背过; 返回 true 表示是新的一天 (需要写回)
bool study_log_mark(StudyLog& log, int32_t day);
bool study_log_has(const StudyLog& log, int32_t day);

// 学习日是星期几: 0 = 周一 ... 6 = 周日 (1970-01-01 是周四)
int study_weekday(int32_t day);
// 本周 (周一到周日) 哪几天背过: bit0 = 周一
uint8_t study_log_week_mask(const StudyLog& log, int32_t today);
// 连续天数: 到 today 为止 (today 没背就从昨天往前数)
int study_log_streak(const StudyLog& log, int32_t today);

// 里程碑: 7, 14, 30, 60, 100, 180, 365, 500, 730, 1000 天; i 超出返回 0
int study_log_milestone(int i);
// 已累计 log.n 天, 有没庆祝过的里程碑就返回它的下标, 否则 -1
int study_log_pending_milestone(const StudyLog& log);
// 下一个里程碑的天数 (都过了返回 0)
int study_log_next_milestone(const StudyLog& log);

#endif // STUDY_LOG_H
