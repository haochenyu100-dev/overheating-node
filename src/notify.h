#pragma once
// ============================================================================
//  Mobile alert push (Route A: standalone background task) -- src/notify.h
//
//  Design principles (strictly follows docs/SAFETY.md):
//    1. Strictly non-blocking: main loop() (Core 1) only enqueues a struct to
//       a FreeRTOS queue (<1 ms); actual HTTPS POST runs in a dedicated Core 0
//       task not registered with loop WDT, so external timeouts never affect
//       sampling, buzzer, LED, or flash logging.
//    2. Edge-First: without credentials, WiFi, or on push failure, only increment
//       fail counter; local control loop and MQTT keep running normally.
//    3. Anti-spam + no missed escalations: fires on state transitions; same-level
//       or downgrade transitions respect cooldown (default 5 min), while risk
//       escalations (e.g. PRED -> WARN -> ALARM / FAIL) bypass cooldown.
//    4. Simulated data always tagged: when SIM mode is active, title and body
//       are forced to include a [SIM] tag.
//
//  Supported channels (configured in local include/secrets.h, gitignored):
//    - PushPlus (WeChat push, primary): #define PUSHPLUS_TOKEN "your_token"
//    - Group bot Webhook (optional)   : #define WEBHOOK_URL    "https://..."
//                                       #define WEBHOOK_KIND   "feishu" // or dingtalk / wecom
// ============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#if __has_include("secrets.h")
#include "secrets.h"
#endif

#ifndef PUSHPLUS_TOKEN
#define PUSHPLUS_TOKEN ""
#endif

// PushPlus channels (comma-separated: wechat / app / extension / mail / qq / cp / webhook / sms / voice)
// Normal events (anticipatory / WARNING / recovery / test) use PUSHPLUS_CHANNELS;
// Severe alerts (ALARM / FAIL) use PUSHPLUS_ALARM_CHANNELS if configured, else fall back to PUSHPLUS_CHANNELS.
#ifndef PUSHPLUS_CHANNELS
#define PUSHPLUS_CHANNELS "wechat"
#endif

#ifndef PUSHPLUS_ALARM_CHANNELS
#define PUSHPLUS_ALARM_CHANNELS ""
#endif

#ifndef WEBHOOK_URL
#define WEBHOOK_URL ""
#endif

#ifndef WEBHOOK_KIND
#define WEBHOOK_KIND "feishu"   // Supported: "feishu" | "dingtalk" | "wecom"
#endif

#ifndef NOTIFY_COOLDOWN_MS
#define NOTIFY_COOLDOWN_MS 300000UL   // Same-level alert cooldown: 5 min to prevent threshold chatter spam
#endif

#ifndef NOTIFY_RECOVER_COOLDOWN_MS
#define NOTIFY_RECOVER_COOLDOWN_MS 60000UL  // Minimum interval for recovery notification: 60 s
#endif

// Alert severity levels (higher = more urgent; escalations bypass cooldown immediately)
enum NotifyLevel : uint8_t {
  NTF_NONE       = 0,  // NORMAL without anticipatory warning
  NTF_PRED       = 1,  // NORMAL + anticipatory warning (ETA <= 10 min)
  NTF_WARN       = 2,  // WARNING (>= 27.0 C)
  NTF_ALARM      = 3,  // ALARM (>= 29.5 C)
  NTF_FAIL       = 4,  // MODE_FAIL (air sensor offline >= 30 s)
  NTF_TEST       = 5,  // Manual test (normal channels: serial 'p' or web /notify/test)
  NTF_TEST_ALARM = 6   // Manual test (severe alarm channels: serial uppercase 'P')
};

struct NotifyMsg {
  NotifyLevel level;
  char title[96];
  char body[384];
};

// Runtime statistics (queried by serial 'n' and Web API)
static QueueHandle_t g_ntf_q         = nullptr;
static TaskHandle_t  g_ntf_task      = nullptr;
static uint32_t      g_ntf_sent      = 0;
static uint32_t      g_ntf_fail      = 0;
static uint32_t      g_ntf_drop      = 0;
static int           g_ntf_last_code = 0;

// Static buffers reused by the single Core 0 push task (kept off task stack to prevent overflow during TLS handshake)
static NotifyMsg     g_ntf_rx_msg;
static char          g_ntf_etitle[192];
static char          g_ntf_ebody[768];
static char          g_ntf_ctitle[192];
static char          g_ntf_cbody[768];
static char          g_ntf_payload[1200];

