#include "net.h"
#include "web.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif
#ifndef WEBHOOK_MATCH
#define WEBHOOK_MATCH ""
#endif
#ifndef HOOK_KEY
#define HOOK_KEY ""
#endif
#ifndef WEBHOOK_URL
#define WEBHOOK_URL ""
#endif
#ifndef WEBHOOK_BLACK_GOAL
#define WEBHOOK_BLACK_GOAL ""
#endif
#ifndef WEBHOOK_YELLOW_GOAL
#define WEBHOOK_YELLOW_GOAL ""
#endif
#ifndef WEBHOOK_WIN
#define WEBHOOK_WIN ""
#endif
#ifndef WEBHOOK_RESET
#define WEBHOOK_RESET ""
#endif

const char *const HOOK_NAMES[HOOK_COUNT] = {"Black goal", "Yellow goal", "Game won", "Score reset", "Match won"};
static const char *const HOOK_IDS[HOOK_COUNT] = {"black_goal", "yellow_goal", "win", "reset", "match_won"};
static const char *const AP_NAME = "Foosball-Setup";

Settings settings;
void (*onUpdate)(bool) = [](bool) {};
RemoteResult (*onRemote)(Action) = [](Action) { return RemoteResult{}; };
static String hookKey;  // the secret in the incoming webhook's address
static Preferences prefs;
static WebServer server(80);
static String password;
static bool apMode = false;
static uint32_t restartAt = 0, lostSince = 0, tryStarted = 0;
static int trying = -1;  // which of networks[] is being joined, -1 for none
static String joined;    // the network last tried
constexpr uint32_t JOIN_MS = 15000, RETRY_MS = 300000;

struct HookJob { Hook hook; int black, yellow, blackGames, yellowGames; };
static QueueHandle_t jobs;

