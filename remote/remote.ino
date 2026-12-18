/*
 * RGB LED Remote Control - M5Stack CoreS3/SE + Core2
 *
 * Features:
 * - 2D HSV color wheel (like traditional color picker)
 * - Hue: angle around the circle
 * - Brightness/Lightness: radial distance (center=white/bright, edge=dark/vivid)
 * - Saturation: radial distance (center=desaturated/white, edge=saturated)
 * - Display timeout after 20 seconds with pickup wake
 * - Power off via power button (stays on when charging)
 * - ESP-NOW transmission to Light device
 * - Runtime board detection (CoreS3/SE vs Core2)
 */

#include <M5Unified.h>
#include <esp_now.h>
#include <WiFi.h>
#include <Preferences.h>
// FastLED version note: on the ESP8266 fixture (fixture.ino), FastLED
// 3.10.4 caused a silent hang inside FastLED.addLeds<...>() — no
// exception/stack trace, just a bare "wdt reset" with nothing printed
// past it. 3.9.20 and 3.10.3 are both confirmed working there. Not
// independently confirmed on this board (ESP32), but since this sketch
// pulls in the same library, keep it pinned to 3.10.3 or 3.9.20 here too
// unless 3.10.4+ is specifically re-tested and confirmed fine on ESP32.
#include <FastLED.h>

// M5Go Bottom2 — 10 SK6812 LEDs; Core2 bus right-pin-8 = GPIO 25, CoreS3 = GPIO 5
#define M5GO_LED_PIN 5
#define M5GO_LED_NUM 10
static CRGB m5goLeds[M5GO_LED_NUM];

// Maximum number of discoverable lights (runtime count stored in numLights)
#define MAX_LIGHTS 8

// Broadcast MAC for ESP-NOW discovery
static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

uint8_t lightMacAddresses[MAX_LIGHTS][6];  // Filled at runtime during discovery

// Display settings
#define DISPLAY_TIMEOUT 30000   // 20 seconds before display dims
#define POWER_OFF_TIMEOUT 60000  // 1 minute before auto power off (when not charging)

// Light color bar at top
#define LIGHT_BAR_HEIGHT 25         // Increased (was 20)
#define LIGHT_BAR_Y 0
#define LIGHT_BAR_INDICATOR_HEIGHT 3  // Active light indicator thickness
#define LIGHT_BAR_GAP 3  // Gap between light bar and content below

// Page system - new flow
#define NUM_PAGES 10
#define PAGE_LOADING        0
#define PAGE_LIGHT_SELECT   1
#define PAGE_LIGHT_MAIN     2
#define PAGE_PRESETS        3   // Standalone page, reached from Light Main
#define PAGE_HSV            4   // Settings group: first sub-page
#define PAGE_COLOR_SELECTOR 5
#define PAGE_SETTINGS       6
#define PAGE_MODE           7
#define PAGE_RANDOM         8
#define PAGE_SETUP          9   // System options page
#define IS_SETTINGS_PAGE(p) ((p) >= PAGE_HSV && (p) <= PAGE_RANDOM)

// Auto-return timeout
#define AUTO_RETURN_TIMEOUT 5000  // 3 seconds

// Page button (lower right corner)
#define PAGE_BUTTON_X 285
#define PAGE_BUTTON_Y 215
#define PAGE_BUTTON_RADIUS 20

// Brightness slider (Page 2) - full width, no title
#define BRIGHTNESS_SLIDER_X 0       // Full width (was 60)
#define BRIGHTNESS_SLIDER_Y (LIGHT_BAR_HEIGHT + LIGHT_BAR_GAP + 30)  // Below gap + some spacing
#define BRIGHTNESS_SLIDER_WIDTH 320 // Full screen width (was 200)
#define BRIGHTNESS_SLIDER_HEIGHT 60 // Taller (was 30)

// Color wheel settings - rectangular, full width
#define WHEEL_X 0               // Start at left edge
#define WHEEL_Y (LIGHT_BAR_HEIGHT + LIGHT_BAR_GAP)  // Below light bar + gap (28px)
#define WHEEL_WIDTH 320         // Full screen width

#define SNAV_Y       196                          // Bottom of content area (px from top)
#define WHEEL_HEIGHT (SNAV_Y - WHEEL_Y)          // 204 - 28 = 176 px

// Battery indicator settings (top right corner with padding)
#define BATTERY_INDICATOR_X 313  // 5px padding: 320 - 5 - (radius*2) = 320 - 5 - 2 = 313 (center)
#define BATTERY_INDICATOR_Y 7    // 5px padding: 0 + 5 + radius = 5 + 2 = 7 (center)
#define BATTERY_INDICATOR_RADIUS 4  // 4px radius = 8px diameter

// Button dimensions for new UI
#define BUTTON_MARGIN 20
#define BUTTON_HEIGHT 60
#define BUTTON_SPACING 10

// UI fonts — Font2 (normal) and Font4 (large)
#define UI_FONT       Font2
#define UI_FONT_LARGE Font4

// Accelerometer wake threshold
#define ACCEL_THRESHOLD 0.2  // g-force threshold for wake (very sensitive)

// ---------- GLOBAL VARIABLES ----------
// Current page
uint8_t currentPage = PAGE_LIGHT_SELECT;

// Current light selection
uint8_t currentLight = 0; // 0, 1, or 2 for lights 1, 2, 3

// Store HSV values for each light independently
uint8_t lightHue[MAX_LIGHTS];
uint8_t lightSat[MAX_LIGHTS];
uint8_t lightVal[MAX_LIGHTS];
bool lightOn[MAX_LIGHTS];
int  lightMode[MAX_LIGHTS];
uint8_t lightSpeed[MAX_LIGHTS];
uint8_t lightFadeout[MAX_LIGHTS];
uint8_t lightFx[MAX_LIGHTS];
int  lightMaxMode[MAX_LIGHTS];    // Highest valid mode number for each fixture
char lightNames[MAX_LIGHTS][16];  // Light names (max 15 chars + null terminator)

// Current HSV values (for active light)
uint8_t currentHue = 30;
uint8_t currentSat = 200;
uint8_t currentVal = 200;
bool currentOn = true;       // Current light ON/OFF state
int currentMode = 0;         // Current light mode (0=solid, 1=confetti)
uint8_t currentSpeed = 128;
uint8_t currentFadeout = 10;
uint8_t currentFx = 128;

// Preset definitions — loaded from each lamp via ESP-NOW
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

// Per-lamp preset storage (filled on demand from each lamp)
LampPreset lightPresets[MAX_LIGHTS][MAX_PRESETS];
uint8_t    lightPresetCount[MAX_LIGHTS];
bool       lightPresetsLoaded[MAX_LIGHTS];

// Touch state
bool displayOn = true;
unsigned long lastTouchTime = 0;
unsigned long lastPageChangeTime = 0;  // For auto-return
bool wasTouching = false;
bool touchLocked = false;
bool colorWheelActive = false;
bool sliderWasUsed = false;  // Track if slider was dragged on settings page

// Dice face (1-6) shown on the Mode page's RANDOM button
uint8_t diceFace = 1;

// Auto-return toggle
bool autoReturnEnabled = true;

// System settings (setup page) — persisted via Preferences
Preferences prefs;
bool    beepEnabled  = true;
uint8_t uiFontSize   = 1;   // 1 = Font2 (normal), 2 = Font4 (large)

inline const lgfx::IFont* uiFont() {
  return (uiFontSize > 1) ? &fonts::UI_FONT_LARGE : &fonts::UI_FONT;
}

void saveSetupPrefs() {
  prefs.begin("setup", false);
  prefs.putBool("beep",       beepEnabled);
  prefs.putBool("autoReturn", autoReturnEnabled);
  prefs.putUChar("fontSize",  uiFontSize);
  prefs.end();
}

void loadSetupPrefs() {
  prefs.begin("setup", true);
  beepEnabled       = prefs.getBool("beep",       true);
  autoReturnEnabled = prefs.getBool("autoReturn",  true);
  uiFontSize        = prefs.getUChar("fontSize",   1);
  prefs.end();
}

// USB/charging state tracking for event detection
bool lastChargingState = false;

// Page navigation history for auto-return
uint8_t previousPage = PAGE_LIGHT_SELECT;
uint8_t lastSettingsPage = PAGE_SETTINGS;  // Last visited settings sub-page
const char* settingsPageNames[] = { "HSV", "Color", "Settings", "Mode", "Random" };
bool ignoreFirstTouch = false;  // Ignore first touch after page navigation

// Single debounce variable and time for ALL buttons, sliders, interactions
#define DEBOUNCE 400  // ms - applies to all buttons
unsigned long lastInteractionTime = 0;

bool ignoreNextTouch = false;
unsigned long ignoreUntilTime = 0;

// Color wheel canvas sprites (pre-rendered background + working canvas)
M5Canvas canvas(&M5.Display);
M5Canvas wheelBg(&M5.Display);
float cwX = 0.5f, cwY = 0.25f;  // Normalised cursor position on color wheel
bool  wheelReady = false;        // True once wheelBg has been rendered

// Extra vertical px gained by not having a bottom nav bar
#define NAV_EXTRA 20

// Color wheel canvas height
int wheelHeight = WHEEL_HEIGHT + NAV_EXTRA;

// LIGHT_PROTOCOL_MAGIC identifies a packet as belonging to this
// remote/fixture pair specifically — checked first, before anything else
// in a received packet is trusted (see OnDataRecvFromLight() below).
// ESP-NOW has no built-in isolation between unrelated projects sharing a
// channel; an unrelated device's broadcast would need to coincidentally
// match this exact 4-byte value to be accepted at all, which is
// astronomically unlikely. Must match the identical #define in
// fixture.ino exactly — it's duplicated rather than shared via a header
// because these two sketches don't share one. Change this (in both files,
// together) only if it's ever suspected of colliding with something else.
#define LIGHT_PROTOCOL_MAGIC 0x4C495431

// ESP-NOW message structure (matches Light device)
typedef struct struct_message {
  uint32_t magic;  // LIGHT_PROTOCOL_MAGIC — see above
  uint8_t h;
  uint8_t s;
  uint8_t v;
  bool power;
  int mode;
  uint8_t speed;        // Animation speed (0-255)
  uint8_t fadeout;      // Fadeout rate (0-255)
  uint8_t fx;           // Effect parameter (0-255)
  bool requestState;      // If true: light should reply with its state, not apply changes
  bool isDiscovery;       // If true: discovery broadcast — light should reply with its name
  char deviceName[16];    // Device name (sent in discovery reply)
  int  maxMode;           // Max mode index, sent by lamp during discovery
  bool requestPresets;    // If true: light should reply with its preset list
  bool requestModeNames;  // If true: light should reply with mode names list
} struct_message;

// ---------- MODE NAMES PACKET ----------
// One packet per mode — fixture can have any number of modes without reflashing remote
#define MAX_MODE_NAME_LEN 16
#define MAX_MODES_REMOTE  30   // Max modes any fixture can ever have
typedef struct {
  bool    isModeNamePacket;
  uint8_t modeIndex;
  uint8_t totalModes;
  char    name[MAX_MODE_NAME_LEN];
} mode_name_packet;

// Per-light mode name storage
char    lightModeNames[MAX_LIGHTS][MAX_MODES_REMOTE][MAX_MODE_NAME_LEN];
uint8_t lightModeNamesReceived[MAX_LIGHTS];
bool    lightModeNamesLoaded[MAX_LIGHTS];

struct_message outgoingData;

// Runtime device count (filled during discovery)
int numLights = 0;

// ESP-NOW peer info
esp_now_peer_info_t peerInfo;

// State-read tracking (set by receive callback during requestLightStates)
bool lightStateReceived[MAX_LIGHTS];

// M5Go Bottom2 MPU6886 — true when detected on I2C bus at 0x68
bool hasBottomIMU = false;

// ---------- USB SERIAL CONTROL STATE ----------
// Bit i set = light i's state changed and still has to be reported.
// Set from both loop() and the ESP-NOW receive callback (Wi-Fi task), so
// it's updated atomically; it's printed only from loop() so lines from the
// two tasks never interleave.
volatile uint32_t serialStateDirty = 0;

// Set when a serial command changed something the screen shows; the
// screen is redrawn once after commands stop arriving (see loop()).
bool          serialUiDirty     = false;
unsigned long serialUiChangedAt = 0;


