/*
  Charades Movie Picker — M5Stack Dial
  ─────────────────────────────────────
  36-slot roulette wheel. Each slot maps to a movie from a 1000-title pool.
  Tap to spin. Wheel stops within 5s. Result fills the whole screen.
  Tap again to dismiss and return to wheel — slot then refreshes with next movie.
  All state persists in NVS across power cycles.

  States: IDLE → SPINNING → RESULT → IDLE
*/

#include <M5Dial.h>
#include <Preferences.h>
#include <math.h>
#include "movie_pool.h"   // MOVIE_POOL[], POOL_SIZE

// ── Wheel order: 1–36, European sequence ─────────────────────────────────────
static const uint8_t WHEEL_ORDER[] = {
  32,15,19,4,21,2,25,17,34,6,27,13,36,11,30,8,23,10,5,
  24,16,33,1,20,14,31,9,22,18,29,7,28,12,35,3,26
};
static const uint8_t WHEEL_SIZE = sizeof(WHEEL_ORDER);

static bool isRed(uint8_t n) {
  static const uint8_t reds[] = {1,3,5,7,9,12,14,16,18,19,21,23,25,27,30,32,34,36};
  for (auto r : reds) if (r == n) return true;
  return false;
}

// ── NVS ───────────────────────────────────────────────────────────────────────
Preferences prefs;
static uint16_t slotMovie[36];
static uint16_t poolPtr = 0;

void loadNVS() {
  prefs.begin("charades", false);
  poolPtr = prefs.getUShort("poolPtr", 36);
  for (uint8_t i = 0; i < 36; i++) {
    char key[5]; sprintf(key, "s%02d", i);
    slotMovie[i] = prefs.getUShort(key, (uint16_t)i);
  }
  prefs.end();
}

void savePoolPtr() {
  prefs.begin("charades", false);
  prefs.putUShort("poolPtr", poolPtr);
  prefs.end();
}

void saveSlot(uint8_t idx) {
  prefs.begin("charades", false);
  char key[5]; sprintf(key, "s%02d", idx);
  prefs.putUShort(key, slotMovie[idx]);
  prefs.end();
}

void refreshSlot(uint8_t slotIdx) {
  // Pick a random pool index that isn't currently assigned to any slot
  uint16_t candidate;
  bool collision;
  int attempts = 0;
  do {
    candidate = random(POOL_SIZE);
    collision = false;
    for (uint8_t i = 0; i < 36; i++) {
      if (slotMovie[i] == candidate) { collision = true; break; }
    }
    attempts++;
  } while (collision && attempts < 200);  // give up after 200 tries (pool >> 36 so rare)
  poolPtr = candidate;
  slotMovie[slotIdx] = candidate;
  saveSlot(slotIdx);
  savePoolPtr();
}

// ── Display / Canvas ──────────────────────────────────────────────────────────
M5Canvas canvas(&M5Dial.Display);
static const int W  = 240;
static const int CX = W/2, CY = W/2;

// Wheel geometry — ball starts in outer track, drops into number band
static const float OUTER_R    = 108.0f;  // outer edge of number band
static const float INNER_R    =  68.0f;  // inner edge of number band
static const float BALL_TRACK = 116.0f;  // ball orbits in outer track
static const float HUB_R      =  52.0f;  // hub outer radius

// Colours
static const uint32_t C_FELT      = 0x0B2D0B;  // deep green felt
static const uint32_t C_WOOD      = 0x1C0A00;  // dark mahogany
static const uint32_t C_WOOD_HI   = 0x2E1200;  // lighter mahogany highlight
static const uint32_t C_GOLD      = 0xD4A017;  // rich gold
static const uint32_t C_GOLD_DIM  = 0x8B6914;  // shadow gold
static const uint32_t C_RED       = 0xC41200;  // deep roulette red
static const uint32_t C_BLACK_SLT = 0x080808;  // near-black pocket
static const uint32_t C_DIVIDER   = 0xD4A017;  // gold divider lines

// ── State ─────────────────────────────────────────────────────────────────────
enum State { IDLE, SPINNING, RESULT };
static State state = IDLE;

static float wheelAngle = 0.0f;
static float wheelVel   = 0.0f;
static const float FRICTION  = 0.986f;
static const float STOP_VEL  = 0.15f;

