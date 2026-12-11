// Flappy Bird for an 8x8 SK6812MINI-E matrix on the ESP32-S3-MINI-1 board.
//
// Same hardware as firmware/dino:
//   LED DIN  GPIO5 -> 74AHCT1G125 -> first SK6812, 800 kHz, GRB
//   BOOT     GPIO0, active low (also flaps). Held at reset = download mode.
//   RESET    EN, not a GPIO
//   INPUT    GPIO6, active low, internal pull-up. Also flaps.
//
// Viewer coordinates: x = 0 left, y = 0 top. MIRROR_X defaults on because
// the reverse-mount LEDs are seen from the bottom of the board.

#include <Arduino.h>
#include <FastLED.h>
#include <math.h>
#include <Preferences.h>

#if defined(ARDUINO_ARCH_ESP32)
#include <esp_random.h>
#endif

#ifndef LED_PIN
#define LED_PIN 5
#endif
#ifndef INPUT_BUTTON_PIN
#define INPUT_BUTTON_PIN 6
#endif
#ifndef BOOT_BUTTON_PIN
#define BOOT_BUTTON_PIN 0
#endif

#ifndef MIRROR_X
#define MIRROR_X 1
#endif
#ifndef MIRROR_Y
#define MIRROR_Y 0
#endif
#ifndef SWAP_XY
#define SWAP_XY 0
#endif
#ifndef FIRST_COLUMN_DOWN
#define FIRST_COLUMN_DOWN 1
#endif
#ifndef SERPENTINE
#define SERPENTINE 1
#endif


static const int MATRIX_W = 8;
static const int MATRIX_H = 8;
static const int NUM_LEDS = MATRIX_W * MATRIX_H;
static const int BIRD_X = 1;
static const int GROUND_Y = 7;
static const int GAP_H = 3;
static const float BIRD_START_Y = 3.0f;
static const float GRAVITY = 18.0f;    // px/s^2, +y is down
static const float FLAP_VEL = -7.5f;   // px/s, each tap lifts about 1.5 px
static const float MAX_FALL = 11.0f;
static const uint8_t BRIGHTNESS = 3;
static const uint32_t DEBOUNCE_MS = 25;
static const uint32_t BOOT_HOLD_MS = 300;

CRGB leds[NUM_LEDS];
static const CRGB COL_BIRD(255, 210, 0); //yellow
static const CRGB COL_GROUND(70, 0, 120);   // deep purple
static const CRGB COL_PIPE(139,0,0);     // red
static const CRGB COL_SCORE(100, 180, 255);
static const CRGB COL_RECORD(255, 170, 0);   // gold for the high score
static const uint8_t FLASH_BRIGHTNESS = 8;
// Defined here, before any function, so the Arduino IDE can compile this
// sketch as a single file. A function parameter of this type gets a
// prototype inserted above the struct and then fails to compile.
struct Pipe {
    float x;
    uint8_t gapTop;
    bool live;
    bool scored;
};

static const uint8_t FONT[10][5] = {
    {0b111, 0b101, 0b101, 0b101, 0b111},
    {0b010, 0b110, 0b010, 0b010, 0b111},
    {0b111, 0b001, 0b111, 0b100, 0b111},
    {0b111, 0b001, 0b111, 0b001, 0b111},
    {0b101, 0b101, 0b111, 0b001, 0b001},
    {0b111, 0b100, 0b111, 0b001, 0b111},
    {0b111, 0b100, 0b111, 0b101, 0b111},
    {0b111, 0b001, 0b001, 0b001, 0b001},
    {0b111, 0b101, 0b111, 0b101, 0b111},
    {0b111, 0b101, 0b111, 0b001, 0b111},
};

enum Mode { MODE_TEST, MODE_READY, MODE_PLAY, MODE_FLASH, MODE_SCORE };

struct Button {
    int pin;
    bool rawDown;
    bool stableDown;
    uint32_t changedAt;

    void begin() {
        pinMode(pin, INPUT_PULLUP);
        rawDown = digitalRead(pin) == LOW;
        stableDown = rawDown;
        changedAt = millis();
    }

    void update() {
        bool down = digitalRead(pin) == LOW;
        uint32_t now = millis();
        if (down != rawDown) {
            rawDown = down;
            changedAt = now;
        } else if ((now - changedAt) >= DEBOUNCE_MS) {
            stableDown = rawDown;
        }
    }
};

static Button inputBtn = {INPUT_BUTTON_PIN, false, false, 0};
static Button bootBtn = {BOOT_BUTTON_PIN, false, false, 0};
static bool prevInput = false;
static bool prevBoot = false;