// ---------- FUNCTION DECLARATIONS ----------
void setupESPNow();
void requestLightStates();
void rescanDevices();
void requestLampPresets(int lightIdx);
void requestLampModeNames(int lightIdx);
void sendColorData();
void buildColorWheel();
void drawColorWheelCanvas();
void syncCwFromColor();
void drawUI();
void drawPresetsPage();
void drawPageTitle();
void drawLightBar();
void drawBatteryIndicator();
void drawLightSelectPage();
void drawSetupPage();
void drawLightMainPage();
void drawColorSelectorPage();
void drawSettingsPage();
void drawHSVPage();
void drawModePage();
void drawRandomPage();
void drawVerticalSlider(int x, int centerY, int width, int height, int value, int minVal, int maxVal);
void drawSliderLabel(int x, int centerY, int width, int height, const char* label);
void drawModeButtons(int x, int centerY, int width, int height, int value);
void drawDiceFace(int x, int y, int size, int face);
void rollRandomColor();
void handleTouch();
void switchToLight(uint8_t lightIndex);
void navigateToPage(uint8_t page, bool playSound = false);
void checkAutoReturn();
void handleHardwareButtons();
void checkSleep();
void showLoadingScreen();
void showShutdownAnimation();
void setupAccelerometer();
bool checkAccelerometer();
void HSVtoRGB(uint8_t h, uint8_t s, uint8_t v, uint8_t &r, uint8_t &g, uint8_t &b);
void playClick();
void updateM5GoLEDs();
void markSerialStateDirty(int idx);
void checkSerialCommands();
void flushSerialState();

// ---------- BOARD DETECTION ----------
// Detected once in setup(); used to branch hardware-specific code.
static bool isCore2 = false;

// ---------- POWER KEY ----------
// CoreS3/SE: M5.BtnPWR is broken, must read AXP2101 directly via I2C.
//   Register 0x49 bit 1 = short press. Must read BEFORE M5.update().
// Core2: M5.BtnPWR works via M5Unified — read AFTER M5.update().

static inline uint8_t axpRead(uint8_t reg) {
  return M5.In_I2C.readRegister8(0x34, reg, 400000UL);
}
static inline void axpWrite(uint8_t reg, uint8_t val) {
  M5.In_I2C.writeRegister8(0x34, reg, val, 400000UL);
}

static uint32_t powerKeyReadyAt = 0;

void initPowerKey() {
  if (isCore2) {
    // M5Unified handles AXP192 / BtnPWR natively on Core2
    powerKeyReadyAt = millis() + 4000;
    return;
  }
  // CoreS3/SE — AXP2101 direct I2C
  axpWrite(0x41, axpRead(0x41) | 0x03);  // enable short-press + release IRQs
  axpWrite(0x25, 0x00);                  // minimum short-press timer
  axpWrite(0x49, 0x03);                  // clear stale boot-press bits
  powerKeyReadyAt = millis() + 4000;
}

bool powerKeyShortPressed() {
  if (millis() < powerKeyReadyAt) return false;
  if (isCore2) {
    return M5.BtnPWR.wasClicked();
  }
  // CoreS3/SE — AXP2101 direct I2C
  uint8_t irq1 = axpRead(0x49);
  if (irq1 & 0x03) axpWrite(0x49, irq1 & 0x03);  // clear bits
  return (irq1 & 0x02) != 0;
}

// ---------- SETUP ----------
void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);

  loadSetupPrefs();

  // Keep M5GFX's own default rotation (landscape, right way up) instead of
  // forcing one: M5GFX 0.3.x changed CoreS3/SE/Core2 to native rotation 0,
  // so the old hard-coded setRotation(1) turned the screen 90° to portrait.
  // As a safety net, force landscape if a library version ever boots portrait.
  if (M5.Display.width() < M5.Display.height()) {
    M5.Display.setRotation((M5.Display.getRotation() + 1) & 3);
  }
  M5.Display.setBrightness(128);

  // Reserve a thin strip at the bottom of the touch panel for the emulated
  // A/B/C hardware buttons (Core2/CoreS3/SE have no physical A/B/C buttons).
  M5.setTouchButtonHeight(5);

  // Detect board type (must be after M5.begin)
  isCore2 = (M5.getBoard() == m5::board_t::board_M5StackCore2);

  // M5Go Bottom2 LED bar — FastLED RMT backend on ESP32-S3
  FastLED.addLeds<WS2812B, M5GO_LED_PIN, GRB>(m5goLeds, M5GO_LED_NUM);
  FastLED.setBrightness(64);
  fill_solid(m5goLeds, M5GO_LED_NUM, CRGB::Black);
  FastLED.show();

  Serial.begin(115200);
  delay(100);
  Serial.printf("RGB Remote Starting... Board: %s\n", isCore2 ? "Core2" : "CoreS3/SE");
  Serial.printf("M5Go LED bar init: pin=%d leds=%d\n", M5GO_LED_PIN, M5GO_LED_NUM);

  Serial.printf("[BATT] Level: %d%%  Charging: %s\n",
                M5.Power.getBatteryLevel(),
                M5.Power.isCharging() ? "yes" : "no");

  WiFi.mode(WIFI_STA);
  Serial.print("MAC Address: ");
  Serial.println(WiFi.macAddress());

  // Initialize light arrays with safe defaults
  for (int i = 0; i < MAX_LIGHTS; i++) {
    lightHue[i] = 30;
    lightSat[i] = 200;
    lightVal[i] = 200;
    lightOn[i] = true;
    lightMode[i] = 0;
    lightSpeed[i] = 128;
    lightFadeout[i] = 10;
    lightFx[i] = 128;
    lightMaxMode[i] = 8;
    lightNames[i][0] = '\0';
    lightStateReceived[i] = false;
    lightPresetsLoaded[i] = false;
    lightPresetCount[i] = 0;
  }

  // Setup ESP-NOW (registers callback + broadcast peer)
  setupESPNow();

  // Setup accelerometer for wake
  setupAccelerometer();

  // Send discovery broadcast BEFORE the loading animation so replies
  // arrive while the animation plays — no extra waiting screen needed.
  numLights = 0;
  struct_message disc = {};
  disc.magic = LIGHT_PROTOCOL_MAGIC;
  disc.isDiscovery = true;
  esp_now_send(BROADCAST_MAC, (uint8_t*)&disc, sizeof(disc));
  unsigned long discoveryDeadline = millis() + 500;
  Serial.println("Discovery broadcast sent");

  // Show loading animation (~1.1 s). ESP-NOW callbacks run in a
  // FreeRTOS Wi-Fi task so discovery replies are collected in parallel.
  showLoadingScreen();

  // Wait out any remaining discovery time (usually only a few hundred ms)
  while (millis() < discoveryDeadline) delay(20);
  Serial.printf("Discovery complete: %d device(s) found\n", numLights);

  // Read current state and mode names from discovered lights
  if (numLights > 0) {
    requestLightStates();
    for (int i = 0; i < numLights; i++) requestLampModeNames(i);
  }

  // Create color wheel sprites (320 × wheelHeight)
  canvas.createSprite(320, wheelHeight);
  wheelBg.createSprite(320, wheelHeight);

  // Draw initial UI (Light Select page)
  currentPage = PAGE_LIGHT_SELECT;
  drawUI();
  
  // Send initial color
  // sendColorData(); // Commented out - don't send on startup
  
  FastLED.setBrightness(64);  // restore after startup fade-in
  updateM5GoLEDs();

  lastTouchTime = millis();

  // Initialize charging state tracking
  lastChargingState = M5.Power.isCharging();
  
  initPowerKey();
  Serial.println("Ready!");
}

// ---------- MAIN LOOP ----------
void loop() {
  // CoreS3/SE: check power button BEFORE M5.update() so M5Unified can't clear AXP2101 IRQ bits.
  // Core2: M5.BtnPWR is updated by M5.update(), so it must be checked after.
  if (!isCore2 && powerKeyShortPressed()) {
    if (!M5.Power.isCharging()) {
      Serial.println("Power button — shutting down");
      showShutdownAnimation();
    } else {
      Serial.println("Power button — ignored (charging)");
    }
  }

  M5.update();

  // Core2: power button check after M5.update()
  if (isCore2 && powerKeyShortPressed()) {
    if (!M5.Power.isCharging()) {
      Serial.println("Power button — shutting down");
      showShutdownAnimation();
    } else {
      Serial.println("Power button — ignored (charging)");
    }
  }

  // Check for USB/charging state changes
  bool currentChargingState = M5.Power.isCharging();
  if (currentChargingState != lastChargingState) {
    lastChargingState = currentChargingState;
    Serial.println(currentChargingState ? "USB connected/Charging" : "USB disconnected/On battery");
    drawBatteryIndicator();
  }
  
  // Handle A/B/C hardware buttons (emulated via touch zones)
  handleHardwareButtons();

  // Check for auto-return to previous page
  checkAutoReturn();

  // Animate B hint line shrinking toward AUTO_RETURN_TIMEOUT
  { static unsigned long lastBHintMs = 0;
    unsigned long _now = millis();
    if (_now - lastBHintMs >= 50) { lastBHintMs = _now; updateBHintLine(); } }
  
  bool isTouching = (M5.Touch.getCount() > 0);
  
  // Handle touch input - only on fresh touch (not while holding)
  if (isTouching) {
    if (!displayOn) {
      // Wake display - just turn on backlight, no redraw
      M5.Display.setBrightness(128);
      displayOn = true;
    }
    if (!wasTouching) {
      // Fresh touch down - handle it
      handleTouch();
    } else if ((currentPage == PAGE_COLOR_SELECTOR || currentPage == PAGE_SETTINGS || currentPage == PAGE_HSV) && !ignoreFirstTouch) {
      // Color selector and settings sliders need continuous drag updates
      handleTouch();
    }
    lastTouchTime = millis();
  }
  
  // Detect touch release
  if (wasTouching && !isTouching) {
    // Play click sound on release only if slider was actually dragged
    if ((currentPage == PAGE_SETTINGS || currentPage == PAGE_HSV) && sliderWasUsed) {
      playClick();
    }
    
    wasTouching = false;
    ignoreFirstTouch = false;  // Clear flag on finger lift
    colorWheelActive = false;  // Reset color wheel flag
    sliderWasUsed = false;     // Reset slider flag
    // Check if we should unlock touches
    unsigned long now = millis();
    if (touchLocked && now >= ignoreUntilTime) {
      touchLocked = false;
      Serial.println("=== UNLOCKING TOUCHES ===");
    }
  }
  
  // USB serial control (remote-control.html): run received commands,
  // report changed light states, and redraw the screen once commands have
  // stopped arriving for a moment (not on every slider step from the page).
  checkSerialCommands();
  flushSerialState();
  if (serialUiDirty && !isTouching && currentPage != PAGE_LOADING &&
      millis() - serialUiChangedAt >= 150) {
    serialUiDirty = false;
    drawUI();
  }

  // Check for sleep conditions
  checkSleep();

  // --- Periodic battery/state diagnostics (every 60 seconds) ---
  static unsigned long lastBattLog = 0;
  if (millis() - lastBattLog >= 60000) {
    lastBattLog = millis();
    Serial.printf("[BATT] %d%%  Charging: %s  Display: %s  TimeSinceTouch: %lus\n",
                  M5.Power.getBatteryLevel(),
                  M5.Power.isCharging() ? "yes" : "no",
                  displayOn ? "on" : "off",
                  (millis() - lastTouchTime) / 1000);
    // Refresh battery indicator so the percentage updates while charging
    if (displayOn && currentPage != PAGE_LOADING) drawBatteryIndicator();
  }

  delay(50);
}

