// The web scoreboard: the CYD's screens, drawn with the same coordinates and colours as src/main.cpp.
// It reads /api/state and sends each tap to /api/cmd, so the two always agree.
#pragma once
#include <Arduino.h>

static const char WEB_PAGE[] PROGMEM = R"page(<!DOCTYPE html>
<meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>Foosball</title>
<style>
body{margin:0;background:#111;color:#ccc;font-family:sans-serif;text-align:center}
svg{display:block;width:100%;max-width:960px;max-height:88vh;margin:auto;background:#000;
  touch-action:manipulation;user-select:none;-webkit-user-select:none}
text{font-family:monospace;font-weight:bold;text-anchor:middle;dominant-baseline:central}
[data-do]{cursor:pointer}
[data-do]:active{filter:brightness(2.2)}
.blink{animation:blink .8s steps(1) infinite}
@keyframes blink{50%{opacity:0}}
.drop{animation:drop .25s linear}
@keyframes drop{from{transform:translateY(-108px)}}
.fall{animation:fall linear infinite}
@keyframes fall{from{transform:translateY(-10px)}to{transform:translateY(245px)}}
p{margin:.6em}a{color:#6af}
</style>
<svg id=s viewBox="0 0 320 240"></svg>
<p><span id=off></span> <a href=/admin>Admin</a></p>
<script>
var st = null, screen = 'score', seq = 0, party = 0, drop = -1, shown = '';
var TEAM = ['#fff', '#ff0'], DIM = ['#999', '#990'], NAMES = ['black', 'yellow'];
var SEG = [63, 6, 91, 79, 102, 109, 125, 7, 127, 111];
var BARS = [[5,0,36,11], [35,5,11,41], [35,50,11,41], [5,85,36,11], [0,50,11,41], [0,5,11,41], [5,43,36,11]];

function rect(x, y, w, h, fill, extra) {
  return '<rect x="' + x + '" y="' + y + '" width="' + w + '" height="' + h + '" rx="8" fill="' + fill + '"' + (extra || '') + '/>';
}
function text(x, y, s, size, fill) {
  return '<text x="' + x + '" y="' + y + '" font-size="' + size + '" fill="' + (fill || '#fff') + '" xml:space="preserve">' + s + '</text>';
}
function button(x, y, w, h, color, label, what, ink, size) {
  return '<g' + (what ? ' data-do="' + what + '"' : '') + '>' + rect(x, y, w, h, color) +
    text(x + w / 2, y + h / 2, label, size || 18, ink) + '</g>';
}
function hit(x, y, w, h, what) {
  return '<g data-do="' + what + '"><rect x="' + x + '" y="' + y + '" width="' + w + '" height="' + h + '" fill="transparent"/>';
}
function sign(x, y, s, plus) {
  var cx = x + 30, cy = y + 21, o = rect(x, y, 60, 42, '#000', ' stroke="#444"');
  o += '<path fill="' + DIM[s] + '" d="M' + (cx - 14) + ' ' + (cy - 2) + 'h28v4h-28z"/>';
  if (plus) o += '<path fill="' + DIM[s] + '" d="M' + (cx - 2) + ' ' + (cy - 14) + 'h4v28h-4z"/>';
  return o;
}
function digit(x, y, d, color) {
  var o = '';
  for (var i = 0; i < 7; i++)
    if (SEG[d] >> i & 1) o += '<rect x="' + (x + BARS[i][0]) + '" y="' + (y + BARS[i][1]) + '" width="' + BARS[i][2] +
      '" height="' + BARS[i][3] + '" rx="4" fill="' + color + '"/>';
  return o;
}
function score(s) {
  var bx = s ? 190 : 22, n = st[NAMES[s]], tens = Math.floor(n / 10), ones = n % 10;
  // Centre what is lit: a "1" only uses the right-hand edge of its digit.
  var skip = (n >= 10 ? tens : ones) == 1 ? 35 : 0;
  var x = bx + Math.floor((108 - ((n >= 10 ? 56 : 0) + 46 - skip)) / 2) - skip, o = '';
  if (n >= 10) { o += digit(x, 72, tens, TEAM[s]); x += 56; }
  o += digit(x, 72, ones, TEAM[s]);
  o = '<svg x="' + bx + '" y="60" width="108" height="120" viewBox="' + bx + ' 60 108 120"><g' +
    (drop == s ? ' class=drop' : '') + '>' + o + '</g></svg>';
  if (st.winner == NAMES[s])
    o += '<rect class=blink x="' + (bx + 2) + '" y="62" width="104" height="116" rx="9" fill="none" stroke="' + TEAM[s] + '" stroke-width="4"/>';
  return o;
}
function clock() {
  var t = Math.min(st.time, 5999), m = Math.floor(t / 60), s = t % 60;
  return (m < 10 ? '0' : '') + m + ':' + (s < 10 ? '0' : '') + s;
}
function scoreScreen() {
  var o = '';
  for (var s = 0; s < 2; s++) {
    var bx = s ? 188 : 0;
    o += hit(s ? 190 : 22, 60, 108, 120, 'start_' + NAMES[s]) + '</g>' + score(s);
    o += hit(bx, 0, 132, 62, NAMES[s] + '_up') + sign(s ? 214 : 46, 8, s, true) + '</g>';
    o += hit(bx, 178, 132, 62, NAMES[s] + '_down') + sign(s ? 214 : 46, 190, s, false) + '</g>';
    var x = s ? 309 : 11;
    if (st.serves == NAMES[s]) o += '<circle cx="' + x + '" cy="120" r="7" fill="' + TEAM[s] + '"/>';
    if (st.best_of > 1)
      for (var i = 0; i <= (st.best_of - 1) / 2; i++)
        o += '<circle cx="' + x + '" cy="' + (20 + i * 16) + '" r="5" ' +
          (i < st[NAMES[s] + '_games'] ? 'fill="' + TEAM[s] + '"' : 'fill="none" stroke="#555"') + '/>';
  }
  o += hit(132, 0, 56, 40, 'clock') + text(160, 24, clock(), 18, st.running ? '#fff' : '#777') + '</g>';
  o += hit(132, 40, 56, 80, 'page:confirm') + rect(135, 66, 50, 48, '#555') +
    '<path d="M160 78A12 12 0 1 0 171 94" fill="none" stroke="#fff" stroke-width="4"/>' +
    '<path d="M162 85L167 71L174 82Z" fill="#fff"/></g>';
  o += hit(132, 120, 56, 80, 'page:menu') + rect(135, 126, 50, 48, '#555');
  for (var k = 0; k < 8; k++)
    o += '<path d="M160 150L' + (160 + Math.round(15 * Math.cos(k * Math.PI / 4))) + ' ' +
      (150 + Math.round(15 * Math.sin(k * Math.PI / 4))) + '" stroke="#fff" stroke-width="3" stroke-linecap="round"/>';
  return o + '<circle cx="160" cy="150" r="11" fill="#fff"/><circle cx="160" cy="150" r="5" fill="#555"/></g>';
}
function celebrate() {
  var colors = ['#f33', '#3f6', '#38f', '#f4f', '#fff', '#ff0'], o = '<g data-do="page:score"><rect width="320" height="240" fill="#000"/>';
  for (var i = 0; i < 60; i++)
    o += '<rect class=fall x="' + (i * 53) % 316 + '" y="0" width="5" height="5" fill="' + colors[i % 6] +
      '" style="animation-duration:' + (1 + i % 7 / 5) + 's;animation-delay:-' + (i % 13 / 6) + 's"/>';
  var s = st.winner == 'black' ? 0 : 1, who = st.winner.toUpperCase() + ' WINS';
  if (st.match_winner == 'none') o += text(160, 120, who, 36, TEAM[s]);
  else o += text(160, 100, who, 36, TEAM[s]) + text(160, 140, 'THE MATCH', 36, TEAM[s]);
  return o + '</g>';
}
function confirmScreen() {
  var open = st.best_of > 1 && st.started && st.match_winner == 'none';
  if (!open)
    return text(160, 80, st.match_winner == 'none' ? 'Reset score?' : 'New match?', 27) +
      button(30, 140, 120, 60, '#c62828', 'YES', 'reset') + button(170, 140, 120, 60, '#555', 'NO', 'page:score');
  var between = st.winner != 'none' || st.black + st.yellow == 0;
  return text(160, 80, between ? 'Start next game?' : 'Reset what?', 27) +
    (between ? text(160, 112, 'END clears the match', 18) : '') +
    button(10, 140, 96, 60, between ? '#00893a' : '#c62828', between ? 'NEXT' : 'GAME', 'reset') +
    button(112, 140, 96, 60, '#c62828', between ? 'END' : 'MATCH', 'reset_match') +
    button(214, 140, 96, 60, '#555', 'CANCEL', 'page:score');
}
function step(y, up, on, what) {
  return button(up ? 250 : 20, y, 50, 42, on ? '#555' : '#222', up ? '+' : '-', on ? what : '', on ? '#fff' : '#555', 27);
}
function toggle(y, on, label, what) {
  return button(20, y, 280, 42, on ? '#00893a' : '#333', label + (on ? '  ON' : '  OFF'), what);
}
function menuScreen() {
  var o = button(4, 4, 80, 32, '#555', 'BACK', 'page:score') + button(108, 4, 84, 32, '#1565c0', 'RULES', 'page:rules') +
    button(216, 4, 100, 32, '#1565c0', 'SETUP', 'page:admin');
  if (st.sound == 'on')
    o += step(44, false, st.volume > 0, 'volume_down') + step(44, true, st.volume < st.max_volume, 'volume_up') +
      button(76, 44, 168, 42, '#00893a', 'Volume ' + st.volume, 'sound_toggle');
  else o += button(20, 44, 280, 42, '#333', 'Volume  OFF', 'sound_toggle');
  o += step(92, false, st.max_volume > 0, 'max_down') + step(92, true, st.max_volume < 100, 'max_up') +
    text(160, 113, 'Max volume ' + st.max_volume, 18);
  return o + toggle(140, st.auto, 'Auto-score', 'auto_score') + toggle(188, st.webhooks == 'on', 'Webhooks', 'webhooks');
}
function rulesScreen() {
  var lock = st.started, ink = lock ? '#555' : '#fff';
  function row(y, color, label, what) { return button(20, y, 280, 42, lock ? '#222' : color, label, lock ? '' : what, ink); }
  return button(4, 4, 80, 32, '#555', 'BACK', 'page:menu') + (lock ? text(254, 20, 'RESET to change', 10) : '') +
    row(44, '#555', 'First to ' + st.points_to_win, 'target') +
    row(92, st.win_by_two ? '#00893a' : '#333', 'Win by two  ' + (st.win_by_two ? 'ON' : 'OFF'), 'win_by_two') +
    row(140, '#555', st.best_of == 1 ? 'Match: 1 game' : 'Match: best of ' + st.best_of, 'best_of') +
    button(20, 188, 280, 42, st.can_swap ? '#1565c0' : '#222', 'Swap sides', st.can_swap ? 'swap' : '',
      st.can_swap ? '#fff' : '#555');
}
function draw() {
  if (!st) return;
  var o = party ? celebrate() : screen == 'confirm' ? confirmScreen() : screen == 'menu' ? menuScreen() :
    screen == 'rules' ? rulesScreen() : scoreScreen();
  // Redrawing restarts the animations, so only when something differs.
  if (o != shown) document.getElementById('s').innerHTML = shown = o;
  drop = -1;
}
function take(next) {
  if (st) {
    for (var s = 0; s < 2; s++)
      if (next[NAMES[s]] > st[NAMES[s]]) drop = s;
    if (next.winner != 'none' && st.winner == 'none' && screen == 'score') {
      party = setTimeout(function () { party = 0; draw(); }, 3500);
    }
    if (next.winner == 'none') { clearTimeout(party); party = 0; }
  }
  st = next;
  draw();
}
// Replies older than the latest request are dropped, so a slow poll can't undo a tap.
function ask(url, options) {
  var mine = ++seq;
  return fetch(url, options).then(function (r) {
    if (!r.ok) throw r.status;
    return r.json();
  }).then(function (next) {
    document.getElementById('off').textContent = '';
    if (mine == seq) take(next);
  }).catch(function () {
    document.getElementById('off').textContent = 'Not connected.';
  });
}
function poll() {
  ask('/api/state').then(function () { setTimeout(poll, 1000); });
}
document.getElementById('s').addEventListener('click', function (e) {
  var g = e.target.closest('[data-do]');
  if (!g) return;
  var what = g.getAttribute('data-do');
  if (what == 'page:admin') { location.href = '/admin'; return; }
  if (what.indexOf('page:') == 0) {
    clearTimeout(party);
    party = 0;
    screen = what.slice(5);
    draw();
    return;
  }
  if (what.indexOf('reset') == 0) screen = 'score';
  // The header keeps other web pages from working the scoreboard with a saved login.
  ask('/api/cmd?action=' + what, {method: 'POST', headers: {'X-Scoreboard': '1'}});
});
poll();
</script>
)page";
