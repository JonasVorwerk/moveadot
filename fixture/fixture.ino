/*
 * Fixture - ESP-NOW LED Fixture
 * Jonas Vorwerk 2026
 *
 * Supports:
 *   DEVICE_NANOCIRCLE  →  ESP8266 + WS2812  (60 LEDs)          Data: GPIO 12
 *   DEVICE_CIRCLE      →  ESP8266 + APA102  (300 LEDs)         Data: GPIO 14 | Clock: GPIO 12
 *   DEVICE_CIRCLE_180  →  ESP8266 + APA102  (180 LEDs)         Data: GPIO 14 | Clock: GPIO 12
 *   DEVICE_PAINTING    →  ESP8266 + UCS2903 (ROWS×COLS matrix) Data: GPIO 14
 *   DEVICE_LINE_NICO   →  ESP8266 + APA102  (335 LEDs)         Data: GPIO D7 | Clock: GPIO D8
 *
 * Optional ENCODER (rotary encoder + integrated push-button):
 *   ESP8266 Huzzah: ENCODER_PIN1=12, ENCODER_PIN2=13, ENCODER_BUTTON_PIN=2
 *   ESP32 Huzzah:   ENCODER_PIN1=33, ENCODER_PIN2=15, ENCODER_BUTTON_PIN=14
 *   Rotate      → adjust brightness
 *   Short press → next preset
 *   Long press  → power off
 *   Note: pins may collide with a device's DATA_PIN/CLOCK_PIN — check before enabling.
 *
 * Circle/NanoCircle modes:
 *   0  - Move a dot       (speed = speed,         fadeout = trail,         fx = hue spread)
 *   1  - Solid color      (                                                fx = hue drift speed)
 *   2  - Confetti         (speed = spawn rate,    fadeout = fade depth,    fx = hue jitter)
 *   3  - Noise flow       (speed = flow speed,    fadeout = blob size,     fx = hue shift)
 *   4  - Noise flow hue   (speed = flow speed,    fadeout = blob size,     fx = drift speed)
 *   5  - Half circle      (speed = direction,     fadeout = blend edge,    fx = hue offset)
 *   6  - Wave             (speed = BPM,           fadeout = wave width,    fx = hue rotation)
 *   7  - Color wipe       (speed = wipe speed,    fadeout = blend width,   fx = hue distance)
 *   8  - Palette rotate   (speed = direction,                              fx = color span)
 *   9  - Candle           (speed = flicker rate,  fadeout = flicker depth, fx = hue warmth)
 *   10 - Breathing        (speed = breath rate,                            fx = hue shift)
 *   11 - Northern lights  (speed = drift speed,   fadeout = dark patches,  fx = band amplitude)
 *   12 - Sparkle burst    (speed = focal speed,   fadeout = cluster width, fx = hue variation)
 *   13 - Lava lamp        (speed = blob speed,    fadeout = blob size,     fx = hue spread)
 *   14 - Clouds           (speed = move speed,    fadeout = cloud length,  fx = hue spread)
 *   15 - Segments         (speed = move speed,    fadeout = seg length,    fx = hue spread)
 *   16 - Confetti 2       (speed = spawn rate,    fadeout = fade depth,    fx = sat variation)
 *   17 - Eclipse          (speed = dot speed,      fadeout = trail,         fx = frequency)
 *   18 - One Part         (speed = part width,     fadeout = edge curve,    fx = part position)
 *
 * Painting modes (also controllable via button on GPIO15):
 *   0  - Solid color
 *   1  - Confetti          (speed = spawn rate,    fadeout = fade depth)
 *   2  - Noise flow        (2D Perlin, fixed hue)
 *   9  - Confetti 2        (same as confetti, same hue, sat varies per spark)
 *   3  - Noise flow hue    (2D Perlin, drifting hue)
 *   4  - Weirdo            (autonomous color/effect changes)
 *   5  - Wave 1            (sine scanner per column)
 *   6  - Wave 2            (sawtooth scanner per row)
 *   7  - Wave 3            (individual LED oscillation)
 *   8  - Wave 4            (row pulse, each row breathes at its own rate)
 */

// ============================================================
// DEVICE SELECTION — uncomment ONE:
// ============================================================
// #define DEVICE_NANOCIRCLE
// #define DEVICE_CIRCLE
// #define DEVICE_CIRCLE_180
//#define DEVICE_LINE
#define DEVICE_LINE_NICO
// #define DEVICE_PAINTING
// ============================================================

// Uncomment to wipe EEPROM and boot with defaults (re-comment and reflash after!)
// #define EEPROM_RESET

// Uncomment if this board has a rotary encoder (with integrated push-button)
// for local brightness/preset/power control.
// On the ESP8266 Huzzah: ENCODER_PIN1=0, ENCODER_PIN2=15, ENCODER_BUTTON_PIN=2
//#define ENCODER

// ---------- INCLUDES ----------
#ifdef ESP8266
  #include <ESP8266WiFi.h>
  #include <espnow.h>
#else
  #include <WiFi.h>
  #include <esp_now.h>
#endif
// FastLED version note: 3.10.4 causes a silent hang inside
// FastLED.addLeds<...>() on ESP8266 (Feather HUZZAH), no exception/stack
// trace — just a bare "wdt reset" right after that call, with nothing
// printed past it. 3.9.20 and 3.10.3 are both confirmed working. If you
// hit a boot-loop with no other clues, check the installed FastLED
// version first before suspecting anything else.
#include "FastLED.h"
#include <EEPROM.h>
#if defined(DEVICE_PAINTING) || defined(ENCODER)
  #include <OneButton.h>
#endif
#ifdef ENCODER
  #include <ESP32Encoder.h>
#endif

// ---------- DEVICE CONFIG ----------
#ifdef DEVICE_NANOCIRCLE
  #define DEVICE_NAME  "NanoCircle"
  #define NUM_LEDS     60
  #define MAX_MODE     18
#elif defined(DEVICE_CIRCLE)
  #define DEVICE_NAME  "Circle"
  #define NUM_LEDS     300
  #define DATA_PIN     14
  #define CLOCK_PIN    12
  // #define DATA_PIN     13
  // #define CLOCK_PIN    12
  #define MAX_MODE     18
#elif defined(DEVICE_CIRCLE_180)
  #define DEVICE_NAME  "CircleSmall"
  #define NUM_LEDS     180
  #define DATA_PIN     14
  #define CLOCK_PIN    12
  #define MAX_MODE     18
#elif defined(DEVICE_LINE)
  #define DEVICE_NAME  "Line"
  #define NUM_LEDS     335
  #define DATA_PIN     D7
  #define CLOCK_PIN    D8
  #define MAX_MODE     18
#elif defined(DEVICE_LINE_NICO)
  #define DEVICE_NAME  "Line Nico"
  #define NUM_LEDS     335
  #define DATA_PIN     D7
  #define CLOCK_PIN    D8
  #define MAX_MODE     4   // Restricted mode set — see modeNames below
#elif defined(DEVICE_PAINTING)
  #define DEVICE_NAME  "Painting"
  #define ROWS         14
  #define COLS         7
  #define NUM_LEDS     (ROWS * COLS)
  #define SERPENTINE   1
  #define DATA_PIN     14
  #define BUTTON_PIN   15
  #define MAX_MODE     9
#else
  #error "No device selected — uncomment one DEVICE_ define above"
#endif

#define EEPROM_MAGIC      0xAC
#define EEPROM_ADDR_MAGIC 0
#define EEPROM_ADDR_DATA  1

#define BRIGHTNESS         255
#define FRAMES_PER_SECOND  30

// ---------- ENCODER CONFIG ----------
#ifdef ENCODER
  #define ENCODER_PIN1       33
  #define ENCODER_PIN2       15
  #define ENCODER_BUTTON_PIN 14
  #define ENCODER_STEP       8   // brightness change per detent
#endif

// Deferred EEPROM write — set in callbacks, flushed in loop()
static bool           eepromPending     = false;
static unsigned long  eepromPendingTime = 0;

CRGB leds[NUM_LEDS];

#ifdef DEVICE_PAINTING
OneButton btn(BUTTON_PIN, false, false);
#endif