void settingsLoad() {
  prefs.begin("foosball");
  settings.sound = prefs.getBool("sound", true);
  settings.autoScore = prefs.getBool("auto", true);
  settings.hooks = prefs.getBool("hooks", false);
  settings.volume.setMax(prefs.getInt("maxvol", 100));
  settings.volume.set(prefs.getInt("volume", 50));
  settings.ssid = prefs.getString("ssid", "");
  settings.pass = prefs.getString("pass", "");
  for (int i = 0; i < HOOK_COUNT; i++) {
    settings.hookUrl[i] = prefs.getString(("url" + String(i)).c_str(), "");
  }
  password = prefs.getString("key", "");
  if (password.length() < 8) {
    password = String(10000000 + esp_random() % 90000000);
    prefs.putString("key", password);
  }
  // The key in secrets.h, else one made up on first start.
  hookKey = HOOK_KEY;
  if (hookKey.isEmpty()) hookKey = prefs.getString("hookkey", "");
  if (hookKey.isEmpty()) {
    char made[17];
    snprintf(made, sizeof made, "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    hookKey = made;
    prefs.putString("hookkey", hookKey);
  }
}

void settingsSave() {
  prefs.putBool("sound", settings.sound);
  prefs.putBool("auto", settings.autoScore);
  prefs.putBool("hooks", settings.hooks);
  prefs.putInt("maxvol", settings.volume.max);
  prefs.putInt("volume", settings.volume.level);
  prefs.putString("ssid", settings.ssid);
  prefs.putString("pass", settings.pass);
  for (int i = 0; i < HOOK_COUNT; i++) {
    prefs.putString(("url" + String(i)).c_str(), settings.hookUrl[i]);
  }
}

// The URL from the setup page, else the event's own in secrets.h, else the one for all events.
static String hookUrl(int i) {
  static const char *const SECRET[HOOK_COUNT] = {WEBHOOK_BLACK_GOAL, WEBHOOK_YELLOW_GOAL, WEBHOOK_WIN,
                                                 WEBHOOK_RESET, WEBHOOK_MATCH};
  if (settings.hookUrl[i].length()) return settings.hookUrl[i];
  return String(SECRET[i][0] ? SECRET[i] : WEBHOOK_URL);
}

// Webhooks run on their own task so a slow server never freezes the scoreboard.
static void hookTask(void *) {
  HookJob job;
  for (;;) {
    xQueueReceive(jobs, &job, portMAX_DELAY);
    String url = hookUrl(job.hook);
    if (WiFi.status() != WL_CONNECTED || url.isEmpty()) {
      Serial.printf("hook %s skipped (%s)\n", HOOK_IDS[job.hook], url.isEmpty() ? "no URL" : "offline");
      continue;
    }
    JsonDocument doc;
    doc["event"] = HOOK_IDS[job.hook];
    doc["black"] = job.black;
    doc["yellow"] = job.yellow;
    doc["black_games"] = job.blackGames;
    doc["yellow_games"] = job.yellowGames;
    // Extra details for automations: add more here. Every call has every field.
    const char *winner = job.black > job.yellow ? "black" : "yellow";
    doc["team"] = job.hook == HOOK_RESET ? "none"
                  : job.hook == HOOK_WIN || job.hook == HOOK_MATCH ? winner
                  : job.hook == HOOK_BLACK ? "black" : "yellow";
    doc["win"] = job.hook == HOOK_WIN ? winner : "none";
    doc["reset"] = job.hook == HOOK_RESET ? "yes" : "no";
    doc["sound"] = settings.sound ? "on" : "off";  // tapping the volume in Settings
    doc["volume"] = settings.sound ? settings.volume.level : 0;  // percent, never above the max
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

void netFireHook(Hook hook, const Game &game) {
  if (!settings.hooks) return;
  HookJob job{hook, game.score[BLACK], game.score[YELLOW], game.games[BLACK], game.games[YELLOW]};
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
  if (allowed()) server.send_P(200, "text/html", WEB_PAGE);
}

static void handleAdmin() {
  if (!allowed()) return;
  String p = F("<!DOCTYPE html><meta name=viewport content='width=device-width'><title>Foosball setup</title>"
               "<style>body{font-family:sans-serif;max-width:30em;margin:auto;padding:1em}"
               "input[type=text],input[type=password]{width:100%;padding:.5em;margin:.3em 0 1em;box-sizing:border-box}"
               "button{padding:.7em 2em}</style><p><a href=/>&larr; Scoreboard</a></p><h1>Foosball setup</h1><form method=post action=/save><h2>Wi-Fi</h2>");
  p += "Network name<input type=text name=ssid value=\"" + esc(settings.ssid) + "\">";
  p += F("Password (leave empty to keep it)<input type=password name=pass><h2>Webhooks</h2>"
         "<p>Each sends a POST with JSON: event, team, win, reset, sound, volume, black, yellow, black_games, yellow_games. An empty box uses the URL in secrets.h, if any. "
         "Turn them on with Webhooks on the scoreboard.</p>"
         "Max volume (webhooks never send more)<select name=maxvol>");
  for (int v = 0; v <= 100; v += VOLUME_STEP) {
    p += "<option" + String(v == settings.volume.max ? " selected>" : ">") + v + "</option>";
  }
  p += F("</select><br><br>");
  for (int i = 0; i < HOOK_COUNT; i++) {
    p += String(HOOK_NAMES[i]) + "<input type=text name=url" + i + " placeholder=\"http://...\" value=\"" +
         esc(settings.hookUrl[i]) + "\">";
  }
  p += F("<button>Save</button></form><h2>Incoming webhook</h2><p>POST to this address to work the scoreboard. "
         "Keep it private.</p><p style='word-break:break-all'><code>");
  p += "http://" + esc(server.hostHeader()) + "/hook/" + esc(hookKey);
  p += F("</code></p><p>with <code>{\"action\": \"black_up\"}</code>. Actions:");
  for (int i = 0; i < ACT_WEB_ONLY; i++) p += String(" ") + ACTION_NAMES[i];
  p += F(".</p>");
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
  if (server.hasArg("maxvol")) settings.volume.setMax(server.arg("maxvol").toInt());
  for (int i = 0; i < HOOK_COUNT; i++) {
    settings.hookUrl[i] = server.arg("url" + String(i));
    settings.hookUrl[i].trim();
  }
  settingsSave();
  server.send(200, "text/html", wifiChanged ? "Saved. Restarting to join the network."
                                            : "Saved. <a href=/admin>Back</a>");
  if (wifiChanged) restartAt = millis() + 1000;
}

// How the game stands after doing the action,
// with its web-page extras when the web scoreboard asks.
static void reply(Action action, bool web = false) {
  RemoteResult r = onRemote(action);
  int w = r.game.winner();
  JsonDocument out;
  out["changed"] = r.changed;
  out["black"] = r.game.score[BLACK];
  out["yellow"] = r.game.score[YELLOW];
  out["winner"] = w < 0 ? "none" : w == BLACK ? "black" : "yellow";
  int m = r.game.matchWinner();
  out["match_winner"] = m < 0 ? "none" : m == BLACK ? "black" : "yellow";
  out["black_games"] = r.game.games[BLACK];
  out["yellow_games"] = r.game.games[YELLOW];
  out["best_of"] = r.game.rules.bestOf;
  int next = r.game.server();
  out["serves"] = next < 0 ? "none" : next == BLACK ? "black" : "yellow";
  out["time"] = r.seconds;
  out["running"] = r.running;
  out["points_to_win"] = r.game.rules.target;
  out["win_by_two"] = r.game.rules.winByTwo;
  out["sound"] = settings.sound ? "on" : "off";
  out["volume"] = settings.sound ? settings.volume.level : 0;
  out["webhooks"] = settings.hooks ? "on" : "off";
  if (web) {
    out["volume"] = settings.volume.level;  // as set, even while muted
    out["max_volume"] = settings.volume.max;
    out["auto"] = settings.autoScore;
    out["started"] = r.game.started();
    out["can_swap"] = r.game.canSwap();
  }
  String body;
  serializeJson(out, body);
  server.send(200, "application/json", body);
}

// The web scoreboard, behind the same login as the admin page.
static void handleState() {
  if (allowed()) reply(ACT_STATUS, true);
}

static void handleCommand() {
  if (!allowed()) return;
  // Other web pages can't add this header, so they can't use a saved login to work the scoreboard.
  if (!server.hasHeader("X-Scoreboard")) return server.send(403, "text/plain", "Forbidden");
  Action action = parseAction(server.arg("action").c_str());
  if (action == ACT_NONE) return server.send(400, "text/plain", "Unknown action");
  reply(action, true);
}

// A GET of the incoming webhook's address only reads, so it's safe to poll.
static void handleStatus() { reply(ACT_STATUS); }

// The incoming webhook. The action is JSON ({"action": "reset"}), a form field or ?action=reset.
static void handleHook() {
  String name = server.arg("action");
  if (name.isEmpty()) {
    JsonDocument in;
    if (!deserializeJson(in, server.arg("plain"))) name = in["action"] | "";
  }
  Action action = parseAction(name.c_str());
  if (action >= ACT_WEB_ONLY) action = ACT_NONE;
  if (action == ACT_NONE) {
    server.send(400, "application/json", "{\"error\":\"unknown action\"}");
  } else {
    reply(action);
  }
  Serial.printf("remote %s\n", action == ACT_NONE ? "unknown" : ACTION_NAMES[action]);
}

// Networks to try in turn: the one in secrets.h, then the one from the setup page.
static bool network(int i, String &ssid, String &pass) {
  ssid = i == 0 ? String(WIFI_SSID) : settings.ssid;
  pass = i == 0 ? String(WIFI_PASSWORD) : settings.pass;
  return ssid.length() > 0;
}

static void startAp() {
  apMode = true;
  WiFi.disconnect();  // scanning for a network would disturb the hotspot
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_NAME, password.c_str());
  lostSince = millis();
  Serial.println("wifi: hotspot on");
}

// Join the first network from index i on; with none left, offer the hotspot.
static void join(int i) {
  String ssid, pass;
  for (; i < 2; i++) {
    if (!network(i, ssid, pass)) continue;
    trying = i;
    tryStarted = millis();
    joined = ssid;
    WiFi.mode(apMode ? WIFI_AP_STA : WIFI_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());
    return;
  }
  trying = -1;
  startAp();
}

static void wifiLoop() {
  if (WiFi.status() == WL_CONNECTED) {
    trying = -1;
    lostSince = 0;
    if (apMode) {
      apMode = false;
      WiFi.softAPdisconnect(true);
    }
  } else if (trying >= 0) {
    if (millis() - tryStarted > JOIN_MS) join(trying + 1);
  } else if (!apMode) {
    if (!lostSince) lostSince = millis();
    else if (millis() - lostSince > JOIN_MS) join(0);
  } else if (millis() - lostSince > RETRY_MS && WiFi.softAPgetStationNum() == 0) {
    // The network may be back (after a power cut, say). Leave anyone on the hotspot alone.
    lostSince = millis();
    String ssid, pass;
    if (network(0, ssid, pass) || network(1, ssid, pass)) join(0);
  }
}

// Updates over Wi-Fi: tools/ota_upload.py sends the new firmware to /update. Off
// unless secrets.h sets a password.
static bool updateAllowed = false, updateOk = false;

static bool updateAuth() {
  return strlen(OTA_PASSWORD) && !server.header("Origin").length() && server.authenticate("ota", OTA_PASSWORD);
}

static void handleUpdateData() {
  // The library also calls this for requests with no file, when there is no upload() to read.
  if (!server.header("Content-Type").startsWith("multipart/")) return;
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    updateOk = false;
    updateAllowed = updateAuth();
    if (!updateAllowed) return;
    onUpdate(true);
    Update.begin(UPDATE_SIZE_UNKNOWN);
  } else if (!updateAllowed) {
    return;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!Update.hasError()) Update.write(up.buf, up.currentSize);
  } else if (up.status == UPLOAD_FILE_END) {
    updateOk = Update.end(true);  // checks the image before switching to it
    if (!updateOk) onUpdate(false);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    onUpdate(false);
  }
}

