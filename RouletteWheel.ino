/*
  RouletteWheel — M5Stack Dial
  ─────────────────────────────
  Touchscreen: tap → spin
  While spinning: tap → brake/stop early
  Rotary encoder: scroll through 1–37 bet selection (optional tactile feel)
  Button (BtnA): same as tap — spin / stop

  Display: 240×240 round TFT
  States: IDLE → SPINNING → RESULT → IDLE
*/

#include <M5Dial.h>
#include <math.h>

// ── Roulette numbers in wheel order (1-37, mapped from European 0-36) ────────
// Original EU order shifted: 0→37, all others +0 (1-36 stay, 0 becomes 37)
static const uint8_t WHEEL_ORDER[] = {
  37,32,15,19,4,21,2,25,17,34,6,27,13,36,11,30,8,23,10,5,
  24,16,33,1,20,14,31,9,22,18,29,7,28,12,35,3,26
};
static const uint8_t WHEEL_SIZE = sizeof(WHEEL_ORDER);

// Colour: 37=green (was 0), odd red, even black (standard EU layout)
static bool isRed(uint8_t n) {
  static const uint8_t reds[] = {1,3,5,7,9,12,14,16,18,19,21,23,25,27,30,32,34,36};
  for (auto r : reds) if (r == n) return true;
  return false;
}

// ── Display / Canvas ──────────────────────────────────────────────────────────
M5Canvas canvas(&M5Dial.Display);
static const int W = 240;
static const int CX = W/2, CY = W/2;

// ── Wheel geometry ────────────────────────────────────────────────────────────
static const float OUTER_R   = 115.0f;  // outer rim
static const float INNER_R   =  72.0f;  // inner edge of number band
static const float BALL_TRACK =  65.0f; // ball orbit radius
static const float HUB_R      =  55.0f; // hub circle

// ── Game state ─────────────────────────────────────────────────────────────────
enum State { IDLE, SPINNING, RESULT };
static State state = IDLE;

// Spin physics
static float wheelAngle  = 0.0f;   // degrees, top = 0
static float wheelVel    = 0.0f;   // deg / frame
static const float FRICTION = 0.986f;  // per-frame deceleration
static const float STOP_VEL = 0.15f;   // considered stopped below this

// Ball
static float ballAngle   = 0.0f;   // degrees
static float ballVel     = 0.0f;   // deg / frame (opposite direction)
static const float BALL_FRICTION = 0.992f;
static const float BALL_DROP_VEL = 1.8f;   // ball "drops" into slots below this speed
static bool ballDropped  = false;

// Result
static uint8_t resultNumber = 0;
static uint32_t resultTimer = 0;
static const uint32_t RESULT_SHOW_MS = 3000;

// Bet
static int8_t  betNumber   = 7;   // 1-37, selected via encoder
static long    encBase     = 0;

// ── Helper: draw a filled arc slice (wheel segment) ──────────────────────────
// Draws a pie slice from startDeg to endDeg, outer radius OR, inner radius IR
void drawSlice(float startDeg, float endDeg, float IR, float OR, uint32_t color) {
  // Fan-fill with thin triangles
  for (float a = startDeg; a < endDeg - 0.5f; a += 0.5f) {
    float a0 = a * DEG_TO_RAD;
    float a1 = (a + 0.5f) * DEG_TO_RAD;
    float x0i = CX + IR * cosf(a0), y0i = CY + IR * sinf(a0);
    float x1i = CX + IR * cosf(a1), y1i = CY + IR * sinf(a1);
    float x0o = CX + OR * cosf(a0), y0o = CY + OR * sinf(a0);
    float x1o = CX + OR * cosf(a1), y1o = CY + OR * sinf(a1);
    canvas.fillTriangle(x0i, y0i, x0o, y0o, x1o, y1o, color);
    canvas.fillTriangle(x0i, y0i, x1o, y1o, x1i, y1i, color);
  }
}