// ---------- ESP-NOW RECEIVE CALLBACK ----------
// Called for both discovery replies and state responses from lights.
void OnDataRecvFromLight(const esp_now_recv_info_t *recv_info, const uint8_t *data, int len) {
  const uint8_t *mac = recv_info->src_addr;

  // ── Preset packet: lamp sends its preset list ──────────────────────────
  if (len == (int)sizeof(preset_packet)) {
    const preset_packet *pp = (preset_packet*)data;
    if (pp->isPresetPacket) {
      for (int i = 0; i < numLights; i++) {
        if (memcmp(mac, lightMacAddresses[i], 6) == 0) {
          uint8_t cnt = (pp->count < MAX_PRESETS) ? pp->count : MAX_PRESETS;
          lightPresetCount[i] = cnt;
          for (int j = 0; j < cnt; j++) lightPresets[i][j] = pp->slots[j];
          lightPresetsLoaded[i] = true;
          Serial.printf("Presets received from Light %d (%s): %d presets\n", i + 1, lightNames[i], cnt);
          break;
        }
      }
      return;
    }
  }

  // ── Single mode name packet ─────────────────────────────────────────────
  if (len == (int)sizeof(mode_name_packet)) {
    const mode_name_packet *mn = (mode_name_packet*)data;
    if (mn->isModeNamePacket && mn->modeIndex < MAX_MODES_REMOTE) {
      for (int i = 0; i < numLights; i++) {
        if (memcmp(mac, lightMacAddresses[i], 6) == 0) {
          strncpy(lightModeNames[i][mn->modeIndex], mn->name, MAX_MODE_NAME_LEN - 1);
          lightModeNames[i][mn->modeIndex][MAX_MODE_NAME_LEN - 1] = '\0';
          lightModeNamesReceived[i]++;
          if (lightModeNamesReceived[i] >= mn->totalModes) {
            lightModeNamesLoaded[i] = true;
            Serial.printf("All mode names received from Light %d (%s)\n", i + 1, lightNames[i]);
          }
          break;
        }
      }
      return;
    }
  }

  if (len < (int)sizeof(struct_message)) return;
  struct_message *msg = (struct_message*)data;

  // Belt-and-suspenders alongside the length check above: reject anything
  // that isn't actually from this remote/fixture protocol, even if it
  // happened to be the right size by coincidence. See LIGHT_PROTOCOL_MAGIC
  // above.
  if (msg->magic != LIGHT_PROTOCOL_MAGIC) return;

  // ── Discovery reply: light announces itself with its name ──────────────
  if (msg->isDiscovery && !msg->requestState) {
    if (numLights >= MAX_LIGHTS) return;

    // Ignore if we already know this device (duplicate reply)
    for (int i = 0; i < numLights; i++) {
      if (memcmp(mac, lightMacAddresses[i], 6) == 0) return;
    }

    int idx = numLights;
    memcpy(lightMacAddresses[idx], mac, 6);
    strncpy(lightNames[idx], msg->deviceName, 15);
    lightNames[idx][15] = '\0';
    lightMaxMode[idx] = msg->maxMode;

    // Register this light as an ESP-NOW peer so we can send to it
    esp_now_peer_info_t newPeer = {};
    memcpy(newPeer.peer_addr, mac, 6);
    newPeer.channel = 0;
    newPeer.encrypt = false;
    esp_now_add_peer(&newPeer);

    numLights++;
    Serial.printf("Discovered: \"%s\" (%02X:%02X:%02X:%02X:%02X:%02X) maxMode=%d\n",
                  lightNames[idx],
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                  lightMaxMode[idx]);
    return;
  }

  // ── State response: light replies to requestLightStates() ──────────────
  if (msg->requestState) return;  // Safety: ignore stray requests

  for (int i = 0; i < numLights; i++) {
    if (memcmp(mac, lightMacAddresses[i], 6) == 0) {
      lightHue[i]     = msg->h;
      lightSat[i]     = msg->s;
      lightVal[i]     = msg->v;
      lightOn[i]      = msg->power;
      lightMode[i]    = msg->mode;
      lightSpeed[i]   = msg->speed;
      lightFadeout[i] = msg->fadeout;
      lightFx[i]      = msg->fx;
      lightStateReceived[i] = true;
      markSerialStateDirty(i);
      Serial.printf("State received from Light %d (%s): H=%d S=%d V=%d ON=%d Mode=%d Speed=%d Fade=%d Fx=%d\n",
                    i + 1, lightNames[i], msg->h, msg->s, msg->v, msg->power, msg->mode, msg->speed, msg->fadeout, msg->fx);
      break;
    }
  }
}

// ---------- ESP-NOW SETUP ----------
void setupESPNow() {
  if (esp_now_init() != ESP_OK) {
    Serial.println("Error initializing ESP-NOW");
    return;
  }
  Serial.println("ESP-NOW Initialized");

  // Register receive callback (handles discovery replies and state responses)
  esp_now_register_recv_cb(OnDataRecvFromLight);

  // Register broadcast peer — used to send discovery packets to all devices
  esp_now_peer_info_t broadcastPeer = {};
  memcpy(broadcastPeer.peer_addr, BROADCAST_MAC, 6);
  broadcastPeer.channel = 0;
  broadcastPeer.encrypt = false;
  if (esp_now_add_peer(&broadcastPeer) != ESP_OK) {
    Serial.println("Failed to add broadcast peer");
  } else {
    Serial.println("Broadcast peer added");
  }
}


// ---------- RESCAN DEVICES ----------
// Re-sends the discovery broadcast and waits briefly for replies. Used when
// the Light Select page shows "NO DEVICES FOUND" and the user taps the screen.
void rescanDevices() {
  Serial.println("Rescanning for devices...");

  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setFont(uiFont());
  M5.Display.setTextSize(1);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  M5.Display.drawString("SCANNING...", 160, 110);

  int prevNumLights = numLights;

  struct_message disc = {};
  disc.magic = LIGHT_PROTOCOL_MAGIC;
  disc.isDiscovery = true;
  esp_now_send(BROADCAST_MAC, (uint8_t*)&disc, sizeof(disc));

  unsigned long deadline = millis() + 500;
  while (millis() < deadline) delay(20);

  Serial.printf("Rescan complete: %d device(s) found\n", numLights);

  if (numLights > prevNumLights) {
    requestLightStates();
    for (int i = prevNumLights; i < numLights; i++) requestLampModeNames(i);
  }

  drawUI();
}

// ---------- REQUEST LIGHT STATES ----------
// Sends a state-request ping to each discovered light and waits up to 2s for responses.
void requestLightStates() {
  if (numLights == 0) return;
  Serial.println("Requesting state from all lights...");

  // Reset receive flags
  for (int i = 0; i < numLights; i++) lightStateReceived[i] = false;

  // Send request to each light (lights ignore h/s/v/etc when requestState=true)
  struct_message req = {};
  req.magic = LIGHT_PROTOCOL_MAGIC;
  req.requestState = true;
  for (int i = 0; i < numLights; i++) {
    esp_err_t result = esp_now_send(lightMacAddresses[i], (uint8_t*)&req, sizeof(req));
    Serial.printf("State request sent to Light %d (%s): %s\n", i + 1, lightNames[i],
                  result == ESP_OK ? "OK" : "FAIL");
  }

  // Wait up to 500ms for all lights to respond
  unsigned long deadline = millis() + 500;
  while (millis() < deadline) {
    bool allDone = true;
    for (int i = 0; i < numLights; i++) {
      if (!lightStateReceived[i]) { allDone = false; break; }
    }
    if (allDone) break;
    delay(20);
  }

  // Log final results
  for (int i = 0; i < numLights; i++) {
    if (lightStateReceived[i]) {
      Serial.printf("Light %d (%s): state updated from device\n", i + 1, lightNames[i]);
    } else {
      Serial.printf("Light %d (%s): no response — keeping defaults\n", i + 1, lightNames[i]);
    }
  }

  // Sync active light's working values
  if (currentLight < numLights) {
    currentHue     = lightHue[currentLight];
    currentSat     = lightSat[currentLight];
    currentVal     = lightVal[currentLight];
    currentOn      = lightOn[currentLight];
    currentMode    = lightMode[currentLight];
    currentSpeed   = lightSpeed[currentLight];
    currentFadeout = lightFadeout[currentLight];
    currentFx      = lightFx[currentLight];
  }
}

// ---------- REQUEST LAMP PRESETS ----------
// Sends a preset-request to one lamp and waits up to 1 s for the reply.
void requestLampPresets(int idx) {
  if (idx < 0 || idx >= numLights) return;
  Serial.printf("Requesting presets from Light %d (%s)...\n", idx + 1, lightNames[idx]);

  struct_message req = {};
  req.magic = LIGHT_PROTOCOL_MAGIC;
  req.requestPresets = true;
  esp_err_t result = esp_now_send(lightMacAddresses[idx], (uint8_t*)&req, sizeof(req));
  if (result != ESP_OK) {
    Serial.printf("Preset request send failed for Light %d\n", idx + 1);
    return;
  }

  unsigned long deadline = millis() + 1000;
  while (millis() < deadline && !lightPresetsLoaded[idx]) delay(20);

  if (lightPresetsLoaded[idx]) {
    Serial.printf("Presets loaded for Light %d (%d presets)\n", idx + 1, lightPresetCount[idx]);
  } else {
    Serial.printf("Preset timeout for Light %d\n", idx + 1);
  }
}

// ---------- REQUEST MODE NAMES ----------
void requestLampModeNames(int idx) {
  if (idx < 0 || idx >= numLights) return;
  Serial.printf("Requesting mode names from Light %d (%s)...\n", idx + 1, lightNames[idx]);

  lightModeNamesReceived[idx] = 0;
  lightModeNamesLoaded[idx]   = false;

  struct_message req = {};
  req.magic = LIGHT_PROTOCOL_MAGIC;
  req.requestModeNames = true;
  esp_err_t result = esp_now_send(lightMacAddresses[idx], (uint8_t*)&req, sizeof(req));
  if (result != ESP_OK) {
    Serial.printf("Mode names request send failed for Light %d\n", idx + 1);
    return;
  }

  // Wait up to 3s — modes × 20ms per packet + loop() frame time buffer
  unsigned long deadline = millis() + 3000;
  while (millis() < deadline && !lightModeNamesLoaded[idx]) delay(20);

  if (lightModeNamesLoaded[idx]) {
    Serial.printf("Mode names loaded for Light %d\n", idx + 1);
  } else {
    Serial.printf("Mode names timeout for Light %d (%d/%d received)\n",
                  idx + 1, lightModeNamesReceived[idx], lightMaxMode[idx] + 1);
  }
}

// ---------- SEND COLOR DATA ----------
void sendColorData() {
  // Always flush current light's state into arrays before saving
  lightHue[currentLight]     = currentHue;
  lightSat[currentLight]     = currentSat;
  lightVal[currentLight]     = currentVal;
  lightOn[currentLight]      = currentOn;
  lightMode[currentLight]    = currentMode;
  lightSpeed[currentLight]   = currentSpeed;
  lightFadeout[currentLight] = currentFadeout;
  lightFx[currentLight]      = currentFx;

  outgoingData.magic        = LIGHT_PROTOCOL_MAGIC;
  outgoingData.h            = currentHue;
  outgoingData.s            = currentSat;
  outgoingData.v            = currentVal;
  outgoingData.power        = currentOn;
  outgoingData.mode         = currentMode;
  outgoingData.speed        = currentSpeed;
  outgoingData.fadeout      = currentFadeout;
  outgoingData.fx           = currentFx;
  outgoingData.requestState    = false;
  outgoingData.isDiscovery     = false;
  outgoingData.requestPresets  = false;
  outgoingData.requestModeNames = false;
  
  // Send to currently selected light
  esp_err_t result = esp_now_send(lightMacAddresses[currentLight], (uint8_t *) &outgoingData, sizeof(outgoingData));
  
  if (result == ESP_OK) {
    Serial.printf("Sent to Light %d: H=%d S=%d V=%d Power=%d Mode=%d Speed=%d Fade=%d Fx=%d\n", currentLight + 1, currentHue, currentSat, currentVal, currentOn, currentMode, currentSpeed, currentFadeout, currentFx);
  } else {
    Serial.printf("Error sending to Light %d\n", currentLight + 1);
  }

  updateM5GoLEDs();
  markSerialStateDirty(currentLight);
}

// ---------- USB SERIAL CONTROL ----------
// Line-based text protocol over the USB cable, used by remote-control.html
// (Web Serial). Every reply line starts with an UPPERCASE keyword and a
// colon, so the page can tell them apart from the ordinary debug prints
// that share the same serial port. Light indexes are 0-based. Commands:
//
//   HELLO                       -> HELLO:remote,1          (protocol version)
//   LIST                        -> LIGHT:i,maxMode,name  + STATE:... per light, then END:LIST
//   GET i                       -> STATE:i,h,s,v,power,mode,speed,fadeout,fx
//   SET i,h,s,v,power,mode,speed,fadeout,fx   -> applies + sends to light i, then STATE:...
//   MODES i                     -> MODE:i,index,name per mode, then END:MODES,i
//   PRESETS i                   -> PRESET:i,j,h,s,v,power,mode,speed,fadeout,fx,name, then END:PRESETS,i
//   PRESET i,j                  -> applies preset j of light i, then STATE:...
//   REFRESH                     -> re-reads every light's state, then STATE:... per light
//   SCAN                        -> rediscovers lights, then the LIST reply
//
// Errors reply ERR:<reason>. Changes made on the touchscreen (or state
// read back from a light) are also reported as STATE: lines, so the page
// stays in sync without polling.

#define SERIAL_PROTOCOL_VERSION 1
#define SERIAL_LINE_MAX 96

// (serialStateDirty / serialUiDirty are declared with the other globals.)

void markSerialStateDirty(int idx) {
  if (idx < 0 || idx >= MAX_LIGHTS) return;
  __atomic_fetch_or(&serialStateDirty, (uint32_t)1 << idx, __ATOMIC_RELAXED);
}

void printSerialState(int i) {
  Serial.printf("STATE:%d,%d,%d,%d,%d,%d,%d,%d,%d\n", i,
                lightHue[i], lightSat[i], lightVal[i], lightOn[i] ? 1 : 0,
                lightMode[i], lightSpeed[i], lightFadeout[i], lightFx[i]);
}

