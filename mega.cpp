#include <FastLED.h>

//----------------------------------------------------------------------------------------
// 442 Football Park – SPEED (Arduino Mega 2560) – 3 ROUNDS
// Each target has 80 WS2812B pixels on its own data pin (BRG order)
// Score output:
//   score=MM:SS   (5 chars, char#5 is seconds ones digit)
//   ms=########   (milliseconds)
//----------------------------------------------------------------------------------------

#define SERIAL_BAUD_RATE 115200

// Door control
#define DOOR_PIN 21
bool doorOpen = false;
unsigned long doorOpenTime = 0;
#define DOOR_OPEN_MS 8000UL

// Start/Finish + Buzzer
#define START_SENSOR_PIN 22   // ACTIVE LOW
#define MIN_TARGETS_TO_STOP 8 // out of 11

#define BUZZER_PIN 51 // ACTIVE LOW
#define BUZZER_MS 400

// Debounce
#define START_DEBOUNCE_MS 350
#define TARGET_DEBOUNCE_MS 250

// Targets / LEDs
#define NUM_TARGETS 11
#define LEDS_PER_TARGET 80
#define BRIGHTNESS 120

#define SENSOR22_TIMEOUT_MS (5UL * 60UL * 1000UL) // 5 minutes
unsigned long lastSensor22HitMs = 0;

const uint8_t TARGET_SIGNAL_PINS[NUM_TARGETS] = {24, 26, 28, 30, 32, 34,
                                                 36, 38, 40, 42, 44};
const uint8_t TARGET_LED_PINS[NUM_TARGETS] = {25, 27, 29, 31, 33, 35,
                                              37, 39, 41, 43, 45};

// 3 rounds
#define TOTAL_ROUNDS 3

// LED buffers (one WS2812 chain per target pin)
CRGB t0[LEDS_PER_TARGET];
CRGB t1[LEDS_PER_TARGET];
CRGB t2[LEDS_PER_TARGET];
CRGB t3[LEDS_PER_TARGET];
CRGB t4[LEDS_PER_TARGET];
CRGB t5[LEDS_PER_TARGET];
CRGB t6[LEDS_PER_TARGET];
CRGB t7[LEDS_PER_TARGET];
CRGB t8[LEDS_PER_TARGET];
CRGB t9[LEDS_PER_TARGET];
CRGB t10[LEDS_PER_TARGET];

CRGB *TARGET_LEDS[NUM_TARGETS] = {t0, t1, t2, t3, t4, t5, t6, t7, t8, t9, t10};

// Game state
bool gameArmed = false;
bool timerRunning = false;

unsigned long startTimeMs = 0;

// Progress rule (skip allowed): reached target i => all targets 1..i go GREEN
uint8_t highestTargetReached = 0;

// Rounds
uint8_t currentRound = 0;                // 0 = none, 1..3 active
unsigned long roundTimeMs[TOTAL_ROUNDS]; // store 3 times

// Debounce states
bool lastStartState = HIGH;
unsigned long lastStartEdgeMs = 0;

bool lastTargetState[NUM_TARGETS];
unsigned long lastTargetEdgeMs[NUM_TARGETS];

// Buzzer non-blocking
bool buzzerActive = false;
unsigned long buzzerOffAtMs = 0;

//------------------------------------------------------------
// Buzzer (ACTIVE LOW)
//------------------------------------------------------------
static inline void buzzerOn() { digitalWrite(BUZZER_PIN, LOW); }
static inline void buzzerOff() { digitalWrite(BUZZER_PIN, HIGH); }

void buzzerBeepNonBlocking() {
  buzzerOn();
  buzzerActive = true;
  buzzerOffAtMs = millis() + BUZZER_MS;
}

void updateBuzzer() {
  if (buzzerActive && (long)(millis() - buzzerOffAtMs) >= 0) {
    buzzerOff();
    buzzerActive = false;
  }
}