#ifdef ENCODER
ESP32Encoder rotaryEncoder;
OneButton encoderBtn(ENCODER_BUTTON_PIN, true, true);
int64_t   encoderLastPos        = 0;
uint8_t   presetIndex            = 0;
bool      encoderEepromPending  = false;
unsigned long encoderLastChange = 0;
#endif

// ---------- CURRENT STATE ----------
uint8_t hue     = 30;
uint8_t sat     = 200;
uint8_t val     = 200;
bool    power   = true;
#ifdef DEVICE_PAINTING
int     mode    = 3;   // Default: noise hue
#elif defined(DEVICE_LINE_NICO)
int     mode    = 0;   // Default: solid color
#else
int     mode    = 0;   // Default: move a dot
#endif
uint8_t speed   = 128;
uint8_t fadeout = 10;
uint8_t fx      = 128;

// ---------- MODE NAMES SEND STATE ----------
bool          pendingSendModeNames    = false;
uint8_t       pendingModeNamesMac[6];
int           pendingModeNamesIdx     = 0;
unsigned long previousMillisModeNames = 0;

// ---------- SHARED ANIMATION STATE ----------
uint16_t      noiseZ                 = 0;
uint8_t       driftHue               = 0;
unsigned long previousMillisHue      = 0;
unsigned long previousMillisConfetti = 0;

// ---------- DEVICE-SPECIFIC STATE ----------
#ifdef DEVICE_PAINTING

uint16_t      noiseScale         = 20;
unsigned long previousMillisWeirdo = 0;
unsigned long previousMillisStep   = 0;
uint8_t       weirdoHue            = 20;
uint8_t       weirdoSat            = 125;
uint8_t       weirdoFadeout        = 50;
uint8_t       weirdoI              = 0;
bool          weirdoDirection      = true;

#else  // circle devices

float    halfCircleOffset    = 0.0f;
int      wipePos             = 0;
bool     wipeReverse         = false;
unsigned long previousMillisWipe = 0;
float    paletteOffset       = 0.0f;
uint16_t candleZ             = 0;
float    breathPhase         = 0.0f;
uint16_t northernZ           = 0;
float    northernHueShift    = 0.0f;
float    burstPos            = 0.0f;
uint8_t  sparkleBri[NUM_LEDS];

#define NUM_DOTS              5
#define MAX_DOT_AGE           500
#define SPEED_DOTS_DIFFERENCE 50
#define HUE_SPREAD            8
#define SAT_SPREAD            200
#define VAL_SPREAD            40

float   pos_dot[NUM_DOTS];
float   spd_dot[NUM_DOTS];
int     age_dot[NUM_DOTS];
int8_t  hue_offset[NUM_DOTS];
uint8_t sat_reduction[NUM_DOTS];
uint8_t val_reduction[NUM_DOTS];
bool    dotsInitialized = false;

#define NUM_BLOBS 4
float  blobPos[NUM_BLOBS];
float  blobSpd[NUM_BLOBS];
int8_t blobHueOff[NUM_BLOBS];
bool   blobsInitialized = false;

// Eclipse state (mode 17)
// 0=normal, 1=fading to blue, 2=holding blue, 3=fading back
uint8_t       eclipseState   = 0;
float         eclipseCurHue  = 0.0f;
unsigned long eclipseNext    = 0;     // millis() when to start next event
unsigned long eclipseStateMs = 0;     // millis() when current state began

#define NUM_CLOUDS 4
float   cloudPos[NUM_CLOUDS];
float   cloudSpd[NUM_CLOUDS];
uint8_t cloudHue[NUM_CLOUDS];
bool    cloudsInitialized = false;

#endif // device-specific state

// ---------- PRESETS ----------
#define MAX_PRESETS 8

struct LampPreset {
  char    name[12];
  uint8_t h, s, v;
  bool    power;
  uint8_t mode;
  uint8_t speed;
  uint8_t fadeout;
  uint8_t fx;
};

typedef struct {
  bool       isPresetPacket;
  uint8_t    count;
  LampPreset slots[MAX_PRESETS];
} preset_packet;

#ifdef DEVICE_NANOCIRCLE
static const LampPreset lampPresets[MAX_PRESETS] = {
  { "Eclipse",  40, 216, 255, true, 17,  56,   5, 0 },
  { "Circle",   40, 216, 255, true,  0,  56,   5, 0 },
  { "Dimmed",   43, 191, 101, true,  0,  98,   0, 0 },
  { "Gold",     63, 131, 255, true,  2, 251,  15, 0 },
  { "Flow",     52, 116, 255, true,  3, 255, 255, 128 },
  { "Pastel",   84, 131, 255, true,  5,   0, 255, 128 },
  { "Split",   159, 171, 255, true,  5,  29,   0, 128 },
  { "Clouds",  168,  80, 255, true, 14, 185, 255, 128 },
};
#elif defined(DEVICE_CIRCLE) || defined(DEVICE_CIRCLE_180) || defined(DEVICE_LINE)
static const LampPreset lampPresets[MAX_PRESETS] = {
  { "Eclipse",  40, 216, 255, true, 17,  56,   5, 0 },
  { "Circle",   40, 216, 255, true,  0,  56,   5, 0 },
  { "Dimmed",   43, 191, 101, true,  0,  98,   0, 0 },
  { "Gold",     63, 131, 255, true,  2, 251,  15, 0 },
  { "Confetti", 40, 120, 130, true, 16, 190,   5,  50 },  // Confetti 2: ~6.5 sparks/s, ~80 s spark life, one hue + slight sat variation
  { "Pastel",   84, 131, 255, true,  5,   0, 255, 128 },
  { "Split",   159, 171, 255, true,  5,  29,   0, 128 },
  { "Clouds",  168,  80, 255, true, 14, 185, 255, 128 },
};
#elif defined(DEVICE_LINE_NICO)
// Local mode numbering for this device's restricted mode set:
// 0 = Solid Color | 1 = Confetti | 2 = Noise Flow | 3 = Segments | 4 = One Part
// Monochrome fixture — sat is always 0 so every preset is a shade/pattern of white.
static const LampPreset lampPresets[MAX_PRESETS] = {
  { "Solid",     0, 0, 255, true, 0,   0,   0,   0 },
  { "Dimmed",    0, 0, 101, true, 0,   0,   0,   0 },
  { "Confetti",  0, 0, 255, true, 1, 140,  40,   0 },
  { "Sparkle",   0, 0, 255, true, 1, 250, 200,   0 },
  { "OnePart",   0, 0, 255, true, 4,  40,   0, 128 },
  { "SoftPart",  0, 0, 255, true, 4, 120, 220, 128 },
  { "WidePart",  0, 0, 255, true, 4, 200,   0, 128 },
  { "Edge",      0, 0, 255, true, 4,  60, 255,   0 },
};
#elif defined(DEVICE_PAINTING)
static const LampPreset lampPresets[MAX_PRESETS] = {
  { "Weirdo",   18, 180, 255, true, 4, 128,  10, 128 },
  { "Daylight",150,  80, 255, true, 0, 128,  10, 128 },
  { "Sunset",   15, 255, 200, true, 0, 128,  10, 128 },
  { "Weirdo",   80, 200, 200, true, 4, 128,  50, 128 },
  { "Noise",    30, 200, 200, true, 3, 100,  20, 128 },
  { "Wave",    170, 255, 220, true, 5, 150,  20, 128 },
  { "Night",    20, 220,  50, true, 0, 128,  10, 128 },
  { "Confetti", 80, 255, 255, true, 1, 180,  80, 128 },
};
#endif

// ---------- MODE NAMES ----------
#define MAX_MODE_NAME_LEN 16

typedef struct {
  bool    isModeNamePacket;
  uint8_t modeIndex;
  uint8_t totalModes;
  char    name[MAX_MODE_NAME_LEN];
} mode_name_packet;

#ifdef DEVICE_PAINTING
static const char* modeNames[] = {
  "Solid Color",
  "Confetti",
  "Noise Flow",
  "Noise Hue",
  "Weirdo",
  "Wave 1",
  "Wave 2",
  "Wave 3",
  "Wave 4",
  "Confetti 2",
};
#elif defined(DEVICE_LINE_NICO)
static const char* modeNames[] = {
  "Solid Color",
  "Confetti",
  "Noise Flow",
  "Segments",
  "One Part",
};
#else
static const char* modeNames[] = {
  "Move a Dot",
  "Solid Color",
  "Confetti",
  "Noise Flow",
  "Noise Hue",
  "Half Circle",
  "Wave",
  "Color Wipe",
  "Palette",
  "Candle",
  "Breathing",
  "Northern Lights",
  "Sparkle Burst",
  "Lava Lamp",
  "Clouds",
  "Segments",
  "Confetti 2",
  "Eclipse",
  "One Part",
};
#endif