void flushSerialState() {
  uint32_t dirty = __atomic_exchange_n(&serialStateDirty, (uint32_t)0, __ATOMIC_RELAXED);
  for (int i = 0; i < numLights; i++) {
    if (dirty & ((uint32_t)1 << i)) printSerialState(i);
  }
}

void printSerialList() {
  for (int i = 0; i < numLights; i++) {
    Serial.printf("LIGHT:%d,%d,%s\n", i, lightMaxMode[i], lightNames[i]);
    printSerialState(i);
  }
  Serial.println("END:LIST");
}

// Sends light idx's stored state (light* arrays) to that light. When idx is
// the light selected on the touchscreen, its working copy (current*) is
// updated too so the remote's own UI shows the new values.
void sendLightFromArrays(int idx) {
  if (idx == currentLight) {
    currentHue     = lightHue[idx];
    currentSat     = lightSat[idx];
    currentVal     = lightVal[idx];
    currentOn      = lightOn[idx];
    currentMode    = lightMode[idx];
    currentSpeed   = lightSpeed[idx];
    currentFadeout = lightFadeout[idx];
    currentFx      = lightFx[idx];
    sendColorData();  // also updates the M5Go LEDs and marks the state dirty
  } else {
    struct_message msg = {};
    msg.magic   = LIGHT_PROTOCOL_MAGIC;
    msg.h       = lightHue[idx];
    msg.s       = lightSat[idx];
    msg.v       = lightVal[idx];
    msg.power   = lightOn[idx];
    msg.mode    = lightMode[idx];
    msg.speed   = lightSpeed[idx];
    msg.fadeout = lightFadeout[idx];
    msg.fx      = lightFx[idx];
    if (esp_now_send(lightMacAddresses[idx], (uint8_t*)&msg, sizeof(msg)) != ESP_OK) {
      Serial.printf("Error sending to Light %d\n", idx + 1);
    }
    markSerialStateDirty(idx);
  }
  serialUiDirty     = true;
  serialUiChangedAt = millis();
}

// Parses up to maxVals comma-separated integers from s. Returns the count.
int parseSerialInts(const char* s, int* vals, int maxVals) {
  int n = 0;
  while (*s && n < maxVals) {
    char* end;
    long v = strtol(s, &end, 10);
    if (end == s) break;
    vals[n++] = (int)v;
    s = end;
    while (*s == ',' || *s == ' ') s++;
  }
  return n;
}

static inline uint8_t clampByte(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

void handleSerialLine(char* line) {
  // Split "CMD args" at the first space
  char* args = strchr(line, ' ');
  if (args) { *args++ = '\0'; while (*args == ' ') args++; } else { args = line + strlen(line); }
  for (char* p = line; *p; p++) *p = toupper(*p);

  int v[10];
  int n = parseSerialInts(args, v, 10);
  bool hasLight = (n >= 1 && v[0] >= 0 && v[0] < numLights);

  if (strcmp(line, "HELLO") == 0) {
    Serial.printf("HELLO:remote,%d\n", SERIAL_PROTOCOL_VERSION);
  } else if (strcmp(line, "LIST") == 0) {
    printSerialList();
  } else if (strcmp(line, "GET") == 0) {
    if (!hasLight) { Serial.println("ERR:bad light"); return; }
    printSerialState(v[0]);
  } else if (strcmp(line, "SET") == 0) {
    if (!hasLight) { Serial.println("ERR:bad light"); return; }
    if (n < 9)     { Serial.println("ERR:SET needs i,h,s,v,power,mode,speed,fadeout,fx"); return; }
    int i = v[0];
    if (v[5] < 0 || v[5] > lightMaxMode[i]) { Serial.println("ERR:bad mode"); return; }
    lightHue[i]     = clampByte(v[1]);
    lightSat[i]     = clampByte(v[2]);
    lightVal[i]     = clampByte(v[3]);
    lightOn[i]      = v[4] != 0;
    lightMode[i]    = v[5];
    lightSpeed[i]   = clampByte(v[6]);
    lightFadeout[i] = clampByte(v[7]);
    lightFx[i]      = clampByte(v[8]);
    sendLightFromArrays(i);
  } else if (strcmp(line, "MODES") == 0) {
    if (!hasLight) { Serial.println("ERR:bad light"); return; }
    int i = v[0];
    if (!lightModeNamesLoaded[i]) requestLampModeNames(i);
    for (int m = 0; m <= lightMaxMode[i] && m < MAX_MODES_REMOTE; m++) {
      Serial.printf("MODE:%d,%d,%s\n", i, m, lightModeNames[i][m]);
    }
    Serial.printf("END:MODES,%d\n", i);
  } else if (strcmp(line, "PRESETS") == 0) {
    if (!hasLight) { Serial.println("ERR:bad light"); return; }
    int i = v[0];
    if (!lightPresetsLoaded[i]) requestLampPresets(i);
    for (int j = 0; j < lightPresetCount[i]; j++) {
      const LampPreset& p = lightPresets[i][j];
      char name[sizeof(p.name) + 1];
      memcpy(name, p.name, sizeof(p.name));
      name[sizeof(p.name)] = '\0';
      Serial.printf("PRESET:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%s\n", i, j,
                    p.h, p.s, p.v, p.power ? 1 : 0, p.mode, p.speed, p.fadeout, p.fx, name);
    }
    Serial.printf("END:PRESETS,%d\n", i);
  } else if (strcmp(line, "PRESET") == 0) {
    if (!hasLight) { Serial.println("ERR:bad light"); return; }
    int i = v[0];
    if (n < 2 || v[1] < 0 || v[1] >= lightPresetCount[i]) { Serial.println("ERR:bad preset"); return; }
    const LampPreset& p = lightPresets[i][v[1]];
    lightHue[i]     = p.h;
    lightSat[i]     = p.s;
    lightVal[i]     = p.v;
    lightOn[i]      = p.power;
    lightMode[i]    = p.mode;
    lightSpeed[i]   = p.speed;
    lightFadeout[i] = p.fadeout;
    lightFx[i]      = p.fx;
    sendLightFromArrays(i);
  } else if (strcmp(line, "REFRESH") == 0) {
    requestLightStates();  // replies mark each light dirty -> STATE lines
    serialUiDirty     = true;
    serialUiChangedAt = millis();
  } else if (strcmp(line, "SCAN") == 0) {
    rescanDevices();       // redraws the screen itself
    printSerialList();
  } else if (line[0] != '\0') {
    Serial.println("ERR:unknown command");
  }
}

// Reads whatever has arrived on USB serial without blocking and runs each
// complete line. Called once per loop().
void checkSerialCommands() {
  static char buf[SERIAL_LINE_MAX];
  static size_t len = 0;
  static bool overflow = false;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (overflow) Serial.println("ERR:line too long");
      else { buf[len] = '\0'; handleSerialLine(buf); }
      len = 0;
      overflow = false;
    } else if (len < SERIAL_LINE_MAX - 1) {
      buf[len++] = c;
    } else {
      overflow = true;
    }
  }
}

// ---------- DRAW UI ----------
// ---------- DRAW PRESETS PAGE ----------
void drawPresetsPage() {
  // Load presets from lamp if not yet fetched
  if (!lightPresetsLoaded[currentLight]) {
    M5.Display.setFont(uiFont());
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextSize(1);
    M5.Display.drawString("LOADING...", 160, 100);
    requestLampPresets(currentLight);
    M5.Display.fillScreen(TFT_BLACK);
    drawBatteryIndicator();
  }

  const int sqW = 60, cols = 4;
  const int spacing = 10;
  const int startX = 25;
  const int rowY[2] = { 36, 126 };

  uint8_t count = lightPresetCount[currentLight];

  for (int i = 0; i < 8; i++) {
    int col = i % cols;
    int row = i / cols;
    int x = startX + col * (sqW + spacing);
    int y = rowY[row];

    if (i < count) {
      uint8_t r, g, b;
      HSVtoRGB(lightPresets[currentLight][i].h,
               lightPresets[currentLight][i].s,
               lightPresets[currentLight][i].v, r, g, b);
      M5.Display.fillRect(x, y, sqW, sqW, M5.Display.color565(r, g, b));
    } else {
      M5.Display.fillRect(x, y, sqW, sqW, M5.Display.color565(30, 30, 30));
    }

    M5.Display.setFont(uiFont());
    M5.Display.setTextColor(M5.Display.color565(100, 100, 100), TFT_BLACK);
    M5.Display.setTextDatum(top_center);
    M5.Display.setTextSize(1);
    const char* label = (i < count) ? lightPresets[currentLight][i].name : "";
    M5.Display.drawString(upper(label), x + sqW / 2, y + sqW + 6);
  }
}

// ---------- BUTTON HINT LINE ----------
// Draws small lines at y=237 aligned with the three sliders (x=30, 120, 210, w=80).
// The B line width is passed explicitly so it can be animated.
void drawButtonHint(bool showA, bool showB, bool showC, int wB = 80) {
  const int sw = 80, sp = BUTTON_SPACING;
  const int sx = (320 - (sw * 3 + sp * 2)) / 2;  // 30
  const int bx = sx + sw + sp;                     // 120
  uint16_t grey = M5.Display.color565(60, 60, 60);
  int y = 237, h = 2;
  M5.Display.fillRect(0, y, 320, h, TFT_BLACK);
  if (showA) M5.Display.fillRect(sx,           y, sw,        h, grey);
  if (showB && wB > 0) M5.Display.fillRect(bx, y, wB,        h, grey);
  if (showC) M5.Display.fillRect(sx+(sw+sp)*2, y, sw,        h, grey);
}

// Called every loop tick to animate the B hint line shrinking with AUTO_RETURN_TIMEOUT.
void updateBHintLine() {
  if (currentPage == PAGE_LOADING || currentPage == PAGE_LIGHT_SELECT) return;
  bool acActive = IS_SETTINGS_PAGE(currentPage);
  bool bActive  = IS_SETTINGS_PAGE(currentPage)
               || currentPage == PAGE_PRESETS
               || currentPage == PAGE_LIGHT_MAIN
               || currentPage == PAGE_SETUP;
  if (!bActive) return;

  const int sw = 80, sp = BUTTON_SPACING;
  const int bx = (320 - (sw * 3 + sp * 2)) / 2 + sw + sp;  // 120
  uint16_t grey = M5.Display.color565(60, 60, 60);
  int y = 237, h = 2;

  if (!autoReturnEnabled) {
    // No countdown — keep full-width line permanently
    M5.Display.fillRect(bx, y, sw, h, grey);
    return;
  }

  unsigned long elapsed = millis() - lastPageChangeTime;
  float progress = constrain((float)elapsed / AUTO_RETURN_TIMEOUT, 0.0f, 1.0f);
  int wB = (int)(sw * (1.0f - progress));
  M5.Display.fillRect(bx, y, sw, h, TFT_BLACK);
  if (wB > 0) M5.Display.fillRect(bx, y, wB, h, grey);
}

// ---------- DRAW PAGE TITLE ----------
// Settings sub-page name, centered in the top bar (replaces the old
// bottom-nav title).
void drawPageTitle() {
  const char* name;
  if (currentPage == PAGE_PRESETS)      name = "Presets";
  else if (IS_SETTINGS_PAGE(currentPage)) name = settingsPageNames[currentPage - PAGE_HSV];
  else return;

  M5.Display.fillRect(0, LIGHT_BAR_Y, 320, LIGHT_BAR_HEIGHT, TFT_BLACK);
  M5.Display.setFont(&fonts::UI_FONT);   // always small — title bar is only 25px
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString(upper(name), 160, LIGHT_BAR_Y + LIGHT_BAR_HEIGHT / 2);
}


// ---------- HANDLE HARDWARE A/B/C BUTTONS ----------
// A = one settings sub-page to the left, C = one to the right (wraps,
// mirrors the SNAV nav-bar triangles). B = up a level (settings sub-page or
// Presets -> Light Main -> Light Select).
void handleHardwareButtons() {
  bool a = M5.BtnA.wasPressed();
  bool b = M5.BtnB.wasPressed();
  bool c = M5.BtnC.wasPressed();
  if (!a && !b && !c) return;

  unsigned long now = millis();
  if (now - lastInteractionTime < DEBOUNCE) return;
  lastInteractionTime = now;
  lastTouchTime = now;

  // Wake the display without navigating if it was asleep
  if (!displayOn) {
    M5.Display.setBrightness(128);
    displayOn = true;
    return;
  }

  if (a && IS_SETTINGS_PAGE(currentPage)) {
    uint8_t prev = (currentPage <= PAGE_HSV) ? PAGE_RANDOM : currentPage - 1;
    navigateToPage(prev, true);
  } else if (c && IS_SETTINGS_PAGE(currentPage)) {
    uint8_t next = (currentPage >= PAGE_RANDOM) ? PAGE_HSV : currentPage + 1;
    navigateToPage(next, true);
  } else if (b) {
    if (IS_SETTINGS_PAGE(currentPage) || currentPage == PAGE_PRESETS) {
      navigateToPage(PAGE_LIGHT_MAIN, true);
    } else if (currentPage == PAGE_LIGHT_MAIN) {
      navigateToPage(PAGE_LIGHT_SELECT, true);
    } else if (currentPage == PAGE_SETUP) {
      navigateToPage(PAGE_LIGHT_SELECT, true);
    }
  }
}

