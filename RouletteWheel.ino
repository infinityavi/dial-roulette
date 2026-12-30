/*
  RouletteWheel — M5Stack Dial
  ─────────────────────────────
  Number picker 1–37. Tap to spin, tap again to brake.
  Result shown in hub for 3s, then returns to idle.

  Display: 240×240 round TFT
  States: IDLE → SPINNING → RESULT → IDLE
*/

#include <M5Dial.h>
#include <math.h>

// ── Wheel order (European layout, 0 replaced with 37) ────────────────────────
static const uint8_t WHEEL_ORDER[] = {
  37,32,15,19,4,21,2,25,17,34,6,27,13,36,11,30,8,23,10,5,
  24,16,33,1,20,14,31,9,22,18,29,7,28,12,35,3,26
};
static const uint8_t WHEEL_SIZE = sizeof(WHEEL_ORDER);

// Colour: 37=green, standard red/black for the rest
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
static const float OUTER_R    = 115.0f;
static const float INNER_R    =  72.0f;
static const float BALL_TRACK =  65.0f;
static const float HUB_R      =  55.0f;

// ── State ─────────────────────────────────────────────────────────────────────
enum State { IDLE, SPINNING, RESULT };
static State state = IDLE;

// Wheel physics
static float wheelAngle = 0.0f;
static float wheelVel   = 0.0f;
static const float FRICTION  = 0.986f;
static const float STOP_VEL  = 0.15f;

// Ball
static float ballAngle  = 0.0f;
static float ballVel    = 0.0f;
static const float BALL_FRICTION = 0.992f;
static const float BALL_DROP_VEL = 1.8f;
static bool  ballDropped = false;

// Result
static uint8_t  resultNumber = 0;
static uint32_t resultTimer  = 0;
static const uint32_t RESULT_SHOW_MS = 3000;

// Spin timeout — always resolve within 5 seconds
static uint32_t spinStart = 0;
static const uint32_t SPIN_MAX_MS = 5000;

// ── Draw a filled arc slice ───────────────────────────────────────────────────
void drawSlice(float startDeg, float endDeg, float IR, float OR, uint32_t color) {
  for (float a = startDeg; a < endDeg - 0.5f; a += 0.5f) {
    float a0 = a * DEG_TO_RAD, a1 = (a + 0.5f) * DEG_TO_RAD;
    float x0i = CX + IR*cosf(a0), y0i = CY + IR*sinf(a0);
    float x1i = CX + IR*cosf(a1), y1i = CY + IR*sinf(a1);
    float x0o = CX + OR*cosf(a0), y0o = CY + OR*sinf(a0);
    float x1o = CX + OR*cosf(a1), y1o = CY + OR*sinf(a1);
    canvas.fillTriangle(x0i,y0i, x0o,y0o, x1o,y1o, color);
    canvas.fillTriangle(x0i,y0i, x1o,y1o, x1i,y1i, color);
  }
}

// ── Draw wheel ────────────────────────────────────────────────────────────────
void drawWheel() {
  float sliceDeg = 360.0f / WHEEL_SIZE;
  for (uint8_t i = 0; i < WHEEL_SIZE; i++) {
    uint8_t num = WHEEL_ORDER[i];
    float startA = wheelAngle - 90.0f + i * sliceDeg;
    float endA   = startA + sliceDeg;

    uint32_t bgCol;
    if (num == 37)       bgCol = 0x00AA00;
    else if (isRed(num)) bgCol = 0xCC2200;
    else                 bgCol = 0x111111;

    drawSlice(startA, endA, INNER_R, OUTER_R, bgCol);

    float divRad = startA * DEG_TO_RAD;
    canvas.drawLine(
      CX + INNER_R*cosf(divRad), CY + INNER_R*sinf(divRad),
      CX + OUTER_R*cosf(divRad), CY + OUTER_R*sinf(divRad),
      0x444444
    );

    float midA = (startA + sliceDeg / 2.0f) * DEG_TO_RAD;
    float tx = CX + (INNER_R + (OUTER_R - INNER_R) * 0.5f) * cosf(midA);
    float ty = CY + (INNER_R + (OUTER_R - INNER_R) * 0.5f) * sinf(midA);
    canvas.setTextSize(1);
    canvas.setTextColor(0xFFFFFF);
    canvas.setTextDatum(middle_center);
    canvas.drawString(String(num), (int)tx, (int)ty);
  }

  canvas.drawCircle(CX, CY, (int)OUTER_R,     0xAA8800);
  canvas.drawCircle(CX, CY, (int)OUTER_R + 1, 0xAA8800);
  canvas.fillCircle(CX, CY, (int)HUB_R, 0x1A1A1A);
  canvas.drawCircle(CX, CY, (int)HUB_R, 0x888888);
}