// State tracking (accessed only from Core 1 loop(), no lock needed)
static NotifyLevel   g_ntf_prev_lvl     = NTF_NONE;
static NotifyLevel   g_ntf_last_alert   = NTF_NONE;
static bool          g_ntf_had_alert    = false;
static uint32_t      g_ntf_last_push_ms = 0;

static bool notify_has_pushplus() {
  return PUSHPLUS_TOKEN[0] != '\0';
}

static bool notify_has_webhook() {
  return WEBHOOK_URL[0] != '\0';
}

static bool notify_enabled() {
  return notify_has_pushplus() || notify_has_webhook();
}

static const char* notify_cfg_str() {
  if (notify_has_pushplus() && notify_has_webhook()) return "pushplus+webhook";
  if (notify_has_pushplus()) return "pushplus";
  if (notify_has_webhook())  return WEBHOOK_KIND;
  return "off";
}

// Minimal JSON string escaping so newlines or quotes do not break the payload
static void notify_json_escape(char* dst, size_t dst_sz, const char* src) {
  size_t j = 0;
  for (size_t i = 0; src[i] != '\0' && j + 2 < dst_sz; i++) {
    unsigned char c = (unsigned char)src[i];
    if (c == '"' || c == '\\') {
      dst[j++] = '\\';
      dst[j++] = (char)c;
    } else if (c == '\n') {
      dst[j++] = '\\';
      dst[j++] = 'n';
    } else if (c == '\r') {
      continue;
    } else if (c < 0x20) {
      dst[j++] = ' ';
    } else {
      dst[j++] = (char)c;
    }
  }
  dst[j] = '\0';
}

// Execute a single HTTPS POST (called only from the Core 0 background task)
static bool notify_http_post_json(const char* url, const char* json_body,
                                  int* out_code, char* resp_snip = nullptr, size_t snip_sz = 0) {
  WiFiClientSecure client;
  client.setInsecure();      // Skip root CA maintenance for public push APIs; payload has only telemetry, no PII
  client.setTimeout(6);      // seconds

  HTTPClient http;
  http.setTimeout(6000);     // milliseconds
  if (!http.begin(client, url)) {
    *out_code = -100;
    return false;
  }
  http.addHeader("Content-Type", "application/json; charset=utf-8");
  int code = http.POST((uint8_t*)json_body, strlen(json_body));
  *out_code = code;
  if (resp_snip && snip_sz > 1) {
    String body = http.getString();
    strncpy(resp_snip, body.c_str(), snip_sz - 1);
    resp_snip[snip_sz - 1] = '\0';
  }
  http.end();
  return (code >= 200 && code < 300);
}

// Carrier-safe sanitizer for SMS/Voice gateways (China telecom templates often reject [] brackets)
static void notify_strip_brackets(char* dst, size_t dst_sz, const char* src) {
  size_t j = 0;
  for (size_t i = 0; src[i] != '\0' && j + 1 < dst_sz; i++) {
    char c = src[i];
    if (c == '[' || c == ']') continue;
    dst[j++] = c;
  }
  dst[j] = '\0';
}

