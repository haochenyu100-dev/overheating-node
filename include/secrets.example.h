// ============================================================================
//  Example credentials file: copy to include/secrets.h and fill in your own
//  Wi-Fi / hotspot credentials to enable MQTT uplink and phone push alerts.
//  include/secrets.h is excluded by .gitignore and will not be committed.
//
//  For LAN-only mode (device AP hotspot only), include/secrets.h is optional:
//  local sensing, prediction, alarms, web dashboard, and logging work normally.
// ============================================================================
#pragma once

#define WIFI_SSID "MyPhoneHotspot"
#define WIFI_PASS "12345678"

// ---- Mobile Alert Push (Route A: non-blocking Core 0 FreeRTOS task; leave blank to disable) ----
// 1) PushPlus multi-channel push (Android/iOS/Desktop): https://www.pushplus.plus
#define PUSHPLUS_TOKEN ""
//    Normal alerts / recovery / test channels (comma-separated: wechat, app, extension, mail, qq, cp, webhook)
#define PUSHPLUS_CHANNELS "wechat"
//    High-severity channels for ALARM / FAIL (leave blank to use PUSHPLUS_CHANNELS; e.g. "wechat,app,mail,sms,voice")
#define PUSHPLUS_ALARM_CHANNELS ""

// 2) Group bot Webhook (Feishu / DingTalk / WeCom, optional):
//    WEBHOOK_KIND supports "feishu" | "dingtalk" | "wecom"
#define WEBHOOK_URL  ""
#define WEBHOOK_KIND "feishu"
