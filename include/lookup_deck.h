#ifndef LOOKUP_DECK_H
#define LOOKUP_DECK_H

#include <stddef.h>
#include "dict_lookup.h"
#include "spell_types.h"

/**
 * @file lookup_deck.h
 * @brief "查过的词" 词库 (TF 卡 decks/lookup.json, 只在板子上生成, 不随词库包覆盖)
 */

#define LOOKUP_DECK_ID   "lookup"
#define LOOKUP_DECK_FILE "lookup.json"
#define LOOKUP_DECK_NAME "查过的词"

// 把一个词加进词库 JSON (json_in 可为空, 表示新建); 已有同一个词时不重复加, *added 为 false。
// 写到 out, 返回长度; 缓冲不够或输入损坏返回 0
size_t lookup_deck_add(const char* json_in, size_t len, const DictEntry& e, const char* cat, char* out, size_t out_cap,
                       bool* added);

// manifest 里没有 lookup 词库时补一条 (只改内存里的列表); 返回新的个数
int lookup_deck_ensure_listed(DeckEntry* decks, int n, int max);

#endif // LOOKUP_DECK_H
