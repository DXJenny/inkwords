#include "asr_client.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <esp_random.h>

bool wifi_is_connected() { return WiFi.status() == WL_CONNECTED; }

bool wifi_connect(const char* ssid, const char* password, uint32_t timeout_ms) {
    if (wifi_is_connected()) return true;
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(true);
    WiFi.begin(ssid, password);
    uint32_t t0 = millis();
    while (!wifi_is_connected() && millis() - t0 < timeout_ms) delay(100);
    Serial.printf("[WIFI] %s %s (%lu ms)\n", ssid, wifi_is_connected() ? "已连接" : "连接失败",
                  (unsigned long)(millis() - t0));
    return wifi_is_connected();
}

void wifi_off() {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}

// ---- 一次识别任务的状态 (WebSocket 回调里更新) ----
namespace {
struct AsrState {
    bool connected = false;
    bool closed = false;
    bool started = false;
    bool finished = false;
    bool failed = false;
    char text[256] = "";
    char partial[256] = "";
    char err[128] = "";
    int disconnects = 0;
};
AsrState* g_st = nullptr;

void onEvent(WStype_t type, uint8_t* payload, size_t length) {
    if (!g_st) return;
    switch (type) {
        case WStype_CONNECTED:
            g_st->connected = true;
            break;
        case WStype_DISCONNECTED:
            g_st->disconnects++;
            // 还没连上时的断开: 库会按 setReconnectInterval 再试, 不算结束
            if (g_st->connected) g_st->closed = true;
            break;
        case WStype_ERROR:
            if (!g_st->err[0])
                snprintf(g_st->err, sizeof(g_st->err), "连接出错: %.*s", (int)(length > 80 ? 80 : length), (const char*)payload);
            break;
        case WStype_TEXT: {
            JsonDocument doc;
            if (deserializeJson(doc, payload, length)) break;
            const char* ev = doc["header"]["event"] | "";
            if (!strcmp(ev, "task-started")) {
                g_st->started = true;
            } else if (!strcmp(ev, "result-generated")) {
                JsonObjectConst s = doc["payload"]["output"]["sentence"];
                if (s["heartbeat"] | false) break;
                const char* t = s["text"] | "";
                if (s["sentence_end"] | false) {
                    size_t used = strlen(g_st->text);
                    snprintf(g_st->text + used, sizeof(g_st->text) - used, "%s%s", used ? " " : "", t);
                    g_st->partial[0] = '\0';
                } else {
                    snprintf(g_st->partial, sizeof(g_st->partial), "%s", t);
                }
            } else if (!strcmp(ev, "task-finished")) {
                g_st->finished = true;
            } else if (!strcmp(ev, "task-failed")) {
                g_st->failed = true;
                snprintf(g_st->err, sizeof(g_st->err), "%s", doc["header"]["error_message"] | "识别失败");
            }
            break;
        }
        default:
            break;
    }
}

void make_uuid(char* out) {  // 32 位十六进制, 不带连字符
    for (int i = 0; i < 4; i++) sprintf(out + i * 8, "%08lx", (unsigned long)esp_random());
}

// 一边跑 WebSocket 事件循环一边等条件成立
template <typename F>
bool pump_until(WebSocketsClient& ws, F done, uint32_t timeout_ms) {
    uint32_t t0 = millis();
    while (millis() - t0 < timeout_ms) {
        ws.loop();
        if (done()) return true;
        if (g_st->failed || g_st->closed) return false;
        delay(5);
    }
    return false;
}
}  // namespace

