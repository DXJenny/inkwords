#include "lookup_deck.h"
#include <ArduinoJson.h>
#include <string.h>
#include <stdio.h>

size_t lookup_deck_add(const char* json_in, size_t len, const DictEntry& e, const char* cat, char* out, size_t out_cap,
                       bool* added) {
    *added = false;
    JsonDocument doc;
    if (json_in && len > 0) {
        if (deserializeJson(doc, json_in, len)) return 0;
    }
    doc["id"] = LOOKUP_DECK_ID;
    doc["name"] = LOOKUP_DECK_NAME;
    JsonArray cards = doc["cards"].is<JsonArray>() ? doc["cards"].as<JsonArray>() : doc["cards"].to<JsonArray>();
    for (JsonObject c : cards) {
        if (strcmp(c["en"] | "", e.word) == 0) {
            size_t need = measureJson(doc) + 1;
            return need <= out_cap ? serializeJson(doc, out, out_cap) : 0;
        }
    }
    JsonObject c = cards.add<JsonObject>();
    char key[48];
    snprintf(key, sizeof(key), "lookup-%s", e.word);
    c["key"] = key;
    c["en"] = e.word;
    if (e.ipa[0]) c["ipa"] = e.ipa;
    c["zh"] = e.zh;
    if (e.def[0]) c["def"] = e.def;
    if (e.ex_en[0]) c["ex"] = e.ex_en;
    if (cat && *cat) c["cat"] = cat;
    doc["count"] = cards.size();
    size_t need = measureJson(doc) + 1;
    if (need > out_cap) return 0;
    *added = true;
    return serializeJson(doc, out, out_cap);
}

int lookup_deck_ensure_listed(DeckEntry* decks, int n, int max) {
    for (int i = 0; i < n; i++)
        if (strcmp(decks[i].id, LOOKUP_DECK_ID) == 0) return n;
    if (n >= max) return n;
    DeckEntry& d = decks[n];
    memset(&d, 0, sizeof(d));
    snprintf(d.id, sizeof(d.id), "%s", LOOKUP_DECK_ID);
    snprintf(d.file, sizeof(d.file), "%s", LOOKUP_DECK_FILE);
    snprintf(d.label, sizeof(d.label), "%s", LOOKUP_DECK_NAME);
    return n + 1;
}
