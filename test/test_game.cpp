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

  // The scorer serves next, and corrections restore it.
  assert(g.server() == -1);  // nobody has started or scored yet
  g.add(BLACK);
  assert(g.server() == BLACK);
  g.add(YELLOW);
  assert(g.server() == YELLOW);
  g.subtract(YELLOW);
  assert(g.server() == BLACK);
  g.add(YELLOW);
  g.subtract(BLACK);  // not the latest goal
  assert(g.server() == YELLOW && g.goals == 1);
  for (int i = 0; i < 9; i++) g.add(YELLOW);
  assert(g.winner() == YELLOW && g.server() == YELLOW);  // the winner starts next
  g.reset();
  assert(g.server() == YELLOW);
  g.add(BLACK);
  assert(g.server() == BLACK);
  g.subtract(BLACK);
  assert(g.server() == YELLOW);  // back to the starter
  assert(g.setStarter(BLACK) && g.server() == BLACK);
  g.add(YELLOW);
  assert(!g.setStarter(YELLOW) && g.server() == YELLOW);  // too late to pick
  g.reset();  // an unfinished game keeps its starter
  assert(g.server() == BLACK && g.valid());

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
  assert(parseAction("status") == ACT_STATUS && parseAction("reset_match") == ACT_RESET_MATCH);
  assert(parseAction("reset_match") < ACT_WEB_ONLY && parseAction("status") < ACT_WEB_ONLY);
  assert(parseAction("webhooks") >= ACT_WEB_ONLY && parseAction("swap") == ACT_SWAP && ACT_CLOCK == ACT_WEB_ONLY);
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

  Game five;
  five.rules.target = 5;
  assert(!five.started());
  for (int i = 0; i < 4; i++) five.add(BLACK);
  assert(five.started() && five.winner() == -1);
  five.add(BLACK);
  assert(five.winner() == BLACK && !five.add(YELLOW) && five.valid());

  Game two;
  two.rules.winByTwo = true;
  for (int i = 0; i < 9; i++) { two.add(BLACK); two.add(YELLOW); }
  assert(two.add(BLACK) && two.winner() == -1);  // 10-9
  assert(two.add(YELLOW) && two.winner() == -1);  // 10-10
  two.add(BLACK);
  two.add(BLACK);
  assert(two.winner() == BLACK && two.score[BLACK] == 12);
  assert(two.subtract(BLACK) && two.winner() == -1);
  while (two.winner() < 0) { two.add(YELLOW); two.add(BLACK); }  // trading points
  assert(two.score[BLACK] == MAX_SCORE || two.score[YELLOW] == MAX_SCORE);
  assert(two.valid() && two.goals < 2 * MAX_SCORE);

  Game match;
  match.rules.bestOf = 3;
  match.rules.target = 5;
  assert(!match.matchOpen());
  for (int i = 0; i < 5; i++) match.add(BLACK);
  assert(match.games[BLACK] == 1 && match.matchWinner() == -1 && match.matchOpen() && match.valid());
  assert(match.subtract(BLACK) && match.games[BLACK] == 0);  // the game reopens
  match.add(BLACK);
  match.nextGame();
  assert(match.score[BLACK] == 0 && match.games[BLACK] == 1 && match.started() && match.matchOpen());
  for (int i = 0; i < 5; i++) match.add(YELLOW);
  assert(match.games[YELLOW] == 1 && match.matchWinner() == -1);
  match.nextGame();
  for (int i = 0; i < 5; i++) match.add(YELLOW);
  assert(match.matchWinner() == YELLOW && !match.matchOpen() && match.valid());
  match.reset();
  assert(!match.started() && match.games[YELLOW] == 0 && match.rules.bestOf == 3);

  Game ends;
  ends.rules.bestOf = 3;
  assert(!ends.swapGames());  // nothing won yet
  for (int i = 0; i < 10; i++) ends.add(BLACK);
  assert(!ends.swapGames() && ends.games[BLACK] == 1);  // not until the next game
  ends.nextGame();
  assert(ends.server() == BLACK);
  assert(ends.swapGames() && ends.server() == YELLOW && ends.swapGames() && ends.server() == BLACK);
  assert(ends.swapGames() && ends.games[BLACK] == 0 && ends.games[YELLOW] == 1 && ends.valid());
  ends.add(BLACK);
  assert(!ends.swapGames());  // not once it's under way

  Game single;  // one game is not a match
  for (int i = 0; i < 10; i++) single.add(BLACK);
  assert(single.matchWinner() == -1 && !single.matchOpen() && single.valid());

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