static Mode mode = MODE_READY;
static float birdY = BIRD_START_Y;
static float birdVy = 0.0f;
static int score = 0;
Preferences prefs;
static int highScore = 0;
static bool newRecord = false;
static bool showingHigh = false;   // score screen alternates: your score, then the high score
static Pipe pipes[3];
static uint32_t lastFrame = 0;
static uint32_t flashUntil = 0;
static uint8_t flashesLeft = 0;
static bool flashOn = false;
static float scoreScroll = 0.0f;
static bool restartArmed = false;

static int testX = 0;
static int testY = 0;
static uint32_t testUntil = 0;
static bool testWalking = false;

int xy(int x, int y) {
    if ((unsigned)x >= (unsigned)MATRIX_W || (unsigned)y >= (unsigned)MATRIX_H) {
        return -1;
    }
    int px = SWAP_XY ? y : x;
    int py = SWAP_XY ? x : y;
    if (MIRROR_X) {
        px = MATRIX_W - 1 - px;
    }
    if (MIRROR_Y) {
        py = MATRIX_H - 1 - py;
    }
    const bool odd = (px & 1) != 0;
    const bool down = SERPENTINE ? (FIRST_COLUMN_DOWN ? !odd : odd) : (FIRST_COLUMN_DOWN != 0);
    const int row = down ? py : (MATRIX_H - 1 - py);
    return px * MATRIX_H + row;
}

void plot(int x, int y, const CRGB &color) {
    int i = xy(x, y);
    if (i >= 0 && i < NUM_LEDS) {
        leds[i] = color;
    }
}

void checkMapping() {
    uint8_t seen[NUM_LEDS];
    memset(seen, 0, sizeof seen);
    bool ok = true;
    for (int y = 0; y < MATRIX_H; y++) {
        for (int x = 0; x < MATRIX_W; x++) {
            int i = xy(x, y);
            if (i < 0 || i >= NUM_LEDS || seen[i]) {
                ok = false;
            } else {
                seen[i] = 1;
            }
        }
    }
    Serial.println(ok ? "mapping: 64 unique indices" : "mapping: DUPLICATE index, check flags");
    Serial.printf("viewer (0,0) -> led %d, viewer (7,0) -> led %d\n", xy(0, 0), xy(7, 0));
    Serial.println("defaults: chain index 0 is viewer top-right (MIRROR_X on)");
}

void pollButtons() {
    inputBtn.update();
    bootBtn.update();
}

bool flapEdge() {
    bool in = inputBtn.stableDown;
    bool boot = bootBtn.stableDown;
    bool edge = (in && !prevInput) || (boot && !prevBoot);
    prevInput = in;
    prevBoot = boot;
    return edge;
}

bool anyHeld() {
    return inputBtn.stableDown || bootBtn.stableDown;
}

void syncEdges() {
    prevInput = inputBtn.stableDown;
    prevBoot = bootBtn.stableDown;
}

void clearPipes() {
    for (int i = 0; i < 3; i++) {
        pipes[i].live = false;
        pipes[i].scored = false;
        pipes[i].x = 0;
        pipes[i].gapTop = 0;
    }
}

float scrollSpeed() {
    float s = 2.1f + (float)min(score, 12) * 0.18f;
    if (s > 4.2f) {
        s = 4.2f;
    }
    return s;
}

void resetGame() {
    birdY = BIRD_START_Y;
    birdVy = 0.0f;
    score = 0;
    scoreScroll = 0.0f;
    clearPipes();
    lastFrame = millis();
    mode = MODE_READY;
    syncEdges();
    restartArmed = false;
}

int randomGapTop() {
    // Gap stays in rows 0..6. Row 7 is the ground.
    return (int)random(GROUND_Y - GAP_H + 1);
}

void trySpawn() {
    float rightmost = -100.0f;
    int slot = -1;
    for (int i = 0; i < 3; i++) {
        if (!pipes[i].live) {
            if (slot < 0) {
                slot = i;
            }
        } else if (pipes[i].x > rightmost) {
            rightmost = pipes[i].x;
        }
    }
    if (slot < 0) {
        return;
    }
    float gap = scrollSpeed() > 3.2f ? 5.0f : 6.0f;
    if (rightmost > -50.0f && rightmost > (float)MATRIX_W - gap) {
        return;
    }
    pipes[slot].live = true;
    pipes[slot].scored = false;
    pipes[slot].x = (float)MATRIX_W;
    pipes[slot].gapTop = (uint8_t)randomGapTop();
}

