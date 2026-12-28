// Foosball scoreboard for the CYD (ESP32-2432S028, 320x240).
#include <Arduino.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <Preferences.h>
#include <Wire.h>
#include "game.h"
#include "net.h"

// ---- Wiring ----
constexpr int PIN_GOAL[2] = {22, 27};  // scores for Black, scores for Yellow
// A sensor pulls its pin LOW when the ball breaks the beam. Each goal is the
// one that scores for that side: mount PIN_GOAL[BLACK] in Yellow's goal.
constexpr int PIN_SPEAKER = 26;
constexpr int PIN_BACKLIGHT = 21;
constexpr int PIN_LED[3] = {4, 16, 17};  // on-board RGB LED, active low
constexpr uint32_t GOAL_LOCKOUT_MS = 1500;  // one ball can't score twice

// ---- Display ----
class Display : public lgfx::LGFX_Device {
  lgfx::Bus_SPI bus;
  lgfx::Panel_ILI9341 ili;
  lgfx::Panel_ST7789 st;
  lgfx::Light_PWM light;
  lgfx::Touch_XPT2046 resistive;
  lgfx::Touch_CST816S capacitive;

  // Read the controller's ID by bit-banging, before the SPI bus is set up.
  static uint32_t readId(uint8_t cmd) {
    constexpr int SCK_ = 14, MOSI_ = 13, MISO_ = 12, DC_ = 2, CS_ = 15;
    pinMode(SCK_, OUTPUT); pinMode(MOSI_, OUTPUT); pinMode(MISO_, INPUT);
    pinMode(DC_, OUTPUT); pinMode(CS_, OUTPUT);
    digitalWrite(SCK_, LOW); digitalWrite(CS_, LOW); digitalWrite(DC_, LOW);
    for (int i = 7; i >= 0; i--) {
      digitalWrite(MOSI_, (cmd >> i) & 1);
      digitalWrite(SCK_, HIGH); delayMicroseconds(1); digitalWrite(SCK_, LOW);
    }
    digitalWrite(DC_, HIGH);
    uint32_t value = 0;
    for (int i = 0; i < 25; i++) {  // one dummy bit, then 24 data bits
      digitalWrite(SCK_, HIGH); delayMicroseconds(1);
      if (i) value = (value << 1) | digitalRead(MISO_);
      digitalWrite(SCK_, LOW); delayMicroseconds(1);
    }
    digitalWrite(CS_, HIGH);
    return value;
  }

 public:
  uint32_t id = 0;
  bool isSt7789 = false, isCapacitive = false;

  void detectAndInit() {
    id = readId(0x04);
    isSt7789 = (id & 0xFFFF) == 0x8552;
    Wire.begin(33, 32);
    Wire.beginTransmission(0x15);
    isCapacitive = Wire.endTransmission() == 0;
    Wire.end();

    auto b = bus.config();
    b.spi_host = HSPI_HOST;
    b.freq_write = 40000000;
    b.freq_read = 16000000;
    b.pin_sclk = 14; b.pin_mosi = 13; b.pin_miso = 12; b.pin_dc = 2;
    bus.config(b);

    lgfx::Panel_Device *panel = isSt7789 ? (lgfx::Panel_Device *)&st : (lgfx::Panel_Device *)&ili;
    panel->setBus(&bus);
    auto p = panel->config();
    p.pin_cs = 15; p.pin_rst = -1; p.pin_busy = -1;
    p.panel_width = 240; p.panel_height = 320;
    p.bus_shared = false;
    panel->config(p);

    auto l = light.config();
    l.pin_bl = PIN_BACKLIGHT; l.pwm_channel = 7; l.freq = 12000;
    light.config(l);
    panel->setLight(&light);

    if (isCapacitive) {
      auto t = capacitive.config();
      t.i2c_port = 0; t.i2c_addr = 0x15; t.pin_sda = 33; t.pin_scl = 32; t.pin_rst = 25;
      t.x_min = 0; t.x_max = 239; t.y_min = 0; t.y_max = 319;
      capacitive.config(t);
      panel->setTouch(&capacitive);
    } else {
      auto t = resistive.config();
      t.spi_host = -1;  // its own pins, driven in software
      t.pin_sclk = 25; t.pin_mosi = 32; t.pin_miso = 39; t.pin_cs = 33; t.pin_int = 36;
      t.freq = 2000000; t.bus_shared = false;
      t.x_min = 300; t.x_max = 3900; t.y_min = 3700; t.y_max = 200;
      resistive.config(t);
      panel->setTouch(&resistive);
    }
    setPanel(panel);
    init();
    setRotation(1);
    setBrightness(255);
  }
};