// ---------- ESP-NOW MESSAGE STRUCT ----------
// LIGHT_PROTOCOL_MAGIC identifies a packet as belonging to this
// remote/fixture pair specifically — checked first, before anything else
// in a received packet is trusted (see onDataRecv() below). ESP-NOW has
// no built-in isolation between unrelated projects sharing a channel; an
// unrelated device's broadcast would need to coincidentally match this
// exact 4-byte value to be accepted at all, which is astronomically
// unlikely. Must match the identical #define in remote.ino exactly — it's
// duplicated rather than shared via a header because these two sketches
// don't share one. Change this (in both files, together) only if it's
// ever suspected of colliding with something else.
#define LIGHT_PROTOCOL_MAGIC 0x4C495431

typedef struct struct_message {
  uint32_t magic;    // LIGHT_PROTOCOL_MAGIC — see above
  uint8_t h;
  uint8_t s;
  uint8_t v;
  bool    power;
  int     mode;
  uint8_t speed;
  uint8_t fadeout;
  uint8_t fx;               // Effect parameter (0-255)
  bool    requestState;     // If true: reply with current state, don't apply changes
  bool    isDiscovery;      // If true: discovery broadcast — reply with device name
  char    deviceName[16];   // Device name sent in discovery reply
  int     maxMode;          // Max mode index, sent by lamp during discovery
  bool    requestPresets;   // If true: reply with preset list
  bool    requestModeNames; // If true: reply with mode names list
} struct_message;

struct_message incomingData;

// ---------- PEER HELPER ----------
// Abstracts the different add-peer APIs between ESP8266 and ESP32.
void addPeerIfNeeded(const uint8_t *mac) {
#ifdef ESP8266
  esp_now_add_peer((uint8_t*)mac, ESP_NOW_ROLE_COMBO, 1, NULL, 0);
#else
  if (!esp_now_is_peer_exist(mac)) {
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, mac, 6);
    peerInfo.channel = 0;
    peerInfo.encrypt = false;
    esp_now_add_peer(&peerInfo);
  }
#endif
}

// ---------- ESP-NOW CALLBACK ----------
#ifdef ESP8266
void onDataRecv(uint8_t *mac, uint8_t *incomingDataBytes, uint8_t len) {
#else
void onDataRecv(const esp_now_recv_info_t *recv_info, const uint8_t *incomingDataBytes, int len) {
  const uint8_t *mac = recv_info->src_addr;
#endif
  // Guard against a shorter packet from something else entirely (ESP-NOW
  // has no built-in isolation between unrelated projects sharing a
  // channel — this was previously missing here, unlike remote.ino's own
  // OnDataRecvFromLight(), which already checks this). Without it, a
  // shorter foreign packet gets copied into incomingData anyway, reading
  // past the real received bytes into whatever follows in memory and
  // applying that as if it were valid hue/sat/val/power/mode — this is
  // what let an unrelated ESP-NOW device's broadcasts (a separate M5Stack-
  // based sound/LED installation, not this lamp's remote) change this
  // fixture's state.
  if (len < (int)sizeof(incomingData)) return;
  memcpy(&incomingData, incomingDataBytes, sizeof(incomingData));

  // Belt-and-suspenders alongside the length check above: reject anything
  // that isn't actually from this remote/fixture protocol, even if it
  // happened to be the right size by coincidence. See LIGHT_PROTOCOL_MAGIC
  // above.
  if (incomingData.magic != LIGHT_PROTOCOL_MAGIC) return;

  if (incomingData.isDiscovery) {
    struct_message response = {};
    response.magic = LIGHT_PROTOCOL_MAGIC;
    response.isDiscovery = true;
    strncpy(response.deviceName, DEVICE_NAME, sizeof(response.deviceName) - 1);
    response.maxMode = MAX_MODE;
    addPeerIfNeeded(mac);
    esp_now_send(mac, (uint8_t*)&response, sizeof(response));
    Serial.println("Discovery — sending name to remote");
    return;
  }

  if (incomingData.requestState) {
    struct_message response = {};
    response.magic        = LIGHT_PROTOCOL_MAGIC;
    response.h            = hue;
    response.s            = sat;
    response.v            = val;
    response.power        = power;
    response.mode         = mode;
    response.speed        = speed;
    response.fadeout      = fadeout;
    response.fx           = fx;
    response.requestState = false;
    addPeerIfNeeded(mac);
    esp_now_send(mac, (uint8_t*)&response, sizeof(response));
    Serial.println("State request — sending state to remote");
    return;
  }

  if (incomingData.requestPresets) {
    preset_packet pp = {};
    pp.isPresetPacket = true;
    pp.count = MAX_PRESETS;
    for (int i = 0; i < MAX_PRESETS; i++) pp.slots[i] = lampPresets[i];
    addPeerIfNeeded(mac);
    esp_now_send(mac, (uint8_t*)&pp, sizeof(pp));
    Serial.println("Preset request — sending presets to remote");
    return;
  }

  if (incomingData.requestModeNames) {
    addPeerIfNeeded(mac);
    memcpy(pendingModeNamesMac, mac, 6);
    pendingModeNamesIdx  = 0;
    pendingSendModeNames = true;
    return;
  }

  hue      = incomingData.h;
  driftHue = hue;  // sync noise hue drift to the chosen hue
  sat      = incomingData.s;
  val      = incomingData.v;
  power    = incomingData.power;
  mode     = incomingData.mode;
  speed    = incomingData.speed;
  fadeout  = incomingData.fadeout;
  fx       = incomingData.fx;

  eepromPending     = true;
  eepromPendingTime = millis();

  Serial.printf("ESP-NOW -> H:%d S:%d V:%d Power:%d Mode:%d Speed:%d Fade:%d Fx:%d\n",
                hue, sat, val, power, mode, speed, fadeout, fx);
}

// ---------- BUTTON HANDLER (painting only) ----------
#ifdef DEVICE_PAINTING
void handleButtonClick() {
  mode = (mode + 1) % (MAX_MODE + 1);
  incomingData.mode = mode;
  eepromPending     = true;
  eepromPendingTime = millis();
  Serial.print("Button: mode -> ");
  Serial.println(mode);
}
#endif

// ---------- ENCODER BUTTON HANDLERS ----------
#ifdef ENCODER
// Short press: apply the next preset
void handleEncoderClick() {
  const LampPreset &p = lampPresets[presetIndex];
  hue      = p.h;
  sat      = p.s;
  val      = p.v;
  power    = p.power;
  mode     = p.mode;
  speed    = p.speed;
  fadeout  = p.fadeout;
  fx       = p.fx;
  driftHue = hue;

  incomingData.h       = hue;
  incomingData.s       = sat;
  incomingData.v       = val;
  incomingData.power   = power;
  incomingData.mode    = mode;
  incomingData.speed   = speed;
  incomingData.fadeout = fadeout;
  incomingData.fx      = fx;
  eepromPending     = true;
  eepromPendingTime = millis();

  Serial.print("Encoder: preset -> ");
  Serial.println(p.name);

  presetIndex = (presetIndex + 1) % MAX_PRESETS;
}

// Long press: power off
void handleEncoderLongPress() {
  power = false;
  incomingData.power = power;
  eepromPending     = true;
  eepromPendingTime = millis();
  Serial.println("Encoder: power off");
}
#endif

// ---------- SETUP ----------
void setup() {
#ifndef ESP8266
  delay(300);  // Give USB-serial time to attach on ESP32 (kept short — the remote's
               // discovery broadcast only waits ~500ms, and this delay runs before
               // WiFi/ESP-NOW init, so a long delay here can make the fixture miss it)
#endif
  Serial.begin(115200);
  Serial.printf("%s booting...\n", DEVICE_NAME);

  // incomingData doubles as the "current live state" staging struct for
  // locally-triggered changes (button/encoder handlers below write
  // straight into its fields), not just received ESP-NOW packets — set
  // this once, unconditionally, so any save that happens before this
  // unit's first valid ESP-NOW packet still gets tagged correctly.
  // Overwritten with whatever was actually saved if the EEPROM restore
  // below succeeds (which will be this same value, from a previous valid
  // save) — this is just the baseline for every other case.
  incomingData.magic = LIGHT_PROTOCOL_MAGIC;

  EEPROM.begin(1 + sizeof(struct_message));

#ifdef EEPROM_RESET
  EEPROM.write(EEPROM_ADDR_MAGIC, 0x00);
  EEPROM.commit();
  Serial.println("EEPROM reset — using defaults. Re-comment EEPROM_RESET and reflash!");
#else
  if (EEPROM.read(EEPROM_ADDR_MAGIC) == EEPROM_MAGIC) {
    EEPROM.get(EEPROM_ADDR_DATA, incomingData);
    // Reject data saved by firmware from before struct_message had the
    // `magic` field — EEPROM.get() doesn't know the struct grew, so it
    // reads the old (4-bytes-shorter) saved blob at the new, larger
    // struct's offsets, and every field ends up holding whatever the next
    // field over used to hold. `mode` in particular then gets a garbage
    // value used elsewhere as an array/effect index, which is what
    // actually caused the crash-on-boot loop, not just wrong colors.
    // EEPROM_MAGIC (the 1-byte "is anything saved at all" flag) alone
    // can't tell old-format data from new — only the struct's own new
    // magic field can now that it's part of what gets saved.
    if (incomingData.magic == LIGHT_PROTOCOL_MAGIC) {
      hue     = incomingData.h;
      sat     = incomingData.s;
      val     = incomingData.v;
      power   = incomingData.power;
      mode    = incomingData.mode;
      speed   = incomingData.speed;
      fadeout = incomingData.fadeout;
      fx      = incomingData.fx;
      Serial.println("Settings restored from EEPROM.");
    } else {
      // EEPROM.get() above already overwrote incomingData with the
      // old-format garbage — reset it to a clean, correctly-tagged state
      // rather than leaving stray fields (h/s/v/mode/etc., everything
      // except the magic check itself already caught) full of leftover
      // noise. Anything reading incomingData directly later (the local
      // button/encoder handlers write individual fields into it, not the
      // whole struct) would otherwise still see that garbage in the
      // fields they don't touch.
      incomingData = {};
      incomingData.magic = LIGHT_PROTOCOL_MAGIC;
      Serial.println("Saved settings are from an older firmware layout — using defaults instead of risking garbage values.");
    }
  } else {
    Serial.println("No saved settings — using defaults.");
  }
#endif

  WiFi.mode(WIFI_STA);
#ifndef ESP8266
  WiFi.disconnect();  // flush any remembered AP — required for reliable ESP-NOW on ESP32
#endif
  Serial.print("MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != 0) {
    Serial.println("Error initializing ESP-NOW");
    return;
  }
#ifdef ESP8266
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
#endif
  esp_now_register_recv_cb(onDataRecv);
  Serial.println("ESP-NOW ready");

#ifdef DEVICE_NANOCIRCLE
  FastLED.addLeds<WS2812, 12, GRB>(leds, NUM_LEDS).setCorrection(TypicalSMD5050);
#elif defined(DEVICE_PAINTING)
  FastLED.addLeds<UCS2903, DATA_PIN, RGB>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip);
#else
  //for Circles 1 to 5
  //FastLED.addLeds<WS2812B, 12, GRB>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip);
  //newer Circles
  FastLED.addLeds<APA102, DATA_PIN, CLOCK_PIN, BGR>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip);
