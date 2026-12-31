// Scoring rules and the game clock, free of hardware so they can be tested on a PC (test/test_game.cpp).
#pragma once
#include <stdint.h>
#include <string.h>

// What can be done from outside: by the incoming webhook, and (from ACT_CLOCK on) only by the web scoreboard.
enum Action {
  ACT_BLACK_UP, ACT_BLACK_DOWN, ACT_YELLOW_UP, ACT_YELLOW_DOWN, ACT_RESET,
  ACT_SOUND_TOGGLE, ACT_SOUND_ON, ACT_SOUND_OFF, ACT_STATUS, ACT_RESET_MATCH,
  ACT_CLOCK, ACT_START_BLACK, ACT_START_YELLOW, ACT_VOLUME_DOWN, ACT_VOLUME_UP, ACT_MAX_DOWN, ACT_MAX_UP,
  ACT_AUTO, ACT_WEBHOOKS, ACT_TARGET, ACT_WIN_BY_TWO, ACT_BEST_OF, ACT_SWAP, ACT_NONE
};
constexpr int ACT_WEB_ONLY = ACT_CLOCK;  // the incoming webhook refuses these
static const char *const ACTION_NAMES[ACT_NONE] = {
    "black_up", "black_down", "yellow_up", "yellow_down", "reset", "sound_toggle", "sound_on", "sound_off", "status", "reset_match",
    "clock", "start_black", "start_yellow", "volume_down", "volume_up", "max_down", "max_up",
    "auto_score", "webhooks", "target", "win_by_two", "best_of", "swap"};

// ACT_NONE for anything that isn't exactly one of the names.
inline Action parseAction(const char *name) {
  for (int i = 0; i < ACT_NONE; i++)
    if (!strcmp(name, ACTION_NAMES[i])) return (Action)i;
  return ACT_NONE;
}

constexpr int MAX_SCORE = 99;  // ends a win-by-two game that won't end: the screen has two digits
enum Side { BLACK = 0, YELLOW = 1 };  // Black is on the left of the screen

struct Rules {
  int target = 10;  // points to win: 5 or 10
  bool winByTwo = false;
  int bestOf = 1;  // games in a match: 1, 3 or 5
};

struct Game {
  Rules rules;
  int score[2] = {0, 0};
  int games[2] = {0, 0};  // won in this match
  int starter = -1;  // who serves first: -1 until someone picks or wins a game
  uint8_t history[2 * MAX_SCORE] = {};  // who scored each point, in order
  int goals = 0;

  // -1 while nobody has won.
  int winner() const {
    for (int s = 0; s < 2; s++) {
      if (score[s] < rules.target) continue;
      if (!rules.winByTwo || score[s] - score[1 - s] >= 2 || score[s] >= MAX_SCORE) return s;
    }
    return -1;
  }
  // -1 until someone has won most of a match's games. A single game isn't a match.
  int matchWinner() const {
    for (int s = 0; s < 2; s++)
      if (rules.bestOf > 1 && games[s] > rules.bestOf / 2) return s;
    return -1;
  }
  // The rules can only change before the first goal of a game or match.
  bool started() const { return goals > 0 || games[BLACK] > 0 || games[YELLOW] > 0; }
  // Part way through a match, so there's a next game to go on to.
  bool matchOpen() const { return rules.bestOf > 1 && started() && matchWinner() < 0; }
  // Who serves next: whoever scored last, so after a win the winner, who starts the next game;
  // before the first goal, the starter (-1 if not known).
  int server() const {
    if (winner() >= 0) return winner();
    return goals == 0 ? starter : history[goals - 1];
  }
  // Picking who starts, only before the first goal of a game.
  bool setStarter(Side s) {
    if (goals > 0 || starter == s) return false;
    starter = s;
    return true;
  }
  // False if the game is already over.
  bool add(Side s) {
    if (winner() >= 0) return false;
    score[s]++;
    history[goals++] = s;
    if (winner() == s) games[s]++;
    return true;
  }
  // Takes back that side's latest goal.
  bool subtract(Side s) {
    if (score[s] == 0) return false;
    int won = winner();
    score[s]--;
    int i = goals - 1;
    while (history[i] != s) i--;
    for (; i < goals - 1; i++) history[i] = history[i + 1];
    goals--;
    if (won >= 0 && winner() != won) games[won]--;  // the game reopens
    return true;
  }
  // Between games, players changing ends take the other colour, and their games go with them.
  bool canSwap() const { return goals == 0 && games[BLACK] != games[YELLOW]; }
  bool swapGames() {
    if (!canSwap()) return false;
    int black = games[BLACK];
    games[BLACK] = games[YELLOW];
    games[YELLOW] = black;
    if (starter >= 0) starter = 1 - starter;  // it's the players who start
    return true;
  }
  // Clears the score, keeping the games won.
  void nextGame() {
    if (winner() >= 0) starter = winner();  // an unfinished game keeps its starter
    score[BLACK] = score[YELLOW] = goals = 0;
  }
  void reset() {
    nextGame();
    games[BLACK] = games[YELLOW] = 0;
  }
  // Whether this could have come from playing: for checking a saved game.
  bool valid() const {
    if (rules.target != 5 && rules.target != 10) return false;
    if (starter < -1 || starter > YELLOW) return false;
    if (rules.bestOf != 1 && rules.bestOf != 3 && rules.bestOf != 5) return false;
    for (int s = 0; s < 2; s++)
      if (games[s] < 0 || games[s] > rules.bestOf / 2 + 1) return false;
    if (goals < 0 || goals > 2 * MAX_SCORE || score[BLACK] < 0 || score[YELLOW] < 0) return false;
    if (score[BLACK] > MAX_SCORE || score[YELLOW] > MAX_SCORE || score[BLACK] + score[YELLOW] != goals) return false;
    for (int i = 0; i < goals; i++)
      if (history[i] > YELLOW) return false;
    return true;
  }
};

// The volume sent in webhooks, in percent. level never exceeds max.
constexpr int VOLUME_STEP = 10;

struct Volume {
  int level = 50, max = 100;

  // The nearest step from 0 to 100.
  static int snap(int v) {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return (v + VOLUME_STEP / 2) / VOLUME_STEP * VOLUME_STEP;
  }
  void set(int v) {
    level = snap(v);
    if (level > max) level = max;
  }
  // Lowering the max pulls the level down with it; raising it leaves the level alone.
  void setMax(int v) {
    max = snap(v);
    set(level);
  }
};

struct Clock {
  uint32_t total = 0, since = 0;
  bool running = false;

  void start(uint32_t now) {
    if (!running) since = now;
    running = true;
  }
  void stop(uint32_t now) {
    if (running) total += now - since;
    running = false;
  }
  void reset() { total = 0; running = false; }
  uint32_t seconds(uint32_t now) const { return (total + (running ? now - since : 0)) / 1000; }
};
