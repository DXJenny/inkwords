#ifndef LOOKUP_CONFIG_H
#define LOOKUP_CONFIG_H

#include <stddef.h>

/**
 * @file lookup_config.h
 * @brief 查单词的配置 (TF 卡 spell/config/lookup.txt, 纯逻辑可在主机上测试)
 *  每行 key=value, # 开头为注释:
 *    wifi_ssid=家里的WiFi名
 *    wifi_password=WiFi密码
 *    api_key=阿里云百炼的 API Key (sk-...)
 *    asr_host=dashscope.aliyuncs.com   (可选)
 *    utc_offset=8                       (可选, 联网对时用的时区, 默认北京时间 +8)
 */

#define LOOKUP_CONFIG_PATH "/sdcard/spell/config/lookup.txt"

struct LookupConfig {
    char wifi_ssid[33];
    char wifi_password[65];
    char api_key[512];  // 新版百炼的 Key 很长 (几百个字符), 不只是 sk- 开头的短 Key
    char asr_host[96];
    int utc_offset;     // 小时, 默认 8 (北京时间)
};

// 解析配置文本; 缺 wifi_ssid 或 api_key 时返回 false (其余字段照样填)
bool lookup_config_parse(const char* text, size_t len, LookupConfig& cfg);

#endif // LOOKUP_CONFIG_H