#endif

  FastLED.setBrightness(BRIGHTNESS);
  FastLED.setDither(DISABLE_DITHER);  // temporal dithering flickers at low brightness when frame timing jitters (WiFi/ESP-NOW)

#ifdef DEVICE_PAINTING
  FastLED.clear();
  noiseZ    = random16();
  weirdoHue = random(256);
  btn.attachClick(handleButtonClick);
#else
  fill_solid(leds, NUM_LEDS, CHSV(hue, sat, val));
  FastLED.show();
  noiseZ = random16();
#endif

#ifdef ENCODER
  ESP32Encoder::useInternalWeakPullResistors = puType::up;
  rotaryEncoder.attachFullQuad(ENCODER_PIN1, ENCODER_PIN2);
  rotaryEncoder.setCount(0);
  encoderLastPos = 0;
  encoderBtn.attachClick(handleEncoderClick);
  encoderBtn.attachLongPressStart(handleEncoderLongPress);
#endif
}

// ---------- SERIAL CONTROL ----------
void checkSerial() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();

  if (cmd == "GET") {
    Serial.printf("STATE:%d,%d,%d,%d,%d,%d,%d,%d\n", hue, sat, val, power, mode, speed, fadeout, fx);
    return;
  }
  if (cmd == "NAME") {
    Serial.println("NAME:" DEVICE_NAME);
    return;
  }

  int vals[8];
  int idx = 0;
  char buf[64];
  cmd.toCharArray(buf, sizeof(buf));
  char* tok = strtok(buf, ",");
  while (tok && idx < 8) { vals[idx++] = atoi(tok); tok = strtok(NULL, ","); }
  if (idx >= 7) {
    hue     = (uint8_t)vals[0];
    sat     = (uint8_t)vals[1];
    val     = (uint8_t)vals[2];
    power   = (bool)vals[3];
    mode    = vals[4];
    speed   = (uint8_t)vals[5];
    fadeout = (uint8_t)vals[6];
    if (idx >= 8) fx = (uint8_t)vals[7];
    EEPROM.write(EEPROM_ADDR_MAGIC, EEPROM_MAGIC);
    // Named-field assignment, not positional {hue, sat, val, ...} — a
    // positional initializer silently shifts every value into the wrong
    // field the moment struct_message's layout changes (exactly what
    // adding the `magic` field at the front just did: this used to write
    // hue into h, sat into s, etc., and instead started writing hue into
    // magic, sat into h, and so on — garbage settings, then a crash on
    // the next boot that tried to use them).
    struct_message save = {};
    save.magic   = LIGHT_PROTOCOL_MAGIC;
    save.h       = hue;
    save.s       = sat;
    save.v       = val;
    save.power   = power;
    save.mode    = mode;
    save.speed   = speed;
    save.fadeout = fadeout;
    save.fx      = fx;
    EEPROM.put(EEPROM_ADDR_DATA, save);
    EEPROM.commit();
    Serial.println("OK");
  }
}

// ---------- LOOP ----------
void loop() {
  // Send mode names one at a time — non-blocking, 20ms between packets
  if (pendingSendModeNames) {
    unsigned long now = millis();
    if (now - previousMillisModeNames >= 20) {
      previousMillisModeNames = now;
      mode_name_packet mn = {};
      mn.isModeNamePacket = true;
      mn.modeIndex        = pendingModeNamesIdx;
      mn.totalModes       = MAX_MODE + 1;
      strncpy(mn.name, modeNames[pendingModeNamesIdx], MAX_MODE_NAME_LEN - 1);
      esp_now_send(pendingModeNamesMac, (uint8_t*)&mn, sizeof(mn));
      pendingModeNamesIdx++;
      if (pendingModeNamesIdx > MAX_MODE) {
        pendingSendModeNames = false;
        Serial.printf("Mode names sent (%d modes)\n", MAX_MODE + 1);
      }
    }
  }

#ifdef DEVICE_PAINTING
  btn.tick();
#endif

#ifdef ENCODER
  encoderBtn.tick();

  int64_t encoderPos   = rotaryEncoder.getCount();
  int64_t encoderDelta = encoderPos - encoderLastPos;

  if (encoderDelta != 0) {
    Serial.print("Encoder raw: ");
    Serial.print((long)encoderPos);
    Serial.print("  delta: ");
    Serial.println((long)encoderDelta);
  }

  if (encoderDelta != 0) {
    // ENCODER_STEP is the change per full detent (4 quarter-steps)
    int newVal = constrain((int)val + (int)encoderDelta * ENCODER_STEP / 4, 0, 255);
    if (newVal != val) {
      val            = (uint8_t)newVal;
      incomingData.v = val;
      encoderEepromPending = true;
      encoderLastChange    = millis();
      Serial.print("Encoder: brightness -> ");
      Serial.println(val);
    }
    encoderLastPos = encoderPos;
  }

  // Debounce brightness EEPROM writes — only persist once rotation has settled
  if (encoderEepromPending && millis() - encoderLastChange > 500) {
    encoderEepromPending = false;
    eepromPending        = true;
    eepromPendingTime    = millis();
  }
#endif

  // Flush any pending EEPROM write (deferred from callbacks to avoid WDT resets)
  if (eepromPending && millis() - eepromPendingTime > 200) {
    EEPROM.write(EEPROM_ADDR_MAGIC, EEPROM_MAGIC);
    EEPROM.put(EEPROM_ADDR_DATA, incomingData);
    EEPROM.commit();
    eepromPending = false;
  }

  checkSerial();

  // Non-blocking frame pacing — FastLED.delay() blocks the CPU between
  // frames, which starves the ESP-NOW receive path and made the remote feel
  // unresponsive. Rendering here only when due keeps loop() free to service
  // incoming packets the rest of the time.
  static unsigned long previousMillisFrame = 0;
  unsigned long        nowFrame            = millis();
  if (nowFrame - previousMillisFrame >= (1000 / FRAMES_PER_SECOND)) {
    previousMillisFrame = nowFrame;
    displayLeds();
    FastLED.show();
  }
}

