// ============================================================================
//  logger.h -- Persist CSV logs to on-chip LittleFS (standalone, PC-independent)
//
//  Why needed: serial output only exists while a PC is connected. To answer
//  "how did this room behave over a full day", the board must log locally;
//  exporting raw CSV files during demo/defense is far more credible than screenshots.
//
//  Timebase (most easily misunderstood part of this file -- read first):
//   - The board has no RTC and no internet NTP, so after boot it only knows
//     uptime seconds `t`;
//   - When a phone/PC connects to the board's AP, the Web UI sends its clock
//     to the board (GET /time?e=<unix_sec>), so the board records the offset
//     between `epoch` and `millis()`, computing wall-clock time thereafter.
//     Trade-off: this offset only lasts while powered; rebooting clears it until
//     the Web UI is opened again.
//   - Therefore `t` in CSV is always valid, while `wall` is only valid after sync.
//     This must be stated clearly in the report.
//
//  Other design trade-offs:
//   - One row every 5 s (not 1 s): flash write endurance is limited; 5 s suffices
//     for thermal processes (tau in tens of minutes), ~1.6 MB/day.
//   - Flush every 6 rows: at most 30 s of data lost on sudden power loss.
//   - Rotate to a new file above 2 MB, keeping the latest 8 files (~16 MB cap,
//     oldest deleted first).
//   - Create a new bNNNN.csv on each boot (sequence stored in Preferences so
//     reboots never overwrite), and prune 0-byte files at startup (leftovers
//     from immediate brownout/reboots that would clutter statistics).
//   - Auto-format on mount failure (true), as partition tables often mismatch
//     after changing board configs.
// ============================================================================
#pragma once
#include <Arduino.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <time.h>

static File     g_log      = File();
static bool     g_log_ok   = false;
static uint32_t g_log_n    = 0;      // Boot sequence number for this power-on (also filename index)
static uint32_t g_log_rows = 0;      // Rows written to current file
static uint32_t g_log_drop = 0;      // Write failure count (power loss / disk full)
// Offset between epoch and millis(): 0 means time has not been synced this boot
static int64_t  g_log_epoch_base = 0;

#define LOG_MAX_BYTES   (2UL * 1024UL * 1024UL)
#define LOG_KEEP_FILES  8
#define LOG_TZ_OFFSET_S (8L * 3600L)   // China Standard Time UTC+8 (no DST, safe to hardcode)

// ---------------------------------------------------------------------------
//  Time
// ---------------------------------------------------------------------------
static String log_wall_now();      // Forward declaration (defined below, used immediately on sync)

// Web UI sends its unix seconds: record (epoch - millis) and extrapolate linearly.
// Range check: timestamps before 2020-09-13 are rejected as invalid (guards against 0 or garbage).
//
// On first sync, append `# WALLSYNC t=.. wall=..` to the current log:
// the header is written at boot when time is usually unsynced; without this anchor
// line, export tools could not reconstruct wall-clock times for earlier/later rows.
static void logger_sync_time(uint32_t epoch_now, const char* src = "browser") {
  if (epoch_now < 1600000000UL) return;
  bool first = (g_log_epoch_base == 0);
  g_log_epoch_base = (int64_t)epoch_now - (int64_t)(millis() / 1000UL);
  if (first && g_log_ok && g_log) {
    g_log.println("# WALLSYNC t=" + String((unsigned long)(millis() / 1000UL)) +
                  " wall=" + log_wall_now() + " src=" + src);
    g_log.flush();
  }
}

static bool logger_time_synced() { return g_log_epoch_base != 0; }

// Current wall-clock time formatted as "2026-10-26 17:30:12"; returns "unsynced" if not synced
static String log_wall_now() {
  if (g_log_epoch_base == 0) return String("unsynced");
  time_t utc = (time_t)(g_log_epoch_base + (int64_t)(millis() / 1000UL));
  time_t loc = utc + LOG_TZ_OFFSET_S;
  struct tm tmv;
  gmtime_r(&loc, &tmv);            // TZ offset already added manually, so use gmtime_r
  char b[24];
  snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d:%02d", tmv.tm_year + 1900,
           tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
  return String(b);
}