// Split comma-separated channel list and send via PushPlus one by one (e.g. "wechat,app,mail,extension")
static bool notify_deliver_pushplus_list(const char* channels_csv,
                                         const char* etitle, const char* ebody,
                                         const char* raw_title) {
  bool any_ok = false;
  const char* p = (channels_csv && channels_csv[0]) ? channels_csv : "wechat";
  while (*p) {
    while (*p == ' ' || *p == ',') p++;
    if (!*p) break;
    char ch[24];
    size_t k = 0;
    while (*p && *p != ',' && *p != ' ' && k + 1 < sizeof(ch)) ch[k++] = *p++;
    ch[k] = '\0';
    while (*p && *p != ',') p++;
    if (!ch[0]) continue;

    bool is_telecom = (strcmp(ch, "sms") == 0 || strcmp(ch, "voice") == 0);
    if (is_telecom) {
      notify_strip_brackets(g_ntf_ctitle, sizeof(g_ntf_ctitle), etitle);
      notify_strip_brackets(g_ntf_cbody,  sizeof(g_ntf_cbody),  ebody);
      snprintf(g_ntf_payload, sizeof(g_ntf_payload),
               "{\"token\":\"%s\",\"channel\":\"%s\",\"title\":\"%s\",\"content\":\"%s\",\"template\":\"txt\"}",
               PUSHPLUS_TOKEN, ch, g_ntf_ctitle, g_ntf_cbody);
    } else {
      snprintf(g_ntf_payload, sizeof(g_ntf_payload),
               "{\"token\":\"%s\",\"channel\":\"%s\",\"title\":\"%s\",\"content\":\"%s\",\"template\":\"txt\"}",
               PUSHPLUS_TOKEN, ch, etitle, ebody);
    }
    int code = 0;
    char snip[96] = {0};
    bool ok = notify_http_post_json("https://www.pushplus.plus/send", g_ntf_payload, &code, snip, sizeof(snip));
    g_ntf_last_code = code;
    if (ok) {
      any_ok = true;
      Serial.printf("[notify] PushPlus[%s] HTTP %d (%s): %s\n", ch, code, snip, raw_title);
    } else {
      Serial.printf("[notify] PushPlus[%s] send failed (HTTP %d)\n", ch, code);
    }
    if (*p) vTaskDelay(pdMS_TO_TICKS(1000));   // 1 s spacing on Core 0 to respect PushPlus API burst limit
  }
  return any_ok;
}

static void notify_deliver_one(const NotifyMsg& m) {
  if (WiFi.status() != WL_CONNECTED) {
    g_ntf_fail++;
    g_ntf_last_code = -1;
    Serial.println("[notify] Skipped push: STA WiFi not connected (local alarm unaffected)");
    return;
  }

  notify_json_escape(g_ntf_etitle, sizeof(g_ntf_etitle), m.title);
  notify_json_escape(g_ntf_ebody,  sizeof(g_ntf_ebody),  m.body);

  bool any_ok = false;

  // 1) PushPlus (supports multi-channel and severity-based routing)
  if (notify_has_pushplus()) {
    bool high = (m.level == NTF_ALARM || m.level == NTF_FAIL || m.level == NTF_TEST_ALARM);
    const char* chs = (high && PUSHPLUS_ALARM_CHANNELS[0] != '\0')
                          ? PUSHPLUS_ALARM_CHANNELS
                          : PUSHPLUS_CHANNELS;
    if (notify_deliver_pushplus_list(chs, g_ntf_etitle, g_ntf_ebody, m.title)) any_ok = true;
  }

  // 2) Feishu / DingTalk / WeCom group bot Webhook (optional)
  if (notify_has_webhook()) {
    if (strcmp(WEBHOOK_KIND, "feishu") == 0) {
      snprintf(g_ntf_payload, sizeof(g_ntf_payload),
               "{\"msg_type\":\"text\",\"content\":{\"text\":\"%s\\n%s\"}}",
               g_ntf_etitle, g_ntf_ebody);
    } else {
      // DingTalk and WeCom share the same text message JSON schema
      snprintf(g_ntf_payload, sizeof(g_ntf_payload),
               "{\"msgtype\":\"text\",\"text\":{\"content\":\"%s\\n%s\"}}",
               g_ntf_etitle, g_ntf_ebody);
    }
    int code = 0;
    bool ok = notify_http_post_json(WEBHOOK_URL, g_ntf_payload, &code);
    g_ntf_last_code = code;
    if (ok) {
      any_ok = true;
      Serial.printf("[notify] Webhook(%s) sent (HTTP %d): %s\n",
                    WEBHOOK_KIND, code, m.title);
    } else {
      Serial.printf("[notify] Webhook(%s) send failed (HTTP %d)\n", WEBHOOK_KIND, code);
    }
  }

  if (any_ok) g_ntf_sent++;
  else        g_ntf_fail++;
}

static void notify_task_fn(void* /*arg*/) {
  for (;;) {
    if (xQueueReceive(g_ntf_q, &g_ntf_rx_msg, portMAX_DELAY) == pdTRUE) {
      notify_deliver_one(g_ntf_rx_msg);
      vTaskDelay(pdMS_TO_TICKS(500));   // 0.5 s breather between consecutive messages to avoid starving WiFi
    }
  }
}

