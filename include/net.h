// Wi-Fi, the phone setup page, saved settings and webhooks.
#pragma once
#include <Arduino.h>
#include "game.h"

enum Hook { HOOK_BLACK, HOOK_YELLOW, HOOK_WIN, HOOK_RESET, HOOK_COUNT };
extern const char *const HOOK_NAMES[HOOK_COUNT];

struct Settings {
  bool sound = true;
  bool autoScore = true;  // count goals from the sensors
  bool hooks = false;  // all webhooks on or off
  Volume volume;  // sent in webhooks
  String hookUrl[HOOK_COUNT];
  String ssid, pass;  // entered on the setup page; include/secrets.h is tried first
};
extern Settings settings;

void settingsLoad();
void settingsSave();
// Called when an update over Wi-Fi starts (true) or fails (false).
extern void (*onUpdate)(bool running);
void netBegin();
void netLoop();
void netFireHook(Hook hook, int black, int yellow);  // returns at once
bool netOnline();
String netAddress();
String netName();      // home network name, or the setup network's
String netPassword();  // for the setup network and the setup page
