#ifndef ASR_CLIENT_H
#define ASR_CLIENT_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file asr_client.h
 * @brief Wi-Fi 与阿里云百炼 Paraformer 实时语音识别 (WebSocket)
 *  流程: 连接 wss://<host>/api-ws/v1/inference/ -> run-task -> 等 task-started -> 发 PCM -> finish-task
 *        -> 收 result-generated (sentence_end 的文本拼起来) -> task-finished
 */

// 连接 Wi-Fi (已连上则直接返回 true)
bool wifi_connect(const char* ssid, const char* password, uint32_t timeout_ms);
bool wifi_is_connected();
void wifi_off();

// 识别一段单声道 16-bit PCM; 成功时 text 为识别文字 (可能为空串: 没听到话), 失败时 err 为原因
bool asr_recognize(const char* host, const char* api_key, const int16_t* pcm, size_t samples, int sample_rate,
                   char* text, size_t text_len, char* err, size_t err_len);

#endif // ASR_CLIENT_H