static void notify_begin() {
  if (!notify_enabled()) {
    Serial.println("[notify] Push credentials not configured (set PUSHPLUS_TOKEN or WEBHOOK_URL in include/secrets.h)");
    return;
  }
  g_ntf_q = xQueueCreate(4, sizeof(NotifyMsg));
  if (!g_ntf_q) {
    Serial.println("[notify] Failed to create push queue");
    return;
  }
  // Pin to Core 0, isolated from main loop (Core 1); 12 KB stack leaves ample margin for TLS handshake
  BaseType_t ok = xTaskCreatePinnedToCore(
      notify_task_fn, "notify_task", 12288, nullptr, 1, &g_ntf_task, 0);
  if (ok != pdPASS) {
    Serial.println("[notify] Failed to create background push task");
    vQueueDelete(g_ntf_q);
    g_ntf_q = nullptr;
    return;
  }
  Serial.printf("[notify] Push ready: channel=%s [%s%s%s] cooldown=%lus (Core 0 async)\n",
                notify_cfg_str(),
                notify_has_pushplus() ? PUSHPLUS_CHANNELS : "-",
                (notify_has_pushplus() && PUSHPLUS_ALARM_CHANNELS[0]) ? " | ALARM:" : "",
                (notify_has_pushplus() && PUSHPLUS_ALARM_CHANNELS[0]) ? PUSHPLUS_ALARM_CHANNELS : "",
                (unsigned long)(NOTIFY_COOLDOWN_MS / 1000UL));
}

// Non-blocking enqueue (called from Core 1, takes microseconds)
static bool notify_enqueue(const NotifyMsg& m) {
  if (!g_ntf_q) return false;
  if (xQueueSend(g_ntf_q, &m, 0) != pdTRUE) {
    g_ntf_drop++;
    Serial.println("[notify] Push queue full, dropping message");
    return false;
  }
  return true;
}

static void notify_fmt_num(char* buf, size_t n, float v, const char* fmt) {
  if (isnan(v)) snprintf(buf, n, "n/a");
  else          snprintf(buf, n, fmt, (double)v);
}

// Format and enqueue a notification (body includes live telemetry summary for quick mobile triage)
static bool notify_send_event(NotifyLevel lvl, const char* tag_zh,
                              float t_air, float rh, float wbgt, float dew,
                              float sl, float eta, const char* cf_zh,
                              bool sim_on, const char* extra_note) {
  NotifyMsg m{};
  m.level = lvl;

  char ts[16], rhs[16], ws[16], ds[16], sls[16], etas[24];
  notify_fmt_num(ts,  sizeof(ts),  t_air, "%.2f C");
  notify_fmt_num(rhs, sizeof(rhs), rh,    "%.1f%%");
  notify_fmt_num(ws,  sizeof(ws),  wbgt,  "%.1f C");
  notify_fmt_num(ds,  sizeof(ds),  dew,   "%.1f C");
  notify_fmt_num(sls, sizeof(sls), sl,    "%+.2f C/min");
  if (isnan(eta)) snprintf(etas, sizeof(etas), "none");
  else            snprintf(etas, sizeof(etas), "%.1f min", (double)eta);

  const char* sim_prefix = sim_on ? "[SIM] " : "";
  snprintf(m.title, sizeof(m.title), "%sOverheat Node: %s", sim_prefix, tag_zh);

  String ip_str = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "";
  snprintf(m.body, sizeof(m.body),
           "%sStatus: %s\n"
           "Air Temp: %s | RH: %s\n"
           "WBGT: %s | Dew Point: %s | Comfort: %s\n"
           "Slope: %s | ETA: %s\n"
           "Dashboard: http://%s | Uptime: %lu s%s%s",
           sim_on ? "[NOTE: Simulated data source active SIM=1]\n" : "",
           tag_zh, ts, rhs, ws, ds, (cf_zh && cf_zh[0]) ? cf_zh : "--",
           sls, etas,
           ip_str.length() ? ip_str.c_str() : "192.168.4.1",
           (unsigned long)(millis() / 1000UL),
           (extra_note && extra_note[0]) ? "\nNote: " : "",
           (extra_note && extra_note[0]) ? extra_note : "");

  return notify_enqueue(m);
}