static void handleUpdateDone() {
  if (!updateAuth()) return server.requestAuthentication();
  server.send(updateOk ? 200 : 500, "text/plain", updateOk ? "OK" : "Update failed");
  if (updateOk) restartAt = millis() + 1000;
  updateOk = false;
}

void netBegin() {
  jobs = xQueueCreate(8, sizeof(HookJob));
  xTaskCreatePinnedToCore(hookTask, "hooks", 10240, nullptr, 1, nullptr, 0);
  WiFi.persistent(false);
  WiFi.setHostname("foosball");
  join(0);
  static const char *headers[] = {"Origin", "Content-Type", "X-Scoreboard"};
  server.collectHeaders(headers, 3);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/admin", HTTP_GET, handleAdmin);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/cmd", HTTP_POST, handleCommand);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/hook/" + hookKey, HTTP_POST, handleHook);
  server.on("/hook/" + hookKey, HTTP_GET, handleStatus);
  server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateData);
  server.begin();
}

void netLoop() {
  server.handleClient();
  if (restartAt && millis() > restartAt) ESP.restart();
  wifiLoop();
}

bool netOnline() { return WiFi.status() == WL_CONNECTED; }
String netAddress() { return netOnline() ? WiFi.localIP().toString() : WiFi.softAPIP().toString(); }
String netName() { return netOnline() ? joined : String(AP_NAME); }
String netPassword() { return password; }