bool asr_recognize(const char* host, const char* api_key, const int16_t* pcm, size_t samples, int sample_rate,
                   char* text, size_t text_len, char* err, size_t err_len) {
    text[0] = '\0';
    err[0] = '\0';
    if (!wifi_is_connected()) {
        snprintf(err, err_len, "Wi-Fi 没连上");
        return false;
    }
    // 诊断信息: 域名解析 + 内部内存 (TLS 握手要几十 KB 的连续内部内存)
    IPAddress ip;
    if (!WiFi.hostByName(host, ip)) {
        snprintf(err, err_len, "找不到 %s (域名解析失败)", host);
        Serial.printf("[ASR] DNS 失败: %s\n", host);
        return false;
    }
    Serial.printf("[ASR] %s -> %s, 内部内存 最大块 %u KB / 共 %u KB\n", host, ip.toString().c_str(),
                  (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    WiFi.setSleep(false);  // 识别期间关掉 Wi-Fi 省电模式, 收发更稳
    AsrState st;
    g_st = &st;
    WebSocketsClient ws;
    static char headers[600];  // Key 可能有几百个字符
    snprintf(headers, sizeof(headers), "Authorization: bearer %s", api_key);
    Serial.printf("[ASR] API Key 长度 %u\n", (unsigned)strlen(api_key));
    ws.setExtraHeaders(headers);
    ws.onEvent(onEvent);
    ws.setReconnectInterval(1500);  // 第一次没连上时 1.5 秒后再试
    ws.beginSSL(host, 443, "/api-ws/v1/inference/", "", "");  // TODO: 换成校验证书

    bool ok = pump_until(ws, [&] { return st.connected; }, 15000);
    Serial.printf("[ASR] WebSocket %s (断开 %d 次)\n", ok ? "已连接" : "没连上", st.disconnects);
    char task_id[40];
    make_uuid(task_id);
    if (ok) {
        char run[512];
        snprintf(run, sizeof(run),
                 "{\"header\":{\"action\":\"run-task\",\"task_id\":\"%s\",\"streaming\":\"duplex\"},"
                 "\"payload\":{\"task_group\":\"audio\",\"task\":\"asr\",\"function\":\"recognition\","
                 "\"model\":\"paraformer-realtime-v2\",\"parameters\":{\"format\":\"pcm\",\"sample_rate\":%d,"
                 "\"language_hints\":[\"en\",\"zh\"],\"disfluency_removal_enabled\":true},\"input\":{}}}",
                 task_id, sample_rate);
        ws.sendTXT(run);
        ok = pump_until(ws, [&] { return st.started; }, 6000);
    }
    if (ok) {
        // 每包 100ms 音频; 比实时快约 4 倍地发出去
        const size_t chunk = (size_t)sample_rate / 10;
        for (size_t off = 0; off < samples && ok; off += chunk) {
            size_t n = samples - off < chunk ? samples - off : chunk;
            ok = ws.sendBIN((const uint8_t*)(pcm + off), n * sizeof(int16_t));
            uint32_t t0 = millis();
            while (millis() - t0 < 25) { ws.loop(); delay(2); }
            if (st.failed || st.closed) ok = false;
        }
    }
    if (ok) {
        char fin[200];
        snprintf(fin, sizeof(fin),
                 "{\"header\":{\"action\":\"finish-task\",\"task_id\":\"%s\",\"streaming\":\"duplex\"},"
                 "\"payload\":{\"input\":{}}}", task_id);
        ws.sendTXT(fin);
        ok = pump_until(ws, [&] { return st.finished; }, 10000);
    }
    ws.disconnect();
    g_st = nullptr;
    WiFi.setSleep(true);

    if (!st.connected && !st.err[0]) {
        // 再单独做一次 TLS 连接, 看具体卡在哪一步
        WiFiClientSecure c;
        c.setInsecure();
        c.setTimeout(8);
        bool tls = c.connect(host, 443);
        char tls_err[80] = "";
        if (!tls) c.lastError(tls_err, sizeof(tls_err));
        c.stop();
        Serial.printf("[ASR] TLS 诊断: %s %s\n", tls ? "能连上" : "连不上", tls_err);
        if (tls) snprintf(st.err, sizeof(st.err), "服务器拒绝了连接 (握手失败)");
        else snprintf(st.err, sizeof(st.err), "加密连接失败: %s", tls_err[0] ? tls_err : "超时");
    }

    if (!st.text[0] && st.partial[0]) snprintf(st.text, sizeof(st.text), "%s", st.partial);
    snprintf(text, text_len, "%s", st.text);
    if (!ok) {
        if (st.err[0]) snprintf(err, err_len, "%s", st.err);
        else if (!st.connected) snprintf(err, err_len, "连不上识别服务, 请检查网络");
        else if (!st.started) snprintf(err, err_len, "识别服务没有响应, 请检查 API Key");
        else snprintf(err, err_len, "识别超时");
        Serial.printf("[ASR] 失败: %s\n", err);
        return text[0] != '\0';  // 超时但已有结果时仍算成功
    }
    Serial.printf("[ASR] 识别结果: \"%s\"\n", text);
    return true;
}
