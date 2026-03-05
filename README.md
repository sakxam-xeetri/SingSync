# SingSync — ESP32 Lyrics Display Controller

Control song lyrics on a 128×64 OLED screen from your phone over WiFi.

---

## Circuit Wiring Diagram

```
                 ┌──────────────────┐
                 │    ESP32 DevKit   │
                 │                  │
                 │  3V3 ──────┐    │
                 │  GND ────┐ │    │
                 │  GPIO21 ─┼─┼─┐  │
                 │  GPIO22 ─┼─┼─┼─┐│
                 └──────────┼─┼─┼─┼┘
                            │ │ │ │
        ┌───────────────────┼─┼─┼─┼───────┐
        │  1.3" OLED Module │ │ │ │       │
        │  (SH1106/SSD1306) │ │ │ │       │
        │                   │ │ │ │       │
        │  VCC ─────────────┘ │ │ │       │
        │                     │ │ │       │
        │  GND ───────────────┘ │ │       │
        │                       │ │       │
        │  SDA ─────────────────┘ │       │
        │                         │       │
        │  SCL ───────────────────┘       │
        └─────────────────────────────────┘

    ESP32 Pin       OLED Pin      Wire Colour (suggested)
    ─────────       ────────      ──────────────────────
    3V3             VCC           Red
    GND             GND           Black
    GPIO 21         SDA           Blue / Yellow
    GPIO 22         SCL           Green / White
```

> **Note:** Many 1.3" OLED boards have the pin order **GND – VCC – SCL – SDA**.
> Double-check your module's silk-screen before wiring.

---

## Quick Start

1. **Install Arduino IDE** (2.x recommended) and add the ESP32 board package:
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`

2. **Install libraries** via Library Manager:
   - `U8g2` by olikraus

3. **Open** `SingSync.ino` in Arduino IDE.

4. **Select board:** `ESP32 Dev Module`.

5. **Upload** the sketch to your ESP32.

6. On your phone, connect to WiFi:
   | Field    | Value              |
   |----------|--------------------|
   | SSID     | `LYRICS-CONTROLLER`|
   | Password | `12345678`         |

7. Open a browser and go to **`http://192.168.4.1`**.

8. Type or paste lyrics, press **Send Lyrics**, then use **Next / Previous** to navigate.

---

## How the Phone Controls the Display

```
┌──────────┐    WiFi AP     ┌──────────┐   I2C    ┌──────────┐
│  Phone   │  ──────────►   │  ESP32   │ ───────► │  OLED    │
│ (Browser)│  HTTP API      │  Web     │  SDA/SCL │ 128×64   │
│          │  ◄──────────   │  Server  │          │          │
└──────────┘  JSON/text     └──────────┘          └──────────┘
```

1. The ESP32 creates a WiFi Access Point (`LYRICS-CONTROLLER`).
2. Your phone connects to this AP — no internet router needed.
3. The phone's browser loads the embedded webpage from the ESP32.
4. Button presses on the webpage call **fetch API** requests to these endpoints:

| Endpoint   | Method | Action                                |
|------------|--------|---------------------------------------|
| `/send`    | POST   | Send full lyrics text, split by `\n`  |
| `/next`    | POST   | Advance to the next lyric line        |
| `/prev`    | POST   | Go back to the previous lyric line    |
| `/clear`   | POST   | Clear the display and reset state     |

5. The ESP32's `WebServer` processes the request, updates the internal lyrics buffer, and triggers OLED animations.
6. The OLED re-renders with a **scroll + typewriter** animation — all non-blocking so the web server stays responsive.

---

## OLED Display Features

| Feature             | Description                                              |
|---------------------|----------------------------------------------------------|
| Word wrapping       | Long lines break at word boundaries to fit 128 px width  |
| Centre alignment    | Every line is horizontally and vertically centred         |
| Scroll animation    | New lines slide in from above or below (2 px/frame)      |
| Typewriter effect   | Characters appear one-by-one (35 ms per character)       |
| Non-blocking render | `loop()` uses a 60 fps frame limiter with no `delay()`   |

---

## Customising the Web Page

The entire HTML/CSS/JS UI is stored inside the `WEBPAGE` string in [`SingSync.ino`](SingSync.ino).