static float ballAngle   = 0.0f;
static float ballVel     = 0.0f;
static const float BALL_FRICTION = 0.992f;
static const float BALL_DROP_VEL = 1.8f;
static bool  ballDropped = false;

static uint8_t  resultSlotIdx = 0;
static uint8_t  resultNumber  = 0;

static uint32_t spinStart = 0;
static const uint32_t SPIN_MAX_MS = 5000;

// ── Draw helpers ──────────────────────────────────────────────────────────────
void drawSlice(float startDeg, float endDeg, float IR, float OR, uint32_t color) {
  for (float a = startDeg; a < endDeg - 0.4f; a += 0.4f) {
    float a0 = a * DEG_TO_RAD, a1 = (a + 0.4f) * DEG_TO_RAD;
    float x0i = CX + IR*cosf(a0), y0i = CY + IR*sinf(a0);
    float x1i = CX + IR*cosf(a1), y1i = CY + IR*sinf(a1);
    float x0o = CX + OR*cosf(a0), y0o = CY + OR*sinf(a0);
    float x1o = CX + OR*cosf(a1), y1o = CY + OR*sinf(a1);
    canvas.fillTriangle(x0i,y0i, x0o,y0o, x1o,y1o, color);
    canvas.fillTriangle(x0i,y0i, x1o,y1o, x1i,y1i, color);
  }
}

// Draw a thick ring of concentric circles
void drawRing(float r, int thickness, uint32_t color) {
  for (int i = 0; i < thickness; i++)
    canvas.drawCircle(CX, CY, (int)(r) + i, color);
}

void drawWheel() {
  float sliceDeg = 360.0f / WHEEL_SIZE;

  // ── 1. Dark felt background ──────────────────────────────────────────────
  canvas.fillSprite(C_FELT);

  // ── 2. Outer wooden bowl (ball track + frame) ────────────────────────────
  canvas.fillCircle(CX, CY, 119, C_WOOD);
  // Subtle highlight ring on outer rim to suggest curved bowl lip
  drawRing(117, 2, C_WOOD_HI);

  // ── 3. Number band (red/black pockets) ───────────────────────────────────
  for (uint8_t i = 0; i < WHEEL_SIZE; i++) {
    uint8_t num = WHEEL_ORDER[i];
    float startA = wheelAngle - 90.0f + i * sliceDeg;
    uint32_t col = isRed(num) ? C_RED : C_BLACK_SLT;
    drawSlice(startA, startA + sliceDeg, INNER_R, OUTER_R, col);
  }

  // ── 4. Gold divider frets between pockets ────────────────────────────────
  for (uint8_t i = 0; i < WHEEL_SIZE; i++) {
    float a = (wheelAngle - 90.0f + i * sliceDeg) * DEG_TO_RAD;
    // Draw 2-pixel wide fret lines
    for (int d = -1; d <= 1; d++) {
      float aa = a + d * 0.004f;
      canvas.drawLine(
        CX + (INNER_R+2)*cosf(aa), CY + (INNER_R+2)*sinf(aa),
        CX + (OUTER_R-2)*cosf(aa), CY + (OUTER_R-2)*sinf(aa),
        C_GOLD
      );
    }
  }

  // ── 5. Number text ────────────────────────────────────────────────────────
  for (uint8_t i = 0; i < WHEEL_SIZE; i++) {
    uint8_t num = WHEEL_ORDER[i];
    float startA = wheelAngle - 90.0f + i * sliceDeg;
    float midA = (startA + sliceDeg / 2.0f) * DEG_TO_RAD;
    float r = INNER_R + (OUTER_R - INNER_R) * 0.52f;
    canvas.setTextSize(1);
    canvas.setTextColor(0xFFFFFF);
    canvas.setTextDatum(middle_center);
    canvas.drawString(String(num), (int)(CX + r*cosf(midA)), (int)(CY + r*sinf(midA)));
  }

  // ── 6. Thick gold borders around number band ─────────────────────────────
  drawRing(OUTER_R + 1, 5, C_GOLD_DIM);  // shadow layer
  drawRing(OUTER_R + 2, 4, C_GOLD);       // main gold outer border
  drawRing(INNER_R - 5, 1, C_GOLD_DIM);
  drawRing(INNER_R - 4, 4, C_GOLD);       // main gold inner border

  // ── 7. Diamond/fret markers in outer ball track ───────────────────────────
  // 18 metal diamond deflectors at R=115, every 20 degrees, fixed (not rotating)
  for (int d = 0; d < 18; d++) {
    float a = (d * 20.0f) * DEG_TO_RAD;
    int dx = CX + 115 * cosf(a);
    int dy = CY + 115 * sinf(a);
    canvas.fillCircle(dx, dy, 2, 0xE8E8E8);
    canvas.drawCircle(dx, dy, 2, 0x888888);
  }

  // ── 8. Inner cone (wood, inside number band) ──────────────────────────────
  canvas.fillCircle(CX, CY, (int)(INNER_R - 5), C_WOOD);
  // Subtle radial highlight lines on inner cone
  for (int d = 0; d < 12; d++) {
    float a = (d * 30.0f) * DEG_TO_RAD;
    canvas.drawLine(CX, CY,
      CX + (INNER_R-6)*cosf(a), CY + (INNER_R-6)*sinf(a),
      C_WOOD_HI);
  }

  // ── 9. Hub gold ring + fill ───────────────────────────────────────────────
  drawRing(HUB_R - 4, 1, C_GOLD_DIM);
  drawRing(HUB_R - 3, 4, C_GOLD);
  canvas.fillCircle(CX, CY, (int)(HUB_R - 4), 0x100500);

  // Hub: 8-spoke star pattern
  for (int s = 0; s < 8; s++) {
    float a = (s * 45.0f) * DEG_TO_RAD;
    canvas.drawLine(CX, CY,
      CX + (int)((HUB_R-6)*cosf(a)), CY + (int)((HUB_R-6)*sinf(a)),
      C_GOLD_DIM);
  }
  // Centre boss
  canvas.fillCircle(CX, CY, 9, C_GOLD);
  canvas.fillCircle(CX, CY, 6, C_WOOD);
  canvas.fillCircle(CX, CY, 3, C_GOLD);
}

