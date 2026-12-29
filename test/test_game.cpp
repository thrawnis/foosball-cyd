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

  Volume v;
  assert(v.level == 50 && v.max == 100);
  v.set(110);
  assert(v.level == 100);
  v.set(-10);
  assert(v.level == 0);
  v.set(80);
  v.setMax(60);  // a lower max pulls the level down
  assert(v.level == 60 && v.max == 60);
  v.set(v.level + VOLUME_STEP);  // and nothing goes past it
  assert(v.level == 60);
  v.setMax(100);
  assert(v.level == 60);
  v.setMax(44);  // only steps of 10
  assert(v.max == 40 && v.level == 40);
  v.setMax(0);
  v.set(50);
  assert(v.level == 0);

  for (int i = 0; i < ACT_NONE; i++) assert(parseAction(ACTION_NAMES[i]) == i);
  assert(parseAction("black_up") == ACT_BLACK_UP && parseAction("sound_off") == ACT_SOUND_OFF);
  assert(parseAction("status") == ACT_STATUS);
  assert(parseAction("") == ACT_NONE && parseAction("black") == ACT_NONE && parseAction("RESET") == ACT_NONE);

  Game saved;
  assert(saved.valid());
  saved.add(BLACK);
  assert(saved.valid());
  saved.score[BLACK] = 7;  // doesn't match the goals
  assert(!saved.valid());
  saved.reset();
  saved.goals = -1;
  assert(!saved.valid());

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