// ---------------------------------------------------------------------------
//  File management
// ---------------------------------------------------------------------------
static void log_prune() {
  // Keep only the latest LOG_KEEP_FILES bNNNN.csv files to avoid filling the partition
  File dir = LittleFS.open("/log");
  if (!dir || !dir.isDirectory()) return;
  int cnt = 0;
  File f = dir.openNextFile();
  while (f) { if (!f.isDirectory()) cnt++; f = dir.openNextFile(); }
  dir.close();
  while (cnt > LOG_KEEP_FILES) {
    File d2 = LittleFS.open("/log");
    uint32_t minN = 0xFFFFFFFF; String minName = "";
    File g = d2.openNextFile();
    while (g) {
      String nm = g.name();
      if (!g.isDirectory() && nm.startsWith("/log/b")) {
        uint32_t n = (uint32_t)nm.substring(6, nm.length() - 4).toInt();
        if (n < minN) { minN = n; minName = nm; }
      }
      g = d2.openNextFile();
    }
    d2.close();
    if (minName == "") break;
    LittleFS.remove(minName);
    cnt--;
  }
}

// Remove 0-byte old logs: empty shells from immediate reboots that clutter stats
static int log_drop_empty() {
  File dir = LittleFS.open("/log");
  if (!dir || !dir.isDirectory()) return 0;
  String names[32];
  int n = 0;
  File f = dir.openNextFile();
  while (f && n < 32) {
    if (!f.isDirectory() && f.size() == 0) names[n++] = f.name();
    f = dir.openNextFile();
  }
  dir.close();
  for (int i = 0; i < n; i++) LittleFS.remove(names[i]);
  return n;
}

// One-line summary of firmware build & reset reason, written to header for traceability
static String g_log_info = "build=? reset=?";

static bool log_open_new() {
  if (g_log) g_log.close();
  char path[40];
  snprintf(path, sizeof(path), "/log/b%04lu.csv", (unsigned long)g_log_n);
  g_log = LittleFS.open(path, "w");
  if (!g_log) { g_log_ok = false; return false; }
  g_log.println("# overheat-node log  boot=" + String((unsigned long)g_log_n));
  g_log.println("# " + g_log_info);
  g_log.println("# wall_at_open=" + log_wall_now() +
                "  t=seconds since power-on (wall only valid after Web UI sync)");
  g_log.println("t,T,RH,LUX,EXT,WBGT,HI,SL,ETA,MODE,SIM,P,CF");
  g_log_rows = 0;
  return true;
}

// info is formatted by main (firmware build time / reset reason / MAC)
static bool logger_begin(const char* info) {
  if (info && *info) g_log_info = String(info);
  if (!LittleFS.begin(true)) {          // true = format on mount failure
    g_log_ok = false;
    return false;
  }
  Preferences pr;
  pr.begin("lognode", false);
  g_log_n = pr.getUInt("seq", 0) + 1;
  pr.putUInt("seq", g_log_n);
  pr.end();

  LittleFS.mkdir("/log");
  int dropped = log_drop_empty();
  if (dropped > 0) Serial.printf("[fs] Removed %d empty 0-byte logs\n", dropped);

  g_log_ok = log_open_new();
  if (g_log_ok) log_prune();
  return g_log_ok;
}

// ---------------------------------------------------------------------------
//  Writing
// ---------------------------------------------------------------------------
// Append a line; count failures silently without spamming serial (may fail repeatedly on brownout)
static void logger_push(const char* line) {
  if (!g_log_ok || !g_log) { g_log_drop++; return; }
  if (g_log.size() > LOG_MAX_BYTES) {
    g_log_n++;
    if (!log_open_new()) return;
  }
  if (g_log.println(line)) {
    g_log_rows++;
    if ((g_log_rows % 6) == 0) g_log.flush();    // Max 30 s loss on brownout; more frequent wears flash
  } else {
    g_log_drop++;
  }
}