// ============================================================
// ANIMATIONS — SHARED
// ============================================================

// ---------- SOLID COLOR ----------
// fx = hue drift speed (0 = frozen, 255 = fast drift)
void solidColor() {
  if (fx > 0) {
    unsigned long now      = millis();
    unsigned long interval = map(fx, 1, 255, 8000UL, 50UL);
    if (now - previousMillisHue >= interval) {
      previousMillisHue = now;
      driftHue++;
    }
    fill_solid(leds, NUM_LEDS, CHSV(driftHue, sat, val));
  } else {
    fill_solid(leds, NUM_LEDS, CHSV(hue, sat, val));
  }
}

// ---------- CONFETTI ----------
// speed = spawn rate | fadeout = fade depth | fx = hue jitter per spark
void confetti() {
  if (fadeout > 0) {
    uint8_t fadeAmount = map(fadeout, 0, 255, 2, 30);
    fadeToBlackBy(leds, NUM_LEDS, fadeAmount);
  }
  unsigned long now           = millis();
  unsigned long spawnInterval = map(speed, 0, 255, 600, 16);
  if (now - previousMillisConfetti >= spawnInterval) {
    previousMillisConfetti = now;
    uint8_t jitter   = map(fx, 0, 255, 0, 64);
    uint8_t spawnHue = hue + (jitter > 0 ? random8(jitter * 2 + 1) - jitter : 0);
    leds[random16(NUM_LEDS)] += CHSV(spawnHue, sat, val);
  }
}

// ---------- CONFETTI 2 ----------
// Like confetti but every spark keeps the same hue; only saturation varies slightly.
// speed = spawn rate | fadeout = fade depth | fx = sat variation width
//
// Fades much more slowly than confetti(): the fade is time-based with a
// quadratic curve, so low fadeout values let sparks linger long enough for
// the circle to (almost) fill up. Several sparks may spawn in one frame at
// high speed, so the spawn rate isn't capped by the 30 fps frame rate.
void confetti2() {
  static unsigned long lastFadeMs = 0;
  static uint32_t      fadeAcc    = 0;   // fade units × 1000 (ms-weighted)
  unsigned long now = millis();

  unsigned long dt = now - lastFadeMs;
  lastFadeMs = now;
  if (dt > 200) dt = 200;                // avoid a big jump after a pause

  if (fadeout > 0) {
    // ~3 units/s at fadeout 1 (half-life ≈ 1 min) up to ~600 units/s at 255
    uint32_t fadePerSec = 3 + ((uint32_t)fadeout * fadeout * 600UL) / 65025UL;
    fadeAcc += fadePerSec * dt;
    if (fadeAcc >= 1000) {
      uint32_t amount = fadeAcc / 1000;
      fadeAcc -= amount * 1000;
      fadeToBlackBy(leds, NUM_LEDS, (uint8_t)min(amount, (uint32_t)255));
    }
  } else {
    fadeAcc = 0;
  }

  unsigned long spawnInterval = map(speed, 0, 255, 600, 8);
  uint8_t spawns = 0;
  while (now - previousMillisConfetti >= spawnInterval && spawns < 8) {
    previousMillisConfetti += spawnInterval;
    spawns++;
    uint8_t sJitter  = map(fx, 0, 255, 10, 90);
    uint8_t spawnHue = hue;
    uint8_t spawnSat = (uint8_t)constrain((int)sat + (int)random8(sJitter) - sJitter / 2, 0, 255);
    leds[random16(NUM_LEDS)] += CHSV(spawnHue, spawnSat, val);
  }
  // Resync after a mode switch or long gap so we don't burst-spawn.
  if (now - previousMillisConfetti >= spawnInterval) previousMillisConfetti = now;
}

// ---------- NOISE FLOW ----------
// Painting: 2D Perlin across the matrix (fixed hue).
// Circle:   1D Perlin along the strip (fadeout = blob size).
// fx = hue shift along noise brightness (0 = fixed hue, 255 = full sweep)
void noiseFlow() {
#ifdef DEVICE_PAINTING
  uint8_t noiseSpeed = map(speed, 0, 255, 1, 8);
  for (int y = 0; y < ROWS; y++) {
    for (int x = 0; x < COLS; x++) {
      uint8_t n          = inoise8(x * noiseScale, y * noiseScale, noiseZ);
      uint8_t brightness = map(n, 0, 255, 0, val);
      uint8_t h          = hue + (uint8_t)((uint16_t)n * fx / 255);
      leds[XY(x, y)] = CHSV(h, sat, brightness);
    }
  }
  noiseZ += noiseSpeed;
#else
  uint8_t  noiseSpeed   = map(speed, 0, 255, 1, 8);
  uint16_t dynamicScale = map(fadeout, 0, 255, 5, 80);
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t n          = inoise8(i * dynamicScale, noiseZ);
    uint8_t brightness = map(n, 0, 255, 0, val);
    uint8_t h          = hue + (uint8_t)((uint16_t)n * fx / 255);
    leds[i] = CHSV(h, sat, brightness);
  }
  noiseZ += noiseSpeed;
#endif
}

// ---------- NOISE FLOW HUE ----------
// Same as noiseFlow but hue drifts autonomously through the spectrum.
// fx = drift speed (0 = very slow, 255 = fast)
void noiseFlowHue() {
  unsigned long now          = millis();
  unsigned long driftInterval = map(fx, 0, 255, 4000UL, 30UL);
  if (now - previousMillisHue >= driftInterval) {
    previousMillisHue = now;
    driftHue++;
  }
#ifdef DEVICE_PAINTING
  uint8_t noiseSpeed = map(speed, 0, 255, 1, 8);
  for (int y = 0; y < ROWS; y++) {
    for (int x = 0; x < COLS; x++) {
      uint8_t n          = inoise8(x * noiseScale, y * noiseScale, noiseZ);
      uint8_t brightness = map(n, 0, 255, 0, val);
      leds[XY(x, y)] = CHSV(driftHue, sat, brightness);
    }
  }
  noiseZ += noiseSpeed;
#else
  uint8_t  noiseSpeed   = map(speed, 0, 255, 1, 8);
  uint16_t dynamicScale = map(fadeout, 0, 255, 5, 80);
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t n          = inoise8(i * dynamicScale, noiseZ);
    uint8_t brightness = map(n, 0, 255, 0, val);
    leds[i] = CHSV(driftHue, sat, brightness);
  }
  noiseZ += noiseSpeed;
#endif
}

// ============================================================
// ANIMATIONS — PAINTING ONLY
// ============================================================
#ifdef DEVICE_PAINTING

// ---------- XY MATRIX MAPPING ----------
uint16_t XY(int x, int y) {
  if (SERPENTINE && (y & 0x01)) return (y * COLS) + (COLS - 1 - x);
  return (y * COLS) + x;
}

uint8_t getBpm() { return map(speed, 0, 255, 3, 60); }