//------------------------------------------------------------
// Time formatting: MM:SS (5 chars)
// Character positions: 1 2 3 4 5
//                      M M : S S
// So character 5 is seconds ones digit
//------------------------------------------------------------
void printScoreMMSS(unsigned long elapsedMs) {
  unsigned long totalSeconds = elapsedMs / 1000UL;
  unsigned long minutes =
      (totalSeconds / 60UL) % 100UL; // 00..99 (keeps 2 digits)
  unsigned long seconds = totalSeconds % 60UL;

  char buf[6]; // "MM:SS" + '\0'
  snprintf(buf, sizeof(buf), "%02lu:%02lu", minutes, seconds);

  Serial.print(F("score="));
  Serial.println(buf);
}

//------------------------------------------------------------
// LEDs
//------------------------------------------------------------
void setTargetColor(uint8_t idx, const CRGB &c) {
  for (int i = 0; i < LEDS_PER_TARGET; i++) {
    TARGET_LEDS[idx][i] = c;
  }
}

void allTargetsColor(const CRGB &c) {
  for (uint8_t i = 0; i < NUM_TARGETS; i++)
    setTargetColor(i, c);
  FastLED.show();
}

void applyColorsFromProgress() {
  for (uint8_t i = 0; i < NUM_TARGETS; i++) {
    if (i < highestTargetReached)
      setTargetColor(i, CRGB::Green);
    else
      setTargetColor(i, CRGB(102, 102, 102));
  }
  FastLED.show();
}

//------------------------------------------------------------
// Round control
//------------------------------------------------------------
void prepareRound(uint8_t roundNumber) {
  highestTargetReached = 0;
  allTargetsColor(CRGB(102, 102, 102));

  Serial.print(F("Round "));
  Serial.println(roundNumber);
}

//------------------------------------------------------------
// Reset/Arm for 3 rounds
//------------------------------------------------------------
void resetGame3Rounds() {
  gameArmed = true;
  timerRunning = false;
  startTimeMs = 0;

  lastSensor22HitMs = millis(); // start timeout immediately

  for (uint8_t i = 0; i < TOTAL_ROUNDS; i++)
    roundTimeMs[i] = 0;

  currentRound = 1;
  prepareRound(currentRound);

  Serial.println(F("Game armed for 3 rounds."));
}

//----------------------------------------------------------------------------------------
// Door Control
//----------------------------------------------------------------------------------------
void openDoorFor10Sec() {
  digitalWrite(DOOR_PIN, HIGH);
  doorOpen = true;
  doorOpenTime = millis();

  Serial.println("Door opened for 10 seconds");
}

//------------------------------------------------------------
// Serial
//------------------------------------------------------------
void handleSerial() {
  if (!Serial.available())
    return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  cmd.toUpperCase();

  if (cmd == "START") {
    resetGame3Rounds();
  } else if (cmd == "OPENDOOR") {
    openDoorFor10Sec();
    Serial.println(F("Door command received."));
  } else if (cmd.length() > 0) {
    Serial.print(F("Unknown command: "));
    Serial.println(cmd);
    Serial.println(F("Use: START"));
  }
}

//------------------------------------------------------------
// Start/Finish sensor (PIN 22, ACTIVE LOW)
//------------------------------------------------------------
void handleStartFinish() {
  bool cur = digitalRead(START_SENSOR_PIN);
  bool fallingEdge = (lastStartState == HIGH && cur == LOW);

  if (fallingEdge) {
    unsigned long now = millis();
    if (now - lastStartEdgeMs >= START_DEBOUNCE_MS) {
      lastStartEdgeMs = now;

      lastSensor22HitMs = now;

      if (!gameArmed || currentRound == 0) {
        // do nothing
      } else if (!timerRunning) {
        // START round
        timerRunning = true;
        startTimeMs = now;
        buzzerBeepNonBlocking();
        applyColorsFromProgress();

        Serial.print(F("Round "));
        Serial.print(currentRound);
        Serial.println(F(" STARTED."));
      } else {
        // STOP round (ANTI-CHEAT)
        if (highestTargetReached < MIN_TARGETS_TO_STOP) {
          Serial.print(F("STOP blocked: reached "));
          Serial.print(highestTargetReached);
          Serial.print(F(" / "));
          Serial.println(MIN_TARGETS_TO_STOP);
        } else {
          timerRunning = false;
          buzzerBeepNonBlocking();

          unsigned long elapsed = now - startTimeMs;
          roundTimeMs[currentRound - 1] = elapsed;

          Serial.print(F("Round "));
          Serial.print(currentRound);
          Serial.println(F(" STOPPED."));

          Serial.print(F("ms="));
          Serial.println(elapsed);

          if (currentRound < TOTAL_ROUNDS) {
            currentRound++;
            prepareRound(currentRound);
          } else {
            gameArmed = false;
            currentRound = 0;
            allTargetsColor(CRGB::Black);
            Serial.println(F("Game finished. Type START to play again."));
          }
        }
      }
    }
  }

  lastStartState = cur;
}