void drawUI() {
  M5.Display.fillScreen(TFT_BLACK);
  
  // Draw page-specific content
  switch (currentPage) {
    case PAGE_LIGHT_SELECT:   drawLightSelectPage();    break;
    case PAGE_LIGHT_MAIN:     drawLightMainPage();      break;
    case PAGE_PRESETS:        drawPresetsPage();        break;
    case PAGE_HSV:            drawHSVPage();            break;
    case PAGE_COLOR_SELECTOR: drawColorSelectorPage();  break;
    case PAGE_SETTINGS:       drawSettingsPage();       break;
    case PAGE_MODE:           drawModePage();           break;
    case PAGE_RANDOM:         drawRandomPage();         break;
    case PAGE_SETUP:          drawSetupPage();          break;
  }

  if (currentPage != PAGE_LOADING) {
    if (IS_SETTINGS_PAGE(currentPage) || currentPage == PAGE_PRESETS) drawPageTitle();
    drawBatteryIndicator();

    bool acActive = IS_SETTINGS_PAGE(currentPage);
    bool bActive  = IS_SETTINGS_PAGE(currentPage)
                 || currentPage == PAGE_PRESETS
                 || currentPage == PAGE_LIGHT_MAIN
                 || currentPage == PAGE_SETUP;
    if (acActive || bActive)
      drawButtonHint(acActive, bActive, acActive);
  }
}

// ---------- DRAW LIGHT BAR ----------
void drawLightBar() {
  if (numLights == 0) return;
  int barW = 320 / numLights;  // Width of each light's section

  for (int i = 0; i < numLights; i++) {
    int x = i * barW;

    // Get the color for this light
    uint8_t r, g, b;
    HSVtoRGB(lightHue[i], lightSat[i], lightVal[i], r, g, b);
    uint16_t color = M5.Display.color565(r, g, b);

    // Draw rectangle for this light
    M5.Display.fillRect(x, LIGHT_BAR_Y, barW, LIGHT_BAR_HEIGHT, color);

    // Draw white indicator line under active light (3px thick at bottom of bar)
    if (i == currentLight) {
      for (int line = 0; line < LIGHT_BAR_INDICATOR_HEIGHT; line++) {
        M5.Display.drawLine(x, LIGHT_BAR_Y + LIGHT_BAR_HEIGHT - LIGHT_BAR_INDICATOR_HEIGHT + line,
                            x + barW - 1, LIGHT_BAR_Y + LIGHT_BAR_HEIGHT - LIGHT_BAR_INDICATOR_HEIGHT + line,
                            TFT_WHITE);
      }
    }

    // Draw thin separator line between lights
    if (i < numLights - 1) {
      int lineX = (i + 1) * barW;
      M5.Display.drawLine(lineX, LIGHT_BAR_Y, lineX, LIGHT_BAR_Y + LIGHT_BAR_HEIGHT, TFT_BLACK);
    }
  }

}


// ---------- DRAW COLOR WHEEL ----------
// ---------- COLOR WHEEL CANVAS (pre-rendered, flicker-free) ----------

// Pre-render HSV gradient into wheelBg sprite (runs once on first page visit)
void buildColorWheel() {
  for (int y = 0; y < wheelHeight; y++) {
    float yNorm = (float)y / (wheelHeight - 1);
    uint8_t sat, val;
    if (yNorm < 0.5f) {
      sat = (uint8_t)(yNorm * 2.0f * 255);
      val = 255;
    } else {
      sat = 255;
      val = (uint8_t)((1.0f - yNorm) * 2.0f * 255);
    }
    for (int x = 0; x < WHEEL_WIDTH; x++) {
      uint8_t hue = (uint8_t)((float)x / (WHEEL_WIDTH - 1) * 255);
      uint8_t r, g, b;
      HSVtoRGB(hue, sat, val, r, g, b);
      wheelBg.drawPixel(x, y, wheelBg.color565(r, g, b));
    }
  }
  wheelReady = true;
}

// Blit background + cursor into canvas, then DMA-push to LCD
void drawColorWheelCanvas() {
  if (!wheelReady) buildColorWheel();
  wheelBg.pushSprite(&canvas, 0, 0);

  int cx = constrain((int)(cwX * (WHEEL_WIDTH  - 1)), 0, WHEEL_WIDTH  - 1);
  int cy = constrain((int)(cwY * (wheelHeight - 1)), 0, wheelHeight - 1);

  uint8_t r, g, b;
  HSVtoRGB(currentHue, currentSat, currentVal, r, g, b);
  uint16_t pickedCol = canvas.color565(r, g, b);

  canvas.fillCircle(cx, cy, 14, pickedCol);   // Larger cursor (radius 14)
  canvas.pushSprite(WHEEL_X, WHEEL_Y);        // DMA push to LCD
}

// Initialise cwX / cwY from the current HSV values so the cursor lands
// on the right spot when entering the color selector page
void syncCwFromColor() {
  cwX = (float)currentHue / 255.0f;
  float yNorm;
  if (currentSat < 255) {
    yNorm = (currentSat / 255.0f) * 0.5f;        // Top half (white → colour)
  } else {
    yNorm = 1.0f - (currentVal / 255.0f) * 0.5f; // Bottom half (colour → black)
  }
  cwY = yNorm;
}

// ---------- DRAW BATTERY INDICATOR ----------
void drawBatteryIndicator() {
  // Get battery voltage and percentage
  int batteryLevel = M5.Power.getBatteryLevel(); // Returns 0-100
  bool isCharging = M5.Power.isCharging();
  bool isUsbConnected = isCharging || (!isCore2 && M5.Power.Axp2101.isVBUS());

  // Determine color based on battery and power state
  uint16_t batteryColor;
  if (isUsbConnected) {
    // Blue when USB connected (charging or full on USB)
    batteryColor = M5.Display.color565(0, 150, 255);
  } else if (batteryLevel > 60) {
    // Green (full)
    batteryColor = M5.Display.color565(0, 255, 0);
  } else if (batteryLevel > 30) {
    // Orange (medium)
    batteryColor = M5.Display.color565(255, 165, 0);
  } else {
    // Red (low)
    batteryColor = M5.Display.color565(255, 0, 0);
  }
  
  // Clear the indicator area (text + dot) before redrawing to avoid ghosting
  M5.Display.fillRect(270, 0, 50, 14, TFT_BLACK);

  // Draw percentage text just left of the dot
  char buf[6];
  snprintf(buf, sizeof(buf), "%d%%", batteryLevel);
  M5.Display.setFont(&fonts::Font0);
  M5.Display.setTextSize(1.0f);
  M5.Display.setTextDatum(middle_right);
  M5.Display.setTextColor(M5.Display.color565(100, 100, 100), TFT_BLACK);
  M5.Display.drawString(buf, BATTERY_INDICATOR_X - BATTERY_INDICATOR_RADIUS - 3, BATTERY_INDICATOR_Y + 1);

  // Draw battery indicator circle
  M5.Display.fillCircle(BATTERY_INDICATOR_X, BATTERY_INDICATOR_Y, BATTERY_INDICATOR_RADIUS, batteryColor);
}

// ---------- SWITCH TO LIGHT ----------
void switchToLight(uint8_t lightIndex) {
  if (lightIndex >= (uint8_t)numLights) return;

  // Flush current light's working state back to its array slot
  lightHue[currentLight]     = currentHue;
  lightSat[currentLight]     = currentSat;
  lightVal[currentLight]     = currentVal;
  lightOn[currentLight]      = currentOn;
  lightMode[currentLight]    = currentMode;
  lightSpeed[currentLight]   = currentSpeed;
  lightFadeout[currentLight] = currentFadeout;
  lightFx[currentLight]      = currentFx;

  // Switch to new light
  currentLight = lightIndex;

  // Load new light's values
  currentHue     = lightHue[currentLight];
  currentSat     = lightSat[currentLight];
  currentVal     = lightVal[currentLight];
  currentOn      = lightOn[currentLight];
  currentMode    = lightMode[currentLight];
  currentSpeed   = lightSpeed[currentLight];
  currentFadeout = lightFadeout[currentLight];
  currentFx      = lightFx[currentLight];

  Serial.printf("Switched to Light %d (%s) H=%d S=%d V=%d ON=%d Mode=%d Speed=%d Fade=%d Fx=%d\n",
                currentLight + 1, lightNames[currentLight],
                currentHue, currentSat, currentVal, currentOn, currentMode, currentSpeed, currentFadeout, currentFx);

  // Update light bar to show active light indicator
  drawLightBar();
  drawBatteryIndicator();

  // Send color to newly selected light
  sendColorData();
}

// ---------- DRAW SETUP CUBE ICON ----------
// Draws an isometric-style cube (top + left + right face) centred at (cx, cy).
// s = half-width of the cube (diamond half-span).
// Small circle used as the setup button indicator.
void drawSetupDot(int cx, int cy, uint16_t col) {
  M5.Display.fillCircle(cx, cy, 8, col);
}

// ---------- DRAW SETUP PAGE ----------
void drawSetupPage() {
  M5.Display.fillRect(0, WHEEL_Y, 320, SNAV_Y - WHEEL_Y, TFT_BLACK);

  uint16_t grey   = M5.Display.color565(100, 100, 100);
  uint16_t white  = TFT_WHITE;
  uint16_t active = M5.Display.color565(180, 180, 180);

  const int rowH  = 50;
  const int startY = WHEEL_Y + 10;
  const int labelX = 20;
  const int btnX   = 240;
  const int btnW   = 60;
  const int btnH   = 32;

  struct { const char* label; bool value; const char* on; const char* off; } toggles[] = {
    { "Beep",        beepEnabled,       "ON",    "OFF"  },
    { "Auto Return", autoReturnEnabled, "ON",    "OFF"  },
    { "Font Size",   uiFontSize > 1,    "LARGE", "SMALL"},
  };

  for (int i = 0; i < 3; i++) {
    int y = startY + i * rowH;
    // Label
    M5.Display.setFont(uiFont());
    M5.Display.setTextSize(1);
    M5.Display.setTextDatum(middle_left);
    M5.Display.setTextColor(grey, TFT_BLACK);
    M5.Display.drawString(toggles[i].label, labelX, y + btnH / 2);
    // Toggle button
    uint16_t btnCol = toggles[i].value ? active : M5.Display.color565(40, 40, 40);
    M5.Display.fillRect(btnX, y, btnW, btnH, btnCol);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(toggles[i].value ? TFT_BLACK : grey, btnCol);
    M5.Display.drawString(toggles[i].value ? toggles[i].on : toggles[i].off,
                          btnX + btnW / 2, y + btnH / 2);
  }
}

// ---------- DRAW LIGHT SELECT PAGE ----------
void drawLightSelectPage() {
  if (numLights == 0) {
    // No lights found — show message only
    M5.Display.setFont(uiFont());
    M5.Display.setTextSize(1);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("NO DEVICES", 160, 100);
    M5.Display.drawString("FOUND", 160, 120);
    M5.Display.setTextColor(M5.Display.color565(100, 100, 100), TFT_BLACK);
    M5.Display.drawString("TAP TO SCAN", 160, 150);
    drawSetupDot(20, 20, M5.Display.color565(90, 90, 90));
    return;
  }

  int squareSize = 80;
  int totalWidth = (squareSize * numLights) + (BUTTON_SPACING * (numLights - 1));
  int startX = (320 - totalWidth) / 2;
  int y = (240 - squareSize) / 2;

  for (int i = 0; i < numLights; i++) {
    int x = startX + (i * (squareSize + BUTTON_SPACING));

    uint8_t r, g, b;
    HSVtoRGB(lightHue[i], lightSat[i], lightVal[i], r, g, b);
    uint16_t color = M5.Display.color565(r, g, b);
    M5.Display.fillRect(x, y, squareSize, squareSize, color);

    // If OFF, overlay black triangle on top-left diagonal
    if (!lightOn[i]) {
      for (int py = 0; py < squareSize; py++) {
        for (int px = 0; px < squareSize; px++) {
          if (px + py < squareSize) {
            M5.Display.drawPixel(x + px, y + py, TFT_BLACK);
          }
        }
      }
    }

    // Draw label below square
    M5.Display.setFont(uiFont());
    M5.Display.setTextColor(M5.Display.color565(100, 100, 100), TFT_BLACK);
    M5.Display.setTextDatum(top_center);
    M5.Display.setTextSize(1);
    M5.Display.drawString(upper(lightNames[i]), x + squareSize / 2, y + squareSize + 6);
  }

  // Setup diamond — always visible in upper left
  drawSetupDot(20, 20, M5.Display.color565(90, 90, 90));
}