// Manual test push (serial 'p' = normal channels, 'P' = severe alarm channels, web /notify/test = normal)
static bool notify_trigger_test(float t_air, float rh, float wbgt, float dew,
                                float sl, float eta, const char* cf_zh, bool sim_on,
                                bool alarm_channels = false) {
  if (!notify_enabled()) {
    Serial.println("[notify] PUSHPLUS_TOKEN or WEBHOOK_URL not configured in include/secrets.h");
    return false;
  }
  bool ok = notify_send_event(alarm_channels ? NTF_TEST_ALARM : NTF_TEST,
                              alarm_channels ? "All-Channel Alert Test" : "Manual Test Push",
                              t_air, rh, wbgt, dew, sl, eta, cf_zh, sim_on,
                              alarm_channels ? "Testing ALARM/FAIL multi-channel push" : "Connectivity test from serial/Web UI");
  if (ok) Serial.printf("[notify] %s queued (sending in background)\n",
                        alarm_channels ? "All-channel test message" : "Test message");
  return ok;
}

// Called once per second: observe state machine and predictor to decide whether to push
// mode: 0=NORMAL, 1=WARN, 2=ALARM, 3=FAIL
static void notify_service(int mode, bool pred_active,
                           float t_air, float rh, float wbgt, float dew,
                           float sl, float eta, const char* cf_zh, bool sim_on) {
  if (!notify_enabled()) return;

  NotifyLevel cur = NTF_NONE;
  if      (mode == 3)      cur = NTF_FAIL;
  else if (mode == 2)      cur = NTF_ALARM;
  else if (mode == 1)      cur = NTF_WARN;
  else if (pred_active)    cur = NTF_PRED;
  else                     cur = NTF_NONE;

  if (cur == g_ntf_prev_lvl) return;   // Only evaluate on state transitions to avoid periodic spam

  NotifyLevel prev = g_ntf_prev_lvl;
  g_ntf_prev_lvl = cur;

  uint32_t now = millis();
  uint32_t elapsed = now - g_ntf_last_push_ms;

  // 1) Back to normal: send "recovered" only if an alert was actually sent and >= 60 s elapsed
  if (cur == NTF_NONE) {
    if (g_ntf_had_alert && (g_ntf_last_push_ms == 0 || elapsed >= NOTIFY_RECOVER_COOLDOWN_MS)) {
      if (notify_send_event(NTF_NONE, "Environment Recovered",
                            t_air, rh, wbgt, dew, sl, NAN, cf_zh, sim_on,
                            prev == NTF_FAIL ? "Air sensor back online" : "Temperature returned to safe zone")) {
        g_ntf_had_alert    = false;
        g_ntf_last_alert   = NTF_NONE;
        g_ntf_last_push_ms = now;
      }
    }
    return;
  }

  // 2) Entering abnormal/warning state: escalations send immediately; same/downgrade require 5 min cooldown
  bool escalated = (cur > g_ntf_last_alert);
  bool cooled    = (g_ntf_last_push_ms == 0) || (elapsed >= NOTIFY_COOLDOWN_MS);
  if (!escalated && !cooled) {
    Serial.printf("[notify] State changed to level=%u, but in cooldown (%lu s left), skipping\n",
                  (unsigned)cur, (unsigned long)((NOTIFY_COOLDOWN_MS - elapsed) / 1000UL));
    return;
  }

  const char* tag  = "State Change";
  const char* note = "";
  if (cur == NTF_PRED) {
    tag  = "Early Warning (Threshold Approaching)";
    note = "At current heating rate, temp will exceed 27.0 C within 10 min; ventilate or cool early";
  } else if (cur == NTF_WARN) {
    tag  = "High Temp WARNING";
    note = "Air temperature exceeded 27.0 C warning threshold";
  } else if (cur == NTF_ALARM) {
    tag  = "Severe Overheat ALARM";
    note = "Air temperature exceeded 29.5 C; cool down immediately";
  } else if (cur == NTF_FAIL) {
    tag  = "Sensor Fault FAIL";
    note = "No valid air reading for 30 s; device entered fail-safe mode, check wiring";
  }

  if (notify_send_event(cur, tag, t_air, rh, wbgt, dew, sl,
                        cur == NTF_PRED ? eta : NAN, cf_zh, sim_on, note)) {
    g_ntf_had_alert    = true;
    g_ntf_last_alert   = cur;
    g_ntf_last_push_ms = now;
  }
}