// ── Draw the wheel at current wheelAngle ─────────────────────────────────────
void drawWheel() {
  float sliceDeg = 360.0f / WHEEL_SIZE;

  for (uint8_t i = 0; i < WHEEL_SIZE; i++) {
    uint8_t num = WHEEL_ORDER[i];
    // Angle of this slot's start, offset by wheelAngle; -90 so 0 is top
    float startA = wheelAngle - 90.0f + i * sliceDeg;
    float endA   = startA + sliceDeg;

    uint32_t bgCol;
    if (num == 37)       bgCol = 0x00AA00;  // green (was 0)
    else if (isRed(num)) bgCol = 0xCC2200;  // red
    else                 bgCol = 0x111111;  // black

    drawSlice(startA, endA, INNER_R, OUTER_R, bgCol);

    // Divider lines
    float midRad = (startA * DEG_TO_RAD);
    canvas.drawLine(
      CX + INNER_R * cosf(midRad), CY + INNER_R * sinf(midRad),
      CX + OUTER_R * cosf(midRad), CY + OUTER_R * sinf(midRad),
      0x444444
    );

    // Number text in slot centre
    float midA = (startA + sliceDeg / 2.0f) * DEG_TO_RAD;
    float tx = CX + (INNER_R + (OUTER_R - INNER_R) * 0.5f) * cosf(midA);
    float ty = CY + (INNER_R + (OUTER_R - INNER_R) * 0.5f) * sinf(midA);
    canvas.setTextSize(1);
    canvas.setTextColor(0xFFFFFF);
    canvas.setTextDatum(middle_center);
    canvas.drawString(String(num), (int)tx, (int)ty);
  }

  // Outer rim
  canvas.drawCircle(CX, CY, (int)OUTER_R, 0xAA8800);
  canvas.drawCircle(CX, CY, (int)OUTER_R + 1, 0xAA8800);
  // Inner hub
  canvas.fillCircle(CX, CY, (int)HUB_R, 0x1A1A1A);
  canvas.drawCircle(CX, CY, (int)HUB_R, 0x888888);
}

// ── Draw the ball ─────────────────────────────────────────────────────────────
void drawBall() {
  float r = ballDropped ? (INNER_R + OUTER_R) / 2.0f : BALL_TRACK;
  float a = ballAngle * DEG_TO_RAD;
  int bx = CX + r * cosf(a);
  int by = CY + r * sinf(a);
  canvas.fillCircle(bx, by, 5, 0xFFFFFF);
  canvas.drawCircle(bx, by, 5, 0xBBBBBB);
}

// ── Draw hub content ──────────────────────────────────────────────────────────
void drawHubIdle() {
  canvas.setTextSize(1);
  canvas.setTextColor(0xFFEE55);
  canvas.setTextDatum(middle_center);
  canvas.drawString("BET: " + String(betNumber), CX, CY - 10);
  canvas.setTextSize(1);
  canvas.setTextColor(0xAAAAAA);
  canvas.drawString("TAP TO SPIN", CX, CY + 8);
}

void drawHubSpinning() {
  canvas.setTextSize(1);
  canvas.setTextColor(0xAAAAAA);
  canvas.setTextDatum(middle_center);
  canvas.drawString("TAP TO", CX, CY - 6);
  canvas.drawString("BRAKE", CX, CY + 8);
}

void drawHubResult() {
  uint32_t col;
  String label;
  if (resultNumber == 37)            { col = 0x00DD00; label = "GREEN"; }
  else if (isRed(resultNumber))      { col = 0xFF4422; label = "RED"; }
  else                               { col = 0xCCCCCC; label = "BLACK"; }

  canvas.setTextDatum(middle_center);
  canvas.setTextSize(3);
  canvas.setTextColor(col);
  canvas.drawString(String(resultNumber), CX, CY - 10);
  canvas.setTextSize(1);
  canvas.setTextColor(col);
  canvas.drawString(label, CX, CY + 20);

  // Win/lose
  bool won = (betNumber == resultNumber);
  canvas.setTextSize(1);
  canvas.setTextColor(won ? 0xFFEE00 : 0x888888);
  canvas.drawString(won ? "YOU WIN!" : "BET: " + String(betNumber), CX, CY + 36);
}