// Wave 1: sine scanner — one dot per column at beatsin8 row
// fx = hue gradient across columns (0 = solid hue, 255 = full spectrum)
void wave1() {
  fadeToBlackBy(leds, NUM_LEDS, map(fadeout, 0, 255, 2, 50));
  uint8_t bpm = getBpm();
  for (int x = 0; x < COLS; x++) {
    uint8_t h = hue + (uint8_t)((uint16_t)x * fx / COLS);
    leds[XY(x, beatsin8(x + bpm, 0, ROWS - 1))] = CHSV(h, sat, val);
  }
}

// Wave 2: sawtooth scanner — one dot per row at beat8 column
// fx = hue gradient across rows (0 = solid hue, 255 = full spectrum)
void wave2() {
  fadeToBlackBy(leds, NUM_LEDS, map(fadeout, 0, 255, 2, 50));
  uint8_t bpm = getBpm();
  for (int y = 0; y < ROWS; y++) {
    uint8_t h = hue + (uint8_t)((uint16_t)y * fx / ROWS);
    leds[XY(map8(beat8(bpm + y), 0, COLS - 1), y)] = CHSV(h, sat, val);
  }
}

// Wave 3: each LED oscillates at its own slightly different frequency
// fx = hue spread across LED index (0 = solid hue, 255 = full spectrum)
void wave3() {
  uint8_t bpm = getBpm();
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t h = hue + (uint8_t)((uint16_t)i * fx / NUM_LEDS);
    leds[i] = CHSV(h, sat, beatsin8(bpm + i, 0, val));
  }
}

// Wave 4: each row pulses as a whole at its own rate
// fx = hue gradient across rows (0 = solid hue, 255 = full spectrum)
void wave4() {
  uint8_t bpm = getBpm();
  for (int y = 0; y < ROWS; y++) {
    uint8_t h          = hue + (uint8_t)((uint16_t)y * fx / ROWS);
    uint8_t brightness = beatsin8(bpm + y, 0, val);
    for (int x = 0; x < COLS; x++)
      leds[XY(x, y)] = CHSV(h, sat, brightness);
  }
}

// Scroll helper for weirdo — shifts all rows up or down one step
void scroll() {
  if (weirdoDirection) {
    for (int y = 0; y < ROWS - 1; y++)
      for (int x = 0; x < COLS; x++)
        leds[XY(x, y)] = leds[XY(x, y + 1)];
    for (int x = 0; x < COLS; x++)
      leds[XY(x, ROWS - 1)].fadeToBlackBy(weirdoFadeout);
    leds[XY(weirdoI % COLS, ROWS - 1)] = CHSV(weirdoHue, weirdoSat, val);
  } else {
    for (int y = ROWS - 1; y > 0; y--)
      for (int x = 0; x < COLS; x++)
        leds[XY(x, y)] = leds[XY(x, y - 1)];
    for (int x = 0; x < COLS; x++)
      leds[XY(x, 0)].fadeToBlackBy(weirdoFadeout);
    leds[XY(weirdoI % COLS, 0)] = CHSV(weirdoHue, weirdoSat, val);
  }
  weirdoI++;
}

// Weirdo: autonomous scroll with random color/direction changes
// speed = scroll rate | fx = hue range (0 = stays near base hue, 255 = fully random)
void weirdo() {
  unsigned long now          = millis();
  unsigned long stepInterval = map(speed, 0, 255, 200, 20);
  if (now - previousMillisStep >= stepInterval) {
    previousMillisStep = now;
    scroll();
  }
  if ((now - previousMillisWeirdo) >= (unsigned long)random(300, 2100)) {
    previousMillisWeirdo = now;
    uint8_t range = map(fx, 0, 255, 0, 127);
    weirdoHue     = hue + random8(range * 2 + 1) - range;
    weirdoSat     = random(25, 256);
    weirdoFadeout = random(10, 150);
    if (random(3) == 0) weirdoDirection = !weirdoDirection;
  }
}

#endif // DEVICE_PAINTING

// ============================================================
// ANIMATIONS — CIRCLE / NANOCIRCLE ONLY
// ============================================================
#ifndef DEVICE_PAINTING

// Half circle: two hues split across ring, rotate with speed
// speed = rotation direction & rate (128 = stopped) | fadeout = blend edge
// fx = hue offset between the two halves (0 = same color, 255 = complement)
void halfCircle() {
  float rotationSpeed = ((speed - 128) / 128.0f) * 0.25f;
  halfCircleOffset += rotationSpeed;
  if (halfCircleOffset >= NUM_LEDS) halfCircleOffset -= NUM_LEDS;
  if (halfCircleOffset < 0)         halfCircleOffset += NUM_LEDS;
  int     half    = NUM_LEDS / 2;
  uint8_t hueOff  = map(fx, 0, 255, 0, 128);
  for (int i = 0; i < NUM_LEDS; i++) {
    int  pos       = (int)(i + halfCircleOffset + NUM_LEDS) % NUM_LEDS;
    bool inHalfA   = (pos < half);
    float dist     = inHalfA ? min(pos, half - pos) : min(pos - half, NUM_LEDS - pos);
    float normDist = constrain(dist / (half / 2.0f), 0.0f, 1.0f);
    float blendAmt = (1.0f - normDist) * (fadeout / 255.0f) * 0.5f;
    uint8_t blendedHue = inHalfA ? (uint8_t)(hue + blendAmt * hueOff)
                                  : (uint8_t)(hue + hueOff - blendAmt * hueOff);
    leds[i] = CHSV(blendedHue, sat, val);
  }
}

// Wave: sine brightness wave travelling around the ring
// speed = BPM | fadeout = wave width (0 = narrow peak, 255 = nearly full ring)
// fx = hue rotation across the ring (0 = solid color, 255 = full spectrum)
void wave() {
  uint8_t bpm    = map(speed, 0, 255, 3, 20);
  uint8_t minBri = map(fadeout, 0, 255, 0, val);
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t phase      = (uint8_t)map(i, 0, NUM_LEDS - 1, 0, 255);
    uint8_t brightness = beatsin8(bpm, minBri, val, 0, phase);
    uint8_t h          = hue + (uint8_t)((uint16_t)phase * fx / 255);
    leds[i] = CHSV(h, sat, brightness);
  }
}

// Color wipe: alternates between hue and offset color, blended transition front
// speed = wipe speed | fadeout = blend width | fx = hue distance between colors
void colorWipe() {
  unsigned long wipeInterval = 1 + (unsigned long)((1.0f - speed / 255.0f) * 80.0f);
  unsigned long now = millis();
  if (now - previousMillisWipe >= wipeInterval) {
    previousMillisWipe = now;
    if (++wipePos >= NUM_LEDS) { wipePos = 0; wipeReverse = !wipeReverse; }
  }
  uint8_t wipeOff  = map(fx, 0, 255, 0, 128);
  uint8_t newHue   = wipeReverse ? (uint8_t)(hue + wipeOff) : hue;
  uint8_t prevHue  = wipeReverse ? hue : (uint8_t)(hue + wipeOff);
  int     blendWidth = max(2, (int)map(fadeout, 0, 255, 2, NUM_LEDS / 2));
  CRGB colNew  = CHSV(newHue,  sat, val);
  CRGB colPrev = CHSV(prevHue, sat, val);
  for (int i = 0; i < NUM_LEDS; i++) {
    int dist = (wipePos - i + NUM_LEDS) % NUM_LEDS;
    leds[i]  = dist < blendWidth ? blend(colNew, colPrev, map(dist, 0, blendWidth - 1, 255, 0))
                                  : colNew;
  }
}

// Palette rotate: hue gradient spinning around the ring
// speed = rotation direction & rate (128 = stopped) | fadeout = gradient spread
// fx = total color span (0 = narrow single hue, 255 = full spectrum)
void paletteRotate() {
  float rotationSpeed = ((speed - 128) / 128.0f) * 0.4f;
  paletteOffset += rotationSpeed;
  if (paletteOffset >= NUM_LEDS) paletteOffset -= NUM_LEDS;
  if (paletteOffset < 0)         paletteOffset += NUM_LEDS;
  uint8_t spread = map(fx, 0, 255, 4, 255);
  for (int i = 0; i < NUM_LEDS; i++) {
    int     pos        = (int)(i + paletteOffset) % NUM_LEDS;
    uint8_t blendedHue = hue + (uint8_t)((pos / (float)NUM_LEDS) * spread);
    leds[i] = CHSV(blendedHue, sat, val);
  }
}