void drawBall() {
  float r = ballDropped ? (INNER_R + OUTER_R) / 2.0f : BALL_TRACK;
  float a = ballAngle * DEG_TO_RAD;
  int bx = CX + r*cosf(a), by = CY + r*sinf(a);
  // Ivory ball with highlight
  canvas.fillCircle(bx, by, 5, 0xF5F0E8);
  canvas.fillCircle(bx-1, by-1, 2, 0xFFFFFF);  // specular highlight
  canvas.drawCircle(bx, by, 5, 0xBBB0A0);
}

void drawPointer() {
  // Gold pointer at 12-o'clock, slightly more elaborate
  canvas.fillTriangle(CX-6, 2, CX+6, 2, CX, 20, C_GOLD);
  canvas.drawTriangle(CX-6, 2, CX+6, 2, CX, 20, C_GOLD_DIM);
  canvas.fillCircle(CX, 3, 3, C_GOLD);
}

// ── Hub screens (idle / spinning) ─────────────────────────────────────────────
void drawHubIdle() {
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(1);
  canvas.setTextColor(0x888888);
  canvas.drawString("TAP TO", CX, CY - 6);
  canvas.drawString("SPIN",   CX, CY + 6);
}

void drawHubSpinning() {
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(1);
  canvas.setTextColor(C_GOLD);
  canvas.drawString("...", CX, CY);
}