//------------------------------------------------------------
// Targets (ACTIVE LOW) – only count while timerRunning
//------------------------------------------------------------
void handleTargets() {
  if (!timerRunning)
    return;

  unsigned long now = millis();

  for (uint8_t i = 0; i < NUM_TARGETS; i++) {
    bool cur = digitalRead(TARGET_SIGNAL_PINS[i]);
    bool fallingEdge = (lastTargetState[i] == HIGH && cur == LOW);

    if (fallingEdge && (now - lastTargetEdgeMs[i] >= TARGET_DEBOUNCE_MS)) {
      lastTargetEdgeMs[i] = now;

      uint8_t reached = i + 1; // target number 1..11

      if (reached > highestTargetReached) {
        highestTargetReached = reached;
        applyColorsFromProgress();

        Serial.print(F("Reached target: "));
        Serial.println(reached);
      }
    }

    lastTargetState[i] = cur;
  }
}

//------------------------------------------------------------
// Setup / Loop
//------------------------------------------------------------
void setup() {
  Serial.begin(SERIAL_BAUD_RATE);

  // Door control
  pinMode(DOOR_PIN, OUTPUT);
  digitalWrite(DOOR_PIN, LOW);
  // Inputs
  pinMode(START_SENSOR_PIN, INPUT_PULLUP);
  for (uint8_t i = 0; i < NUM_TARGETS; i++) {
    pinMode(TARGET_SIGNAL_PINS[i], INPUT_PULLUP);
    lastTargetState[i] = digitalRead(TARGET_SIGNAL_PINS[i]);
    lastTargetEdgeMs[i] = 0;
  }

  // Buzzer
  pinMode(BUZZER_PIN, OUTPUT);
  buzzerOff();

  // LEDs (one WS2812 chain per target LED pin) - BRG order
  FastLED.addLeds<WS2812B, 25, BRG>(t0, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 27, BRG>(t1, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 29, BRG>(t2, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 31, BRG>(t3, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 33, BRG>(t4, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 35, BRG>(t5, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 37, BRG>(t6, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 39, BRG>(t7, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 41, BRG>(t8, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 43, BRG>(t9, LEDS_PER_TARGET);
  FastLED.addLeds<WS2812B, 45, BRG>(t10, LEDS_PER_TARGET);

  FastLED.setBrightness(BRIGHTNESS);

  // Start with OFF until user types START
  allTargetsColor(CRGB::Black);

  lastStartState = digitalRead(START_SENSOR_PIN);
  lastStartEdgeMs = 0;

  Serial.println(F("SPEED ready (3 rounds). Type START to begin."));
}

void loop() {
  handleSerial();
  updateBuzzer();
  handleStartFinish();

  // END GAME if Sensor 22 not hit for 5 minutes
  if (gameArmed || timerRunning) {
    unsigned long now = millis();

    if (lastSensor22HitMs > 0 &&
        now - lastSensor22HitMs >= SENSOR22_TIMEOUT_MS) {

      // Force end game
      timerRunning = false;
      gameArmed = false;
      currentRound = 0;

      allTargetsColor(CRGB::Black);

      Serial.println(F("GAME ENDED: Sensor 22 timeout (5 minutes)."));
    }
  }

  handleTargets();

  // Auto close door
  if (doorOpen && millis() - doorOpenTime >= DOOR_OPEN_MS) {
    digitalWrite(DOOR_PIN, LOW);
    doorOpen = false;
    Serial.println("Door closed");
  }
}