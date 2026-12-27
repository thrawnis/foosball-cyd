// Scoring rules, free of hardware so they can be tested on a PC (test/test_game.cpp).
#pragma once

constexpr int WIN_SCORE = 10;
enum Side { BLACK = 0, YELLOW = 1 };  // Black is on the left of the screen

struct Game {
  int score[2] = {0, 0};

  // -1 while nobody has won.
  int winner() const {
    if (score[BLACK] >= WIN_SCORE) return BLACK;
    if (score[YELLOW] >= WIN_SCORE) return YELLOW;
    return -1;
  }
  // False if the game is already over.
  bool add(Side s) {
    if (winner() >= 0) return false;
    score[s]++;
    return true;
  }
  bool subtract(Side s) {
    if (score[s] == 0) return false;
    score[s]--;
    return true;
  }
  void reset() { score[BLACK] = score[YELLOW] = 0; }
};