void drawGround() {
    for (int x = 0; x < MATRIX_W; x++) {
        plot(x, GROUND_Y, COL_GROUND);
    }
}

void drawPipe(int index) {
    int px = (int)floorf(pipes[index].x);
    int open = pipes[index].gapTop;
    for (int y = 0; y < GROUND_Y; y++) {
        if (y < open || y >= open + GAP_H) {
            plot(px, y, COL_PIPE);
        }
    }
}

void drawBird() {
    plot(BIRD_X, (int)lroundf(birdY), COL_BIRD);
}

bool hitPipeOrGround() {
    int by = (int)lroundf(birdY);
    if (by >= GROUND_Y || birdY >= (float)GROUND_Y - 0.35f) {
        return true;
    }
    if (by < 0) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        if (!pipes[i].live) {
            continue;
        }
        if ((int)floorf(pipes[i].x) != BIRD_X) {
            continue;
        }
        int open = pipes[i].gapTop;
        if (by < open || by >= open + GAP_H) {
            return true;
        }
    }
    return false;
}

void beginFlash() {
    mode = MODE_FLASH;
    flashesLeft = 6;
    flashOn = true;
    flashUntil = millis() + 90;
}

void enterTest() {
    mode = MODE_TEST;
    testX = 0;
    testY = 0;
    testWalking = false;
    testUntil = millis() + 1600;
    restartArmed = false;
    FastLED.clear(true);
    Serial.println("test: corners then x,y walk. press INPUT or BOOT to play");
    Serial.println("corners together: (0,0) white  (7,0) red  (0,7) green  (7,7) blue");
}

void drawTest() {
    FastLED.clear();
    uint32_t now = millis();
    if (!testWalking) {
        plot(0, 0, CRGB::White);
        plot(7, 0, CRGB::Red);
        plot(0, 7, CRGB::Green);
        plot(7, 7, CRGB::Blue);
        if ((int32_t)(now - testUntil) >= 0) {
            testWalking = true;
            testUntil = now;
            Serial.printf("walk x=%d y=%d -> led[%d]\n", testX, testY, xy(testX, testY));
        }
    } else {
        plot(testX, testY, CRGB::White);
        if ((int32_t)(now - testUntil) >= 200) {
            testX++;
            if (testX >= MATRIX_W) {
                testX = 0;
                testY++;
                if (testY >= MATRIX_H) {
                    testY = 0;
                }
            }
            testUntil = now;
            Serial.printf("walk x=%d y=%d -> led[%d]\n", testX, testY, xy(testX, testY));
        }
    }
    FastLED.show();
}

bool buttonHeldAtBoot() {
    bool held = true;
    uint32_t start = millis();
    while ((millis() - start) < BOOT_HOLD_MS) {
        if (digitalRead(INPUT_BUTTON_PIN) != LOW) {
            held = false;
            break;
        }
        delay(10);
    }
    return held;
}

// Scrolls one number across the matrix. Returns true when it has scrolled fully off.
bool drawScoreDigits(int shown, bool gold, float dt) {
    int digits[6];
    int n = 0;
    int value = shown;
    if (value < 0) {
        value = 0;
    }
    if (value > 999999) {
        value = 999999;
    }
    if (value == 0) {
        digits[0] = 0;
        n = 1;
    } else {
        int tmp[6];
        int t = 0;
        while (value > 0 && t < 6) {
            tmp[t++] = value % 10;
            value /= 10;
        }
        while (t > 0) {
            digits[n++] = tmp[--t];
        }
    }
    int textW = n * 4;
    int origin = MATRIX_W - (int)floorf(scoreScroll);
    for (int d = 0; d < n; d++) {
        int gx = origin + d * 4;
        const uint8_t *glyph = FONT[digits[d]];
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 3; c++) {
                if (glyph[r] & (1 << (2 - c))) {
                    plot(gx + c, 1 + r, gold ? COL_RECORD : COL_SCORE);
                }
            }
        }
    }
    scoreScroll += 7.0f * dt;
    if (scoreScroll > (float)(textW + MATRIX_W)) {
        scoreScroll = 0.0f;
        return true;
    }
    return false;
}

