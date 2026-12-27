// g++ -std=c++17 -Iinclude test/test_game.cpp -o /tmp/t && /tmp/t
#include <cassert>
#include <cstdio>
#include "game.h"

int main() {
  Game g;
  assert(g.winner() == -1);
  assert(!g.subtract(BLACK));
  for (int i = 0; i < 9; i++) assert(g.add(BLACK));
  assert(g.winner() == -1);
  assert(g.add(BLACK) && g.winner() == BLACK);
  assert(!g.add(BLACK) && !g.add(YELLOW));         // game over: no more goals
  assert(g.subtract(BLACK) && g.winner() == -1);  // a correction reopens it
  assert(g.add(YELLOW));
  g.reset();
  assert(g.score[BLACK] == 0 && g.score[YELLOW] == 0);
  puts("ok");
}