// ── Draw ball ─────────────────────────────────────────────────────────────────
void drawBall() {
  float r = ballDropped ? (INNER_R + OUTER_R) / 2.0f : BALL_TRACK;
  float a = ballAngle * DEG_TO_RAD;
  int bx = CX + r * cosf(a);
  int by = CY + r * sinf(a);
  canvas.fillCircle(bx, by, 5, 0xFFFFFF);
  canvas.drawCircle(bx, by, 5, 0xBBBBBB);
}

// ── Hub content ───────────────────────────────────────────────────────────────
void drawHubIdle() {
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(1);
  canvas.setTextColor(0xAAAAAA);
  canvas.drawString("TAP TO SPIN", CX, CY);
}

void drawHubSpinning() {
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(1);
  canvas.setTextColor(0xAAAAAA);
  canvas.drawString("SPINNING", CX, CY);
}

void drawHubResult() {
  uint32_t col;
  if      (resultNumber == 37)   col = 0x00DD00;
  else if (isRed(resultNumber))  col = 0xFF4422;
  else                           col = 0xDDDDDD;

  canvas.setTextDatum(middle_center);
  canvas.setTextSize(3);
  canvas.setTextColor(col);
  canvas.drawString(String(resultNumber), CX, CY);
}

// ── Pointer at 12-o'clock ─────────────────────────────────────────────────────
void drawPointer() {
  canvas.fillTriangle(CX - 7, 0, CX + 7, 0, CX, 18, 0xFFEE00);
}

// ── Which number is under the pointer ────────────────────────────────────────
uint8_t numberAtPointer() {
  float sliceDeg = 360.0f / WHEEL_SIZE;
  float normalized = fmodf(360.0f - (wheelAngle - 90.0f) + 360.0f, 360.0f);
  uint8_t idx = (uint8_t)(normalized / sliceDeg) % WHEEL_SIZE;
  return WHEEL_ORDER[idx];
}

// ── Spin ──────────────────────────────────────────────────────────────────────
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
  M5Dial.begin(cfg, false, false);  // encoder=false, buzzer=false
  M5Dial.Display.setBrightness(200);
  canvas.createSprite(W, W);
  randomSeed(analogRead(0));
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
      // After 4s start forcing rapid deceleration so we stop by 5s
      uint32_t elapsed = millis() - spinStart;
      float friction = (elapsed > 4000) ? 0.92f : FRICTION;
      float bFriction = (elapsed > 4000) ? 0.92f : BALL_FRICTION;

      wheelAngle += wheelVel;
      wheelVel   *= friction;
      ballAngle  += ballVel;
      ballVel    *= bFriction;

      if (!ballDropped && fabsf(ballVel) < BALL_DROP_VEL) {
        ballDropped = true;
        float sliceDeg = 360.0f / WHEEL_SIZE;
        ballAngle = roundf(ballAngle / sliceDeg) * sliceDeg;
      }

      if (fabsf(wheelVel) < STOP_VEL || elapsed >= SPIN_MAX_MS) {
        wheelVel     = 0;
        ballVel      = 0;
        resultNumber = numberAtPointer();
        resultTimer  = millis();
        state        = RESULT;
      }
      break;
    }

    case RESULT:
      if (millis() - resultTimer > RESULT_SHOW_MS || tapped) {
        state = IDLE;
      }
      break;
  }

  canvas.fillSprite(0x0A0A0A);
  drawWheel();
  if (state == SPINNING || state == RESULT) drawBall();
  drawPointer();

  if      (state == IDLE)     drawHubIdle();
  else if (state == SPINNING) drawHubSpinning();
  else if (state == RESULT)   drawHubResult();

  canvas.pushSprite(0, 0);
  delay(16);
}