void setup() {
    Serial.begin(115200);
    inputBtn.begin();
    bootBtn.begin();

    FastLED.addLeds<SK6812, LED_PIN, GRB>(leds, NUM_LEDS);
    FastLED.setBrightness(BRIGHTNESS);
    FastLED.setMaxPowerInVoltsAndMilliamps(5, 500);
    FastLED.clear(true);

    prefs.begin("flappy", false);
    highScore = prefs.getInt("high", 0);
    Serial.printf("high score %d\n", highScore);

#if defined(ARDUINO_ARCH_ESP32)
    randomSeed(esp_random());
#else
    randomSeed(micros());
#endif

    Serial.println("flappy 8x8  ESP32-S3");
    Serial.printf("LED GPIO%d  INPUT GPIO%d  BOOT GPIO%d\n", LED_PIN, INPUT_BUTTON_PIN,
                  BOOT_BUTTON_PIN);
    Serial.printf("mirrorX=%d mirrorY=%d swapXY=%d firstColumnDown=%d serpentine=%d\n",
                  MIRROR_X, MIRROR_Y, SWAP_XY, FIRST_COLUMN_DOWN, SERPENTINE);
    checkMapping();
    Serial.println("serial: send t to enter the pixel walk");

    if (buttonHeldAtBoot()) {
        Serial.println("INPUT held at boot -> test mode");
        enterTest();
    } else {
        resetGame();
    }
    syncEdges();
}

void loop() {
    pollButtons();

    if (Serial.available()) {
        char c = (char)Serial.read();
        if (c == 't' || c == 'T') {
            enterTest();
            syncEdges();
        }
    }

    uint32_t now = millis();
    float dt = (now - lastFrame) / 1000.0f;
    if (dt < 0.0f) {
        dt = 0.0f;
    }
    if (dt > 0.05f) {
        dt = 0.05f;
    }
    lastFrame = now;

    if (mode == MODE_TEST) {
        drawTest();
        if (!anyHeld()) {
            restartArmed = true;
        }
        if (restartArmed && flapEdge()) {
            resetGame();
        }
        return;
    }

    if (mode == MODE_READY) {
        birdY = BIRD_START_Y + ((now / 220) % 2 ? 0.0f : 0.6f);
        FastLED.clear();
        drawGround();
        drawBird();
        FastLED.show();
        if (flapEdge()) {
            birdY = BIRD_START_Y;
            birdVy = FLAP_VEL;
            mode = MODE_PLAY;
            trySpawn();
        }
        return;
    }

    if (mode == MODE_PLAY) {
        if (flapEdge()) {
            birdVy = FLAP_VEL;
        }
        birdVy += GRAVITY * dt;
        if (birdVy > MAX_FALL) {
            birdVy = MAX_FALL;
        }
        birdY += birdVy * dt;
        if (birdY < 0.0f) {
            birdY = 0.0f;
            if (birdVy < 0.0f) {
                birdVy = 0.0f;
            }
        }

        float speed = scrollSpeed();
        for (int i = 0; i < 3; i++) {
            if (!pipes[i].live) {
                continue;
            }
            pipes[i].x -= speed * dt;
            if (!pipes[i].scored && pipes[i].x + 1.0f < (float)BIRD_X) {
                pipes[i].scored = true;
                score++;
            }
            if (pipes[i].x < -1.0f) {
                pipes[i].live = false;
            }
        }
        trySpawn();

        FastLED.clear();
        for (int i = 0; i < 3; i++) {
            if (pipes[i].live) {
                drawPipe(i);
            }
        }
        drawGround();
        drawBird();
        FastLED.show();
        if (hitPipeOrGround()) {
            newRecord = score > highScore;
            if (newRecord) {
                highScore = score;
                prefs.putInt("high", highScore);
            }
            Serial.printf("score %d  high %d\n", score, highScore);
            beginFlash();
        }
        return;
    }

    if (mode == MODE_FLASH) {
        if ((int32_t)(now - flashUntil) >= 0) {
            flashOn = !flashOn;
            if (flashesLeft > 0) {
                flashesLeft--;
            }
            flashUntil = now + 90;
            if (flashesLeft == 0 && !flashOn) {
                mode = MODE_SCORE;
                scoreScroll = 0.0f;
                showingHigh = false;
                restartArmed = false;
            }
        }
        if (flashOn) {
            FastLED.setBrightness(FLASH_BRIGHTNESS);
            fill_solid(leds, NUM_LEDS, CRGB::White);
        } else {
            FastLED.setBrightness(BRIGHTNESS);
            FastLED.clear();
        }
        FastLED.show();
        flapEdge();
        return;
    }

    if (!anyHeld()) {
        restartArmed = true;
    }
    FastLED.clear();
    drawGround();
    // Your score scrolls in blue (gold if it is a new record), then the high score in gold.
    bool done = showingHigh ? drawScoreDigits(highScore, true, dt)
                            : drawScoreDigits(score, newRecord, dt);
    if (done) {
        showingHigh = !showingHigh;
    }
    FastLED.show();
    if (restartArmed && flapEdge()) {
        resetGame();
    }
}