// ---------- DRAW LIGHT MAIN PAGE ----------
void drawLightMainPage() {
  // No title - just 3 squares in a line with labels
  
  // Calculate square dimensions
  int squareSize = 80;  // Size of each square
  int totalWidth = (squareSize * 3) + (BUTTON_SPACING * 2);
  int startX = (320 - totalWidth) / 2;  // Center horizontally
  int y = (240 - squareSize) / 2;  // Center vertically
  
  const char* labels[3] = {"On/Off", "Presets", "Settings"};
  
  for (int i = 0; i < 3; i++) {
    int x = startX + (i * (squareSize + BUTTON_SPACING));
    
    if (i == 0) {
      // ON/OFF button - diagonal pattern: black top-left, white bottom-right
      // First fill with white
      M5.Display.fillRect(x, y, squareSize, squareSize, TFT_WHITE);
      
      // Fill top-left diagonal half with black
      for (int py = 0; py < squareSize; py++) {
        for (int px = 0; px < squareSize; px++) {
          // Top-left diagonal: if px + py < squareSize
          if (px + py < squareSize) {
            M5.Display.drawPixel(x + px, y + py, TFT_BLACK);
          }
        }
      }
      
    } else if (i == 1) {
      // Color button - always show exact color, overlay black triangle if OFF
      uint8_t r, g, b;
      HSVtoRGB(currentHue, currentSat, currentVal, r, g, b);
      uint16_t color = M5.Display.color565(r, g, b);
      M5.Display.fillRect(x, y, squareSize, squareSize, color);
      
      // If OFF, overlay black triangle on top-left diagonal
      if (!currentOn) {
        for (int py = 0; py < squareSize; py++) {
          for (int px = 0; px < squareSize; px++) {
            if (px + py < squareSize) {
              M5.Display.drawPixel(x + px, y + py, TFT_BLACK);
            }
          }
        }
      }
      
    } else {
      // Settings button - filled white square
      M5.Display.fillRect(x, y, squareSize, squareSize, TFT_WHITE);
    }
    
    // Draw label below square
    M5.Display.setFont(uiFont());
    M5.Display.setTextColor(M5.Display.color565(100, 100, 100));  // Dark grey
    M5.Display.setTextDatum(top_center);
    M5.Display.setTextSize(1);
    M5.Display.drawString(upper(labels[i]), x + squareSize/2, y + squareSize + 6);
  }
}

// ---------- DRAW COLOR SELECTOR PAGE ----------
void drawColorSelectorPage() {
  syncCwFromColor();
  drawColorWheelCanvas();
}

// ---------- DRAW HSV PAGE ----------
void drawHSVPage() {
  int sliderWidth  = 80;
  int sliderHeight = 150 + NAV_EXTRA;
  int startX       = (320 - (sliderWidth * 3 + BUTTON_SPACING * 2)) / 2;
  int centerY      = (WHEEL_Y + SNAV_Y) / 2 - 15 + NAV_EXTRA / 2;

  // Hue (0-255)
  drawVerticalSlider(startX, centerY, sliderWidth, sliderHeight, currentHue, 0, 255);
  drawSliderLabel(startX, centerY, sliderWidth, sliderHeight, "Hue");

  // Saturation (0-255)
  drawVerticalSlider(startX + (sliderWidth + BUTTON_SPACING), centerY, sliderWidth, sliderHeight, currentSat, 0, 255);
  drawSliderLabel(startX + (sliderWidth + BUTTON_SPACING), centerY, sliderWidth, sliderHeight, "Sat");

  // Brightness (0-255)
  drawVerticalSlider(startX + (sliderWidth + BUTTON_SPACING) * 2, centerY, sliderWidth, sliderHeight, currentVal, 0, 255);
  drawSliderLabel(startX + (sliderWidth + BUTTON_SPACING) * 2, centerY, sliderWidth, sliderHeight, "Bright");
}

