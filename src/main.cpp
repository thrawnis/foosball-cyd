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
constexpr int PIN_SPEAKER = 26;  // never driven: the board makes no sound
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
static Clock gameClock;
static Preferences calib;
enum Screen { SCORE, CONFIRM, MENU, RULES, INFO, CELEBRATE };
static Screen screen = SCORE;
static uint32_t screenSince = 0;
static bool flashOn = false;
static uint32_t lastFlash = 0;
static int animSide = -1;  // whose new score is dropping in, -1 for nobody
static uint32_t animStart = 0, lastFrame = 0, shownSeconds = 0;

// ---- The game in progress, kept through a restart or power cut ----
struct Saved {
  uint8_t version;
  Game game;
  uint32_t seconds;
};
constexpr uint8_t SAVE_VERSION = 4;
static Preferences store;
static Saved written;  // what flash holds, so it's only written when something changed

static Saved snapshot() {
  Saved s;
  memset(&s, 0, sizeof s);  // padding too, so snapshots can be compared byte for byte
  s.version = SAVE_VERSION;
  memcpy(&s.game, &game, sizeof game);
  s.seconds = gameClock.seconds(millis());
  if (gameClock.running) s.seconds -= s.seconds % 10;  // don't wear the flash out every second
  return s;
}
// The timer comes back paused: the next goal (or a tap) carries it on.
static void loadGame() {
  store.begin("game");
  Saved s;
  if (store.getBytes("state", &s, sizeof s) == sizeof s && s.version == SAVE_VERSION && s.game.valid()) {
    game = s.game;
    gameClock.total = s.seconds * 1000;
  }
  written = snapshot();
}
static void saveLoop() {
  Saved s = snapshot();
  if (!memcmp(&s, &written, sizeof s)) return;
  store.putBytes("state", &s, sizeof s);
  written = s;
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
static const Rect PLUS[2] = {{46, 8, 60, 42}, {214, 8, 60, 42}};
static const Rect MINUS[2] = {{46, 190, 60, 42}, {214, 190, 60, 42}};
static const Rect SCOREBOX[2] = {{22, 60, 108, 120}, {190, 60, 108, 120}};
static const Rect BTN_RESET = {135, 66, 50, 48}, BTN_SETTINGS = {135, 126, 50, 48};
// uint32_t colours are 24-bit RGB here (LovyanGFX reads the TFT_ constants' type as 16-bit).
constexpr uint32_t WHITE = 0xFFFFFFu, YELLOW_RGB = 0xFFFF00u, BLACK_RGB = 0x000000u;
static const Rect BTN_YES = {30, 140, 120, 60}, BTN_NO = {170, 140, 120, 60};
// Part way through a match, reset has two meanings.
static const Rect BTN_GAME = {10, 140, 96, 60}, BTN_MATCH = {112, 140, 96, 60}, BTN_CANCEL = {214, 140, 96, 60};
static const Rect BTN_BACK = {4, 4, 80, 32}, BTN_RULES = {108, 4, 84, 32}, BTN_INFO = {216, 4, 100, 32};
// The rules screen's rows.
enum { RULE_TARGET, RULE_TWO, RULE_MATCH, RULE_SWAP, RULE_ROWS };
constexpr int MENU_ITEMS = 2;  // the on/off switches
// The menu's rows: volume and max volume (each - value +), then the switches.
// Tapping the volume itself turns sound off and on.
enum { ROW_VOLUME, ROW_MAX, VOLUME_ROWS };
static Rect menuRow(int r) { return {20, 44 + r * 48, 280, 42}; }
static Rect menuItem(int i) { return menuRow(VOLUME_ROWS + i); }
static Rect stepButton(int row, bool up) { return {up ? 250 : 20, menuRow(row).y, 50, menuRow(row).h}; }
static int shownVolume = -1, shownMax = -1;  // as drawn on the menu
static bool &menuValue(int i) {
  return i == 0 ? settings.autoScore : settings.hooks;
}
// Muted, the volume has no - and +, so it fills the row like the switches do.
static Rect volumeToggle() {
  Rect r = menuRow(ROW_VOLUME);
  return settings.sound ? Rect{76, r.y, 168, r.h} : r;
}
static void button(const Rect &r, uint32_t color, const char *label, uint32_t text = WHITE, int size = 2) {
  lcd.fillRoundRect(r.x, r.y, r.w, r.h, 8, color);
  lcd.setFont(&fonts::Font0);
  lcd.setTextSize(size);
  lcd.setTextDatum(lgfx::middle_center);
  lcd.setTextColor(text);
  lcd.drawString(label, r.x + r.w / 2, r.y + r.h / 2);
}

// A button that can't go further is dimmed.
static void drawStep(int row, bool up, bool enabled) {
  button(stepButton(row, up), enabled ? 0x555555u : 0x222222u, up ? "+" : "-", enabled ? WHITE : 0x555555u, 3);
}

static void drawVolumes() {
  shownVolume = settings.volume.level;
  shownMax = settings.volume.max;
  if (settings.sound) {
    drawStep(ROW_VOLUME, false, shownVolume > 0);
    drawStep(ROW_VOLUME, true, shownVolume < shownMax);
    String label = "Volume " + String(shownVolume);
    button(volumeToggle(), 0x00893Au, label.c_str());
  } else {
    button(volumeToggle(), 0x333333u, "Volume  OFF");
  }
  drawStep(ROW_MAX, false, shownMax > 0);
  drawStep(ROW_MAX, true, shownMax < 100);
  String label = "Max volume " + String(shownMax);
  lcd.setTextSize(2);
  lcd.setTextColor(WHITE);
  lcd.drawString(label, 160, menuRow(ROW_MAX).y + menuRow(ROW_MAX).h / 2);
}

static uint32_t teamColor(int s) { return s == BLACK ? WHITE : YELLOW_RGB; }

// Rules are fixed once a game is under way, so those rows are dimmed.
static void drawRules() {
  button(BTN_BACK, 0x555555u, "BACK");
  bool locked = game.started();
  uint32_t text = locked ? 0x555555u : WHITE;
  String target = "First to " + String(game.rules.target);
  button(menuRow(RULE_TARGET), locked ? 0x222222u : 0x555555u, target.c_str(), text);
  bool two = game.rules.winByTwo;
  button(menuRow(RULE_TWO), locked ? 0x222222u : two ? 0x00893Au : 0x333333u, two ? "Win by two  ON" : "Win by two  OFF", text);
  String match = game.rules.bestOf == 1 ? String("Match: 1 game") : "Match: best of " + String(game.rules.bestOf);
  button(menuRow(RULE_MATCH), locked ? 0x222222u : 0x555555u, match.c_str(), text);
  // Not a rule, but it belongs between the games of a match: dimmed the rest of the time.
  bool swap = game.canSwap();
  button(menuRow(RULE_SWAP), swap ? 0x1565C0u : 0x222222u, "Swap sides", swap ? WHITE : 0x555555u);
  if (locked) {
    lcd.setTextSize(1);
    lcd.setTextColor(WHITE);
    lcd.drawString("RESET to change", 254, 20);
  }
}

static void changeRule(int row) {
  if (row == RULE_TARGET) game.rules.target = game.rules.target == 10 ? 5 : 10;
  else if (row == RULE_TWO) game.rules.winByTwo = !game.rules.winByTwo;
  else game.rules.bestOf = game.rules.bestOf == 5 ? 1 : game.rules.bestOf + 2;
}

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
static void digit(lgfx::LovyanGFX &g, int x, int y, int d, uint32_t color) {
  static const uint8_t SEG[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
  static const Rect R[7] = {{5, 0, 36, 11},  {35, 5, 11, 41}, {35, 50, 11, 41}, {5, 85, 36, 11},
                            {0, 50, 11, 41}, {0, 5, 11, 41},  {5, 43, 36, 11}};
  for (int i = 0; i < 7; i++)
    if (SEG[d] & (1 << i)) g.fillRoundRect(x + R[i].x, y + R[i].y, R[i].w, R[i].h, 4, color);
}

static void drawOutline(lgfx::LovyanGFX &g, int x, int y, int s, bool on) {
  const Rect &b = SCOREBOX[s];
  for (int i = 0; i < 4; i++)
    g.drawRoundRect(x + i, y + i, b.w - 2 * i, b.h - 2 * i, 10, on ? teamColor(s) : BLACK_RGB);
}

static lgfx::LGFX_Sprite box(&lcd);

// drop is how far above its place the number still is.
static void drawScore(int s, int drop = 0, bool outline = false) {
  const Rect &b = SCOREBOX[s];
  box.fillScreen(BLACK_RGB);
  int n = game.score[s], y = 12 - drop;
  // Centre what is lit: a "1" only uses the right-hand edge of its digit.
  int tens = n / 10, ones = n % 10;
  int first = n >= 10 ? tens : ones;
  int skip = first == 1 ? 35 : 0;
  int width = (n >= 10 ? 56 : 0) + 46 - skip;
  int x = (b.w - width) / 2 - skip;
  if (n >= 10) {
    digit(box, x, y, tens, teamColor(s));
    x += 56;
  }
  digit(box, x, y, ones, teamColor(s));
  if (outline || (game.winner() == s && flashOn)) drawOutline(box, 0, 0, s, true);
  box.pushSprite(b.x, b.y);
}

// A ball beside the side that serves next.
static void drawServe() {
  for (int s = 0; s < 2; s++)
    lcd.fillCircle(s == BLACK ? 11 : 309, 120, 7, game.server() == s ? teamColor(s) : BLACK_RGB);
}

// Games won in a match: a dot for each needed, filled as they're won.
static void drawGames() {
  if (game.rules.bestOf == 1) return;
  for (int s = 0; s < 2; s++)
    for (int i = 0; i <= game.rules.bestOf / 2; i++) {
      int x = s == BLACK ? 11 : 309, y = 20 + i * 16;
      lcd.fillCircle(x, y, 6, BLACK_RGB);
      if (i < game.games[s]) lcd.fillCircle(x, y, 5, teamColor(s));
      else lcd.drawCircle(x, y, 5, 0x555555u);
    }
}

static void drawClock() {
  shownSeconds = gameClock.seconds(millis());
  uint32_t t = min(shownSeconds, (uint32_t)5999);
  char text[8];
  snprintf(text, sizeof text, "%02u:%02u", (unsigned)(t / 60), (unsigned)(t % 60));
  lcd.setFont(&fonts::Font0);
  lcd.setTextSize(2);
  lcd.setTextDatum(lgfx::middle_center);
  lcd.setTextColor(gameClock.running ? WHITE : 0x777777u, BLACK_RGB);
  lcd.drawString(text, 160, 24);
  lcd.setTextColor(WHITE);
}

// ---- Winning celebration ----
struct Confetti { int16_t x, y, speed; uint32_t color; };
static Confetti confetti[70];

static void startConfetti() {
  static const uint32_t COLORS[] = {0xFF3030u, 0x30FF60u, 0x3080FFu, 0xFF40FFu, 0xFFFFFFu, 0xFFFF00u};
  for (auto &c : confetti)
    c = {(int16_t)random(316), (int16_t)-random(240), (int16_t)random(4, 10), COLORS[random(6)]};
}

static void confettiFrame(int winner) {
  lcd.startWrite();
  for (auto &c : confetti) {
    lcd.fillRect(c.x, c.y, 5, 5, BLACK_RGB);
    c.y += c.speed;
    if (c.y > 240) c.y = -5;
    lcd.fillRect(c.x, c.y, 5, 5, c.color);
  }
  lcd.setFont(&fonts::Font0);
  lcd.setTextSize(4);
  lcd.setTextDatum(lgfx::middle_center);
  lcd.setTextColor(teamColor(winner));
  const char *who = winner == BLACK ? "BLACK WINS" : "YELLOW WINS";
  if (game.matchWinner() < 0) {
    lcd.drawString(who, 160, 120);
  } else {
    lcd.drawString(who, 160, 100);
    lcd.drawString("THE MATCH", 160, 140);
  }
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

// What the reset button is asking.
enum { ASK_RESET, ASK_NEW_MATCH, ASK_GAME_OR_MATCH, ASK_NEXT };
static int shownConfirm = ASK_RESET;
static int confirmKind() {
  if (game.matchWinner() >= 0) return ASK_NEW_MATCH;
  if (!game.matchOpen()) return ASK_RESET;
  return game.winner() >= 0 || game.goals == 0 ? ASK_NEXT : ASK_GAME_OR_MATCH;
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
    drawServe();
    drawClock();
    drawGames();
  } else if (screen == CELEBRATE) {
    // confettiFrame() draws it
  } else if (screen == CONFIRM) {
    lcd.setFont(&fonts::Font0);
    lcd.setTextSize(3);
    lcd.setTextDatum(lgfx::middle_center);
    lcd.setTextColor(WHITE);
    shownConfirm = confirmKind();
    if (shownConfirm == ASK_RESET || shownConfirm == ASK_NEW_MATCH) {
      lcd.drawString(shownConfirm == ASK_RESET ? "Reset score?" : "New match?", 160, 80);
      button(BTN_YES, 0xC62828u, "YES");
      button(BTN_NO, 0x555555u, "NO");
    } else {
      bool between = shownConfirm == ASK_NEXT;
      lcd.drawString(between ? "Start next game?" : "Reset what?", 160, 80);
      lcd.setTextSize(2);
      if (between) lcd.drawString("END clears the match", 160, 112);
      button(BTN_GAME, between ? 0x00893Au : 0xC62828u, between ? "NEXT" : "GAME");
      button(BTN_MATCH, 0xC62828u, between ? "END" : "MATCH");
      button(BTN_CANCEL, 0x555555u, "CANCEL");
    }
  } else if (screen == MENU) {
    button(BTN_BACK, 0x555555u, "BACK");
    button(BTN_RULES, 0x1565C0u, "RULES");
    button(BTN_INFO, 0x1565C0u, "SETUP");
    static const char *const LABELS[MENU_ITEMS] = {"Auto-score", "Webhooks"};
    for (int i = 0; i < MENU_ITEMS; i++) {
      bool on = menuValue(i);
      String label = String(LABELS[i]) + (on ? "  ON" : "  OFF");
      button(menuItem(i), on ? 0x00893Au : 0x333333u, label.c_str());
    }
    drawVolumes();
  } else if (screen == RULES) {
    drawRules();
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
  animSide = -1;
  drawScreen();
}

// ---- Actions ----
static void addGoal(Side s) {
  if (!game.add(s)) return;
  int l = game.score[BLACK], r = game.score[YELLOW];
  netFireHook(s == BLACK ? HOOK_BLACK : HOOK_YELLOW, game);
  gameClock.start(millis());
  if (game.winner() == s) {
    netFireHook(HOOK_WIN, game);
    if (game.matchWinner() == s) netFireHook(HOOK_MATCH, game);
    gameClock.stop(millis());
    flashOn = true;
    lastFlash = millis();
    if (screen == SCORE) {
      startConfetti();
      show(CELEBRATE);
    }
  } else {
    if (screen == SCORE) {
      if (animSide >= 0) drawScore(animSide);  // finish the other one
      animSide = s;
      animStart = millis();
      drawServe();
      drawClock();
    }
  }
  Serial.printf("score %d-%d\n", l, r);
}

static void takeGoal(Side s) {
  bool wasOver = game.winner() >= 0;
  if (!game.subtract(s)) return;
  if (wasOver && game.winner() < 0) gameClock.start(millis());
  if (screen == SCORE) {
    animSide = -1;
    drawScore(BLACK);
    drawScore(YELLOW);
    drawServe();
    drawClock();
    drawGames();
  }
  Serial.printf("score %d-%d\n", game.score[BLACK], game.score[YELLOW]);
}

// all clears the games won too; otherwise only the score.
static void resetGame(bool all) {
  if (all) game.reset();
  else game.nextGame();
  flashOn = false;
  gameClock.reset();
  netFireHook(HOOK_RESET, game);
  show(SCORE);
  Serial.println("score 0-0");
}

static void animLoop() {
  uint32_t now = millis();
  if (now - lastFrame < 30) return;
  if (screen == CELEBRATE) {
    lastFrame = now;
    if (now - screenSince > 3500) show(SCORE);
    else confettiFrame(game.winner());
  } else if (screen == SCORE && animSide >= 0) {
    lastFrame = now;
    uint32_t t = now - animStart;
    if (t >= 800) {
      drawScore(animSide);
      animSide = -1;
      return;
    }
    int drop = t < 250 ? 108 * (250 - t) / 250 : 0;
    drawScore(animSide, drop, (t >= 250 && t < 400) || (t >= 550 && t < 700));
  }
}

// Touch areas on the score screen: larger than the buttons, to be easy to hit.
static const Rect HIT_PLUS[2] = {{0, 0, 132, 62}, {188, 0, 132, 62}};
static const Rect HIT_MINUS[2] = {{0, 178, 132, 62}, {188, 178, 132, 62}};
static const Rect HIT_CLOCK = {132, 0, 56, 40};
static const Rect HIT_RESET = {132, 40, 56, 80}, HIT_SETTINGS = {132, 120, 56, 80};

// False if the touch wasn't on the volume rows.
static bool tapVolumes(int x, int y) {
  if (volumeToggle().has(x, y)) {
    flash(volumeToggle());
    settings.sound = !settings.sound;
    settingsSave();
    drawScreen();
    return true;
  }
  for (int r = 0; r < VOLUME_ROWS; r++)
    for (int up = 0; up < 2; up++) {
      // Muted, the volume's - and + aren't there (the toggle covers their places).
      if ((r == ROW_VOLUME && !settings.sound) || !stepButton(r, up).has(x, y)) continue;
      int level = settings.volume.level, max = settings.volume.max, step = up ? VOLUME_STEP : -VOLUME_STEP;
      if (r == ROW_VOLUME) settings.volume.set(level + step);
      else settings.volume.setMax(max + step);
      if (settings.volume.level == level && settings.volume.max == max) return true;  // as far as it goes
      flash(stepButton(r, up));
      settingsSave();
      drawScreen();
      return true;
    }
  return false;
}

// False if the touch wasn't on anything.
static bool tap(int x, int y) {
  if (screen == CELEBRATE) {
    show(SCORE);
    return true;
  }
  if (screen == SCORE) {
    if (HIT_CLOCK.has(x, y)) {
      if (game.winner() >= 0) return true;
      if (gameClock.running) gameClock.stop(millis());
      else gameClock.start(millis());
      drawClock();
      return true;
    }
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
    // Before the first goal, tapping a score picks who starts.
    for (int s = 0; s < 2; s++)
      if (SCOREBOX[s].has(x, y) && game.setStarter((Side)s)) {
        drawServe();
        return true;
      }
    if (HIT_RESET.has(x, y)) { flash(BTN_RESET); show(CONFIRM); return true; }
    if (HIT_SETTINGS.has(x, y)) { flash(BTN_SETTINGS); show(MENU); return true; }
  } else if (screen == CONFIRM) {
    if (shownConfirm == ASK_RESET || shownConfirm == ASK_NEW_MATCH) {
      if (BTN_YES.has(x, y)) { flash(BTN_YES); resetGame(true); return true; }
      if (BTN_NO.has(x, y)) { flash(BTN_NO); show(SCORE); return true; }
    } else {
      if (BTN_GAME.has(x, y)) { flash(BTN_GAME); resetGame(false); return true; }
      if (BTN_MATCH.has(x, y)) { flash(BTN_MATCH); resetGame(true); return true; }
      if (BTN_CANCEL.has(x, y)) { flash(BTN_CANCEL); show(SCORE); return true; }
    }
  } else if (screen == MENU) {
    if (BTN_BACK.has(x, y)) { flash(BTN_BACK); show(SCORE); return true; }
    if (BTN_INFO.has(x, y)) { flash(BTN_INFO); show(INFO); return true; }
    if (BTN_RULES.has(x, y)) { flash(BTN_RULES); show(RULES); return true; }
    for (int i = 0; i < MENU_ITEMS; i++) {
      if (!menuItem(i).has(x, y)) continue;
      flash(menuItem(i));
      menuValue(i) = !menuValue(i);
      settingsSave();
      drawScreen();
      return true;
    }
    return tapVolumes(x, y);
  } else if (screen == RULES) {
    if (BTN_BACK.has(x, y)) { flash(BTN_BACK); show(MENU); return true; }
    for (int i = 0; i < RULE_ROWS; i++) {
      if (!menuRow(i).has(x, y)) continue;
      if (i == RULE_SWAP ? !game.canSwap() : game.started()) return true;
      flash(menuRow(i));
      if (i == RULE_SWAP) game.swapGames();
      else changeRule(i);
      drawScreen();
      return true;
    }
  } else if (BTN_BACK.has(x, y)) {
    flash(BTN_BACK);
    show(MENU);
    return true;
  }
  return false;
}

// What only the web scoreboard does: the clock, picking the starter, and the settings and rules.
static bool webAction(Action action) {
  if (action == ACT_CLOCK) {
    if (game.winner() >= 0) return false;
    if (gameClock.running) gameClock.stop(millis());
    else gameClock.start(millis());
    if (screen == SCORE) drawClock();
    return true;
  }
  if (action == ACT_START_BLACK || action == ACT_START_YELLOW) {
    if (!game.setStarter(action == ACT_START_BLACK ? BLACK : YELLOW)) return false;
    if (screen == SCORE) drawServe();
    return true;
  }
  if (action >= ACT_VOLUME_DOWN && action <= ACT_WEBHOOKS) {
    int level = settings.volume.level, max = settings.volume.max;
    if (action == ACT_AUTO) settings.autoScore = !settings.autoScore;
    else if (action == ACT_WEBHOOKS) settings.hooks = !settings.hooks;
    else if (action == ACT_MAX_DOWN) settings.volume.setMax(max - VOLUME_STEP);
    else if (action == ACT_MAX_UP) settings.volume.setMax(max + VOLUME_STEP);
    else if (!settings.sound) return false;  // muted, the volume has no - and +
    else settings.volume.set(level + (action == ACT_VOLUME_UP ? VOLUME_STEP : -VOLUME_STEP));
    bool changed = action == ACT_AUTO || action == ACT_WEBHOOKS || level != settings.volume.level ||
                   max != settings.volume.max;
    if (changed) {
      settingsSave();
      if (screen == MENU) drawScreen();
    }
    return changed;
  }
  if (action == ACT_SWAP) {
    if (!game.swapGames()) return false;
  } else {
    if (game.started()) return false;
    changeRule(action == ACT_TARGET ? RULE_TARGET : action == ACT_WIN_BY_TWO ? RULE_TWO : RULE_MATCH);
  }
  if (screen == RULES || screen == SCORE) drawScreen();
  return true;
}

// The incoming webhook: does what the matching button does, lighting it up as a touch would.
static RemoteResult remote(Action action) {
  bool changed = false;
  if (action == ACT_STATUS) {
    // only reads
  } else if (action >= ACT_WEB_ONLY) {
    changed = webAction(action);
  } else if (action <= ACT_YELLOW_DOWN) {
    Side s = action == ACT_BLACK_UP || action == ACT_BLACK_DOWN ? BLACK : YELLOW;
    bool up = action == ACT_BLACK_UP || action == ACT_YELLOW_UP;
    changed = up ? game.winner() < 0 : game.score[s] > 0;
    if (changed) {
      if (screen != SCORE) show(SCORE);
      flash(up ? PLUS[s] : MINUS[s]);
      if (up) {
        drawPlus(s);
        addGoal(s);
      } else {
        drawMinus(s);
        takeGoal(s);
      }
    }
  } else if (action == ACT_RESET || action == ACT_RESET_MATCH) {
    changed = true;  // no "are you sure": whoever sent this can't answer it
    if (screen != SCORE) show(SCORE);
    flash(BTN_RESET);
    // In a match that isn't over, a plain reset keeps the games won (the NEXT and GAME buttons).
    resetGame(action == ACT_RESET_MATCH || game.rules.bestOf == 1 || game.matchWinner() >= 0);
  } else {
    bool on = action == ACT_SOUND_TOGGLE ? !settings.sound : action == ACT_SOUND_ON;
    changed = on != settings.sound;
    if (changed) {
      // The volume itself in Settings, else the gear that leads there.
      if (screen == MENU) flash(volumeToggle());
      else if (screen == SCORE) flash(BTN_SETTINGS);
      settings.sound = on;
      settingsSave();
      if (screen == MENU) drawScreen();
      else if (screen == SCORE) drawSettingsButton();
    }
  }
  return {changed, game, gameClock.seconds(millis()), gameClock.running};
}

static void showUpdate(bool running) {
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
      Serial.printf("panel=%s id=%06lx touch=%s screen=%d score=%d-%d sound=%d auto=%d hooks=%d volume=%d max=%d online=%d ip=%s heap=%lu\n",
                    lcd.isSt7789 ? "ST7789" : "ILI9341", (unsigned long)lcd.id, lcd.isCapacitive ? "capacitive" : "resistive",
                    screen, game.score[BLACK], game.score[YELLOW], settings.sound, settings.autoScore, settings.hooks,
                    settings.volume.level, settings.volume.max, netOnline(),
                    netAddress().c_str(), (unsigned long)ESP.getFreeHeap());
    line = "";
  }
}

void setup() {
  Serial.begin(115200);
  for (int p : PIN_LED) { pinMode(p, OUTPUT); digitalWrite(p, HIGH); }
  pinMode(PIN_SPEAKER, OUTPUT);  // held low, so the speaker's amplifier stays quiet
  digitalWrite(PIN_SPEAKER, LOW);
  settingsLoad();
  calib.begin("touch");
  loadGame();
  lcd.detectAndInit();
  Serial.printf("panel=%s id=%06lx touch=%s\n", lcd.isSt7789 ? "ST7789" : "ILI9341", (unsigned long)lcd.id,
                lcd.isCapacitive ? "capacitive" : "resistive");
  calibrate(false);
  box.createSprite(SCOREBOX[0].w, SCOREBOX[0].h);
  onUpdate = showUpdate;
  onRemote = remote;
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
  // A goal can change what reset means while it's asking.
  if (screen == CONFIRM && shownConfirm != confirmKind()) drawScreen();
  // A goal or the webhook can start a game while its rules are showing.
  static bool shownStarted = false;
  if (screen == RULES && shownStarted != game.started()) drawScreen();
  shownStarted = game.started();
  // The setup page can change the max volume while the menu is showing it.
  if (screen == MENU && (shownVolume != settings.volume.level || shownMax != settings.volume.max)) drawScreen();

  if (screen == SCORE && game.winner() >= 0 && millis() - lastFlash > 400) {
    lastFlash = millis();
    flashOn = !flashOn;
    drawOutline(lcd, SCOREBOX[game.winner()].x, SCOREBOX[game.winner()].y, game.winner(), flashOn);
  }

  if (screen == SCORE && gameClock.seconds(millis()) != shownSeconds) drawClock();

  animLoop();
  serialLoop();
  netLoop();
  saveLoop();
  delay(5);
}