// ── Full-screen result card ───────────────────────────────────────────────────
void drawResultScreen() {
  const char* title = MOVIE_POOL[slotMovie[resultSlotIdx]];

  uint32_t ivory   = canvas.color888(253, 245, 230);  // warm ivory
  uint32_t deepred = canvas.color888(180,   0,   0);  // deep red
  uint32_t barred  = canvas.color888(140,   0,   0);  // darker red for top bar

  // Background: ivory
  canvas.fillSprite(ivory);

  // Top bar: deep red stripe
  canvas.fillRect(0, 0, W, 38, barred);

  // Slot number in top bar — ivory text
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(2);
  canvas.setTextColor(ivory);
  canvas.drawString(String(resultNumber), CX, 19);

  // Gold divider below bar
  canvas.fillRect(10, 38, W-20, 3, C_GOLD);

  // Movie title — word-wrap, large font, deep red
  String t = String(title);
  String lines[5];
  int lineCount = 0;
  String current = "";
  int start = 0;
  const int MAX_CHARS = 16;

  while (start <= (int)t.length() && lineCount < 5) {
    int space = t.indexOf(' ', start);
    if (space == -1) space = t.length();
    String word = t.substring(start, space);
    if (current.length() == 0) {
      current = word;
    } else if ((int)(current.length() + 1 + word.length()) <= MAX_CHARS) {
      current += " " + word;
    } else {
      lines[lineCount++] = current;
      current = word;
    }
    start = space + 1;
    if (start > (int)t.length()) break;
  }
  if (current.length() > 0 && lineCount < 5) lines[lineCount++] = current;

  int lineH        = 22;
  int titleAreaTop = 48;
  int titleAreaBot = 200;
  int totalH       = lineCount * lineH;
  int startY       = titleAreaTop + (titleAreaBot - titleAreaTop - totalH) / 2 + lineH / 2;

  canvas.setTextSize(2);
  canvas.setTextColor(deepred);
  canvas.setTextDatum(middle_center);
  for (int i = 0; i < lineCount; i++)
    canvas.drawString(lines[i], CX, startY + i * lineH);

  // Gold divider above prompt
  canvas.fillRect(10, 202, W-20, 3, C_GOLD);

  // Tap to continue — deep red
  canvas.setTextSize(1);
  canvas.setTextColor(deepred);
  canvas.setTextDatum(middle_center);
  canvas.drawString("TAP TO CONTINUE", CX, 220);
}

// ── Wheel logic ───────────────────────────────────────────────────────────────
uint8_t slotIdxAtPointer() {
  float sliceDeg = 360.0f / WHEEL_SIZE;
  float normalized = fmodf(360.0f - (wheelAngle - 90.0f) + 360.0f, 360.0f);
  return (uint8_t)(normalized / sliceDeg) % WHEEL_SIZE;
}

void startSpin() {
  wheelVel    = 8.0f + random(60) * 0.1f;
  ballVel     = -(6.0f + random(40) * 0.1f);
  ballAngle   = random(360);
  ballDropped = false;
  spinStart   = millis();
  state       = SPINNING;
}

// ── Setup ─────────────────────────────────────────────────────────────────────
void setup() {
  auto cfg = M5.config();
  M5Dial.begin(cfg, false, false);
  M5Dial.Display.setBrightness(220);
  canvas.createSprite(W, W);
  randomSeed(analogRead(0));
  loadNVS();
}

// ── Loop ──────────────────────────────────────────────────────────────────────
void loop() {
  M5Dial.update();

  auto touch = M5Dial.Touch.getDetail();
  bool tapped = touch.wasClicked();

  switch (state) {
    case IDLE:
      if (tapped) startSpin();
      break;

    case SPINNING: {
      uint32_t elapsed = millis() - spinStart;
      float fr  = (elapsed > 4000) ? 0.92f : FRICTION;
      float bfr = (elapsed > 4000) ? 0.92f : BALL_FRICTION;

      wheelAngle += wheelVel;
      wheelVel   *= fr;
      ballAngle  += ballVel;
      ballVel    *= bfr;

      if (!ballDropped && fabsf(ballVel) < BALL_DROP_VEL) {
        ballDropped = true;
        float sliceDeg = 360.0f / WHEEL_SIZE;
        ballAngle = roundf(ballAngle / sliceDeg) * sliceDeg;
      }

      if (fabsf(wheelVel) < STOP_VEL || elapsed >= SPIN_MAX_MS) {
        wheelVel      = 0;
        ballVel       = 0;
        resultSlotIdx = slotIdxAtPointer();
        resultNumber  = WHEEL_ORDER[resultSlotIdx];
        state         = RESULT;
      }
      break;
    }

    case RESULT:
      if (tapped) {
        refreshSlot(resultSlotIdx);
        state = IDLE;
      }
      break;
  }

  // ── Render ──────────────────────────────────────────────────────────────
  if (state == RESULT) {
    // Full-screen movie card — no wheel drawn at all
    drawResultScreen();
  } else {
    // Wheel view
    drawWheel();
    if (state == SPINNING) drawBall();
    drawPointer();
    if (state == IDLE) drawHubIdle();
    else               drawHubSpinning();
  }

  canvas.pushSprite(0, 0);
  delay(16);
}