// ---------- DRAW MODE PAGE ----------
void drawModePage() {
  int squareSize = 80;
  int totalWidth = (squareSize * 2) + BUTTON_SPACING;
  int startX     = (320 - totalWidth) / 2;
  int y          = (240 - squareSize) / 2;
  int leftX      = startX;
  int rightX     = startX + squareSize + BUTTON_SPACING;

  // Clear content area
  M5.Display.fillRect(0, WHEEL_Y, 320, SNAV_Y - WHEEL_Y, TFT_BLACK);

  // Mode name centered above the buttons
  char modeName[MAX_MODE_NAME_LEN + 1];
  if (lightModeNamesLoaded[currentLight] && currentMode < MAX_MODES_REMOTE) {
    strncpy(modeName, lightModeNames[currentLight][currentMode], sizeof(modeName) - 1);
    modeName[sizeof(modeName) - 1] = '\0';
  } else {
    sprintf(modeName, "Mode %d", currentMode);
  }
  M5.Display.setFont(uiFont());
  M5.Display.setTextColor(TFT_WHITE);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString(upper(modeName), 160, y - 31);

  // Prev button
  M5.Display.fillRect(leftX, y, squareSize, squareSize, TFT_WHITE);
  M5.Display.setFont(uiFont());
  M5.Display.setTextColor(M5.Display.color565(100, 100, 100));
  M5.Display.setTextDatum(top_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString("PREV", leftX + squareSize / 2, y + squareSize + 6);

  // Next button
  M5.Display.fillRect(rightX, y, squareSize, squareSize, TFT_WHITE);
  M5.Display.setFont(uiFont());
  M5.Display.setTextColor(M5.Display.color565(100, 100, 100));
  M5.Display.setTextDatum(top_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString("NEXT", rightX + squareSize / 2, y + squareSize + 6);
}

// ---------- DRAW RANDOM PAGE ----------
void drawRandomPage() {
  // Clear content area
  M5.Display.fillRect(0, WHEEL_Y, 320, SNAV_Y - WHEEL_Y, TFT_BLACK);

  int diceSize = 80;
  int x = (320 - diceSize) / 2;
  int y = (240 - diceSize) / 2;

  M5.Display.fillRect(x, y, diceSize, diceSize, TFT_WHITE);
  drawDiceFace(x, y, diceSize, diceFace);
}

// ---------- DRAW SETTINGS PAGE ----------
void drawSettingsPage() {
  // 3 vertical sliders: FX, Speed, Fade
  int sliderWidth  = 80;
  int sliderHeight = 150 + NAV_EXTRA;
  int startX       = (320 - (sliderWidth * 3 + BUTTON_SPACING * 2)) / 2;
  int centerY      = (WHEEL_Y + SNAV_Y) / 2 - 15 + NAV_EXTRA / 2;

  // FX (0-255)
  drawVerticalSlider(startX, centerY, sliderWidth, sliderHeight, currentFx, 0, 255);
  drawSliderLabel(startX, centerY, sliderWidth, sliderHeight, "FX");

  // Speed (0-255)
  drawVerticalSlider(startX + (sliderWidth + BUTTON_SPACING), centerY, sliderWidth, sliderHeight, currentSpeed, 0, 255);
  drawSliderLabel(startX + (sliderWidth + BUTTON_SPACING), centerY, sliderWidth, sliderHeight, "Speed");

  // Fadeout (0-255)
  drawVerticalSlider(startX + (sliderWidth + BUTTON_SPACING) * 2, centerY, sliderWidth, sliderHeight, currentFadeout, 0, 255);
  drawSliderLabel(startX + (sliderWidth + BUTTON_SPACING) * 2, centerY, sliderWidth, sliderHeight, "Fade");
}

// Helper function to draw vertical slider with fill from bottom
void drawVerticalSlider(int x, int centerY, int width, int height, int value, int minVal, int maxVal) {
  int y = centerY - height/2;
  
  // Draw dark grey background (no border)
  uint16_t darkGrey = M5.Display.color565(40, 40, 40);
  M5.Display.fillRect(x, y, width, height, darkGrey);
  
  // Calculate fill percentage
  float fillPercent = (float)(value - minVal) / (float)(maxVal - minVal);
  int fillHeight = (int)(height * fillPercent);
  
  // Fill from bottom up with white (always draw at least 1 pixel if value > minVal)
  if (fillHeight > 0) {
    M5.Display.fillRect(x, y + height - fillHeight, width, fillHeight, TFT_WHITE);
  } else if (value > minVal) {
    // Draw at least 1 pixel for non-zero values
    M5.Display.fillRect(x, y + height - 1, width, 1, TFT_WHITE);
  }
}

// Helper function to draw label below slider
void drawSliderLabel(int x, int centerY, int width, int height, const char* label) {
  int y = centerY + height/2 + 6;  // 6px below slider

  M5.Display.setFont(uiFont());  // Small sans-serif font
  M5.Display.setTextColor(M5.Display.color565(100, 100, 100));  // Dark grey
  M5.Display.setTextDatum(top_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString(upper(label), x + width/2, y);
}

// ---------- DRAW DICE FACE ----------
// Draws a dice pip pattern (1-6) centered within an x,y / size×size square.
void drawDiceFace(int x, int y, int size, int face) {
  int pad = size / 5;
  int cx[3] = { x + pad, x + size / 2, x + size - pad };
  int cy[3] = { y + pad, y + size / 2, y + size - pad };
  int r = size / 12;
  uint16_t col = TFT_BLACK;

  switch (face) {
    case 1:
      M5.Display.fillCircle(cx[1], cy[1], r, col);
      break;
    case 2:
      M5.Display.fillCircle(cx[0], cy[0], r, col);
      M5.Display.fillCircle(cx[2], cy[2], r, col);
      break;
    case 3:
      M5.Display.fillCircle(cx[0], cy[0], r, col);
      M5.Display.fillCircle(cx[1], cy[1], r, col);
      M5.Display.fillCircle(cx[2], cy[2], r, col);
      break;
    case 4:
      M5.Display.fillCircle(cx[0], cy[0], r, col);
      M5.Display.fillCircle(cx[2], cy[0], r, col);
      M5.Display.fillCircle(cx[0], cy[2], r, col);
      M5.Display.fillCircle(cx[2], cy[2], r, col);
      break;
    case 5:
      M5.Display.fillCircle(cx[0], cy[0], r, col);
      M5.Display.fillCircle(cx[2], cy[0], r, col);
      M5.Display.fillCircle(cx[1], cy[1], r, col);
      M5.Display.fillCircle(cx[0], cy[2], r, col);
      M5.Display.fillCircle(cx[2], cy[2], r, col);
      break;
    case 6:
      M5.Display.fillCircle(cx[0], cy[0], r, col);
      M5.Display.fillCircle(cx[2], cy[0], r, col);
      M5.Display.fillCircle(cx[0], cy[1], r, col);
      M5.Display.fillCircle(cx[2], cy[1], r, col);
      M5.Display.fillCircle(cx[0], cy[2], r, col);
      M5.Display.fillCircle(cx[2], cy[2], r, col);
      break;
  }
}

// ---------- ROLL RANDOM COLOR ----------
// Rolls the dice face to a different number and randomizes the current
// light's mode, color, speed and fadeout. Caller is responsible for
// sendColorData() / playClick() / redrawing.
void rollRandomColor() {
  uint8_t newFace;
  do { newFace = random(1, 7); } while (newFace == diceFace);
  diceFace = newFace;

  currentMode    = random(0, lightMaxMode[currentLight] + 1);
  currentHue     = random(256);
  currentSat     = random(100, 256);
  currentVal     = random(80, 256);
  currentSpeed   = random(256);
  currentFadeout = random(256);
  currentFx      = random(256);
  lightMode[currentLight]    = currentMode;
  lightHue[currentLight]     = currentHue;
  lightSat[currentLight]     = currentSat;
  lightVal[currentLight]     = currentVal;
  lightSpeed[currentLight]   = currentSpeed;
  lightFadeout[currentLight] = currentFadeout;
  lightFx[currentLight]      = currentFx;
}

// Draw mode +/- buttons: two square white buttons (width × width).
// "+" top-aligned with sliders, "−" bottom-aligned with sliders.
void drawModeButtons(int x, int centerY, int width, int height, int value) {
  int btnH   = width;                   // Square: 60×60
  int top    = centerY - height / 2;   // Top of slider area    (y=40)
  int bottom = centerY + height / 2;   // Bottom of slider area (y=200)

  // Clear entire column so the gap between buttons is always black
  M5.Display.fillRect(x, top, width, height, TFT_BLACK);

  // "+" button — top-aligned
  M5.Display.fillRect(x, top, width, btnH, TFT_WHITE);
  M5.Display.setFont(&fonts::Font4);
  M5.Display.setTextColor(TFT_BLACK);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString("+", x + width/2, top + btnH/2);

  // "−" button — bottom-aligned
  int minusBtnY = bottom - btnH;
  M5.Display.fillRect(x, minusBtnY, width, btnH, TFT_WHITE);
  M5.Display.setFont(&fonts::Font4);
  M5.Display.setTextColor(TFT_BLACK);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextSize(1);
  M5.Display.drawString("-", x + width/2, minusBtnY + btnH/2);
}

// ---------- NAVIGATE TO PAGE ----------
void navigateToPage(uint8_t page, bool playSound) {
  // Play subtle click sound only if requested (button press, not auto-return)
  if (playSound) {
    playClick();  // 4kHz for 20ms - subtle click
  }
  
  previousPage = currentPage;
  currentPage = page;
  if (IS_SETTINGS_PAGE(page)) lastSettingsPage = page;
  lastPageChangeTime = millis();
  ignoreFirstTouch = true;  // Ignore the first touch after arriving on new page
  drawUI();
}

// ---------- CHECK AUTO RETURN ----------
void checkAutoReturn() {
  // Feature can be toggled via the triangle button in the top-left of the light bar
  if (!autoReturnEnabled) return;

  // Only auto-return if not on Light Select page
  if (currentPage == PAGE_LIGHT_SELECT) {
    return;
  }
  
  unsigned long now = millis();
  if (now - lastPageChangeTime >= AUTO_RETURN_TIMEOUT) {
    if (currentPage == PAGE_LIGHT_MAIN) {
      navigateToPage(PAGE_LIGHT_SELECT);
    } else if (currentPage == PAGE_SETUP) {
      navigateToPage(PAGE_LIGHT_SELECT);
    } else {
      navigateToPage(PAGE_LIGHT_MAIN);
    }
  }
}

// ---------- HANDLE TOUCH ----------
// ---------- HANDLE TOUCH ----------
void handleTouch() {
  auto touch = M5.Touch.getDetail();
  int touchX = touch.x;
  int touchY = touch.y;
  
  // Debounce for button taps — skip when already dragging a slider
  unsigned long now = millis();
  bool onSliderPage = (currentPage == PAGE_HSV || currentPage == PAGE_SETTINGS);
  if (!(onSliderPage && wasTouching) && now - lastInteractionTime < DEBOUNCE) {
    wasTouching = true;
    return;
  }
  
  // Reset auto-return timer on any touch (except setup page — auto-return must still fire there)
  if (currentPage != PAGE_SETUP) lastPageChangeTime = now;


  switch (currentPage) {
    case PAGE_LIGHT_SELECT:
      {
        // Diamond (setup) button — upper left, always present
        if (touchX >= 0 && touchX <= 44 && touchY >= 0 && touchY <= 44) {
          lastInteractionTime = now;
          playClick();
          navigateToPage(PAGE_SETUP);
          wasTouching = true;
          return;
        }

        if (numLights == 0) {
          lastInteractionTime = now;
          rescanDevices();
          wasTouching = true;
          return;
        }

        int squareSize = 80;
        int totalWidth = (squareSize * numLights) + (BUTTON_SPACING * (numLights - 1));
        int startX = (320 - totalWidth) / 2;
        int y = (240 - squareSize) / 2;

        for (int i = 0; i < numLights; i++) {
          int x = startX + (i * (squareSize + BUTTON_SPACING));

          if (touchX >= x && touchX <= x + squareSize &&
              touchY >= y && touchY <= y + squareSize) {
            currentLight = i;
            currentHue     = lightHue[currentLight];
            currentSat     = lightSat[currentLight];
            currentVal     = lightVal[currentLight];
            currentOn      = lightOn[currentLight];
            currentMode    = lightMode[currentLight];
            currentSpeed   = lightSpeed[currentLight];
            currentFadeout = lightFadeout[currentLight];
            currentFx      = lightFx[currentLight];
            // Proactively request presets so they're ready when the user opens Presets
            if (!lightPresetsLoaded[currentLight]) {
              struct_message req = {};
              req.magic = LIGHT_PROTOCOL_MAGIC;
              req.requestPresets = true;
              esp_now_send(lightMacAddresses[currentLight], (uint8_t*)&req, sizeof(req));
            }
            lastInteractionTime = now;
            navigateToPage(PAGE_LIGHT_MAIN, true);
            wasTouching = true;
            return;
          }
        }
      }
      break;
      
    case PAGE_LIGHT_MAIN:
      {
        int squareSize = 80;
        int totalWidth = (squareSize * 3) + (BUTTON_SPACING * 2);
        int startX = (320 - totalWidth) / 2;
        int y = (240 - squareSize) / 2;
        
        for (int i = 0; i < 3; i++) {
          int x = startX + (i * (squareSize + BUTTON_SPACING));
          
          if (touchX >= x && touchX <= x + squareSize &&
              touchY >= y && touchY <= y + squareSize) {
            
            lastInteractionTime = now;
            
            if (i == 0) {
              // ON/OFF toggle
              playClick();  // Click sound
              currentOn = !currentOn;
              lightOn[currentLight] = currentOn;
              sendColorData();
              
              // Redraw only the middle color button
              int colorX = startX + (1 * (squareSize + BUTTON_SPACING));
              uint8_t r, g, b;
              HSVtoRGB(currentHue, currentSat, currentVal, r, g, b);
              uint16_t color = M5.Display.color565(r, g, b);
              M5.Display.fillRect(colorX, y, squareSize, squareSize, color);
              if (!currentOn) {
                for (int py = 0; py < squareSize; py++) {
                  for (int px = 0; px < squareSize; px++) {
                    if (px + py < squareSize) {
                      M5.Display.drawPixel(colorX + px, y + py, TFT_BLACK);
                    }
                  }
                }
              }
            } else if (i == 1) {
              navigateToPage(PAGE_PRESETS, true);
            } else if (i == 2) {
              navigateToPage(lastSettingsPage, true);  // Return to last visited settings sub-page
            }
            
            wasTouching = true;
            return;
          }
        }
      }
      break;
      
    case PAGE_PRESETS:
      {
        const int sqW = 60, cols = 4;
        const int spacing = 10;
        const int startX = 25;
        const int rowY[2] = { 36, 126 };

        uint8_t count = lightPresetCount[currentLight];
        for (int i = 0; i < count; i++) {
          int col = i % cols;
          int row = i / cols;
          int x = startX + col * (sqW + spacing);
          int y = rowY[row];

          if (touchX >= x && touchX < x + sqW &&
              touchY >= y && touchY < y + sqW) {
            currentHue     = lightPresets[currentLight][i].h;
            currentSat     = lightPresets[currentLight][i].s;
            currentVal     = lightPresets[currentLight][i].v;
            currentOn      = lightPresets[currentLight][i].power;
            currentMode    = lightPresets[currentLight][i].mode;
            currentSpeed   = lightPresets[currentLight][i].speed;
            currentFadeout = lightPresets[currentLight][i].fadeout;
            currentFx      = lightPresets[currentLight][i].fx;
            lightHue[currentLight]     = currentHue;
            lightSat[currentLight]     = currentSat;
            lightVal[currentLight]     = currentVal;
            lightOn[currentLight]      = currentOn;
            lightMode[currentLight]    = currentMode;
            lightSpeed[currentLight]   = currentSpeed;
            lightFadeout[currentLight] = currentFadeout;
            lightFx[currentLight]      = currentFx;
            lastInteractionTime = now;
            playClick();
            sendColorData();
            wasTouching = true;
            return;
          }
        }
      }
      break;

    case PAGE_COLOR_SELECTOR:
      {
        // Color wheel does not use debounce (needs continuous dragging)
        if (touchX >= WHEEL_X && touchX < WHEEL_X + WHEEL_WIDTH &&
            touchY >= WHEEL_Y && touchY < WHEEL_Y + wheelHeight) {

          // If light is off, turn it on when user selects a color
          if (!currentOn) {
            currentOn = true;
            lightOn[currentLight] = true;
          }

          // Edge-snap: touching within 12 px of an edge maps to exactly 0 or 1
          #define WHEEL_SNAP 12
          cwX = constrain((float)(touchX - WHEEL_X - WHEEL_SNAP) / (WHEEL_WIDTH  - WHEEL_SNAP * 2), 0.0f, 1.0f);
          cwY = constrain((float)(touchY - WHEEL_Y - WHEEL_SNAP) / (wheelHeight - WHEEL_SNAP * 2), 0.0f, 1.0f);

          currentHue = (uint8_t)(cwX * 255.0f);
          float yNorm = cwY;
          if (yNorm < 0.5f) {
            currentSat = (uint8_t)(yNorm * 2.0f * 255.0f);
            currentVal = 255;
          } else {
            currentSat = 255;
            currentVal = (uint8_t)((1.0f - yNorm) * 2.0f * 255.0f);
          }

          lightHue[currentLight] = currentHue;
          lightSat[currentLight] = currentSat;
          lightVal[currentLight] = currentVal;

          drawColorWheelCanvas();
          sendColorData();
        }
      }
      break;

    case PAGE_HSV:
      {
        int sliderWidth  = 80;
        int sliderHeight = 150 + NAV_EXTRA;
        int startX       = (320 - (sliderWidth * 3 + BUTTON_SPACING * 2)) / 2;
        int centerY      = (WHEEL_Y + SNAV_Y) / 2 - 15 + NAV_EXTRA / 2;
        int sliderY      = centerY - sliderHeight / 2;

        int column = -1;
        for (int col = 0; col < 3; col++) {
          int colX = startX + col * (sliderWidth + BUTTON_SPACING);
          if (touchX >= colX && touchX <= colX + sliderWidth) {
            column = col;
            break;
          }
        }

        if (column >= 0) {
          int constrainedY = constrain(touchY, sliderY, sliderY + sliderHeight);
          float yPercent = 1.0 - ((float)(constrainedY - sliderY) / (float)sliderHeight);
          yPercent = constrain(yPercent, 0.0, 1.0);

          int newValue = (int)(yPercent * 255);
          int oldValue = 0;

          if (column == 0) {
            oldValue = currentHue;
            currentHue = constrain(newValue, 0, 255);
            lightHue[currentLight] = currentHue;
          } else if (column == 1) {
            oldValue = currentSat;
            currentSat = constrain(newValue, 0, 255);
            lightSat[currentLight] = currentSat;
          } else if (column == 2) {
            oldValue = currentVal;
            currentVal = constrain(newValue, 0, 255);
            lightVal[currentLight] = currentVal;
          }

          if (newValue != oldValue) {
            sliderWasUsed = true;
            sendColorData();
            int sliderX = startX + column * (sliderWidth + BUTTON_SPACING);
            uint8_t drawVal = (column == 0) ? currentHue : (column == 1) ? currentSat : currentVal;
            drawVerticalSlider(sliderX, centerY, sliderWidth, sliderHeight, drawVal, 0, 255);
          }
        }

        wasTouching = true;
      }
      break;

    case PAGE_SETTINGS:
      {
        // 3 sliders: FX, Speed, Fade
        int sliderWidth  = 80;
        int sliderHeight = 150 + NAV_EXTRA;
        int startX       = (320 - (sliderWidth * 3 + BUTTON_SPACING * 2)) / 2;
        int centerY      = (WHEEL_Y + SNAV_Y) / 2 - 15 + NAV_EXTRA / 2;
        int sliderY      = centerY - sliderHeight / 2;

        int column = -1;
        for (int col = 0; col < 3; col++) {
          int colX = startX + col * (sliderWidth + BUTTON_SPACING);
          if (touchX >= colX && touchX <= colX + sliderWidth) { column = col; break; }
        }

        if (column >= 0) {
          int constrainedY = constrain(touchY, sliderY, sliderY + sliderHeight);
          float yPercent   = 1.0f - ((float)(constrainedY - sliderY) / (float)sliderHeight);
          yPercent = constrain(yPercent, 0.0f, 1.0f);
          int newValue = (int)(yPercent * 255);
          int oldValue = 0;

          if (column == 0) {
            oldValue = currentFx;      currentFx      = constrain(newValue, 0, 255); lightFx[currentLight]      = currentFx;
          } else if (column == 1) {
            oldValue = currentSpeed;   currentSpeed   = constrain(newValue, 0, 255); lightSpeed[currentLight]   = currentSpeed;
          } else if (column == 2) {
            oldValue = currentFadeout; currentFadeout = constrain(newValue, 0, 255); lightFadeout[currentLight] = currentFadeout;
          }

          if (newValue != oldValue) {
            sliderWasUsed = true;
            sendColorData();
            int sliderX = startX + column * (sliderWidth + BUTTON_SPACING);
            uint8_t drawVal = (column == 0) ? currentFx : (column == 1) ? currentSpeed : currentFadeout;
            drawVerticalSlider(sliderX, centerY, sliderWidth, sliderHeight, drawVal, 0, 255);
          }
        }

        wasTouching = true;
      }
      break;

    case PAGE_MODE:
      {
        int squareSize = 80;
        int totalWidth = (squareSize * 2) + BUTTON_SPACING;
        int startX     = (320 - totalWidth) / 2;
        int leftX      = startX;
        int rightX     = startX + squareSize + BUTTON_SPACING;
        int btnY       = (240 - squareSize) / 2;

        if (!wasTouching) {
          int oldMode = currentMode;
          bool changed = false;

          if (touchX >= leftX && touchX <= leftX + squareSize &&
              touchY >= btnY  && touchY <= btnY + squareSize) {
            currentMode = (currentMode <= 0) ? lightMaxMode[currentLight] : currentMode - 1;
            changed = (currentMode != oldMode);
          } else if (touchX >= rightX && touchX <= rightX + squareSize &&
                     touchY >= btnY   && touchY <= btnY + squareSize) {
            currentMode = (currentMode >= lightMaxMode[currentLight]) ? 0 : currentMode + 1;
            changed = (currentMode != oldMode);
          }

          if (changed) {
            lightMode[currentLight] = currentMode;
            sendColorData();
            playClick();
            drawModePage();
          }
        }

        wasTouching = true;
      }
      break;

    case PAGE_RANDOM:
      {
        if (!wasTouching) {
          rollRandomColor();
          sendColorData();
          playClick();
          drawRandomPage();
        }
        wasTouching = true;
      }
      break;

    case PAGE_SETUP:
      {
        if (!wasTouching) {
          const int btnX = 240, btnW = 60, btnH = 32;
          const int startY = WHEEL_Y + 10, rowH = 50;
          for (int i = 0; i < 3; i++) {
            int y = startY + i * rowH;
            if (touchX >= btnX && touchX <= btnX + btnW &&
                touchY >= y    && touchY <= y + btnH) {
              playClick();
              if      (i == 0) beepEnabled       = !beepEnabled;
              else if (i == 1) autoReturnEnabled  = !autoReturnEnabled;
              else if (i == 2) uiFontSize         = (uiFontSize == 1) ? 2 : 1;
              saveSetupPrefs();
              drawSetupPage();
              break;
            }
          }
        }
        wasTouching = true;
      }
      break;
  }
  
  wasTouching = true;
}

// ---------- CHECK SLEEP ----------
void checkSleep() {
  unsigned long now = millis();
  unsigned long timeSinceTouch = now - lastTouchTime;
  
  // Check for device movement (pickup detection)
  if (!displayOn || timeSinceTouch >= DISPLAY_TIMEOUT) {
    if (checkAccelerometer()) {
      // Device was picked up - just turn on backlight (no redraw needed)
      if (!displayOn) {
        Serial.println(">>> Device picked up - waking display <<<");
        M5.Display.setBrightness(128);
        displayOn = true;
        // No drawUI() call - display content is preserved!
      }
      lastTouchTime = millis(); // Reset timeout
    }
  }
  
  // Display timeout - just turn off backlight
  if (displayOn && timeSinceTouch >= DISPLAY_TIMEOUT) {
    Serial.println("Display timeout - turning off backlight (pickup to wake)");
    M5.Display.setBrightness(0);
    displayOn = false;
  }

  // Auto power off after 2 minutes of inactivity (only when not charging)
  bool usbPresent = M5.Power.isCharging() || (!isCore2 && M5.Power.Axp2101.isVBUS());
  if (timeSinceTouch >= POWER_OFF_TIMEOUT && !usbPresent) {
    Serial.println("Auto power off — no activity and not charging");
    showShutdownAnimation();
  }
}

// ---------- SETUP ACCELEROMETER ----------
// Write one byte to MPU6886 on the internal I2C bus
static void mpu6886Write(uint8_t reg, uint8_t val) {
  M5.In_I2C.writeRegister8(0x68, reg, val, 400000UL);
}

// Read one byte from MPU6886
static uint8_t mpu6886Read(uint8_t reg) {
  return M5.In_I2C.readRegister8(0x68, reg, 400000UL);
}

// Read 6 bytes (3 × int16) accel data from MPU6886
static bool mpu6886ReadAccel(float &ax, float &ay, float &az) {
  uint8_t buf[6];
  if (!M5.In_I2C.readRegister(0x68, 0x3B, buf, 6, 400000UL)) return false;
  // ±2 g range → 16384 LSB/g
  ax = (int16_t)(buf[0] << 8 | buf[1]) / 16384.0f;
  ay = (int16_t)(buf[2] << 8 | buf[3]) / 16384.0f;
  az = (int16_t)(buf[4] << 8 | buf[5]) / 16384.0f;
  return true;
}

void setupAccelerometer() {
  // M5.begin() already initialised the built-in IMU — log what was detected
  auto imuType = M5.Imu.getType();
  Serial.printf("Built-in IMU type: %d (%s)\n", imuType,
    imuType == m5::imu_t::imu_none    ? "none" :
    imuType == m5::imu_t::imu_mpu6886 ? "MPU6886" :
    imuType == m5::imu_t::imu_sh200q  ? "SH200Q" :
    imuType == m5::imu_t::imu_mpu9250 ? "MPU9250" :
    imuType == m5::imu_t::imu_bmi270  ? "BMI270" : "unknown");

  delay(50);
  if (imuType != m5::imu_t::imu_none) {
    auto ok = M5.Imu.update();
    if (ok) {
      auto d = M5.Imu.getImuData();
      Serial.printf("Built-in IMU OK — accel: X=%.2f Y=%.2f Z=%.2f\n",
                    d.accel.x, d.accel.y, d.accel.z);
    } else {
      Serial.println("WARNING: built-in IMU update failed");
    }
  }

  // Probe M5Go Bottom2 MPU6886 at I2C 0x68
  // WHO_AM_I register (0x75) returns 0x19 for MPU6886
  uint8_t whoami = mpu6886Read(0x75);
  if (whoami == 0x19) {
    mpu6886Write(0x6B, 0x00);  // wake up, internal oscillator
    mpu6886Write(0x1C, 0x00);  // accel ±2 g
    hasBottomIMU = true;
    float ax, ay, az;
    mpu6886ReadAccel(ax, ay, az);
    Serial.printf("Bottom MPU6886 OK — accel: X=%.2f Y=%.2f Z=%.2f\n", ax, ay, az);
  } else {
    Serial.printf("Bottom MPU6886 not found (WHO_AM_I=0x%02X)\n", whoami);
  }
}

// ---------- CHECK ACCELEROMETER ----------
bool checkAccelerometer() {
  static float lastX = 0, lastY = 0, lastZ = 0;
  static float lastBX = 0, lastBY = 0, lastBZ = 0;
  static bool initialized = false;
  static bool bottomInitialized = false;
  static unsigned long lastCheckTime = 0;
  unsigned long now = millis();

  if (now - lastCheckTime < 50) return false;
  lastCheckTime = now;

  bool motion = false;

  // --- Built-in IMU (BMI270 on CoreS3, MPU6886 on Core2) ---
  if (M5.Imu.getType() != m5::imu_t::imu_none && M5.Imu.update()) {
    auto data = M5.Imu.getImuData();
    if (!initialized) {
      lastX = data.accel.x; lastY = data.accel.y; lastZ = data.accel.z;
      initialized = true;
    } else {
      float maxDelta = max(abs(data.accel.x - lastX),
                      max(abs(data.accel.y - lastY),
                          abs(data.accel.z - lastZ)));
      lastX = data.accel.x; lastY = data.accel.y; lastZ = data.accel.z;
      if (maxDelta > ACCEL_THRESHOLD) {
        Serial.printf(">>> MOTION (built-in IMU) delta=%.2f g\n", maxDelta);
        motion = true;
      }
    }
  }

  // --- M5Go Bottom2 MPU6886 at I2C 0x68 ---
  if (hasBottomIMU) {
    float ax, ay, az;
    if (mpu6886ReadAccel(ax, ay, az)) {
      if (!bottomInitialized) {
        lastBX = ax; lastBY = ay; lastBZ = az;
        bottomInitialized = true;
      } else {
        float maxDelta = max(abs(ax - lastBX),
                        max(abs(ay - lastBY),
                            abs(az - lastBZ)));
        lastBX = ax; lastBY = ay; lastBZ = az;
        if (maxDelta > ACCEL_THRESHOLD) {
          Serial.printf(">>> MOTION (bottom MPU6886) delta=%.2f g\n", maxDelta);
          motion = true;
        }
      }
    }
  }

  return motion;
}

// ---------- UPPERCASE HELPER ----------
// Converts string to uppercase in a shared buffer — use immediately, don't store.
static char _upperBuf[32];
const char* upper(const char* s) {
  int i = 0;
  for (; s[i] && i < (int)sizeof(_upperBuf) - 1; i++)
    _upperBuf[i] = toupper((unsigned char)s[i]);
  _upperBuf[i] = '\0';
  return _upperBuf;
}

// ---------- CLICK FEEDBACK ----------
void playClick() {
  if (!beepEnabled) return;
  M5.Speaker.tone(4000, 10);
}

// ---------- HSV TO RGB CONVERSION ----------
void HSVtoRGB(uint8_t h, uint8_t s, uint8_t v, uint8_t &r, uint8_t &g, uint8_t &b) {
  if (s == 0) {
    r = g = b = v;
    return;
  }
  
  uint8_t region = h / 43;
  uint8_t remainder = (h - (region * 43)) * 6;
  
  uint8_t p = (v * (255 - s)) >> 8;
  uint8_t q = (v * (255 - ((s * remainder) >> 8))) >> 8;
  uint8_t t = (v * (255 - ((s * (255 - remainder)) >> 8))) >> 8;
  
  switch (region) {
    case 0:
      r = v; g = t; b = p;
      break;
    case 1:
      r = q; g = v; b = p;
      break;
    case 2:
      r = p; g = v; b = t;
      break;
    case 3:
      r = p; g = q; b = v;
      break;
    case 4:
      r = t; g = p; b = v;
      break;
    default:
      r = v; g = p; b = q;
      break;
  }
}


// ---------- M5GO LED BAR ----------
// Sets all 10 LEDs to the active light's color, or off if the light is off.
void updateM5GoLEDs() {
  if (currentOn) {
    uint8_t r, g, b;
    HSVtoRGB(currentHue, currentSat, currentVal, r, g, b);
    fill_solid(m5goLeds, M5GO_LED_NUM, CRGB(r, g, b));
  } else {
    fill_solid(m5goLeds, M5GO_LED_NUM, CRGB::Black);
  }
  FastLED.show();
}

// ---------- SHOW LOADING SCREEN ----------
void showLoadingScreen() {
  M5.Display.fillScreen(TFT_BLACK);

  int centerY    = 120;
  int lineHeight = 3;
  int margin     = 20;
  int maxWidth   = 320 - (2 * margin);
  int startX     = margin;
  int steps      = 20;

  for (int i = 0; i <= steps; i++) {
    int currentWidth = map(i, 0, steps, 0, maxWidth);
    M5.Display.fillRect(startX, centerY - lineHeight / 2, currentWidth, lineHeight, TFT_WHITE);
    // Fade LED bar in: brightness 0 → 64, warm white colour
    FastLED.setBrightness(map(i, 0, steps, 0, 64));
    fill_solid(m5goLeds, M5GO_LED_NUM, CRGB(255, 200, 120));
    FastLED.show();
    delay(15);
  }

  delay(100);
}

void showShutdownAnimation() {
  int centerY   = 120;
  int lineHeight = 3;
  int margin     = 20;
  int maxWidth   = 320 - (2 * margin);
  int startX     = margin;
  int steps      = 30;

  // Capture current LED color before we start fading
  uint8_t r = 255, g = 255, b = 255;
  if (currentOn) HSVtoRGB(currentHue, currentSat, currentVal, r, g, b);

  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.fillRect(startX, centerY - lineHeight / 2, maxWidth, lineHeight, TFT_WHITE);
  delay(200);

  int prevWidth = maxWidth;
  for (int i = steps - 1; i >= 0; i--) {
    int currentWidth = map(i, 0, steps, 0, maxWidth);
    M5.Display.fillRect(startX + currentWidth,
                        centerY - lineHeight / 2,
                        prevWidth - currentWidth,
                        lineHeight,
                        TFT_BLACK);
    prevWidth = currentWidth;
    // Fade LED bar out: brightness 64 → 0
    FastLED.setBrightness(map(i, 0, steps - 1, 0, 64));
    fill_solid(m5goLeds, M5GO_LED_NUM, CRGB(r, g, b));
    FastLED.show();
    delay(30);
  }

  fill_solid(m5goLeds, M5GO_LED_NUM, CRGB::Black);
  FastLED.show();
  delay(100);
  M5.Power.powerOff();
}