static Display lcd;
static Game game;
static Preferences calib;
enum Screen { SCORE, CONFIRM, MENU, INFO };
static Screen screen = SCORE;
static uint32_t screenSince = 0;
static bool flashOn = false;
static uint32_t lastFlash = 0;

// ---- Sound ----
struct Note { uint16_t hz, ms; };
static const Note SND_TAP[] = {{1800, 30}, {0, 0}};
static const Note SND_GOAL[] = {{784, 90}, {988, 90}, {1319, 180}, {0, 0}};
static const Note SND_WIN[] = {{523, 150}, {659, 150}, {784, 150}, {1047, 300}, {784, 150}, {1047, 450}, {0, 0}};
static const Note *tune = nullptr;
static uint32_t noteUntil = 0;

static void play(const Note *t) {
  if (!settings.sound) return;
  tune = t;
  noteUntil = 0;
}
static void soundLoop() {
  if (!tune || millis() < noteUntil) return;
  ledcWriteTone(0, tune->hz);
  if (!tune->hz) { tune = nullptr; return; }
  noteUntil = millis() + tune->ms;
  tune++;
}

// ---- Goal sensors ----
static volatile bool goalHit[2];
static volatile uint32_t goalAt[2];
static void IRAM_ATTR goalIsr(int s) {
  uint32_t now = millis();
  if (now - goalAt[s] < GOAL_LOCKOUT_MS) return;
  goalAt[s] = now;
  goalHit[s] = true;
}
static void IRAM_ATTR isrBlack() { goalIsr(BLACK); }
static void IRAM_ATTR isrYellow() { goalIsr(YELLOW); }