// Candle: noise-driven flicker across all LEDs
// speed = flicker rate | fadeout = flicker depth | fx = hue warmth flicker depth
void candle() {
  uint8_t noiseSpeed = map(speed, 0, 255, 3, 15);
  candleZ += noiseSpeed;
  uint8_t minBri   = val - map(fadeout, 0, 255, 0, val);
  uint8_t hueRange = map(fx, 0, 255, 0, 30);
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t n          = inoise8(i * 15, candleZ);
    uint8_t brightness = map(n, 0, 255, minBri, val);
    uint8_t h          = hue + (uint8_t)((uint16_t)n * hueRange / 255);
    leds[i] = CHSV(h, sat, brightness);
  }
}

// Breathing: whole ring inhales/exhales
// fx = hue shift at peak brightness (0 = fixed color, 255 = shifts up to +128)
void breathing() {
  float breathSpeed = 0.005f + (speed / 255.0f) * 0.03f;
  breathPhase += breathSpeed;
  float   t          = sin(breathPhase) * 0.5f + 0.5f;
  uint8_t brightness = 100 + (uint8_t)(t * (val - 100));
  uint8_t h          = hue + (uint8_t)(t * map(fx, 0, 255, 0, 128));
  fill_solid(leds, NUM_LEDS, CHSV(h, sat, brightness));
}

// Northern lights: noise hue drift with sine-wave hue bands
// speed = drift speed | fadeout = dark patch depth | fx = hue band amplitude
void northernLights() {
  uint8_t noiseSpeed  = map(speed, 0, 255, 1, 20);
  uint8_t bandAmp     = map(fx, 0, 255, 0, 80);
  northernZ += noiseSpeed;
  northernHueShift += 0.1f;
  uint8_t minBri = val - map(fadeout, 0, 255, 0, val);
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t n = inoise8(i * 8, northernZ);
    uint8_t h = hue + (uint8_t)(sin(i * 0.15f + northernHueShift) * bandAmp);
    uint8_t v = map(n, 0, 255, minBri, val);
    leds[i] = CHSV(h, sat, v);
  }
}

// Move a dot: multiple dots with slight speed/hue/sat/val variance
// fx = hue spread between dots (0 = monochromatic, 255 = wide color spread)
void initDot(int i) {
  int globalSpeed = map(speed, 0, 255, 1, 60);
  int spread      = map(speed, 0, 255, 3, SPEED_DOTS_DIFFERENCE);
  int maxSpd      = constrain(globalSpeed + spread, 0, 100);
  int hueSp       = map(fx, 0, 255, 0, 64);
  spd_dot[i]       = (float)map(random(100), 0, 100, globalSpeed, maxSpd) / 100.0f
                     * (random(2) * 2 - 1);
  pos_dot[i]       = random(NUM_LEDS);
  age_dot[i]       = random(MAX_DOT_AGE / 4, MAX_DOT_AGE / 2);
  hue_offset[i]    = (int8_t)(hueSp > 0 ? random(hueSp * 2 + 1) - hueSp : 0);
  sat_reduction[i] = random8(SAT_SPREAD + 1);
  val_reduction[i] = random8(VAL_SPREAD + 1);
}

void moveADot() {
  if (!dotsInitialized) {
    for (int i = 0; i < NUM_DOTS; i++) initDot(i);
    dotsInitialized = true;
  }
  EVERY_N_MILLISECONDS(50) {
    if (fadeout > 0) fadeToBlackBy(leds, NUM_LEDS, map(fadeout, 1, 255, 2, 50));
  }
  for (int i = 0; i < NUM_DOTS; i++) {
    uint8_t dotSat = (uint8_t)max(0, (int)sat - (int)sat_reduction[i]);
    uint8_t dotVal = (uint8_t)max(0, (int)val - (int)val_reduction[i]);
    leds[(int)pos_dot[i]] = CHSV((uint8_t)(hue + hue_offset[i]), dotSat, dotVal);
    pos_dot[i] += spd_dot[i];
    age_dot[i]++;
    if (age_dot[i] > MAX_DOT_AGE) initDot(i);
    if (pos_dot[i] >= NUM_LEDS && spd_dot[i] > 0) pos_dot[i] = 0;
    if (pos_dot[i] < 0         && spd_dot[i] < 0) pos_dot[i] = NUM_LEDS - 1;
  }
}

// Lava lamp: soft blobs drifting around the ring, blending hues where they overlap
// speed = blob speed | fadeout = blob size | fx = hue spread between blobs
void lavaLamp() {
  if (!blobsInitialized) {
    for (int i = 0; i < NUM_BLOBS; i++) {
      blobPos[i]    = random(NUM_LEDS);
      blobSpd[i]    = (random(50) / 100.0f + 0.05f) * (random(2) ? 1 : -1);
      blobHueOff[i] = (int8_t)(random(128) - 64);  // raw ±64, scaled by fx at draw time
    }
    blobsInitialized = true;
  }
  float moveScale = speed / 255.0f;
  for (int i = 0; i < NUM_BLOBS; i++) {
    blobSpd[i] += (random(100) / 100.0f - 0.5f) * 0.005f;
    blobSpd[i]  = constrain(blobSpd[i], -0.4f, 0.4f);
    blobPos[i] += blobSpd[i] * moveScale;
    if (blobPos[i] >= NUM_LEDS) blobPos[i] -= NUM_LEDS;
    if (blobPos[i] < 0)         blobPos[i] += NUM_LEDS;
  }
  int blobWidth = map(fadeout, 0, 255, 8, NUM_LEDS / 2);
  for (int i = 0; i < NUM_LEDS; i++) {
    float totalWeight = 0, weightedHue = 0;
    for (int b = 0; b < NUM_BLOBS; b++) {
      float dist = fabsf(i - blobPos[b]);
      if (dist > NUM_LEDS / 2) dist = NUM_LEDS - dist;
      if (dist < blobWidth) {
        float influence = (1.0f - dist / blobWidth);
        influence *= influence;
        totalWeight += influence;
        weightedHue += influence * (hue + (int8_t)((int)blobHueOff[b] * fx / 255));
      }
    }
    leds[i] = totalWeight > 0
      ? CHSV((uint8_t)(weightedHue / totalWeight), sat, (uint8_t)constrain(totalWeight * val, 0, val))
      : CHSV(hue, sat, 0);
  }
}

// Clouds: soft overlapping blobs with smooth edges and independent hues
// speed = movement speed | fadeout = cloud length | fx = hue spread between clouds
void clouds() {
  if (!cloudsInitialized) {
    for (int i = 0; i < NUM_CLOUDS; i++) {
      cloudPos[i] = (float)i * (NUM_LEDS / NUM_CLOUDS);
      cloudSpd[i] = (random(30) / 100.0f + 0.05f) * (random(2) ? 1 : -1);
      cloudHue[i] = i * (255 / NUM_CLOUDS);  // store offset (0-191), scaled by fx at draw
    }
    cloudsInitialized = true;
  }
  float moveScale = speed / 255.0f;
  int   cloudLen  = map(fadeout, 0, 255, NUM_LEDS / 8, NUM_LEDS / 2);
  int   edgeLen   = max(2, cloudLen / 4);
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  for (int c = 0; c < NUM_CLOUDS; c++) {
    cloudPos[c] += cloudSpd[c] * moveScale;
    if (cloudPos[c] >= NUM_LEDS) cloudPos[c] -= NUM_LEDS;
    if (cloudPos[c] < 0)         cloudPos[c] += NUM_LEDS;
    uint8_t h      = hue + (uint8_t)((uint16_t)cloudHue[c] * fx / 255);
    int     center = (int)cloudPos[c];
    for (int j = -cloudLen / 2; j <= cloudLen / 2; j++) {
      int     idx        = (center + j + NUM_LEDS) % NUM_LEDS;
      int     distToEdge = cloudLen / 2 - abs(j);
      uint8_t bri        = distToEdge >= edgeLen ? val : map(distToEdge, 0, edgeLen, 0, val);
      leds[idx] += CRGB(CHSV(h, sat, bri));
    }
  }
}

