#pragma once
// ============================================================================
//  Cloud uplink (IoT MQTT) -- src/uplink.h
//
//  Clear separation of concerns:
//    * The local closed loop (sampling/evaluation/alarm/logging/Web UI) does
//      NOT depend on this file. If WiFi drops or the broker dies, the board
//      still alarms and logs normally; only the cloud indicator shows offline.
//      This is edge-first design.
//    * This layer does one job: publish the exact same JSON as Web /data to MQTT.
//      Single-source benefits: screen, Web UI, and cloud always match, so any
//      spot-check by reviewers agrees (verified in E4).
//
//  Why a public broker instead of self-hosting:
//    No reliable public server is guaranteed at the defense venue; broker.emqx.io
//    requires no account or setup, and subscribers just need a laptop online.
//    Switching to self-hosted EMQX is a one-line change to MQTT_HOST.
//
//  Non-blocking contract: 1.5 s socket timeout, retry every 15 s; never
//    while(!connected) -- that stalls the alarm cadence (hit once, see E5).
// ============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>

#if __has_include("secrets.h")
#include "secrets.h"
#define UPLINK_HAS_CRED 1
#else
#define UPLINK_HAS_CRED 0
#endif

#ifndef MQTT_HOST
#define MQTT_HOST "broker.emqx.io"   // Public test broker, no account required
#endif
#define MQTT_PORT 1883

// Status globals (read by Web UI and serial; do not duplicate)
static bool     g_up_wifi     = false;   // Whether STA is connected to router
static bool     g_up_mqtt     = false;   // Whether MQTT is connected to broker
static uint32_t g_up_sent     = 0;       // Successfully published messages
static uint32_t g_up_fail     = 0;       // Failure count (including timeouts)
static uint32_t g_up_last_ms  = 0;       // Timestamp of last successful publish
static char     g_up_topic[64] = "overheat/unknown/state";
static char     g_up_lwt[64]   = "overheat/unknown/lwt";

static WiFiClient    g_up_net;
static PubSubClient  g_up_mqtt_cli(g_up_net);

// ---------------------------------------------------------------------------
//  Init: configure state only, never block.
//  Without secrets.h, skip connecting without error -- LAN-only is valid usage.
// ---------------------------------------------------------------------------
static void uplink_begin() {
#if UPLINK_HAS_CRED
  const char* ssid = WIFI_SSID;
  const char* pass = WIFI_PASS;
  if (ssid == nullptr || ssid[0] == '\0') {
    Serial.println("[mqtt] WiFi SSID empty in secrets.h, skipping cloud uplink (local features unaffected)");
    return;
  }
  // AP_STA: keep own AP (direct phone connection) while also acting as STA for internet.
  // STA-only would leave nothing to view if no router is available on site.
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);          // Disable power-save so MQTT keepalive isn't delayed into disconnects
  WiFi.begin(ssid, pass);
  Serial.printf("[mqtt] Connecting to WiFi \"%s\" (non-blocking, local operation continues)\n", ssid);

  uint32_t chip = (uint32_t)(ESP.getEfuseMac() & 0xFFFFFF);
  snprintf(g_up_topic, sizeof(g_up_topic), "overheat/%06lX/state", (unsigned long)chip);
  snprintf(g_up_lwt,   sizeof(g_up_lwt),   "overheat/%06lX/lwt",   (unsigned long)chip);

  g_up_mqtt_cli.setServer(MQTT_HOST, MQTT_PORT);
  // Packet buffer must be enlarged explicitly: PubSubClient defaults to 256 B, while our JSON
  // is ~320 B; exceeding it causes silent publish failures (reconnect loop, sent=0). Learned the hard way.
  g_up_mqtt_cli.setBufferSize(1200);   // 768 is no longer enough with actuator state included in JSON
  g_up_mqtt_cli.setSocketTimeout(1);   // Seconds; default 15 s stalls sampling when unreachable
  g_up_mqtt_cli.setKeepAlive(30);
  Serial.printf("[mqtt] broker %s:%d  topic %s\n", MQTT_HOST, MQTT_PORT, g_up_topic);
#else
  Serial.println("[mqtt] No include/secrets.h, skipping cloud uplink (local features unaffected)");
#endif
}

static bool uplink_ready() { return g_up_mqtt; }

// One-line status string for Web UI / serial
static const char* uplink_state_str() {
  if (!UPLINK_HAS_CRED) return "off";     // No credentials configured
  if (g_up_mqtt) return "online";
  if (g_up_wifi) return "wifi";           // Router connected, broker not yet reachable
  return "offline";
}

// ---------------------------------------------------------------------------
//  Tick service: called every loop(), manages internal timers.
// ---------------------------------------------------------------------------
static void uplink_service(bool (*json_builder)(char*, size_t)) {
#if UPLINK_HAS_CRED
  if (WIFI_SSID == nullptr || WIFI_SSID[0] == '\0') return;

  uint32_t now = millis();

  // 1) WiFi status (checking every 2 s is plenty)
  static uint32_t last_wifi = 0;
  if (now - last_wifi > 2000) {
    last_wifi = now;
    bool up = (WiFi.status() == WL_CONNECTED);
    if (up != g_up_wifi) {
      g_up_wifi = up;
      if (up) Serial.printf("[mqtt] WiFi connected %s  RSSI %d dBm  IP %s\n",
                            WiFi.SSID().c_str(), WiFi.RSSI(),
                            WiFi.localIP().toString().c_str());
      else    Serial.println("[mqtt] WiFi disconnected (local alarm/logging unaffected, auto-reconnecting)");
    }
  }
  if (!g_up_wifi) {
    // Actively retry every 15 s: some routers kick clients and won't auto-reconnect
    static uint32_t last_try = 0;
    if (now - last_try > 15000) { last_try = now; WiFi.reconnect(); }
    return;
  }

  // 2) MQTT connection (try every 15 s, count failures, non-blocking)
  if (!g_up_mqtt_cli.connected()) {
    g_up_mqtt = false;
    static uint32_t last_conn = 0;
    if (now - last_conn > 15000) {
      last_conn = now;
      char cid[32];
      snprintf(cid, sizeof(cid), "overheat-%06lX", (unsigned long)(ESP.getEfuseMac() & 0xFFFFFF));
      // LWT: after power loss/reset, subscribers receive "offline" within 30 s -- surfaces faults faster than "no data"
      bool ok = g_up_mqtt_cli.connect(cid, nullptr, nullptr, g_up_lwt, 0, true, "offline");
      if (ok) {
        g_up_mqtt = true;
        Serial.printf("[mqtt] Connected to %s\n", MQTT_HOST);
        g_up_mqtt_cli.publish(g_up_topic, "{\"boot\":true}", false);
      } else {
        g_up_fail++;
        Serial.printf("[mqtt] Connect failed rc=%d (%lu attempts), retrying in 15 s\n",
                      g_up_mqtt_cli.state(), (unsigned long)g_up_fail);
      }
    }
    return;
  }
  g_up_mqtt = true;
  g_up_mqtt_cli.loop();          // Process keepalive / inbound packets, non-blocking

  // 3) Publish (every 5 s, matching flash logging cadence)
  static uint32_t last_pub = 0;
  if (now - last_pub >= 5000) {
    last_pub = now;
    char payload[512];
    if (json_builder(payload, sizeof(payload))) {
      if (g_up_mqtt_cli.publish(g_up_topic, payload, false)) {
        g_up_sent++;
        g_up_last_ms = now;
      } else {
        g_up_fail++;
        g_up_mqtt = false;       // Treat publish failure as disconnected; reconnect next cycle
      }
    }
  }
#endif
}
