#ifndef DICT_LOOKUP_H
#define DICT_LOOKUP_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file dict_lookup.h
 * @brief 离线词典查找 (纯逻辑, 可在主机上测试)
 *  dict.idx: 按单词排序的 32 字节记录 = 单词 (26 字节, 小写, 0 结尾) + uint16 LE 常用度 (越小越常用, 变形 65535)
 *            + uint32 LE 偏移 (dict.dat 内)
 *  dict.dat: 每行 "word\tipa\tzh\tdef" 或 "form\t=lemma" (屈折形式指向原形)
 */

#define DICT_REC_SIZE  32
#define DICT_WORD_MAX  26
#define DICT_MAX_CANDS 5

struct DictIndex {
    const uint8_t* data;  // dict.idx 整个文件 (调用方读进内存, 约 2MB, 放 PSRAM)
    int            count; // 记录数 = 文件大小 / 32
};

struct DictEntry {
    char word[DICT_WORD_MAX];
    char ipa[64];
    char zh[160];
    char def[224];
    char ex_en[160];  // 例句 (Tatoeba), 可能为空
    char ex_zh[96];
    char lemma[DICT_WORD_MAX];  // 非空表示这是变形, 原形是 lemma
};

const char* dict_word_at(const DictIndex& d, int i);
uint32_t    dict_offset_at(const DictIndex& d, int i);
uint16_t    dict_rank_at(const DictIndex& d, int i);

// 精确查找 (word 须已小写), 返回记录下标或 -1
int dict_find(const DictIndex& d, const char* word);

// 候选词: 精确命中排第一 (也试空格换连字符、去空格), 其后按编辑距离 (1, 2)、前缀相似、常用度排序,
// 变形 (如 dilemmas) 排在原形词后面; 最多 max 个, 返回个数
// 以 prefix 开头的词, 按常用度排序 (变形词跳过), 返回个数
int dict_prefix(const DictIndex& d, const char* prefix, int* out, int max);
// 以 prefix 开头的词里, 下一个字母最可能是哪个 (按常用度加权); 没有返回 0
char dict_next_letter(const DictIndex& d, const char* prefix);
int dict_suggest(const DictIndex& d, const char* query, int* out, int max);

// 解析 dict.dat 的一行 (会改写 line); 成功返回 true
bool dict_parse_line(char* line, DictEntry& e);

// 语音识别文本 -> 查询词: 转小写、去标点; 全是单个字母 (念字母拼写) 时拼成一个词;
// 不超过 3 个词时取整句 (可能是词组); 更长的句子取词典里最不常用的那个词 (d 为 nullptr 时取第一个词)。
// 返回 out 是否非空
bool asr_to_query(const char* asr_text, char* out, size_t out_len, const DictIndex* d = nullptr);

// ---- 中文反查: 说中文查英文 ----
//  zh.idx: 按中文 (UTF-8 字节序) 排序的 32 字节记录 = 中文 (28 字节, 0 结尾) + uint32 LE 偏移 (zh.dat 内)
//  zh.dat: 每行 "中文\t英文1\t英文2..." (最多 ZH_MAX_WORDS 个, 常用的排前面)
#define ZH_REC_SIZE  32
#define ZH_TERM_MAX  28
#define ZH_MAX_WORDS 5

// 读第 i 条记录到 rec; 失败返回 false (设备上从 TF 卡读, 测试里从内存读)
typedef bool (*zh_read_rec_fn)(void* ctx, int i, uint8_t* rec);
struct ZhIndex {
    int            count;
    zh_read_rec_fn read;
    void*          ctx;
};

// 识别结果是不是中文: 有汉字且没有英文字母
bool text_is_chinese(const char* s);
// 中文识别结果 -> 查询词: 只留汉字, 去掉 "用英语怎么说" "是什么意思" 这类话; 返回是否非空
bool zh_clean_query(const char* text, char* out, size_t out_len);
// 精确查找, 找到返回记录下标并写 off (zh.dat 偏移), 否则 -1
int zh_find(const ZhIndex& z, const char* term, uint32_t* off);
// 先查整句, 查不到再找句子里最长的、词典里有的词; matched 写成命中的中文词
bool zh_match(const ZhIndex& z, const char* query, char* matched, size_t matched_len, uint32_t* off);
// 解析 zh.dat 一行 (会改写 line): words 指向各个英文词, 返回个数
int zh_parse_line(char* line, char** words, int max);

#endif // DICT_LOOKUP_H