// Segments: hard-edged segments drifting at independent speeds, blending where they overlap
// speed = movement speed | fadeout = segment length | fx = hue spread between segments
void segments() {
  if (!cloudsInitialized) {
    for (int i = 0; i < NUM_CLOUDS; i++) {
      cloudPos[i] = (float)i * (NUM_LEDS / NUM_CLOUDS);
      cloudSpd[i] = (random(30) / 100.0f + 0.05f) * (random(2) ? 1 : -1);
      cloudHue[i] = i * (255 / NUM_CLOUDS);  // store offset, scaled by fx at draw
    }
    cloudsInitialized = true;
  }
  float moveScale = speed / 255.0f;
  int   segLen    = map(fadeout, 0, 255, NUM_LEDS / 8, NUM_LEDS / 2);
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  for (int c = 0; c < NUM_CLOUDS; c++) {
    cloudPos[c] += cloudSpd[c] * moveScale;
    if (cloudPos[c] >= NUM_LEDS) cloudPos[c] -= NUM_LEDS;
    if (cloudPos[c] < 0)         cloudPos[c] += NUM_LEDS;
    uint8_t h     = hue + (uint8_t)((uint16_t)cloudHue[c] * fx / 255);
    int     start = (int)(cloudPos[c] - segLen / 2 + NUM_LEDS) % NUM_LEDS;
    CRGB    col   = CHSV(h, sat, val);
    for (int j = 0; j < segLen; j++)
      leds[(start + j) % NUM_LEDS] += col;
  }
}

// One Part: all LEDs off except a single lit segment
// speed = width of the segment | fadeout = edge curve (0 = hard cut, 255 = soft cut) | fx = position of the segment along the line
void onePart() {
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  int halfWidth = max(1, (int)map(speed, 0, 255, 1, NUM_LEDS) / 2);
  int center    = map(fx, 0, 255, 0, NUM_LEDS - 1);
  int edgeWidth = map(fadeout, 0, 255, 0, halfWidth);   // 0 = hard cut, halfWidth = fully soft
  int plateau   = halfWidth - edgeWidth;
  for (int i = 0; i < NUM_LEDS; i++) {
    int dist = abs(i - center);
    if (dist > halfWidth) continue;
    float bri;
    if (edgeWidth == 0 || dist <= plateau) {
      bri = 1.0f;
    } else {
      float t = (float)(dist - plateau) / (float)edgeWidth;
      bri = 1.0f - (t * t * (3.0f - 2.0f * t));  // smoothstep falloff
    }
    leds[i] = CHSV(hue, sat, (uint8_t)(val * bri));
  }
}

// Sparkle burst: sparkles cluster around a slowly moving focal point
// speed = focal point speed | fadeout = cluster width (0 = tight, 255 = spread)
// fx = per-position hue variation (0 = solid color, 255 = wide color noise)
void sparkleBurst() {
  float moveSpeed = (speed / 255.0f) * 0.5f;
  burstPos += moveSpeed;
  if (burstPos >= NUM_LEDS) burstPos -= NUM_LEDS;
  for (int i = 0; i < NUM_LEDS; i++) {
    if (sparkleBri[i] > 3) sparkleBri[i] -= 3; else sparkleBri[i] = 0;
  }
  int clusterWidth = map(fadeout, 0, 255, 4, NUM_LEDS);
  int spawns = random(1, 4);
  for (int s = 0; s < spawns; s++) {
    int offset = random(-clusterWidth / 2, clusterWidth / 2);
    leds[((int)burstPos + offset + NUM_LEDS) % NUM_LEDS] = CHSV(hue, sat, val);
    sparkleBri[((int)burstPos + offset + NUM_LEDS) % NUM_LEDS] = val;
  }
  unsigned long t = millis() / 80;
  for (int i = 0; i < NUM_LEDS; i++) {
    uint8_t h = hue + (uint8_t)((uint16_t)inoise8(i * 16, t) * fx / 255);
    leds[i] = CHSV(h, sat, sparkleBri[i]);
  }
}

// ---------- ECLIPSE ----------
// Move-a-dot that instantly switches to blue at random intervals, then back.
// speed   = dot movement speed (same as Move a Dot)
// fadeout = trail depth       (same as Move a Dot)
// fx      = how often the eclipse occurs: 0 = very rare, 255 = frequent
#define ECLIPSE_HUE 160   // FastLED blue
#define ECLIPSE_HOLD_MS 30000UL

void eclipse() {
  unsigned long now      = millis();
  unsigned long interval = map(fx, 0, 255, 3600000UL, 30000UL);

  switch (eclipseState) {
    case 0:  // NORMAL — base hue
      eclipseCurHue = hue;
      if (eclipseNext == 0)
        eclipseNext = now + random(interval / 2, interval);
      if (now >= eclipseNext) {
        eclipseState   = 1;
        eclipseStateMs = now;
      }
      break;

    case 1:  // ECLIPSE — instantly blue, hold, then snap back
      eclipseCurHue = ECLIPSE_HUE;
      if (now - eclipseStateMs >= ECLIPSE_HOLD_MS) {
        eclipseState = 0;
        eclipseNext  = now + random(interval / 2, interval);
      }
      break;
  }

  // Run move-a-dot with eclipseCurHue instead of hue
  if (!dotsInitialized) {
    for (int i = 0; i < NUM_DOTS; i++) initDot(i);
    dotsInitialized = true;
  }
  EVERY_N_MILLISECONDS(50) {
    if (fadeout > 0) fadeToBlackBy(leds, NUM_LEDS, map(fadeout, 1, 255, 2, 50));
  }
  for (int i = 0; i < NUM_DOTS; i++) {
    uint8_t dotVal = (uint8_t)max(0, (int)val - (int)val_reduction[i]);
    uint8_t dotHue, dotSat;
    if (eclipseState == 1) {
      dotHue = ECLIPSE_HUE;
      dotSat = (uint8_t)max(0, (int)sat - (int)sat_reduction[i]);
    } else {
      dotHue = (uint8_t)eclipseCurHue;
      dotSat = (uint8_t)max(0, (int)sat - (int)sat_reduction[i]);
    }
    leds[(int)pos_dot[i]] = CHSV(dotHue, dotSat, dotVal);
    pos_dot[i] += spd_dot[i];
    age_dot[i]++;
    if (age_dot[i] > MAX_DOT_AGE) initDot(i);
    if (pos_dot[i] >= NUM_LEDS && spd_dot[i] > 0) pos_dot[i] = 0;
    if (pos_dot[i] < 0         && spd_dot[i] < 0) pos_dot[i] = NUM_LEDS - 1;
  }
}

#endif // !DEVICE_PAINTING

// ============================================================
// DISPLAY
// ============================================================
void displayLeds() {
  if (!power) { FastLED.clear(); return; }

#ifdef DEVICE_PAINTING
  switch (mode) {
    case 0:  solidColor();   break;
    case 1:  confetti();     break;
    case 2:  noiseFlow();    break;
    case 3:  noiseFlowHue(); break;
    case 4:  weirdo();       break;
    case 5:  wave1();        break;
    case 6:  wave2();        break;
    case 7:  wave3();        break;
    case 8:  wave4();        break;
    case 9:
    default: confetti2();    break;
  }
#elif defined(DEVICE_LINE_NICO)
  switch (mode) {
    case 0:  solidColor();  break;
    case 1:  confetti();    break;
    case 2:  noiseFlow();   break;
    case 3:  segments();    break;
    case 4:
    default: onePart();     break;
  }
#else
  switch (mode) {
    case 0:  moveADot();      break;
    case 1:  solidColor();    break;
    case 2:  confetti();      break;
    case 3:  noiseFlow();     break;
    case 4:  noiseFlowHue();  break;
    case 5:  halfCircle();    break;
    case 6:  wave();          break;
    case 7:  colorWipe();     break;
    case 8:  paletteRotate(); break;
    case 9:  candle();        break;
    case 10: breathing();     break;
    case 11: northernLights(); break;
    case 12: sparkleBurst();  break;
    case 13: lavaLamp();      break;
    case 14: clouds();        break;
    case 15: segments();      break;
    case 16: confetti2();     break;
    case 17: eclipse();      break;
    case 18:
    default: onePart();    break;
  }
#endif
}