// ── Pointer / marker at top (12-o'clock) ─────────────────────────────────────
void drawPointer() {
  canvas.fillTriangle(CX - 7, 0, CX + 7, 0, CX, 18, 0xFFEE00);
}

// ── Figure out which number is under the pointer ─────────────────────────────
uint8_t numberAtPointer() {
  // Pointer is at top (270° in standard coords = -90°)
  float sliceDeg = 360.0f / WHEEL_SIZE;
  // Normalize wheelAngle so slot 0 start is at wheelAngle - 90
  float normalized = fmodf(360.0f - (wheelAngle - 90.0f) + 360.0f, 360.0f);
  uint8_t idx = (uint8_t)(normalized / sliceDeg) % WHEEL_SIZE;
  return WHEEL_ORDER[idx];
}

// ── Trigger a spin ────────────────────────────────────────────────────────────
void startSpin() {
  wheelVel  = 8.0f + random(60) * 0.1f;  // 8–14 deg/frame
  ballVel   = -(6.0f + random(40) * 0.1f); // opposite direction
  ballAngle = random(360);
  ballDropped = false;
  state = SPINNING;
}

// ── Setup ─────────────────────────────────────────────────────────────────────
void setup() {
  auto cfg = M5.config();
  M5Dial.begin(cfg, true, false);  // encoder=true, buzzer=false
  M5Dial.Display.setBrightness(200);
  canvas.createSprite(W, W);
  randomSeed(analogRead(0));
  encBase = M5Dial.Encoder.read();
}

// ── Loop ──────────────────────────────────────────────────────────────────────
void loop() {
  M5Dial.update();

  // ── Encoder for bet selection (always active) ───────────────────────────
  long encNow = M5Dial.Encoder.read();
  int notches = (encNow - encBase) / 4;
  if (notches != 0) {
    encBase += notches * 4;
    if (state == IDLE) {
      betNumber = constrain(betNumber + notches, 1, 37);
    }
  }

  // ── Touch / button input ────────────────────────────────────────────────
  auto touch = M5Dial.Touch.getDetail();
  bool tapped = (touch.wasClicked() || M5Dial.BtnA.wasPressed());

  // ── State machine ───────────────────────────────────────────────────────
  switch (state) {

    case IDLE:
      if (tapped) startSpin();
      break;

    case SPINNING:
      // Physics
      wheelAngle += wheelVel;
      wheelVel   *= FRICTION;

      ballAngle  += ballVel;
      ballVel    *= BALL_FRICTION;

      // Brake on tap
      if (tapped) {
        wheelVel *= 0.3f;
        ballVel  *= 0.3f;
      }

      // Ball dropping into slot
      if (!ballDropped && fabsf(ballVel) < BALL_DROP_VEL) {
        ballDropped = true;
        // Snap ball angle to nearest wheel slot centre
        float sliceDeg = 360.0f / WHEEL_SIZE;
        float snapped = roundf(ballAngle / sliceDeg) * sliceDeg;
        ballAngle = snapped;
      }

      // Wheel fully stopped
      if (fabsf(wheelVel) < STOP_VEL) {
        wheelVel = 0;
        ballVel  = 0;
        resultNumber = numberAtPointer();
        resultTimer  = millis();
        state = RESULT;
      }
      break;

    case RESULT:
      if (millis() - resultTimer > RESULT_SHOW_MS || tapped) {
        state = IDLE;
      }
      break;
  }

  // ── Render ──────────────────────────────────────────────────────────────
  canvas.fillSprite(0x0A0A0A);  // near-black background

  drawWheel();
  if (state == SPINNING || state == RESULT) drawBall();
  drawPointer();

  if      (state == IDLE)     drawHubIdle();
  else if (state == SPINNING) drawHubSpinning();
  else if (state == RESULT)   drawHubResult();

  canvas.pushSprite(0, 0);
  delay(16);  // ~60fps target
}
