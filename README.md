# foosball-cyd

A foosball scoreboard for the CYD ("Cheap Yellow Display", ESP32 with a 320x240 touch screen), with an IR
sensor in each goal.

## Using it

- Black's score (white digits) is on the left, Yellow's (yellow digits) on the right.
- Green **+** and red **-** above and below each score correct it by hand.
- First to 10 wins: a flashing outline appears round the winner's score and further goals are ignored until
  the score is reset (or corrected with **-**).
- A button lights up white when a touch registers.
- **RESET** asks for confirmation (and cancels itself after 10 seconds).
- **SETTINGS** turns on and off: sound, auto-scoring (counting from the sensors) and each webhook.
  **SETUP** there shows how to reach the setup page.

On first start, touch the four arrow tips to calibrate the screen.

## Wiring

| CYD pin | Connect to |
| --- | --- |
| GPIO22 | Output of the sensor in **Yellow's** goal (scores for Black) |
| GPIO27 | Output of the sensor in **Black's** goal (scores for Yellow) |
| 3V3, GND | Sensor power |
| Speaker connector (GPIO26) | Small speaker, for sound |

A sensor must pull its pin **low** when the ball breaks the beam (the pins have internal pull-ups). Keep
the signal at 3.3 V: a 5 V output can damage the ESP32. A sensor can't score twice within 1.5 seconds.

## Setup page (Wi-Fi and webhooks)

1. Tap **SETTINGS**, then **SETUP**. Join the `Foosball-Setup` Wi-Fi with the password shown.
2. Open `http://192.168.4.1` and log in as `admin` with the same password.
3. Enter your Wi-Fi details and webhook URLs, then Save.

Once on your network, **SETUP** shows the board's new address.

Each webhook (Black goal, Yellow goal, game won, score reset) is an HTTP `POST` with JSON:

```json
{"event": "black_goal", "black": 3, "yellow": 2}
```

Events are `black_goal`, `yellow_goal`, `win` and `reset`. A goal added with **+** fires them too; **-** does
not. HTTPS works, but the server's certificate is not checked.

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