// ---- Drawing ----
struct Rect {
  int x, y, w, h;
  bool has(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
// Each score, with its + and -, is centred in its half of the screen.
static const Rect PLUS[2] = {{22, 4, 108, 50}, {190, 4, 108, 50}};
static const Rect MINUS[2] = {{22, 186, 108, 50}, {190, 186, 108, 50}};
static const Rect SCOREBOX[2] = {{22, 60, 108, 120}, {190, 60, 108, 120}};
static const Rect BTN_RESET = {135, 66, 50, 48}, BTN_SETTINGS = {135, 126, 50, 48};
// uint32_t colours are 24-bit RGB here (LovyanGFX reads the TFT_ constants' type as 16-bit).
constexpr uint32_t WHITE = 0xFFFFFFu, YELLOW_RGB = 0xFFFF00u, BLACK_RGB = 0x000000u;
static const Rect BTN_YES = {30, 140, 120, 60}, BTN_NO = {170, 140, 120, 60};
static const Rect BTN_BACK = {4, 4, 80, 32}, BTN_INFO = {216, 4, 100, 32};
constexpr int MENU_ITEMS = 3;
static Rect menuItem(int i) { return {20, 48 + i * 62, 280, 52}; }
static bool &menuValue(int i) {
  return i == 0 ? settings.sound : i == 1 ? settings.autoScore : settings.hooks;
}
static void button(const Rect &r, uint32_t color, const char *label, uint32_t text = WHITE, int size = 2) {
  lcd.fillRoundRect(r.x, r.y, r.w, r.h, 8, color);
  lcd.setFont(&fonts::Font0);
  lcd.setTextSize(size);
  lcd.setTextDatum(lgfx::middle_center);
  lcd.setTextColor(text);
  lcd.drawString(label, r.x + r.w / 2, r.y + r.h / 2);
}

static uint32_t teamColor(int s) { return s == BLACK ? WHITE : YELLOW_RGB; }

// Dimmed symbols in the team's colour, so the scores stand out. Drawing one also
// clears the flash of a press.
static void drawSign(const Rect &r, int s, bool plus) {
  int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
  uint32_t color = s == BLACK ? 0x999999u : 0x999900u;
  lcd.fillRect(r.x, r.y, r.w, r.h, BLACK_RGB);
  lcd.drawRoundRect(r.x, r.y, r.w, r.h, 8, 0x444444u);
  lcd.fillRect(cx - 14, cy - 2, 28, 4, color);
  if (plus) lcd.fillRect(cx - 2, cy - 14, 4, 28, color);
}
static void drawPlus(int s) { drawSign(PLUS[s], s, true); }
static void drawMinus(int s) { drawSign(MINUS[s], s, false); }

// Light the button up so it's clear the touch registered.
static void flash(const Rect &r) {
  lcd.fillRoundRect(r.x, r.y, r.w, r.h, 8, WHITE);
  delay(100);
}

// Large seven-segment digit, 46x96.
static void digit(int x, int y, int d, uint32_t color) {
  static const uint8_t SEG[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
  static const Rect R[7] = {{5, 0, 36, 11},  {35, 5, 11, 41}, {35, 50, 11, 41}, {5, 85, 36, 11},
                            {0, 50, 11, 41}, {0, 5, 11, 41},  {5, 43, 36, 11}};
  for (int i = 0; i < 7; i++)
    if (SEG[d] & (1 << i)) lcd.fillRoundRect(x + R[i].x, y + R[i].y, R[i].w, R[i].h, 4, color);
}

static void drawOutline(int s, bool on) {
  const Rect &b = SCOREBOX[s];
  for (int i = 0; i < 4; i++)
    lcd.drawRoundRect(b.x + i, b.y + i, b.w - 2 * i, b.h - 2 * i, 10, on ? teamColor(s) : BLACK_RGB);
}

static void drawScore(int s) {
  const Rect &b = SCOREBOX[s];
  lcd.startWrite();
  lcd.fillRect(b.x, b.y, b.w, b.h, TFT_BLACK);
  int n = game.score[s], y = b.y + 12;
  // Centre what is lit: a "1" only uses the right-hand edge of its digit.
  int tens = n / 10, ones = n % 10;
  int first = n >= 10 ? tens : ones;
  int skip = first == 1 ? 35 : 0;
  int width = (n >= 10 ? 56 : 0) + 46 - skip;
  int x = b.x + (b.w - width) / 2 - skip;
  if (n >= 10) {
    digit(x, y, tens, teamColor(s));
    x += 56;
  }
  digit(x, y, ones, teamColor(s));
  if (game.winner() == s) drawOutline(s, flashOn);
  lcd.endWrite();
}

constexpr uint32_t GRAY = 0x555555u;

// Circular arrow.
static void drawResetButton() {
  const Rect &r = BTN_RESET;
  int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
  lcd.fillRoundRect(r.x, r.y, r.w, r.h, 8, GRAY);
  lcd.fillArc(cx, cy, 14, 10, 0, 290, WHITE);
  lcd.fillTriangle(cx + 2, cy - 5, cx + 7, cy - 19, cx + 14, cy - 8, WHITE);
}

// Gear.
static void drawSettingsButton() {
  const Rect &r = BTN_SETTINGS;
  int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
  lcd.fillRoundRect(r.x, r.y, r.w, r.h, 8, GRAY);
  for (int i = 0; i < 8; i++) {
    float a = i * PI / 4;
    lcd.drawWideLine(cx, cy, cx + lroundf(15 * cosf(a)), cy + lroundf(15 * sinf(a)), 3, WHITE);
  }
  lcd.fillCircle(cx, cy, 11, WHITE);
  lcd.fillCircle(cx, cy, 5, GRAY);
}

static void drawScreen() {
  lcd.startWrite();
  lcd.fillScreen(TFT_BLACK);
  if (screen == SCORE) {
    for (int s = 0; s < 2; s++) {
      drawPlus(s);
      drawMinus(s);
      drawScore(s);
    }
    drawResetButton();
    drawSettingsButton();
  } else if (screen == CONFIRM) {
    lcd.setFont(&fonts::Font0);
    lcd.setTextSize(3);
    lcd.setTextDatum(lgfx::middle_center);
    lcd.setTextColor(WHITE);
    lcd.drawString("Reset score?", 160, 80);
    button(BTN_YES, 0xC62828u, "YES");
    button(BTN_NO, 0x555555u, "NO");
  } else if (screen == MENU) {
    button(BTN_BACK, 0x555555u, "BACK");
    button(BTN_INFO, 0x1565C0u, "SETUP");
    static const char *const LABELS[MENU_ITEMS] = {"Sound", "Auto-score", "Webhooks"};
    for (int i = 0; i < MENU_ITEMS; i++) {
      bool on = menuValue(i);
      String label = String(LABELS[i]) + (on ? "  ON" : "  OFF");
      button(menuItem(i), on ? 0x00893Au : 0x333333u, label.c_str());
    }
  } else {
    button(BTN_BACK, 0x555555u, "BACK");
    lcd.setTextDatum(lgfx::top_left);
    lcd.setTextColor(WHITE);
    lcd.setTextSize(2);
    lcd.setCursor(0, 48);
    lcd.printf(" %s\n  %s\n\n", netOnline() ? "Connected to" : "Join this Wi-Fi:", netName().c_str());
    lcd.printf(" Then open\n  http://%s\n\n", netAddress().c_str());
    lcd.printf(" User: admin\n Password (also Wi-Fi):\n  %s\n", netPassword().c_str());
  }
  lcd.endWrite();
}

static void show(Screen s) {
  screen = s;
  screenSince = millis();
  drawScreen();
}

// ---- Actions ----
static void addGoal(Side s) {
  if (!game.add(s)) return;
  int l = game.score[BLACK], r = game.score[YELLOW];
  netFireHook(s == BLACK ? HOOK_BLACK : HOOK_YELLOW, l, r);
  if (game.winner() == s) {
    netFireHook(HOOK_WIN, l, r);
    flashOn = true;
    lastFlash = millis();
    play(SND_WIN);
  } else {
    play(SND_GOAL);
  }
  if (screen == SCORE) drawScore(s);
  Serial.printf("score %d-%d\n", l, r);
}

static void takeGoal(Side s) {
  if (!game.subtract(s)) return;
  play(SND_TAP);
  if (screen == SCORE) drawScore(s);
  Serial.printf("score %d-%d\n", game.score[BLACK], game.score[YELLOW]);
}

// Touch areas on the score screen: larger than the buttons, to be easy to hit.
static const Rect HIT_PLUS[2] = {{0, 0, 132, 62}, {188, 0, 132, 62}};
static const Rect HIT_MINUS[2] = {{0, 178, 132, 62}, {188, 178, 132, 62}};
static const Rect HIT_RESET = {132, 40, 56, 80}, HIT_SETTINGS = {132, 120, 56, 80};

// False if the touch wasn't on anything.
static bool tap(int x, int y) {
  if (screen == SCORE) {
    for (int s = 0; s < 2; s++) {
      if (HIT_PLUS[s].has(x, y)) {
        flash(PLUS[s]);
        drawPlus(s);
        addGoal((Side)s);
        return true;
      }
      if (HIT_MINUS[s].has(x, y)) {
        flash(MINUS[s]);
        drawMinus(s);
        takeGoal((Side)s);
        return true;
      }
    }
    if (HIT_RESET.has(x, y)) { flash(BTN_RESET); play(SND_TAP); show(CONFIRM); return true; }
    if (HIT_SETTINGS.has(x, y)) { flash(BTN_SETTINGS); play(SND_TAP); show(MENU); return true; }
  } else if (screen == CONFIRM) {
    if (BTN_YES.has(x, y)) {
      flash(BTN_YES);
      game.reset();
      netFireHook(HOOK_RESET, 0, 0);
      play(SND_TAP);
      show(SCORE);
      Serial.println("score 0-0");
      return true;
    }
    if (BTN_NO.has(x, y)) { flash(BTN_NO); play(SND_TAP); show(SCORE); return true; }
  } else if (screen == MENU) {
    if (BTN_BACK.has(x, y)) { flash(BTN_BACK); play(SND_TAP); show(SCORE); return true; }
    if (BTN_INFO.has(x, y)) { flash(BTN_INFO); play(SND_TAP); show(INFO); return true; }
    for (int i = 0; i < MENU_ITEMS; i++) {
      if (!menuItem(i).has(x, y)) continue;
      flash(menuItem(i));
      menuValue(i) = !menuValue(i);
      settingsSave();
      play(SND_TAP);
      drawScreen();
      return true;
    }
  } else if (BTN_BACK.has(x, y)) {
    flash(BTN_BACK);
    play(SND_TAP);
    show(MENU);
    return true;
  }
  return false;
}

static void showUpdate(bool running) {
  tune = nullptr;
  ledcWriteTone(0, 0);
  if (!running) return show(SCORE);
  lcd.fillScreen(BLACK_RGB);
  lcd.setFont(&fonts::Font0);
  lcd.setTextSize(3);
  lcd.setTextDatum(lgfx::middle_center);
  lcd.setTextColor(WHITE);
  lcd.drawString("Updating...", 160, 120);
}

// Resistive panels vary, so ask for four taps once and remember them.
static void calibrate(bool force) {
  if (lcd.isCapacitive) return;
  uint16_t data[8];
  if (!force && calib.getBytes("touch", data, sizeof data) == sizeof data) {
    lcd.setTouchCalibrate(data);
    return;
  }
  lcd.fillScreen(TFT_BLACK);
  lcd.setTextDatum(lgfx::middle_center);
  lcd.setTextSize(2);
  lcd.setTextColor(WHITE);
  lcd.drawString("Touch each arrow tip", 160, 120);
  lcd.calibrateTouch(data, TFT_YELLOW, TFT_BLACK, 20);
  calib.putBytes("touch", data, sizeof data);
}

// Serial commands, for testing without the sensors or fingers.
static void serialLoop() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\n') { line += c; continue; }
    line.trim();
    int x, y;
    if (line == "a") addGoal(BLACK);
    else if (line == "b") addGoal(YELLOW);
    else if (line == "goal a" || line == "goal b") goalHit[line.endsWith("a") ? BLACK : YELLOW] = true;
    else if (sscanf(line.c_str(), "tap %d %d", &x, &y) == 2) tap(x, y);
    else if (line == "calibrate") { calibrate(true); show(SCORE); }
    else if (line == "status")
      Serial.printf("panel=%s id=%06lx touch=%s screen=%d score=%d-%d sound=%d auto=%d online=%d ip=%s heap=%lu\n",
                    lcd.isSt7789 ? "ST7789" : "ILI9341", (unsigned long)lcd.id, lcd.isCapacitive ? "capacitive" : "resistive",
                    screen, game.score[BLACK], game.score[YELLOW], settings.sound, settings.autoScore, netOnline(),
                    netAddress().c_str(), (unsigned long)ESP.getFreeHeap());
    line = "";
  }
}

void setup() {
  Serial.begin(115200);
  for (int p : PIN_LED) { pinMode(p, OUTPUT); digitalWrite(p, HIGH); }
  ledcSetup(0, 2000, 10);
  ledcAttachPin(PIN_SPEAKER, 0);
  ledcWriteTone(0, 0);
  settingsLoad();
  calib.begin("touch");
  lcd.detectAndInit();
  Serial.printf("panel=%s id=%06lx touch=%s\n", lcd.isSt7789 ? "ST7789" : "ILI9341", (unsigned long)lcd.id,
                lcd.isCapacitive ? "capacitive" : "resistive");
  calibrate(false);
  onUpdate = showUpdate;
  netBegin();
  for (int s = 0; s < 2; s++) pinMode(PIN_GOAL[s], INPUT_PULLUP);
  attachInterrupt(PIN_GOAL[BLACK], isrBlack, FALLING);
  attachInterrupt(PIN_GOAL[YELLOW], isrYellow, FALLING);
  show(SCORE);
}

void loop() {
  for (int s = 0; s < 2; s++)
    if (goalHit[s]) {
      goalHit[s] = false;
      if (settings.autoScore) addGoal((Side)s);
    }

  // One action per touch: wait for release before the next. The first readings of
  // a press can be wild, so act once two in a row agree.
  static bool done = false;
  static uint32_t lastTouch = 0;
  static int32_t px = -100, py = -100;
  int32_t x, y;
  if (lcd.getTouch(&x, &y)) {
    lastTouch = millis();
    if (!done && abs(x - px) < 12 && abs(y - py) < 12) done = tap(x, y);
    px = x;
    py = y;
  } else if (millis() - lastTouch > 60) {
    done = false;
    px = py = -100;
  }

  if (screen == CONFIRM && millis() - screenSince > 10000) show(SCORE);

  if (screen == SCORE && game.winner() >= 0 && millis() - lastFlash > 400) {
    lastFlash = millis();
    flashOn = !flashOn;
    drawOutline(game.winner(), flashOn);
  }

  serialLoop();
  soundLoop();
  netLoop();
  delay(5);
}
