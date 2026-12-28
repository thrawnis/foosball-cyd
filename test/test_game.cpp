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

  // Serve goes to the side just scored on, and corrections restore it.
  assert(g.server() == -1);
  g.add(BLACK);
  assert(g.server() == YELLOW);
  g.add(YELLOW);
  assert(g.server() == BLACK);
  g.subtract(YELLOW);
  assert(g.server() == YELLOW);
  g.add(YELLOW);
  g.subtract(BLACK);  // not the latest goal
  assert(g.server() == BLACK && g.goals == 1);
  for (int i = 0; i < 9; i++) g.add(YELLOW);
  assert(g.winner() == YELLOW && g.server() == -1);

  Clock c;
  assert(c.seconds(5000) == 0);
  c.start(1000);
  c.start(3000);  // already running
  assert(c.seconds(6000) == 5);
  c.stop(6000);
  assert(c.seconds(60000) == 5);
  c.start(60000);
  assert(c.seconds(62000) == 7);
  c.reset();
  assert(!c.running && c.seconds(70000) == 0);
  puts("ok");
}
