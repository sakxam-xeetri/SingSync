/*
 * ============================================================
 *  SingSync — ESP32 Lyrics Display Controller
 * ============================================================
 *  Controls song lyrics on a 128×64 OLED from any phone
 *  via a WiFi Access-Point and embedded web UI.
 *
 *  Hardware : ESP32 Dev Module + 1.3" SH1106/SSD1306 I2C OLED
 *  Pins     : SDA → GPIO 21,  SCL → GPIO 22
 *  Libraries: WiFi, WebServer, U8g2lib, Wire
 *
 *  Section guide
 *  ─────────────
 *   1  Library imports
 *   2  WiFi Access Point setup
 *   3  OLED initialisation
 *   4  Webpage HTML (PROGMEM)
 *   5  API route handlers
 *   6  Text formatting functions
 *   7  Animation functions
 *   8  Main loop
 * ============================================================
 */

// ── Section 1 : Library Imports ─────────────────────────────
#include <WiFi.h>
#include <WebServer.h>
#include <U8g2lib.h>
#include <Wire.h>

// ── Section 2 : WiFi Access Point Setup ─────────────────────
const char *AP_SSID     = "LYRICS-CONTROLLER";
const char *AP_PASSWORD = "12345678";

WebServer server(80);

// ── Section 3 : OLED Initialisation ─────────────────────────
// ► For SH1106 1.3" (most common 1.3" boards):
U8G2_SH1106_128X64_NONAME_F_HW_I2C oled(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
// ► Uncomment the line below instead if your board uses SSD1306:
// U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);

// ── Constants ───────────────────────────────────────────────
#define SCREEN_W       128
#define SCREEN_H        64
#define MAX_LINES       60          // max stored lyric lines
#define LINE_BUF       128          // max chars per raw line
#define WRAP_LINES      10          // max wrapped sub-lines per lyric line
#define ANIM_STEP        3          // scroll speed (pixels/frame)
#define TYPE_DELAY_MS   30          // typewriter inter-char delay

// ── Global State ────────────────────────────────────────────
char   lyrics[MAX_LINES][LINE_BUF]; // raw lyric lines
int    lineCount      = 0;          // how many raw lines stored
int    currentLine    = 0;          // which line is displayed

// Wrapped display buffer for current line
char   wrapBuf[WRAP_LINES][LINE_BUF];
int    wrapCount      = 0;

// Animation state
enum AnimState { IDLE, SCROLLING, TYPING, FADING };
AnimState animState   = IDLE;
int     scrollY       = 0;          // current scroll offset
int     scrollTarget  = 0;          // target scroll offset
int     typeCharIndex = 0;          // how many chars revealed
int     typeTotalLen  = 0;          // total chars in current display
unsigned long lastTypeMillis = 0;
unsigned long lastFrameMillis = 0;
const unsigned long FRAME_INTERVAL = 16; // ~60 fps

bool   needsRedraw   = true;        // flag to repaint OLED

// ── Animation Modes ────────────────────────────────────────
enum AnimMode { ANIM_TYPEWRITER, ANIM_FADE_IN, ANIM_SLIDE_UP, ANIM_SLIDE_DOWN, ANIM_INSTANT };
AnimMode currentAnimMode = ANIM_TYPEWRITER;
int fadeValue = 0;                       // 0..255 contrast for fade-in

// ── Font Definitions ───────────────────────────────────────
struct FontInfo {
  const uint8_t *font;
  int charW;
  int fontH;
  int lineSpacing;
};

const FontInfo FONTS[] = {
  { u8g2_font_5x7_tf,    5,  7, 10 },   // 0: Small
  { u8g2_font_6x10_tf,   6, 10, 13 },   // 1: Medium
  { u8g2_font_7x13B_tf,  7, 13, 16 },   // 2: Bold (default)
  { u8g2_font_9x15B_tf,  9, 15, 18 },   // 3: Large
  { u8g2_font_10x20_tf, 10, 20, 24 }    // 4: Extra Large
};
const int FONT_COUNT = 5;
int currentFontIndex = 2;

// ── Default Lyrics (Jeena Jeena — Badlapur) ────────────────
//    Each entry = one OLED screen.  Use \n for line breaks.
//    Auto-advances based on timing below.
const char *DEFAULT_LYRICS[] = {
  "♫ ♫ ♫",                                 // Intro: humming
  "DEHLEEZ PE\nMERE DIL KI",
  "JO RAKHE HAIN\nTUNE KAADAM",
  "TERE NAAM PE\nMERI ZINDAGI",
  "LIKH DI MERE\nHUMDUM",
  "HAAN SEEKHA MAINE\nJEENA JEENA\nKAISE JEENA",
  "HAAN SEEKHA MAINE\nJEENA MERE HUMDUM",
  "NA SEEKHA KABHI\nJEENA JEENA\nKAISE JEENA",
  "NA SEEKHA JEENA\nTERE BINA HUMDUM"
};

// Duration in milliseconds for each screen before auto-advancing
const unsigned long SCREEN_DURATIONS[] = {
  5000,   // Intro (humm humm): 5 seconds
  10000,  // Screen 1: 10 seconds
  5000,   // Screen 2: 5 seconds
  3000,   // Screen 3: 3 seconds
  4000,   // Screen 4: 4 seconds
  4000,   // Screen 5: 4 seconds
  4000,   // Screen 6: 4 seconds
  5000,   // Screen 7: 5 seconds
  5000    // Screen 8: 5 seconds (loops back to intro)
};

const int DEFAULT_LINE_COUNT = sizeof(DEFAULT_LYRICS) / sizeof(DEFAULT_LYRICS[0]);

// Auto-play state
unsigned long screenStartTime = 0;
bool autoPlayEnabled = true;

void loadDefaultLyrics() {
  lineCount   = 0;
  currentLine = 0;
  for (int i = 0; i < DEFAULT_LINE_COUNT && i < MAX_LINES; i++) {
    strncpy(lyrics[i], DEFAULT_LYRICS[i], LINE_BUF - 1);
    lyrics[i][LINE_BUF - 1] = '\0';
    lineCount++;
  }
  if (lineCount > 0) {
    formatWrappedLines(lyrics[0]);
    startTransition(-1);
    screenStartTime = millis();  // start auto-play timer
  }
  Serial.printf("[BOOT] Loaded %d default lyric lines (auto-play enabled)\n", lineCount);
}

// ── Section 4 : Webpage HTML (PROGMEM) ─────────────────────
const char WEBPAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0, user-scalable=no">
<title>SingSync — Lyrics Controller</title>
<style>
  :root {
    --bg:    #0f0f1a;
    --card:  #1a1a2e;
    --acc:   #e94560;
    --acc2:  #0f3460;
    --txt:   #eaeaea;
    --sub:   #888;
    --radius: 14px;
  }
  * { margin: 0; padding: 0; box-sizing: border-box; }
  body {
    font-family: 'Segoe UI', system-ui, sans-serif;
    background: var(--bg);
    color: var(--txt);
    min-height: 100vh;
    display: flex;
    flex-direction: column;
    align-items: center;
    padding: 20px 16px 40px;
  }
  h1 {
    font-size: 1.6rem;
    margin-bottom: 4px;
    background: linear-gradient(135deg, var(--acc), #ff6b6b);
    -webkit-background-clip: text;
    -webkit-text-fill-color: transparent;
  }
  .sub { font-size: .78rem; color: var(--sub); margin-bottom: 18px; }
  .card {
    background: var(--card);
    border-radius: var(--radius);
    padding: 18px;
    width: 100%;
    max-width: 420px;
    margin-bottom: 14px;
    box-shadow: 0 4px 24px rgba(0,0,0,.4);
  }
  textarea {
    width: 100%;
    min-height: 140px;
    background: #12122a;
    border: 1px solid #2a2a4a;
    border-radius: 10px;
    color: var(--txt);
    font-size: .95rem;
    padding: 12px;
    resize: vertical;
    outline: none;
    transition: border .2s;
  }
  textarea:focus { border-color: var(--acc); }
  textarea::placeholder { color: #555; }
  .hint { font-size: .72rem; color: var(--sub); margin-top: 6px; }
  .btn-row {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 10px;
    margin-top: 12px;
  }
  .btn-row.single { grid-template-columns: 1fr; }
  button {
    padding: 13px 0;
    border: none;
    border-radius: 10px;
    font-size: .95rem;
    font-weight: 600;
    cursor: pointer;
    transition: transform .1s, box-shadow .2s;
    letter-spacing: .3px;
  }
  button:active { transform: scale(.96); }
  .send  { background: linear-gradient(135deg, var(--acc), #ff6b6b); color: #fff; }
  .nav   { background: var(--acc2); color: #ddd; }
  .clear { background: #2a2a2a; color: #bbb; }
  .status {
    margin-top: 10px;
    font-size: .8rem;
    min-height: 20px;
    color: var(--sub);
    text-align: center;
    transition: color .3s;
  }
  .status.ok  { color: #4caf50; }
  .status.err { color: var(--acc); }
  .line-info {
    text-align: center;
    font-size: .82rem;
    color: var(--sub);
    margin-bottom: 6px;
  }
  .preview {
    background: #000;
    border-radius: 8px;
    min-height: 48px;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: 10px;
    font-size: .88rem;
    color: #ccc;
    text-align: center;
    word-break: break-word;
    white-space: pre-wrap;
  }
  .label {
    font-size: .85rem;
    color: var(--sub);
    margin-bottom: 10px;
    text-align: center;
    letter-spacing: .3px;
  }
  .pill-row {
    display: flex;
    flex-wrap: wrap;
    gap: 8px;
    justify-content: center;
  }
  .pill {
    padding: 9px 15px;
    border: 1px solid #333;
    border-radius: 22px;
    background: transparent;
    color: #999;
    font-size: .8rem;
    font-weight: 500;
    cursor: pointer;
    transition: all .2s;
  }
  .pill:active { transform: scale(.94); }
  .pill.active {
    background: linear-gradient(135deg, var(--acc), #ff6b6b);
    color: #fff;
    border-color: transparent;
    box-shadow: 0 2px 12px rgba(233,69,96,.3);
  }
</style>
</head>
<body>

<h1>&#127925; SingSync</h1>
<p class="sub">Lyrics Display Controller</p>

<!-- Lyrics input card -->
<div class="card">
  <textarea id="lyrics" placeholder="Type or paste lyrics here&#10;Each line = one screen..."></textarea>
  <p class="hint">Each line will be one display page. Use Enter for new lines.</p>
  <div class="btn-row single">
    <button class="send" onclick="sendLyrics()">&#9654; Send Lyrics</button>
  </div>
</div>

<!-- Navigation card -->
<div class="card">
  <div class="line-info" id="lineInfo">No lyrics loaded</div>
  <div class="preview" id="preview">—</div>
  <div class="btn-row">
    <button class="nav" onclick="cmd('prev')">&#9664; Previous</button>
    <button class="nav" onclick="cmd('next')">Next &#9654;</button>
  </div>
  <div class="btn-row single" style="margin-top:8px;">
    <button class="clear" onclick="cmd('clear')">&#128465; Clear Screen</button>
  </div>
</div>

<!-- Animation Mode card -->
<div class="card">
  <div class="label">&#10024; Animation Mode</div>
  <div class="pill-row" id="animPills">
    <button class="pill active" onclick="setAnim(0,this)">Typewriter</button>
    <button class="pill" onclick="setAnim(1,this)">Fade In</button>
    <button class="pill" onclick="setAnim(2,this)">Slide Up</button>
    <button class="pill" onclick="setAnim(3,this)">Slide Down</button>
    <button class="pill" onclick="setAnim(4,this)">Instant</button>
  </div>
</div>

<!-- Font Style card -->
<div class="card">
  <div class="label">&#9999;&#65039; Font Style</div>
  <div class="pill-row" id="fontPills">
    <button class="pill" onclick="setFont(0,this)">Small</button>
    <button class="pill" onclick="setFont(1,this)">Medium</button>
    <button class="pill active" onclick="setFont(2,this)">Bold</button>
    <button class="pill" onclick="setFont(3,this)">Large</button>
    <button class="pill" onclick="setFont(4,this)">XL</button>
  </div>
</div>

<div class="status" id="status"></div>

<script>
  let lines = [];
  let cur   = 0;

  function showStatus(msg, ok) {
    const el = document.getElementById('status');
    el.textContent = msg;
    el.className = 'status ' + (ok ? 'ok' : 'err');
    setTimeout(() => { el.textContent = ''; el.className = 'status'; }, 2500);
  }

  function updatePreview() {
    const info    = document.getElementById('lineInfo');
    const preview = document.getElementById('preview');
    if (lines.length === 0) {
      info.textContent    = 'No lyrics loaded';
      preview.textContent = '\u2014';
      return;
    }
    info.textContent    = `Line ${cur + 1} / ${lines.length}`;
    preview.textContent = lines[cur] || '\u2014';
  }

  async function sendLyrics() {
    const raw = document.getElementById('lyrics').value.trim();
    if (!raw) { showStatus('Enter some lyrics first', false); return; }
    lines = raw.split('\n').filter(l => l.trim() !== '');
    cur   = 0;
    try {
      const res = await fetch('/send', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: 'lyrics=' + encodeURIComponent(lines.join('\n'))
      });
      const txt = await res.text();
      showStatus(txt, res.ok);
      updatePreview();
    } catch (e) { showStatus('Connection failed', false); }
  }

  async function cmd(action) {
    try {
      const res = await fetch('/' + action, { method: 'POST' });
      const txt = await res.text();
      if (action === 'next' && lines.length) { cur = Math.min(cur + 1, lines.length - 1); }
      if (action === 'prev' && lines.length) { cur = Math.max(cur - 1, 0); }
      if (action === 'clear') { lines = []; cur = 0; }
      updatePreview();
      showStatus(txt, res.ok);
    } catch (e) { showStatus('Connection failed', false); }
  }

  async function setAnim(mode, el) {
    document.querySelectorAll('#animPills .pill').forEach(b => b.classList.remove('active'));
    el.classList.add('active');
    try {
      const res = await fetch('/anim?mode=' + mode, { method: 'POST' });
      showStatus(await res.text(), res.ok);
    } catch(e) { showStatus('Connection failed', false); }
  }

  async function setFont(id, el) {
    document.querySelectorAll('#fontPills .pill').forEach(b => b.classList.remove('active'));
    el.classList.add('active');
    try {
      const res = await fetch('/font?id=' + id, { method: 'POST' });
      showStatus(await res.text(), res.ok);
    } catch(e) { showStatus('Connection failed', false); }
  }
</script>
</body>
</html>
)rawliteral";

// ── Section 5 : API Route Handlers ─────────────────────────

void handleRoot() {
  server.send(200, "text/html", WEBPAGE);
}

void handleSend() {
  if (!server.hasArg("lyrics")) {
    server.send(400, "text/plain", "No lyrics received");
    return;
  }
  String raw = server.arg("lyrics");
  raw.trim();

  // Parse lines
  lineCount   = 0;
  currentLine = 0;
  int start = 0;
  for (int i = 0; i <= (int)raw.length(); i++) {
    if (i == (int)raw.length() || raw[i] == '\n') {
      if (lineCount < MAX_LINES) {
        int len = i - start;
        if (len >= LINE_BUF) len = LINE_BUF - 1;
        raw.substring(start, start + len).toCharArray(lyrics[lineCount], LINE_BUF);
        lineCount++;
      }
      start = i + 1;
    }
  }

  if (lineCount > 0) {
    formatWrappedLines(lyrics[0]);
    startTransition(-1);
    screenStartTime = millis();
  }

  server.send(200, "text/plain", String(lineCount) + " lines loaded");
  Serial.printf("[SEND] %d lines loaded\n", lineCount);
}

void handleNext() {
  if (lineCount == 0) { server.send(200, "text/plain", "No lyrics"); return; }
  if (currentLine < lineCount - 1) {
    currentLine++;
    formatWrappedLines(lyrics[currentLine]);
    startTransition(-1);
    screenStartTime = millis();  // reset auto-play timer
  }
  server.send(200, "text/plain", String("Line ") + (currentLine + 1) + "/" + lineCount);
  Serial.printf("[NEXT] line %d/%d\n", currentLine + 1, lineCount);
}

void handlePrev() {
  if (lineCount == 0) { server.send(200, "text/plain", "No lyrics"); return; }
  if (currentLine > 0) {
    currentLine--;
    formatWrappedLines(lyrics[currentLine]);
    startTransition(1);
    screenStartTime = millis();  // reset auto-play timer
  }
  server.send(200, "text/plain", String("Line ") + (currentLine + 1) + "/" + lineCount);
  Serial.printf("[PREV] line %d/%d\n", currentLine + 1, lineCount);
}

void handleClear() {
  lineCount   = 0;
  currentLine = 0;
  wrapCount   = 0;
  animState   = IDLE;
  oled.clearBuffer();
  oled.sendBuffer();
  server.send(200, "text/plain", "Screen cleared");
  Serial.println("[CLEAR]");
}

void handleAnim() {
  if (!server.hasArg("mode")) { server.send(400, "text/plain", "Missing mode"); return; }
  int mode = server.arg("mode").toInt();
  if (mode < 0 || mode > 4) { server.send(400, "text/plain", "Invalid mode"); return; }
  currentAnimMode = (AnimMode)mode;
  oled.setContrast(255);                  // reset contrast
  const char* names[] = {"Typewriter", "Fade In", "Slide Up", "Slide Down", "Instant"};
  server.send(200, "text/plain", String("Animation: ") + names[mode]);
  Serial.printf("[ANIM] %s\n", names[mode]);
}

void handleFont() {
  if (!server.hasArg("id")) { server.send(400, "text/plain", "Missing id"); return; }
  int id = server.arg("id").toInt();
  if (id < 0 || id >= FONT_COUNT) { server.send(400, "text/plain", "Invalid font"); return; }
  currentFontIndex = id;
  // Re-wrap and redraw with the new font
  if (lineCount > 0) {
    formatWrappedLines(lyrics[currentLine]);
    typeTotalLen = 0;
    for (int i = 0; i < wrapCount; i++) typeTotalLen += strlen(wrapBuf[i]);
    typeCharIndex = typeTotalLen;
    scrollY = 0;
    animState = IDLE;
    needsRedraw = true;
  }
  const char* names[] = {"Small", "Medium", "Bold", "Large", "XL"};
  server.send(200, "text/plain", String("Font: ") + names[id]);
  Serial.printf("[FONT] %s\n", names[id]);
}

// ── Section 6 : Text Formatting Functions ───────────────────

/*  Word-wrap a single raw line into wrapBuf[][].
 *  Words are kept whole; break only when the next word overflows. */
void formatWrappedLines(const char *text) {
  wrapCount = 0;
  if (!text || text[0] == '\0') return;

  oled.setFont(FONTS[currentFontIndex].font);

  int maxW = SCREEN_W - 4;               // 2 px padding each side
  int col  = 0;                           // pixel column tracker
  int pos  = 0;                           // write position in wrapBuf row

  const char *p = text;
  while (*p && wrapCount < WRAP_LINES) {
    // Skip leading spaces at line start
    if (pos == 0) { while (*p == ' ') p++; }

    // Collect next word
    const char *ws = p;
    while (*p && *p != ' ' && *p != '\n') p++;
    int wordLen = p - ws;
    if (wordLen == 0) { if (*p) p++; continue; }

    int charW = FONTS[currentFontIndex].charW;
    int wordPx = wordLen * charW;

    // If word doesn't fit on current row, start new row
    if (col > 0 && col + charW + wordPx > maxW) {
      wrapBuf[wrapCount][pos] = '\0';
      wrapCount++;
      pos = 0;
      col = 0;
      if (wrapCount >= WRAP_LINES) break;
    }

    // Add space between words
    if (pos > 0) {
      wrapBuf[wrapCount][pos++] = ' ';
      col += charW;
    }

    // Copy word
    for (int i = 0; i < wordLen && pos < LINE_BUF - 1; i++) {
      wrapBuf[wrapCount][pos++] = ws[i];
      col += charW;
    }

    // Handle newline
    if (*p == '\n') {
      wrapBuf[wrapCount][pos] = '\0';
      wrapCount++;
      pos = 0; col = 0;
      p++;
      continue;
    }
    while (*p == ' ') p++;               // consume trailing spaces
  }
  if (pos > 0 && wrapCount < WRAP_LINES) {
    wrapBuf[wrapCount][pos] = '\0';
    wrapCount++;
  }
}

/*  Return the pixel X to centre a string on screen.
 *  Uses getStrWidth() so proportional fonts are handled. */
int centreX(const char *str) {
  int w = oled.getStrWidth(str);
  int x = (SCREEN_W - w) / 2;
  return (x < 0) ? 0 : x;
}

/*  Return first Y so the block of `n` lines is vertically centred. */
int blockStartY(int n) {
  int ls = FONTS[currentFontIndex].lineSpacing;
  int fh = FONTS[currentFontIndex].fontH;
  int blockH = n * ls;
  return (SCREEN_H - blockH) / 2 + fh;
}

// ── Section 7 : Animation Functions ─────────────────────────

void startScrollAnim(int offset) {
  scrollY      = offset;
  scrollTarget = 0;
  animState    = SCROLLING;
}

void startTypewriterAnim() {
  typeCharIndex = 0;
  typeTotalLen  = 0;
  for (int i = 0; i < wrapCount; i++) {
    typeTotalLen += strlen(wrapBuf[i]);
  }
  lastTypeMillis = millis();
  if (animState != SCROLLING) animState = TYPING;
}

/*  Start a transition using the currently selected animation mode.
 *  direction: -1 = next (from below), +1 = prev (from above). */
void startTransition(int direction) {
  oled.setContrast(255);                  // reset in case previous was fade
  typeTotalLen = 0;
  for (int i = 0; i < wrapCount; i++) typeTotalLen += strlen(wrapBuf[i]);

  int ls = FONTS[currentFontIndex].lineSpacing;

  switch (currentAnimMode) {
    case ANIM_TYPEWRITER:
      startScrollAnim(direction * ls * 2);
      typeCharIndex  = 0;
      lastTypeMillis = millis();
      break;
    case ANIM_FADE_IN:
      fadeValue      = 0;
      oled.setContrast(0);
      typeCharIndex  = typeTotalLen;
      scrollY        = 0;
      animState      = FADING;
      break;
    case ANIM_SLIDE_UP:
      typeCharIndex  = typeTotalLen;
      startScrollAnim(SCREEN_H);
      break;
    case ANIM_SLIDE_DOWN:
      typeCharIndex  = typeTotalLen;
      startScrollAnim(-SCREEN_H);
      break;
    case ANIM_INSTANT:
      scrollY        = 0;
      typeCharIndex  = typeTotalLen;
      animState      = IDLE;
      needsRedraw    = true;
      break;
  }
}

/*  Advance scroll animation one step. Returns true when done. */
bool tickScroll() {
  if (scrollY == scrollTarget) return true;
  if (scrollY < scrollTarget) {
    scrollY += ANIM_STEP;
    if (scrollY > scrollTarget) scrollY = scrollTarget;
  } else {
    scrollY -= ANIM_STEP;
    if (scrollY < scrollTarget) scrollY = scrollTarget;
  }
  return (scrollY == scrollTarget);
}

/*  Advance typewriter animation. Returns true when done. */
bool tickTypewriter() {
  unsigned long now = millis();
  if (now - lastTypeMillis >= TYPE_DELAY_MS) {
    lastTypeMillis = now;
    typeCharIndex++;
    if (typeCharIndex > typeTotalLen) {
      typeCharIndex = typeTotalLen;
      return true;
    }
  }
  return false;
}

/*  Draw the current wrapped text, applying scroll offset and
 *  typewriter character limit. Non-blocking. */
void drawFrame() {
  oled.clearBuffer();
  oled.setFont(FONTS[currentFontIndex].font);

  if (wrapCount == 0) { oled.sendBuffer(); return; }

  int ls = FONTS[currentFontIndex].lineSpacing;
  int fh = FONTS[currentFontIndex].fontH;
  int yBase = blockStartY(wrapCount) + scrollY;
  int charsLeft = typeCharIndex;

  for (int i = 0; i < wrapCount; i++) {
    int y = yBase + i * ls;
    if (y < -fh || y > SCREEN_H + fh) continue;

    int x = centreX(wrapBuf[i]);
    int lineLen = strlen(wrapBuf[i]);

    if (animState == TYPING || animState == SCROLLING) {
      if (charsLeft <= 0) continue;
      int show = (charsLeft >= lineLen) ? lineLen : charsLeft;
      charsLeft -= show;

      char tmp[LINE_BUF];
      strncpy(tmp, wrapBuf[i], show);
      tmp[show] = '\0';
      oled.drawStr(x, y, tmp);
    } else {
      oled.drawStr(x, y, wrapBuf[i]);
    }
  }
  oled.sendBuffer();
}

// ── Section 8 : Setup & Main Loop ──────────────────────────

void setup() {
  Serial.begin(115200);
  Serial.println("\n╔══════════════════════════════╗");
  Serial.println("║   SingSync — Lyrics Display  ║");
  Serial.println("╚══════════════════════════════╝");

  // ── I2C + OLED ──
  Wire.begin(21, 22);
  oled.begin();
  oled.setFont(FONTS[currentFontIndex].font);
  oled.clearBuffer();

  // Splash screen
  oled.drawStr(centreX("SingSync"), 28, "SingSync");
  oled.setFont(u8g2_font_5x7_tf);
  oled.drawStr(centreX("Connect to WiFi"), 46, "Connect to WiFi");
  oled.sendBuffer();
  oled.setFont(FONTS[currentFontIndex].font);

  // ── WiFi AP ──
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  delay(300);                             // let DHCP stabilise
  IPAddress ip = WiFi.softAPIP();
  Serial.printf("AP SSID : %s\n", AP_SSID);
  Serial.printf("AP IP   : %s\n", ip.toString().c_str());

  // Show IP on OLED
  oled.clearBuffer();
  oled.drawStr(centreX("SingSync"), 16, "SingSync");
  oled.setFont(u8g2_font_5x7_tf);
  char ipStr[32];
  snprintf(ipStr, sizeof(ipStr), "http://%s", ip.toString().c_str());
  oled.drawStr(centreX(ipStr) + 6, 36, ipStr);
  oled.drawStr(centreX("LYRICS-CONTROLLER"), 50, "LYRICS-CONTROLLER");
  oled.sendBuffer();
  oled.setFont(FONTS[currentFontIndex].font);

  // ── Web server routes ──
  server.on("/",      HTTP_GET,  handleRoot);
  server.on("/send",  HTTP_POST, handleSend);
  server.on("/next",  HTTP_POST, handleNext);
  server.on("/prev",  HTTP_POST, handlePrev);
  server.on("/clear", HTTP_POST, handleClear);
  server.on("/anim",  HTTP_POST, handleAnim);
  server.on("/font",  HTTP_POST, handleFont);
  server.begin();
  Serial.println("Web server started on port 80");

  // ── Load default lyrics so OLED shows them on boot ──
  loadDefaultLyrics();
}

void loop() {
  server.handleClient();                  // non-blocking

  unsigned long now = millis();
  
  // Auto-play: advance to next screen when duration expires
  if (autoPlayEnabled && lineCount > 0 && animState == IDLE) {
    unsigned long elapsed = now - screenStartTime;
    if (elapsed >= SCREEN_DURATIONS[currentLine]) {
      // Auto-advance to next screen
      currentLine++;
      if (currentLine >= lineCount) currentLine = 0;  // loop back to start
      formatWrappedLines(lyrics[currentLine]);
      startTransition(-1);
      screenStartTime = now;
      Serial.printf("[AUTO] advancing to line %d/%d\n", currentLine + 1, lineCount);
    }
  }

  if (now - lastFrameMillis < FRAME_INTERVAL) return;  // frame-rate limiter
  lastFrameMillis = now;

  switch (animState) {
    case SCROLLING: {
      bool done = tickScroll();
      if (currentAnimMode == ANIM_TYPEWRITER) tickTypewriter();
      drawFrame();
      if (done) animState = (currentAnimMode == ANIM_TYPEWRITER) ? TYPING : IDLE;
      break;
    }
    case TYPING: {
      bool done = tickTypewriter();
      drawFrame();
      if (done) animState = IDLE;
      break;
    }
    case FADING: {
      fadeValue += 6;
      if (fadeValue >= 255) {
        fadeValue = 255;
        oled.setContrast(255);
        animState = IDLE;
      } else {
        oled.setContrast(fadeValue);
      }
      drawFrame();
      break;
    }
    case IDLE:
      if (needsRedraw && wrapCount > 0) {
        typeCharIndex = typeTotalLen;      // ensure full reveal
        drawFrame();
        needsRedraw = false;
      }
      break;
  }
}