### Change colours
Edit the CSS custom properties at the top of the `<style>` block:

```css
:root {
  --bg:   #0f0f1a;   /* page background   */
  --card: #1a1a2e;   /* card background    */
  --acc:  #e94560;   /* accent / buttons   */
  --txt:  #eaeaea;   /* text colour        */
}
```

### Add a new button
1. Add a `<button>` inside the HTML, e.g.:
   ```html
   <button class="nav" onclick="cmd('jump')">Jump to Chorus</button>
   ```
2. Create a new handler in the sketch:
   ```cpp
   void handleJump() {
     currentLine = chorusIndex;
     formatWrappedLines(lyrics[currentLine]);
     startTypewriterAnim();
     server.send(200, "text/plain", "Jumped to chorus");
   }
   ```
3. Register the route in `setup()`:
   ```cpp
   server.on("/jump", HTTP_POST, handleJump);
   ```

### Serve the webpage from SPIFFS instead
For larger UIs, move the HTML to a file on SPIFFS and serve it with `server.streamFile()`.

---

## Adding Lyric Playlists (Songs)

You can extend the firmware to store multiple songs and switch between them.

### Option A — Hardcoded playlists in firmware

Add a 2-D song array:

```cpp
#define MAX_SONGS 5

struct Song {
  const char *title;
  const char *lyrics;   // newline-separated
};

const Song playlist[MAX_SONGS] = {
  { "Amazing Grace",
    "Amazing grace how sweet the sound\n"
    "That saved a wretch like me\n"
    "I once was lost but now am found\n"
    "Was blind but now I see" },
  { "Hallelujah",
    "I heard there was a secret chord\n"
    "That David played and it pleased the Lord\n" },
  // ...
};
```

Add a `/song?id=0` endpoint that loads a song by index:

```cpp
void handleSong() {
  int id = server.arg("id").toInt();
  if (id < 0 || id >= MAX_SONGS) {
    server.send(400, "text/plain", "Invalid song ID");
    return;
  }
  // Parse playlist[id].lyrics the same way handleSend() does
  // ...
  server.send(200, "text/plain", playlist[id].title);
}
```

### Option B — Upload songs from the web page

Add a dropdown `<select>` to the webpage that remembers sent lyrics on the client side using `localStorage`:

```js
function saveSong(name, text) {
  let songs = JSON.parse(localStorage.getItem('songs') || '{}');
  songs[name] = text;
  localStorage.setItem('songs', JSON.stringify(songs));
}
```

Then populate the dropdown from `localStorage` on page load and send the selected song on tap.

### Option C — SD card / SPIFFS file storage

Store `.txt` files on an SD card or in SPIFFS. Add a `/list` endpoint that returns JSON file names, and a `/load?file=song1.txt` endpoint to load a specific file.

---

## Choosing SH1106 vs SSD1306

The sketch defaults to **SH1106** (the most common 1.3" I2C OLED driver).

If your display uses **SSD1306**, open `SingSync.ino` and swap the constructor lines:

```cpp
// Comment out SH1106:
// U8G2_SH1106_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);

// Uncomment SSD1306:
U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
```

---

## Tuning Animation Speed

| Constant          | Default | Effect                               |
|-------------------|---------|--------------------------------------|
| `ANIM_STEP`       | 2       | Scroll pixels per frame (↑ = faster) |
| `TYPE_DELAY_MS`   | 35      | Ms between each typed char (↓ = faster) |
| `FRAME_INTERVAL`  | 16      | Frame period in ms (16 ≈ 60 fps)    |

---

## Troubleshooting

| Symptom                      | Fix                                                         |
|------------------------------|-------------------------------------------------------------|
| OLED shows nothing           | Check wiring, try the other driver (SH1106 ↔ SSD1306)      |
| Can't see WiFi network       | Ensure `WiFi.softAP()` returns `true` in Serial Monitor    |
| Page won't load              | Confirm phone is on `LYRICS-CONTROLLER` network, go to `http://192.168.4.1` |
| Text is cut off              | Reduce `LINE_BUF` usage or shorten lines                   |

---

## License

This project is released into the public domain. Use it however you like.
