// ============================================================
//  ESP32 Garage Parking Aid
//  Hardware: GY-530 VL53L0X (I2C) + WS2812B LED strip
//
//  Wiring:
//    VL53L0X  SDA  -> ESP32 GPIO 21
//    VL53L0X  SCL  -> ESP32 GPIO 22
//    VL53L0X  VCC  -> 3.3V
//    VL53L0X  GND  -> GND
//
//    WS2812B  DIN  -> ESP32 GPIO 16  (via 330-470 ohm resistor)
//    WS2812B  5V   -> external 5V supply (NOT ESP32 3.3V pin)
//    WS2812B  GND  -> GND  (common ground with ESP32)
//
//  Libraries needed (install via Arduino Library Manager):
//    - "VL53L0X" by Pololu
//    - "FastLED" by Daniel Garcia
// ============================================================

#include <Wire.h>
#include <VL53L0X.h>
#include <FastLED.h>

// ─────────────────────────────────────────────
//  PIN & STRIP CONFIGURATION
// ─────────────────────────────────────────────
#define LED_PIN        16       // Data pin to WS2812B strip
#define NUM_LEDS       30       // Change to match your actual strip length
#define LED_BRIGHTNESS 40       // 0-255; 40 is comfortable indoors (~16%)

// ─────────────────────────────────────────────
//  DISTANCE THRESHOLDS  (all in millimeters)
//  These are bench-test placeholders.
//  Tune these four values in December on-site.
// ─────────────────────────────────────────────
#define DIST_FAR        1500    // Car enters detection range (bar starts rising)
#define DIST_SWEET_FAR   350    // Sweet spot window opens  (bar turns green)
#define DIST_SWEET_NEAR  200    // Sweet spot window closes (bar turns red)
#define DIST_CRITICAL    100    // Way too close — strip flashes red

// ─────────────────────────────────────────────
//  COLORS
// ─────────────────────────────────────────────
#define COLOR_APPROACH  CRGB(255, 120,   0)   // Amber
#define COLOR_SWEET     CRGB(  0, 200,   0)   // Green
#define COLOR_CLOSE     CRGB(200,   0,   0)   // Red
#define COLOR_OFF       CRGB(  0,   0,   0)   // Off

// ─────────────────────────────────────────────
//  MEDIAN FILTER  (smooths jittery readings)
// ─────────────────────────────────────────────
#define FILTER_SAMPLES  7

uint16_t sampleBuf[FILTER_SAMPLES];
uint8_t  sampleIdx = 0;
bool     bufFull   = false;

// Simple insertion sort on a copy of the buffer
uint16_t medianFilter(uint16_t newVal) {
  sampleBuf[sampleIdx] = newVal;
  sampleIdx = (sampleIdx + 1) % FILTER_SAMPLES;
  if (sampleIdx == 0) bufFull = true;

  uint8_t count = bufFull ? FILTER_SAMPLES : sampleIdx;
  uint16_t sorted[FILTER_SAMPLES];
  memcpy(sorted, sampleBuf, count * sizeof(uint16_t));

  // Insertion sort
  for (uint8_t i = 1; i < count; i++) {
    uint16_t key = sorted[i];
    int8_t j = i - 1;
    while (j >= 0 && sorted[j] > key) {
      sorted[j + 1] = sorted[j];
      j--;
    }
    sorted[j + 1] = key;
  }
  return sorted[count / 2];
}

// ─────────────────────────────────────────────
//  GLOBALS
// ─────────────────────────────────────────────
VL53L0X sensor;
CRGB     leds[NUM_LEDS];

bool     flashState   = false;
uint32_t lastFlash    = 0;
#define  FLASH_INTERVAL 250    // ms between flash toggles

// ─────────────────────────────────────────────
//  SETUP
// ─────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  Serial.println("Parking Aid starting...");

  // LED strip init
  FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(LED_BRIGHTNESS);
  fill_solid(leds, NUM_LEDS, COLOR_OFF);
  FastLED.show();

  // ToF sensor init
  Wire.begin();
  sensor.setTimeout(500);
  if (!sensor.init()) {
    Serial.println("ERROR: VL53L0X not detected! Check wiring.");
    // Blink red slowly to signal hardware fault
    while (true) {
      fill_solid(leds, NUM_LEDS, COLOR_CLOSE);
      FastLED.show();
      delay(500);
      fill_solid(leds, NUM_LEDS, COLOR_OFF);
      FastLED.show();
      delay(500);
    }
  }

  // Faster continuous measurement mode (~50ms/reading)
  sensor.setMeasurementTimingBudget(50000);
  sensor.startContinuous();

  Serial.println("Ready.");
}

// ─────────────────────────────────────────────
//  HELPERS
// ─────────────────────────────────────────────

// Fill the first 'count' LEDs with 'color', rest off
void setBar(int count, CRGB color) {
  for (int i = 0; i < NUM_LEDS; i++) {
    leds[i] = (i < count) ? color : COLOR_OFF;
  }
  FastLED.show();
}

// Fill all LEDs with one color
void setAll(CRGB color) {
  fill_solid(leds, NUM_LEDS, color);
  FastLED.show();
}

// ─────────────────────────────────────────────
//  MAIN LOOP
// ─────────────────────────────────────────────
void loop() {
  // ── Read & filter distance ──
  uint16_t raw = sensor.readRangeContinuousMillimeters();

  if (sensor.timeoutOccurred()) {
    Serial.println("Sensor timeout");
    return;
  }

  uint16_t dist = medianFilter(raw);
  Serial.print("Distance mm: ");
  Serial.println(dist);

  // ── Zone logic ──

  if (dist > DIST_FAR) {
    // ── Zone 1: No car detected — strip off ──
    setAll(COLOR_OFF);

  } else if (dist > DIST_SWEET_FAR) {
    // ── Zone 2: Approaching — rising amber thermometer bar ──
    // Map distance to LED count (far = few LEDs, closer = more LEDs)
    int litCount = map(dist, DIST_FAR, DIST_SWEET_FAR, 1, NUM_LEDS - 1);
    litCount = constrain(litCount, 1, NUM_LEDS - 1);
    setBar(litCount, COLOR_APPROACH);

  } else if (dist >= DIST_SWEET_NEAR) {
    // ── Zone 3: Sweet spot — full bar solid green ──
    setAll(COLOR_SWEET);

  } else if (dist >= DIST_CRITICAL) {
    // ── Zone 4: Too close — full bar solid red ──
    setAll(COLOR_CLOSE);

  } else {
    // ── Zone 5: Critical — full bar flashing red ──
    uint32_t now = millis();
    if (now - lastFlash >= FLASH_INTERVAL) {
      lastFlash  = now;
      flashState = !flashState;
      setAll(flashState ? COLOR_CLOSE : COLOR_OFF);
    }
  }

  delay(30);   // ~33Hz update rate, smooth enough for a car pulling in
}
