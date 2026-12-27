#include "net.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>

const char *const HOOK_NAMES[HOOK_COUNT] = {"Black goal", "Yellow goal", "Game won", "Score reset"};
static const char *const HOOK_IDS[HOOK_COUNT] = {"black_goal", "yellow_goal", "win", "reset"};
static const char *const AP_NAME = "Foosball-Setup";

Settings settings;
static Preferences prefs;
static WebServer server(80);
static String password;
static bool apMode = false;
static uint32_t restartAt = 0, lostSince = 0;

struct HookJob { Hook hook; int black, yellow; };
static QueueHandle_t jobs;

void settingsLoad() {
  prefs.begin("foosball");
  settings.sound = prefs.getBool("sound", true);
  settings.autoScore = prefs.getBool("auto", true);
  settings.ssid = prefs.getString("ssid", "");
  settings.pass = prefs.getString("pass", "");
  for (int i = 0; i < HOOK_COUNT; i++) {
    settings.hookOn[i] = prefs.getBool(("on" + String(i)).c_str(), false);
    settings.hookUrl[i] = prefs.getString(("url" + String(i)).c_str(), "");
  }
  password = prefs.getString("key", "");
  if (password.length() < 8) {
    password = String(10000000 + esp_random() % 90000000);
    prefs.putString("key", password);
  }
}

void settingsSave() {
  prefs.putBool("sound", settings.sound);
  prefs.putBool("auto", settings.autoScore);
  prefs.putString("ssid", settings.ssid);
  prefs.putString("pass", settings.pass);
  for (int i = 0; i < HOOK_COUNT; i++) {
    prefs.putBool(("on" + String(i)).c_str(), settings.hookOn[i]);
    prefs.putString(("url" + String(i)).c_str(), settings.hookUrl[i]);
  }
}

// Webhooks run on their own task so a slow server never freezes the scoreboard.
static void hookTask(void *) {
  HookJob job;
  for (;;) {
    xQueueReceive(jobs, &job, portMAX_DELAY);
    String url = settings.hookUrl[job.hook];
    if (WiFi.status() != WL_CONNECTED || url.isEmpty()) {
      Serial.printf("hook %s skipped (%s)\n", HOOK_IDS[job.hook], url.isEmpty() ? "no URL" : "offline");
      continue;
    }
    JsonDocument doc;
    doc["event"] = HOOK_IDS[job.hook];
    doc["black"] = job.black;
    doc["yellow"] = job.yellow;
    String body;
    serializeJson(doc, body);

    WiFiClient plain;
    WiFiClientSecure tls;
    tls.setInsecure();  // home automation servers often use self-signed certificates
    HTTPClient http;
    http.setConnectTimeout(3000);
    http.setTimeout(3000);
    bool ok = url.startsWith("https://") ? http.begin(tls, url) : http.begin(plain, url);
    int code = -1;
    if (ok) {
      http.addHeader("Content-Type", "application/json");
      code = http.POST(body);
      http.end();
    }
    Serial.printf("hook %s -> %d\n", HOOK_IDS[job.hook], code);
  }
}

void netFireHook(Hook hook, int black, int yellow) {
  if (!settings.hookOn[hook]) return;
  HookJob job{hook, black, yellow};
  xQueueSend(jobs, &job, 0);
}

static String esc(const String &s) {
  String out = s;
  out.replace("&", "&amp;");
  out.replace("\"", "&quot;");
  out.replace("<", "&lt;");
  return out;
}

static bool allowed() {
  if (server.authenticate("admin", password.c_str())) return true;
  server.requestAuthentication();
  return false;
}

static void handleRoot() {
  if (!allowed()) return;
  String p = F("<!DOCTYPE html><meta name=viewport content='width=device-width'><title>Foosball setup</title>"
               "<style>body{font-family:sans-serif;max-width:30em;margin:auto;padding:1em}"
               "input[type=text],input[type=password]{width:100%;padding:.5em;margin:.3em 0 1em;box-sizing:border-box}"
               "button{padding:.7em 2em}</style><h1>Foosball setup</h1><form method=post action=/save><h2>Wi-Fi</h2>");
  p += "Network name<input type=text name=ssid value=\"" + esc(settings.ssid) + "\">";
  p += F("Password (leave empty to keep it)<input type=password name=pass><h2>Webhooks</h2>"
         "<p>Each one sends a POST with JSON: event, black, yellow.</p>");
  for (int i = 0; i < HOOK_COUNT; i++) {
    p += "<label><input type=checkbox name=on" + String(i) + (settings.hookOn[i] ? " checked" : "") + "> <b>" +
         HOOK_NAMES[i] + "</b></label><input type=text name=url" + String(i) + " placeholder=\"http://...\" value=\"" +
         esc(settings.hookUrl[i]) + "\">";
  }
  p += F("<button>Save</button></form>");
  server.send(200, "text/html", p);
}

static void handleSave() {
  if (!allowed()) return;
  // Refuse forms posted from other web pages.
  String origin = server.header("Origin");
  if (origin.length() && !origin.endsWith("//" + server.hostHeader())) {
    server.send(403, "text/plain", "Forbidden");
    return;
  }
  String ssid = server.arg("ssid"), pass = server.arg("pass");
  bool wifiChanged = ssid != settings.ssid || pass.length();
  if (ssid != settings.ssid || pass.length()) settings.pass = pass;
  settings.ssid = ssid;
  for (int i = 0; i < HOOK_COUNT; i++) {
    settings.hookOn[i] = server.hasArg("on" + String(i));
    settings.hookUrl[i] = server.arg("url" + String(i));
    settings.hookUrl[i].trim();
  }
  settingsSave();
  server.send(200, "text/html", wifiChanged ? "Saved. Restarting to join the network."
                                            : "Saved. <a href=/>Back</a>");
  if (wifiChanged) restartAt = millis() + 1000;
}

static void startAp() {
  apMode = true;
  WiFi.mode(settings.ssid.length() ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(AP_NAME, password.c_str());
}

void netBegin() {
  jobs = xQueueCreate(8, sizeof(HookJob));
  xTaskCreatePinnedToCore(hookTask, "hooks", 10240, nullptr, 1, nullptr, 0);
  if (settings.ssid.length()) {
    WiFi.mode(WIFI_STA);
    WiFi.setHostname("foosball");
    WiFi.begin(settings.ssid.c_str(), settings.pass.c_str());
    lostSince = millis();
  } else {
    startAp();
  }
  static const char *headers[] = {"Origin"};
  server.collectHeaders(headers, 1);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.begin();
}

void netLoop() {
  server.handleClient();
  if (restartAt && millis() > restartAt) ESP.restart();
  // If the home network can't be joined, offer the setup network too.
  if (WiFi.status() == WL_CONNECTED) lostSince = 0;
  else if (!apMode) {
    if (!lostSince) lostSince = millis();
    else if (millis() - lostSince > 30000) startAp();
  }
}

bool netOnline() { return WiFi.status() == WL_CONNECTED; }
String netAddress() { return netOnline() ? WiFi.localIP().toString() : WiFi.softAPIP().toString(); }
String netName() { return netOnline() ? settings.ssid : String(AP_NAME); }
String netPassword() { return password; }
