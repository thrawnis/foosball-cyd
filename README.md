# foosball-cyd

A foosball scoreboard for the CYD ("Cheap Yellow Display", ESP32 with a 320x240 touch screen), with an IR
sensor in each goal.

## Using it

- Black's score (shown in white) is on the left, Yellow's (in yellow) on the right.
- **+** and **-** above and below each score correct it by hand.
- First to 10 wins (or to 5, and optionally by two clear points: see **RULES** below): a flashing outline appears round the winner's score and further goals are ignored until
  the score is reset (or corrected with **-**).
- A button lights up white when a touch registers.
- A ball beside a score shows who serves next: whoever scored last. After a win that's the winner, who starts
  the next game. Before anyone has won (the first game), tap a score to pick who starts.
- The game timer at the top starts with the first goal (or when tapped), and stops when someone wins. Tap it
  to pause or carry on.
- Each goal drops the new score into place. A win shows confetti;
  tap to skip it.
- The circular arrow (**RESET**) asks for confirmation (and cancels itself after 10 seconds).
- The gear (**SETTINGS**) has at the top **Volume** and **Max volume**, each with **-** and **+**, 0 to 100 in
  steps of 10. Volume is what webhooks send (it starts at 50) and never goes above the max (starts at 100);
  lowering the max below it lowers it too. The scoreboard itself makes no sound; these control what
  your automations play.
  Tapping the volume itself turns sound off and on; while it's off, the volume's **-**
  and **+** are hidden and webhooks send 0. Below them it turns on and off: auto-scoring (counting from the
  sensors) and webhooks. **SETUP** there shows how to reach the setup page.
- **RULES**, at the top of Settings: first to 5 or 10, and whether a game must be won by two (it then carries
  on up to 99). They can only be changed before the first goal.
- **RULES** also sets the match: 1 game, or best of 3 or 5. In a match, dots beside each score show the games
  won. After a game, **RESET** offers **NEXT** (the next game) or **END** (clear the match); during a game it
  offers **GAME** (restart this game) or **MATCH**.
  When players change ends between games, **Swap sides** on the Rules screen moves the games won to the other
  colour. The goal sensors keep counting for the same colour as before.

The game in progress is saved as you play, so a power cut or restart brings back the score, with the timer
paused (to within 10 seconds).

On first start, touch the four arrow tips to calibrate the screen.

## Wiring

| CYD pin | Connect to |
| --- | --- |
| GPIO22 | Output of the sensor in **Yellow's** goal (scores for Black) |
| GPIO27 | Output of the sensor in **Black's** goal (scores for Yellow) |
| 3V3, GND | Sensor power |

A sensor must pull its pin **low** when the ball breaks the beam (the pins have internal pull-ups). Keep
the signal at 3.3 V: a 5 V output can damage the ESP32. A sensor can't score twice within 1.5 seconds.

## Wi-Fi

Copy `include/secrets.example.h` to `include/secrets.h`, put your network and webhook URLs in it and upload
again. That file is git-ignored, so it isn't pushed.

If the board can't join within 15 seconds, it starts its own `Foosball-Setup` hotspot. It tries your
network again every 5 minutes while nobody is on the hotspot.

## Updating over Wi-Fi

Set `OTA_PASSWORD` in `secrets.h` and upload once over USB. After that:

```sh
pio run -e ota -t upload
```

If `foosball.local` isn't found (on another subnet, say), put the board's address in `local.ini`:

```ini
[local]
ota_address = 192.168.1.50
```

Only the computer needs to reach the
board (port 80). Needs `curl`.

## Web scoreboard

Open `http://foosball.local` and log in as `admin` with the password on the scoreboard's **SETUP** screen. The
page looks and works like the scoreboard's own screen, and the two stay in step. Its **SETUP** button and the
**Admin** link open the setup page.

## Setup page (webhooks and Wi-Fi)

1. Tap **SETTINGS**, then **SETUP**, which shows the network, address and password to use.
2. Open the address followed by `/admin` and log in as `admin` with that password.
3. Enter any webhook URLs to use instead of the ones in `secrets.h` (and, if you like, a Wi-Fi network to use when `secrets.h` doesn't work), then Save.
4. **Max volume** can be set there too; it's the same setting as on the scoreboard.

Each webhook (Black goal, Yellow goal, game won, score reset, match won) is an HTTP `POST` with JSON:

```json
{"event": "black_goal", "team": "black", "win": "none", "reset": "no", "sound": "on", "volume": 50, "black": 3, "yellow": 2, "black_games": 0, "yellow_games": 0}
```

Events are `black_goal`, `yellow_goal`, `win`, `reset` and `match_won` (the winning goal of a match sends it
after `win`). `team` is who scored or won (`none` on a reset),
`win` is the winner on a `win` event and `none` otherwise, `reset` is `yes` on a reset, and `sound` is `off`
when the volume is muted on the scoreboard. `volume` is a whole number from 0 to 100, 0 when muted (in Home
Assistant, divide it by 100 for a media player's `volume_level`). The winning goal sends two calls: the goal, then `win`.

Set `WEBHOOK_URL` in `secrets.h` to send everything to one address. A goal added with **+** fires them too; **-** does
not. HTTPS works, but the server's certificate is not checked.

## Incoming webhook

Other things can work the scoreboard by sending a `POST` to `http://foosball.local/hook/KEY`. The setup page
shows the whole address. `KEY` is `HOOK_KEY` from `secrets.h`, or one the scoreboard makes up. Anyone with
the address can change the score, so keep it private; it is sent unencrypted over your network.

The body is `{"action": "black_up"}` (a form field or `?action=black_up` work too):

| Action | Same as |
| --- | --- |
| `black_up`, `yellow_up` | that side's **+** |
| `black_down`, `yellow_down` | that side's **-** |
| `reset` | **RESET** and then **YES**, or **NEXT** / **GAME** in a match that isn't over (it doesn't ask) |
| `reset_match` | clears the score and the games won |
| `sound_toggle`, `sound_on`, `sound_off` | tapping the volume in Settings |
| `status` | nothing: it only replies (a `GET` of the address does the same) |

The button lights up as if touched. From another screen, a score or reset goes back to the score screen
first. The reply says how the game stands (`time` is the timer in seconds) and whether anything changed (`+` does nothing once a game is won, `-` nothing at 0):

```json
{"changed": true, "black": 1, "yellow": 0, "winner": "none", "serves": "yellow", "time": 42, "running": true, "sound": "on", "volume": 50,
 "webhooks": "off"}
```

It works whether or not **Webhooks** is on; that switch is for the calls the scoreboard sends. Those are sent
for remote actions as for touches, so **don't have an automation answer a goal call with `black_up` or
`yellow_up`**: it would score forever. In Home Assistant:

```yaml
rest_command:
  foosball:
    url: "http://foosball.local/hook/KEY"
    method: post
    content_type: "application/json"
    payload: '{"action": "{{ action }}"}'
```

## Building

Needs [PlatformIO](https://platformio.org/):

```sh
pio run -t upload
```

The scoring rules have a test that runs on a computer:

```sh
g++ -std=c++17 -Iinclude test/test_game.cpp -o /tmp/test_game && /tmp/test_game
```

Serial commands at 115200, for testing: `status`, `a` / `b` (add a Black / Yellow goal), `goal a` / `goal b`
(as if a sensor fired), `tap X Y`, `calibrate`.