// Write a marker line during experiments (room change, AC on, door closed) for post-hoc alignment
static void log_mark(const char* note) {
  if (!g_log_ok || !g_log) return;
  String s = "# MARK t=" + String((unsigned long)(millis() / 1000UL)) +
             " wall=" + log_wall_now();
  if (note && *note) s += String(" note=") + note;
  if (g_log.println(s)) g_log.flush();
}

// ---------------------------------------------------------------------------
//  Query / Export
// ---------------------------------------------------------------------------
// Serial 'f': list files and free space
static void log_report() {
  if (g_log) g_log.flush();      // Flush buffer first, otherwise reported size is 0
  size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
  Serial.printf("[fs] LittleFS %lu/%lu KB used, write failures=%lu, wall=%s\n",
                (unsigned long)(used / 1024), (unsigned long)(total / 1024),
                (unsigned long)g_log_drop, log_wall_now().c_str());
  File dir = LittleFS.open("/log");
  if (!dir || !dir.isDirectory()) { Serial.println("[fs] /log does not exist"); return; }
  File f = dir.openNextFile();
  while (f) {
    if (!f.isDirectory()) Serial.printf("[fs] %s  %lu B\n", f.name(), (unsigned long)f.size());
    f = dir.openNextFile();
  }
  dir.close();
}

// Serial 'd': tail last 800 B of current log file
static void log_tail() {
  if (!g_log_ok || !g_log) { Serial.println("[fs] No open log file"); return; }
  g_log.flush();
  char path[40];
  snprintf(path, sizeof(path), "/log/b%04lu.csv", (unsigned long)g_log_n);
  File f = LittleFS.open(path, "r");
  if (!f) { Serial.println("[fs] Cannot open current log file"); return; }
  size_t sz = f.size();
  size_t back = sz > 800 ? 800 : sz;
  f.seek(sz - back);
  while (f.available()) Serial.write(f.read());
  f.close();
}

// Filename validation: only allow /log/b####.csv to prevent "../" path traversal
static bool log_name_ok(const String& n) {
  if (n.length() != 12) return false;                 // b0000.csv
  if (!n.startsWith("b") || !n.endsWith(".csv")) return false;
  for (int i = 1; i <= 4; i++) if (n[i] < '0' || n[i] > '9') return false;
  return true;
}

// Web /logs: return JSON file list [{n:name,s:bytes}] for export tools
static void log_list_json(String& out) {
  if (g_log) g_log.flush();
  out = "[";
  File dir = LittleFS.open("/log");
  if (dir && dir.isDirectory()) {
    bool first = true;
    File f = dir.openNextFile();
    while (f) {
      if (!f.isDirectory()) {
        String nm = f.name();
        nm = nm.substring(nm.lastIndexOf('/') + 1);
        if (!first) out += ",";
        out += "{\"n\":\"" + nm + "\",\"s\":" + String((unsigned long)f.size()) + "}";
        first = false;
      }
      f = dir.openNextFile();
    }
    dir.close();
  }
  out += "]";
}

// Web /log?f=bNNNN.csv: download specified file; defaults to current file if 'f' is omitted
static void log_send(WebServer& http) {
  if (g_log) g_log.flush();
  String want = http.hasArg("f") ? http.arg("f") : String("");
  String path;
  if (want.length() == 0) {
    char b[40];
    snprintf(b, sizeof(b), "/log/b%04lu.csv", (unsigned long)g_log_n);
    path = b;
  } else if (log_name_ok(want)) {
    path = "/log/" + want;
  } else {
    http.send(400, "text/plain", "bad name");
    return;
  }
  File f = LittleFS.open(path, "r");
  if (!f) { http.send(404, "text/plain", "no log"); return; }
  http.sendHeader("Content-Disposition", "attachment; filename=\"overheat_log.csv\"");
  http.streamFile(f, "text/csv");
  f.close();
}
