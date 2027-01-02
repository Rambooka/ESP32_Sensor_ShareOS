// Room sensor -> serial + MQTT. Temperature and humidity from an AM2302 (DHT22)
// or DHT11, or temperature, humidity and air pressure from an AHT20+BMP280
// module.
//
// Which sensor a room has is set per room in platformio.ini (custom_sensor).
//
// Wiring (AM2302; a DHT11 module has just signal, + and -):
//   AM2302 pin 1 (VCC)  -> 3V3   (not 5V: the data line would then sit at 5 V)
//   AM2302 pin 2 (DATA) -> GPIO 4, plus a 4.7k-10k pull-up from DATA to 3V3
//                          (breakout-board modules already have the pull-up)
//   AM2302 pin 3        -> not connected
//   AM2302 pin 4 (GND)  -> GND
//
// Wiring (AHT20+BMP280 module, I2C):
//   VDD -> 3V3,  GND -> GND,  SDA -> GPIO 4,  SCL -> GPIO 5
//
// One code base for every room. There are two kinds of build:
//   room build  (pio run -e lounge-room -t upload): scripts/room_config.py
//               turns the room and the credentials in secrets.ini into the
//               defines DEVICE_NAME, WIFI_*, MQTT_*, STORE_KEY. On its first
//               start the board writes them into its flash.
//   type build  (pio run -e type-esp32s3-dht11): no room and no passwords
//               inside. It uses what the board holds in its flash, so one file
//               serves every board of that type. These are the files of the
//               Firmware Store app on the NAS.
//
// What is published, every 2.5 minutes, is the mean of the last 30 s of
// readings, not single readings, so the graphs are smooth.
//
// MQTT topics (plain numbers, retained), as the ShareOS sensor history expects:
//   sensors/<room>/temperature   e.g. 24.63
//   sensors/<room>/humidity      e.g. 60.81
//   sensors/<room>/dewpoint      e.g. 16.52 (°C, worked out from the two above)
//   sensors/<room>/pressure      e.g. 1013.25 (hPa, AHT20+BMP280 only)
//   sensors/<room>/rssi          e.g. -58 (WiFi signal in dBm)
//   sensors/<room>/ip            the board's IP address (text; the NAS ignores it)
//   sensors/<room>/version       the firmware version, e.g. v1.0.0 (text as well)
//   sensors/<room>/board         the chip, e.g. ESP32-S3 (text)
//   sensors/<room>/sensor_type   the sensor, e.g. AM2302 (text)
//   sensors/<room>/status        online / offline
//
// New firmware reaches a board in two ways:
//   from the PC      pio run -e <room> -t upload --upload-port <IP address>;
//                    the password for it is the room's MQTT password.
//   from the store   the Firmware Store app sends an approved type build to
//                    the board's web server (see "web server" below).
//
// Onboard LED, RGB on the S3 dev kit / single blue LED on the other boards:
//   red, blinking slowly      / slow blink     no WiFi
//   yellow, blinking quickly  / fast blink     WiFi up, MQTT broker not connected
//   green, steady and dim     / dark           connected
//   blue flash                / short flash    a reading was published
//   magenta flash             / 1 s flash      the sensor did not answer
//   white, blinking quickly   / quick blink    "identify" was pressed in the store
//
// Rules (ESP32 boards): the board's own values switch Tuya devices in the home
// network, see rules.h.
//
// http://<board>/ in a browser shows the values, the board and the rules
// (page.h).

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
#ifdef SENSOR_AHT20_BMP280
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#include <Wire.h>
#else
#include <DHT.h>
#endif
#ifdef ESP8266
#include <EEPROM.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <bearssl/bearssl.h>
#else
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <mbedtls/md.h>
#define HAVE_RULES 1              // rules that switch Tuya devices: rules.h (not on the ESP8266)
#endif

#define DHT_PIN 4                 // AM2302 / DHT11 data: GPIO 4 (NodeMCU: pin D2)
#define I2C_SDA_PIN 4             // AHT20+BMP280 SDA: GPIO 4 (NodeMCU: pin D2)
#define I2C_SCL_PIN 5             // AHT20+BMP280 SCL: GPIO 5 (NodeMCU: pin D1)
// How often the sensor is read. The DHT family (AM2302, DHT22, DHT11) gives a
// new value every 2 s at most: asked sooner, the library hands back the old one.
#ifdef SENSOR_AHT20_BMP280
#define READ_INTERVAL_MS 1000
#else
#define READ_INTERVAL_MS 2000
#endif
#define AVERAGE_MS 30000          // published values are the mean of this much time
#define AVERAGE_SLOTS (AVERAGE_MS / READ_INTERVAL_MS)   // readings in the mean: 30, or 15 for a DHT
// The NAS would keep a point every 30 s, but its history gets slow with that
// many: a day of 12 series took it over 20 s to hand out. 2.5 minutes is
// plenty for a room. The rules and the board's own page do not wait for it.
#define PUBLISH_INTERVAL_MS 150000
#define RETRY_INTERVAL_MS 5000    // between MQTT connection attempts

// Status LED and the name the board reports, by the chip the room is built for
#if defined(ESP8266)
#define CHIP_NAME "ESP8266"
#define PLAIN_LED_PIN 2           // NodeMCU (pin D4): one blue LED, lit when the pin is low
#define PLAIN_LED_ON LOW
#elif CONFIG_IDF_TARGET_ESP32C3
#define CHIP_NAME "ESP32-C3"
#define PLAIN_LED_PIN 8           // C3 SuperMini: one blue LED, lit when the pin is low
#define PLAIN_LED_ON LOW
#elif CONFIG_IDF_TARGET_ESP32
#define CHIP_NAME "ESP32"
#define PLAIN_LED_PIN 2           // 38-pin ESP32 board: one blue LED, lit when the pin is high
#define PLAIN_LED_ON HIGH
#else
#define CHIP_NAME "ESP32-S3"
#define RGB_LED_PIN 48            // S3 dev kit: WS2812; some board versions use 38
#endif
#define LED_BRIGHTNESS 16         // 0-255 (RGB LED only); 0 switches the LED off altogether
#define LED_FLASH_MS 200          // length of the publish / sensor-error flash
#define IDENTIFY_MS 10000         // how long "identify" blinks the LED

// What this file is, readable inside the firmware file itself: the Firmware
// Store takes type and version from here, so a file cannot be mislabelled.
// "room" is empty in a type build; a room build names its room and is refused
// by the store (it has that room's passwords inside).
#ifdef DEVICE_NAME
#define FW_MARK_ROOM DEVICE_NAME
#define FW_BUILD "room"
#else
#define FW_MARK_ROOM ""
#define FW_BUILD "type"
#endif
static const char FW_MARK[] = "SENSORFW{type=" FW_TYPE ";version=" FW_VERSION ";chip=" CHIP_NAME
                              ";sensor=" SENSOR_NAME ";room=" FW_MARK_ROOM "}";

WiFiClient net;
PubSubClient mqtt(net);
#ifdef ESP8266
static ESP8266WebServer web(80);
#else
static WebServer web(80);
#endif

static uint32_t lastRead = 0;
static uint32_t lastPublish = 0;
static uint32_t lastMqttTry = 0;
static bool wifiWasUp = false;
static bool otaStarted = false;
static bool published = false;   // nothing sent yet: send the first values at once
static uint32_t restartAt = 0;   // set after an update from the store: restart then
static uint32_t identifyUntil = 0;

// Print a line on serial. Boards with a native USB port (S3, C3) get it there
// and on the UART pins; the classic ESP32 and the ESP8266 have only the UART.
static void out(const char *line)
{
  Serial.println(line);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.println(line);
#endif
}

static void outf(const char *fmt, ...)
{
  char line[128];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  out(line);
}

// ---- who this board is ----
//
// Room, WiFi, broker and passwords live in the board's flash, apart from the
// firmware, so they stay when another firmware is put on. A room build brings
// them along and writes them there; a type build only reads them.

#define IDENTITY_MAGIC 0x31444953u   // "SID1"

struct Identity {
  uint32_t magic;
  char room[33];            // also the MQTT user and client id
  char wifiSsid[33];
  char wifiPass[65];
  char mqttHost[64];
  uint16_t mqttPort;
  char mqttPass[65];        // also the password for updates from the PC
  char storeKey[65];        // approval password of the Firmware Store; empty: the store cannot update this board
  char reserved[96];        // for later fields: the size of this must never change
};

static Identity ident;
static bool identified = false;   // false: a type build on a board that was never given a room
static char hostName[48];         // name shown in the router

static bool identityRead(Identity &to)
{
#ifdef ESP8266
  EEPROM.begin(sizeof(Identity));
  EEPROM.get(0, to);
#else
  Preferences prefs;
  if (!prefs.begin("sensor", true)) return false;
  size_t got = prefs.getBytes("identity", &to, sizeof(Identity));
  prefs.end();
  if (got != sizeof(Identity)) return false;
#endif
  return to.magic == IDENTITY_MAGIC;
}

static void identityWrite(const Identity &from)
{
#ifdef ESP8266
  EEPROM.begin(sizeof(Identity));
  EEPROM.put(0, from);
  EEPROM.commit();
#else
  Preferences prefs;
  prefs.begin("sensor", false);
  prefs.putBytes("identity", &from, sizeof(Identity));
  prefs.end();
#endif
}

static void identityBegin()
{
  memset(&ident, 0, sizeof(ident));
#ifdef DEVICE_NAME
  // a room build: what it was built with counts, and is kept for later type builds
  ident.magic = IDENTITY_MAGIC;
  strlcpy(ident.room, DEVICE_NAME, sizeof(ident.room));
  strlcpy(ident.wifiSsid, WIFI_SSID, sizeof(ident.wifiSsid));
  strlcpy(ident.wifiPass, WIFI_PASSWORD, sizeof(ident.wifiPass));
  strlcpy(ident.mqttHost, MQTT_HOST, sizeof(ident.mqttHost));
  ident.mqttPort = MQTT_PORT;
  strlcpy(ident.mqttPass, MQTT_PASSWORD, sizeof(ident.mqttPass));
  strlcpy(ident.storeKey, STORE_KEY, sizeof(ident.storeKey));
  static Identity stored;   // static: too big for the stack of the ESP8266
  memset(&stored, 0, sizeof(stored));
  if (!identityRead(stored) || memcmp(&stored, &ident, sizeof(ident)) != 0) {
    identityWrite(ident);
    out("Room and passwords saved in the board's flash");
  }
  identified = true;
#else
  identified = identityRead(ident);
  ident.room[sizeof(ident.room) - 1] = 0;
  ident.wifiSsid[sizeof(ident.wifiSsid) - 1] = 0;
  ident.wifiPass[sizeof(ident.wifiPass) - 1] = 0;
  ident.mqttHost[sizeof(ident.mqttHost) - 1] = 0;
  ident.mqttPass[sizeof(ident.mqttPass) - 1] = 0;
  ident.storeKey[sizeof(ident.storeKey) - 1] = 0;
#endif
  snprintf(hostName, sizeof(hostName), "sensor-%s", ident.room);
}

// "sensors/<room>/<name>": the broker only lets a device publish below its own
// name. The text is only good until the next call.
static const char *topic(const char *name)
{
  static char text[80];
  snprintf(text, sizeof(text), "sensors/%s/%s", ident.room, name);
  return text;
}

// ---- SHA-256 and HMAC-SHA256, to check a firmware that comes from the store ----

#ifdef ESP8266

static br_sha256_context shaCtx;

static void shaBegin()
{
  br_sha256_init(&shaCtx);
}

static void shaAdd(const uint8_t *data, size_t len)
{
  br_sha256_update(&shaCtx, data, len);
}

static void shaEnd(uint8_t *hash)
{
  br_sha256_out(&shaCtx, hash);
}

static void shaDrop()
{
}

static void hmacSha256(const char *key, const char *text, uint8_t *mac)
{
  br_hmac_key_context keyCtx;
  br_hmac_context ctx;
  br_hmac_key_init(&keyCtx, &br_sha256_vtable, key, strlen(key));
  br_hmac_init(&ctx, &keyCtx, 0);
  br_hmac_update(&ctx, text, strlen(text));
  br_hmac_out(&ctx, mac);
}

#else

static mbedtls_md_context_t shaCtx;
static bool shaOpen = false;

static void shaDrop()
{
  if (shaOpen) mbedtls_md_free(&shaCtx);
  shaOpen = false;
}

static void shaBegin()
{
  shaDrop();
  mbedtls_md_init(&shaCtx);
  mbedtls_md_setup(&shaCtx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
  mbedtls_md_starts(&shaCtx);
  shaOpen = true;
}

static void shaAdd(const uint8_t *data, size_t len)
{
  mbedtls_md_update(&shaCtx, data, len);
}

static void shaEnd(uint8_t *hash)
{
  mbedtls_md_finish(&shaCtx, hash);
  shaDrop();
}

static void hmacSha256(const char *key, const char *text, uint8_t *mac)
{
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)key, strlen(key),
                  (const uint8_t *)text, strlen(text), mac);
}

#endif

static void toHex(const uint8_t *in, size_t count, char *text)
{
  static const char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < count; i++) {
    text[2 * i] = digits[in[i] >> 4];
    text[2 * i + 1] = digits[in[i] & 15];
  }
  text[2 * count] = 0;
}

// Compares two texts in the same time wherever they differ, so the time taken
// does not give away how much of a signature was right.
static bool sameText(const char *a, const char *b)
{
  size_t la = strlen(a), lb = strlen(b);
  uint8_t diff = la == lb ? 0 : 1;
  for (size_t i = 0; i < la && i < lb; i++) diff |= (uint8_t)(a[i] ^ b[i]);
  return diff == 0;
}

// ---- sensor: custom_sensor in platformio.ini picks one of the two ----

#define STR_(x) #x
#define STR(x) STR_(x)

#ifdef SENSOR_AHT20_BMP280

#define SENSOR_WHERE "I2C (SDA GPIO " STR(I2C_SDA_PIN) ", SCL GPIO " STR(I2C_SCL_PIN) ")"

static Adafruit_AHTX0 aht;
static Adafruit_BMP280 bmp(&Wire);
static bool ahtReady = false;
static bool bmpReady = false;

static void sensorBegin()
{
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
}

// Reads the sensor; false if it did not answer. hPa is NAN without a pressure
// value. A chip that is missing or drops out is looked for again at each read.
static bool sensorRead(float &rh, float &degC, float &hPa)
{
  if (!ahtReady) ahtReady = aht.begin(&Wire);
  if (!ahtReady) return false;
  sensors_event_t humidity, temperature;
  if (!aht.getEvent(&humidity, &temperature)) {
    ahtReady = false;
    return false;
  }
  rh = humidity.relative_humidity;
  degC = temperature.temperature;
  if (isnan(rh) || isnan(degC)) return false;

  // the BMP280 on these modules answers at 0x77, on some at 0x76
  if (!bmpReady) bmpReady = bmp.begin(0x77) || bmp.begin(0x76);
  hPa = bmpReady ? bmp.readPressure() / 100.0f : NAN;
  if (!(hPa > 300 && hPa < 1100)) {   // outside what the chip can measure
    bmpReady = false;
    hPa = NAN;
  }
  return true;
}

#else

#define SENSOR_WHERE "GPIO " STR(DHT_PIN)

static DHT dht(DHT_PIN, SENSOR_DHT_TYPE);

static void sensorBegin()
{
  dht.begin();
}

// Reads the sensor; false if it did not answer. These have no pressure value.
static bool sensorRead(float &rh, float &degC, float &hPa)
{
  rh = dht.readHumidity();
  degC = dht.readTemperature();
  hPa = NAN;
  return !isnan(rh) && !isnan(degC);
}

#endif

// ---- rolling mean of the last AVERAGE_MS ----
//
// One slot per read, used in a circle. A read that failed puts NAN in its
// slot, so a sensor that stops answering drops out of the mean within 30 s
// and nothing is published for it any more.

static float meanRh[AVERAGE_SLOTS];
static float meanDegC[AVERAGE_SLOTS];
static float meanHpa[AVERAGE_SLOTS];
static float meanRssi[AVERAGE_SLOTS];
static uint8_t meanNext = 0;

static void meanClear()
{
  for (uint8_t i = 0; i < AVERAGE_SLOTS; i++) {
    meanRh[i] = meanDegC[i] = meanHpa[i] = meanRssi[i] = NAN;
  }
}

static void meanAdd(float rh, float degC, float hPa, float rssi)
{
  meanRh[meanNext] = rh;
  meanDegC[meanNext] = degC;
  meanHpa[meanNext] = hPa;
  meanRssi[meanNext] = rssi;
  meanNext = (meanNext + 1) % AVERAGE_SLOTS;
}

// Mean of the slots that hold a value; NAN if none does. count gets how many.
static float meanOf(const float *slots, uint8_t *count = nullptr)
{
  float sum = 0;
  uint8_t n = 0;
  for (uint8_t i = 0; i < AVERAGE_SLOTS; i++) {
    if (!isnan(slots[i])) {
      sum += slots[i];
      n++;
    }
  }
  if (count) *count = n;
  return n ? sum / n : NAN;
}

// ---- status LED ----

static uint32_t flashUntil = 0;
static uint8_t flashR, flashG, flashB;

// Sends a colour to the LED, only when it differs from what is showing.
// A plain LED has no colours: it is lit for any colour and dark for black.
static void setLed(uint8_t r, uint8_t g, uint8_t b)
{
  static uint32_t showing = 0xFFFFFFFF;
  uint32_t colour = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
  if (colour == showing) return;
  showing = colour;
#ifdef RGB_LED_PIN
  neopixelWrite(RGB_LED_PIN, r, g, b);
#else
  digitalWrite(PLAIN_LED_PIN, colour ? PLAIN_LED_ON : !PLAIN_LED_ON);
#endif
}

// Shows a colour for a moment, then the LED goes back to the status.
static void flashLed(bool r, bool g, bool b, uint32_t ms)
{
  flashR = r ? 255 : 0;   // flashes are at full brightness so they stand out
  flashG = g ? 255 : 0;
  flashB = b ? 255 : 0;
  flashUntil = millis() + ms;
}

static void updateLed()
{
  if (LED_BRIGHTNESS == 0) return;
  uint32_t now = millis();
  if (identifyUntil != 0) {
    // "identify" from the store: quick white blinking, over everything else
    if ((int32_t)(identifyUntil - now) > 0) {
      uint8_t lit = (now / 150) % 2 == 0 ? 255 : 0;
      setLed(lit, lit, lit);
      return;
    }
    identifyUntil = 0;
  }
  if (flashUntil != 0) {
    if ((int32_t)(flashUntil - now) > 0) {
      setLed(flashR, flashG, flashB);
      return;
    }
    flashUntil = 0;
  }
  const uint8_t on = LED_BRIGHTNESS;
  if (WiFi.status() != WL_CONNECTED) {
    bool lit = (now / 500) % 2 == 0;          // 1 s cycle
    setLed(lit ? on : 0, 0, 0);
  } else if (!mqtt.connected()) {
    bool lit = (now / 200) % 2 == 0;          // 0.4 s cycle
    setLed(lit ? on : 0, lit ? on : 0, 0);
  } else {
#ifdef RGB_LED_PIN
    setLed(0, on / 4 + 1, 0);
#else
    setLed(0, 0, 0);   // plain LED: dark while connected, so the flashes show
#endif
  }
}

// Firmware updates from the PC. Started once, when WiFi is up for the first time.
static void startOta()
{
  ArduinoOTA.setHostname(hostName);
  ArduinoOTA.setPassword(ident.mqttPass);
  ArduinoOTA.onStart([]() {
    out("Firmware update over WiFi starting");
    setLed(LED_BRIGHTNESS, LED_BRIGHTNESS, LED_BRIGHTNESS);   // white / lit
  });
  ArduinoOTA.onEnd([]() {
    out("Firmware update done, restarting");
  });
  ArduinoOTA.onError([](ota_error_t error) {
    outf("Firmware update failed (error %d)", (int)error);
  });
  ArduinoOTA.begin();
}

// ---- web server: what the Firmware Store app on the NAS talks to ----
//
//   GET  /info       who this board is and what it runs (JSON)
//   POST /identify   blink the LED for 10 s, to find the board in the house
//   POST /update?type=..&version=..&sha256=..&sig=..   a firmware file (form upload)
//
// An update is only taken when it was approved in the store. Approving there
// makes sig: the HMAC-SHA256 of "type\nversion\nsha256" with the approval
// password, which this board holds too (ident.storeKey). So nobody needs a
// password to send an approved file, and nobody can send another one. The
// file's SHA-256 is worked out while it arrives and must fit as well.
// A firmware for another chip is always refused; one for another sensor on
// the same chip needs force=1.
//
// The app's page comes from the NAS, so every answer allows other origins.

static char keyId[9] = "";   // tells the app which approval password this board has, without giving it away

#ifdef HAVE_RULES
// in rules.h, further down
static int rulesCount();
static int rulesActive();
static bool clockSet();
static void rulesWebBegin();
static void rulesNetBegin();
#endif

static struct {
  bool seen;             // a file arrived with this request
  bool ok;               // nothing wrong so far
  int status;            // HTTP status of the answer when not ok
  char error[96];
  char sha[65];          // SHA-256 the sender promised
  uint32_t size;
} upd;

static void webAllow()
{
  web.sendHeader("Access-Control-Allow-Origin", "*");
  web.sendHeader("Access-Control-Allow-Private-Network", "true");
}

#include "page.h"

// The page for a person: values, board, rules. It asks for the rest itself.
static void webPage()
{
  web.sendHeader("Cache-Control", "no-cache");
  web.send_P(200, PSTR("text/html; charset=utf-8"), PAGE_HTML);
}

// Adds ,"name":12.34 to a JSON text being built, or null when there is no value
static int jsonValue(char *to, int size, const char *name, float value)
{
  if (size <= 0) return 0;
  int n = isnan(value) ? snprintf(to, size, ",\"%s\":null", name) : snprintf(to, size, ",\"%s\":%.2f", name, value);
  return n < size ? n : size - 1;
}

static float dewPoint(float degC, float rh);

// The last two hours in the board's memory, one point a minute, for the
// board's own page. Gone after a restart; the NAS keeps the real history.
#define HISTORY_SLOTS 120
#define HISTORY_STEP_MS 60000
#define HISTORY_NONE INT16_MIN
static int16_t historyDegC[HISTORY_SLOTS], historyRh[HISTORY_SLOTS];   // hundredths
static uint8_t historyNext = 0, historyCount = 0;
static uint32_t lastHistory = 0;

// Lowest and highest of today (of the time since the start on a board without
// a clock), and what went wrong how often since the start
static float dayLow[2] = { NAN, NAN }, dayHigh[2] = { NAN, NAN };   // temperature, humidity
static int dayOf = -1;                 // day of the year they are for; -1: no clock
static uint32_t sensorReads = 0, sensorErrors = 0, wifiDrops = 0;

static void dayAdd(int which, float value)
{
  if (isnan(value)) return;
  if (isnan(dayLow[which]) || value < dayLow[which]) dayLow[which] = value;
  if (isnan(dayHigh[which]) || value > dayHigh[which]) dayHigh[which] = value;
}

// Why the board last started, in words
static const char *resetReason()
{
#ifdef ESP8266
  static char why[32];
  strlcpy(why, ESP.getResetReason().c_str(), sizeof(why));
  return why;
#else
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restart by the firmware (update or settings)";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "supply voltage too low";
    case ESP_RST_DEEPSLEEP: return "wake from sleep";
    case ESP_RST_EXT: return "reset pin";
    default: return "unknown";
  }
#endif
}

static void historyAdd(float degC, float rh)
{
  historyDegC[historyNext] = isnan(degC) ? HISTORY_NONE : (int16_t)lroundf(degC * 100);
  historyRh[historyNext] = isnan(rh) ? HISTORY_NONE : (int16_t)lroundf(rh * 100);
  historyNext = (historyNext + 1) % HISTORY_SLOTS;
  if (historyCount < HISTORY_SLOTS) historyCount++;
#ifdef HAVE_RULES
  // a new day by the board's clock: lowest and highest begin again
  if (clockSet()) {
    time_t t = time(nullptr);
    struct tm local;
    localtime_r(&t, &local);
    if (local.tm_yday != dayOf) {
      dayOf = local.tm_yday;
      dayLow[0] = dayLow[1] = dayHigh[0] = dayHigh[1] = NAN;
    }
  }
#endif
  dayAdd(0, degC);
  dayAdd(1, rh);
}

// GET /history: {"step":60,"age":12,"temperature":[21.5,...],"humidity":[...]},
// oldest first; "age" is how many seconds ago the last point was taken
static void webHistory()
{
  String body;
  body.reserve(120 + 14 * historyCount);
  body += "{\"ok\":true,\"step\":";
  body += HISTORY_STEP_MS / 1000;
  body += ",\"age\":";
  body += (millis() - lastHistory) / 1000;
  for (int which = 0; which < 2; which++) {
    const int16_t *slots = which ? historyRh : historyDegC;
    body += which ? ",\"humidity\":[" : ",\"temperature\":[";
    for (int i = 0; i < historyCount; i++) {
      int16_t v = slots[(historyNext + HISTORY_SLOTS - historyCount + i) % HISTORY_SLOTS];
      if (i) body += ',';
      if (v == HISTORY_NONE) body += "null";
      else body += String(v / 100.0f, 1);
    }
    body += ']';
  }
  body += '}';
  webAllow();
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", body);
}

static void webInfo()
{
  char body[1200];
  int len = snprintf(body, sizeof(body),
           "{\"app\":\"sensorfw\",\"room\":\"%s\",\"type\":\"%s\",\"version\":\"%s\",\"build\":\"" FW_BUILD "\",\"chip\":\"%s\","
           "\"sensor\":\"%s\",\"ip\":\"%s\",\"mac\":\"%s\",\"rssi\":%d,\"uptime\":%lu,\"heap\":%lu,"
           "\"mqtt\":%s,\"key\":\"%s\"",
           ident.room, FW_TYPE, FW_VERSION, CHIP_NAME, SENSOR_NAME, WiFi.localIP().toString().c_str(),
           WiFi.macAddress().c_str(), (int)WiFi.RSSI(), (unsigned long)(millis() / 1000),
           (unsigned long)ESP.getFreeHeap(), mqtt.connected() ? "true" : "false", keyId);
#ifdef HAVE_RULES
  // "rules" is only there on a firmware that can run rules
  len += snprintf(body + len, sizeof(body) - len, ",\"rules\":%d,\"rules_active\":%d,\"clock\":%s", rulesCount(),
                  rulesActive(), clockSet() ? "true" : "false");
#endif
  // the means of the last 30 s, as they are published
  float degC = meanOf(meanDegC), rh = meanOf(meanRh);
  len += jsonValue(body + len, sizeof(body) - len, "temperature", degC);
  len += jsonValue(body + len, sizeof(body) - len, "humidity", rh);
  len += jsonValue(body + len, sizeof(body) - len, "dewpoint", dewPoint(degC, rh));
  len += jsonValue(body + len, sizeof(body) - len, "pressure", meanOf(meanHpa));
  // seconds until the values next go to the broker; null while it is not connected
  uint32_t since = millis() - lastPublish;
  if (!mqtt.connected()) len += snprintf(body + len, sizeof(body) - len, ",\"publish_in\":null");
  else len += snprintf(body + len, sizeof(body) - len, ",\"publish_in\":%lu",
                       (unsigned long)(!published || since >= PUBLISH_INTERVAL_MS ? 0 : (PUBLISH_INTERVAL_MS - since) / 1000));
  len += snprintf(body + len, sizeof(body) - len, ",\"publish_every\":%d", PUBLISH_INTERVAL_MS / 1000);
  // lowest and highest of today ("today": false = since the board started, it has no clock)
  len += jsonValue(body + len, sizeof(body) - len, "t_low", dayLow[0]);
  len += jsonValue(body + len, sizeof(body) - len, "t_high", dayHigh[0]);
  len += jsonValue(body + len, sizeof(body) - len, "h_low", dayLow[1]);
  len += jsonValue(body + len, sizeof(body) - len, "h_high", dayHigh[1]);
  len += snprintf(body + len, sizeof(body) - len, ",\"today\":%s,\"reads\":%lu,\"read_errors\":%lu,\"wifi_drops\":%lu,\"reset\":\"%s\"",
                  dayOf >= 0 ? "true" : "false", (unsigned long)sensorReads, (unsigned long)sensorErrors,
                  (unsigned long)wifiDrops, resetReason());
  snprintf(body + len, sizeof(body) - len, "}");
  webAllow();
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", body);
}

static void webIdentify()
{
  identifyUntil = millis() + IDENTIFY_MS;
  if (identifyUntil == 0) identifyUntil = 1;
  webAllow();
  web.send(200, "application/json", "{\"ok\":true}");
}

// Anything else: the browser's question before a cross-origin upload, or 404
static void webOther()
{
  webAllow();
  if (web.method() == HTTP_OPTIONS) {
    web.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    web.sendHeader("Access-Control-Allow-Headers", "*");
    web.sendHeader("Access-Control-Max-Age", "600");
    web.send(204);
    return;
  }
  web.send(404, "application/json", "{\"ok\":false,\"error\":\"not found\"}");
}

static void updateRefuse(int status, const char *why)
{
  upd.ok = false;
  upd.status = status;
  strlcpy(upd.error, why, sizeof(upd.error));   // plain text, no quotes: it goes into JSON as it is
  outf("Firmware from the store refused: %s", why);
}

static void updateDrop()
{
  shaDrop();
#ifdef ESP8266
  Update.end();       // without "true": throws away what was written
#else
  Update.abort();
#endif
}

// The first part of an upload: is this firmware allowed on this board?
static void updateStart()
{
  memset(&upd, 0, sizeof(upd));
  upd.seen = true;
  upd.ok = true;
  String type = web.arg("type"), version = web.arg("version"), sha = web.arg("sha256"), sig = web.arg("sig");
  if (type.length() == 0 || type.length() > 40 || version.length() == 0 || version.length() > 40 ||
      sha.length() != 64 || sig.length() != 64) {
    updateRefuse(400, "type, version, sha256 and sig are needed");
    return;
  }
  if (ident.storeKey[0] == 0) {
    updateRefuse(403, "this board has no approval password: update it once from the PC");
    return;
  }
  char text[160], want[65];
  uint8_t mac[32];
  snprintf(text, sizeof(text), "%s\n%s\n%s", type.c_str(), version.c_str(), sha.c_str());
  hmacSha256(ident.storeKey, text, mac);
  toHex(mac, sizeof(mac), want);
  if (!sameText(want, sig.c_str())) {
    updateRefuse(403, "not approved for this board: the signature does not fit its approval password");
    return;
  }
  if (type != FW_TYPE) {
    // "esp32s3-dht11": the chip is the part before the first "-"
    const char *mine = FW_TYPE;
    size_t chipLen = strcspn(mine, "-");
    if (strncmp(type.c_str(), mine, chipLen) != 0 || type.c_str()[chipLen] != '-') {
      updateRefuse(409, "this firmware is for another chip than " CHIP_NAME);
      return;
    }
    if (web.arg("force") != "1") {
      updateRefuse(409, "this firmware is for another sensor than " SENSOR_NAME);
      return;
    }
  }
  strlcpy(upd.sha, sha.c_str(), sizeof(upd.sha));
#ifdef ESP8266
  Update.runAsync(true);
  bool begun = Update.begin((ESP.getFreeSketchSpace() - 0x1000) & 0xFFFFF000);
#else
  bool begun = Update.begin(UPDATE_SIZE_UNKNOWN);
#endif
  if (!begun) {
    updateRefuse(500, "no room in the flash for an update");
    return;
  }
  shaBegin();
  outf("Firmware %s (%s) from the store arriving", version.c_str(), type.c_str());
  setLed(LED_BRIGHTNESS, LED_BRIGHTNESS, LED_BRIGHTNESS);   // white / lit
}

// Called for every part of the uploaded file
static void webUpdatePart()
{
  HTTPUpload &part = web.upload();
  if (part.status == UPLOAD_FILE_START) {
    updateStart();
  } else if (part.status == UPLOAD_FILE_WRITE) {
    if (!upd.ok) return;   // refused: the rest of the file is read and thrown away
    if (Update.write(part.buf, part.currentSize) != part.currentSize) {
      updateDrop();
      updateRefuse(500, "writing to the flash failed");
      return;
    }
    shaAdd(part.buf, part.currentSize);
    upd.size += part.currentSize;
  } else if (part.status == UPLOAD_FILE_END) {
    if (!upd.ok) return;
    uint8_t hash[32];
    char got[65];
    shaEnd(hash);
    toHex(hash, sizeof(hash), got);
    if (strcmp(got, upd.sha) != 0) {
      updateDrop();
      updateRefuse(400, "the file does not fit its SHA-256: damaged on the way");
      return;
    }
    if (!Update.end(true)) {
      updateRefuse(500, "the flash did not take the firmware");
      return;
    }
    outf("Firmware from the store written (%lu bytes), restarting", (unsigned long)upd.size);
  } else if (part.status == UPLOAD_FILE_ABORTED) {
    if (upd.ok) updateDrop();
    updateRefuse(400, "the upload was cut off");
  }
}

// Called when the whole request is in: the answer
static void webUpdateDone()
{
  char body[160];
  int status = 200;
  if (!upd.seen) {
    status = 400;
    snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"no firmware file in the request\"}");
  } else if (!upd.ok) {
    status = upd.status;
    snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"%s\"}", upd.error);
  } else {
    snprintf(body, sizeof(body), "{\"ok\":true,\"size\":%lu}", (unsigned long)upd.size);
    restartAt = millis() + 1500;   // after the answer has gone out
    if (restartAt == 0) restartAt = 1;
  }
  upd.seen = false;
  webAllow();
  web.send(status, "application/json", body);
}

static void startWeb()
{
  if (ident.storeKey[0] != 0) {
    uint8_t mac[32];
    char hex[65];
    hmacSha256(ident.storeKey, "sensorfw-key-id", mac);
    toHex(mac, sizeof(mac), hex);
    strlcpy(keyId, hex, sizeof(keyId));
  }
  web.on("/", HTTP_GET, webPage);
  web.on("/info", HTTP_GET, webInfo);
  web.on("/history", HTTP_GET, webHistory);
  web.on("/identify", HTTP_POST, webIdentify);
  web.on("/update", HTTP_POST, webUpdateDone, webUpdatePart);
#ifdef HAVE_RULES
  rulesWebBegin();
  rulesNetBegin();
#endif
  web.onNotFound(webOther);
  web.begin();
}

// Keeps WiFi and MQTT connected without ever blocking the sensor loop for long.
static void serviceNetwork()
{
  bool wifiUp = WiFi.status() == WL_CONNECTED;
  if (wifiUp != wifiWasUp) {
    if (!wifiUp) wifiDrops++;
    wifiWasUp = wifiUp;
    if (wifiUp) outf("WiFi connected, IP %s", WiFi.localIP().toString().c_str());
    else out("WiFi lost, reconnecting...");
  }
  if (!wifiUp) return;   // the WiFi stack reconnects by itself

  if (!otaStarted) {
    otaStarted = true;
    startOta();
    startWeb();
  }
  ArduinoOTA.handle();   // an update from the PC that comes in is received in here
  web.handleClient();    // and one from the store in here

  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }
  uint32_t now = millis();
  if (lastMqttTry != 0 && now - lastMqttTry < RETRY_INTERVAL_MS) return;
  lastMqttTry = now ? now : 1;

  // "status" is retained and set to "offline" by the broker if we vanish
  if (mqtt.connect(ident.room, ident.room, ident.mqttPass, topic("status"), 0, true, "offline")) {
    mqtt.publish(topic("status"), "online", true);
    // where to send a firmware update to (tools/ota.py reads this)
    mqtt.publish(topic("ip"), WiFi.localIP().toString().c_str(), true);
    mqtt.publish(topic("version"), FW_VERSION, true);
    mqtt.publish(topic("board"), CHIP_NAME, true);
    mqtt.publish(topic("sensor_type"), SENSOR_NAME, true);
    outf("MQTT connected to %s:%d", ident.mqttHost, ident.mqttPort);
  } else {
    // -2: broker not reachable, 4: bad user/password, 5: not authorized
    outf("MQTT connect failed (state %d), retrying", mqtt.state());
  }
}

// Dew point in °C: the temperature at which this air would start to form
// condensation (Magnus formula; good to a few tenths of a degree indoors).
// NAN when the humidity is not a usable value.
static float dewPoint(float degC, float rh)
{
  if (!(rh > 0.5f && rh <= 100.0f)) return NAN;
  const float a = 17.62f, b = 243.12f;
  float gamma = logf(rh / 100.0f) + a * degC / (b + degC);
  return b * gamma / (a - gamma);
}

// Publishes the means of the last 30 s; false if nothing was sent. Two
// decimals: a mean moves in smaller steps than the sensor's 0.1, and the steps
// would show in the graphs.
static bool publishMeans()
{
  uint8_t count;
  float rh = meanOf(meanRh, &count);
  float degC = meanOf(meanDegC);
  float hPa = meanOf(meanHpa);
  float rssi = meanOf(meanRssi);
  if (count == 0) return false;   // the sensor has not answered for 30 s: nothing to send

  char value[16];
  snprintf(value, sizeof(value), "%.2f", degC);
  bool ok = mqtt.publish(topic("temperature"), value, true);
  snprintf(value, sizeof(value), "%.2f", rh);
  ok = mqtt.publish(topic("humidity"), value, true) && ok;
  float dew = dewPoint(degC, rh);
  if (!isnan(dew)) {
    snprintf(value, sizeof(value), "%.2f", dew);
    ok = mqtt.publish(topic("dewpoint"), value, true) && ok;
  }
  if (!isnan(hPa)) {
    snprintf(value, sizeof(value), "%.2f", hPa);
    ok = mqtt.publish(topic("pressure"), value, true) && ok;
  }
  // WiFi signal of this board: closer to 0 is stronger, below about -80 is weak
  int dBm = isnan(rssi) ? WiFi.RSSI() : (int)lroundf(rssi);
  snprintf(value, sizeof(value), "%d", dBm);
  ok = mqtt.publish(topic("rssi"), value, true) && ok;

  if (!ok) {
    out("  -> MQTT publish failed");
    return false;
  }
  if (isnan(hPa)) {
    outf("  -> published RH=%.2f %%  T=%.2f C  DP=%.2f C (mean of %d, WiFi %d dBm)", rh, degC, dew, count, dBm);
  } else {
    outf("  -> published RH=%.2f %%  T=%.2f C  DP=%.2f C  P=%.2f hPa (mean of %d, WiFi %d dBm)",
         rh, degC, dew, hPa, count, dBm);
  }
  flashLed(false, false, true, LED_FLASH_MS);   // blue
  return true;
}

#ifdef HAVE_RULES
#include "rules.h"
#endif

void setup()
{
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.begin(115200);     // native USB CDC
  Serial.setTxTimeoutMs(0); // don't stall when nothing is listening on USB
  Serial0.begin(115200);    // UART0 (USB-serial chip)
#else
  Serial.begin(115200);     // UART0 (USB-serial chip)
#endif
  sensorBegin();
  meanClear();
#ifdef PLAIN_LED_PIN
  pinMode(PLAIN_LED_PIN, OUTPUT);
#endif
  setLed(0, 0, 0);          // off, whatever it showed before a reset
  identityBegin();
#ifdef HAVE_RULES
  if (identified) rulesBegin();
#endif

  if (identified) {
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(hostName);   // name shown in the router
    WiFi.setAutoReconnect(true);
    WiFi.begin(ident.wifiSsid, ident.wifiPass);
    mqtt.setServer(ident.mqttHost, ident.mqttPort);
    mqtt.setSocketTimeout(3);
  }

  delay(2000);              // sensor needs time to settle after power-up
  out(FW_MARK);
  if (identified) {
    outf(SENSOR_NAME " sensor \"%s\" firmware %s ready, joining WiFi \"%s\"", ident.room, FW_VERSION,
         ident.wifiSsid);
  }
}

void loop()
{
  if (!identified) {
    // a type build on a board that never ran a room build: it does not know
    // its room, WiFi or passwords
    static uint32_t lastTold = 0;
    uint32_t now = millis();
    if (lastTold == 0 || now - lastTold >= 5000) {
      lastTold = now ? now : 1;
      out("This board has no room yet. Flash its room once over USB: pio run -e <room> -t upload");
    }
    updateLed();   // red, blinking: no WiFi
    delay(10);
    return;
  }
  if (restartAt != 0 && (int32_t)(millis() - restartAt) >= 0) {
    ESP.restart();
  }

  serviceNetwork();
  updateLed();

  uint32_t now = millis();
  if (now - lastRead < READ_INTERVAL_MS) {
    delay(10);
    return;
  }
  lastRead = now;

  // WiFi signal goes into the mean as well; it jumps about from read to read
  float rssi = WiFi.status() == WL_CONNECTED ? (float)WiFi.RSSI() : NAN;
  float rh, degC, hPa;
  sensorReads++;
  if (sensorRead(rh, degC, hPa)) {
    meanAdd(rh, degC, hPa, rssi);
    if (isnan(hPa)) outf("RH=%.1f %%  T=%.1f C", rh, degC);
    else outf("RH=%.1f %%  T=%.1f C  P=%.1f hPa", rh, degC, hPa);
  } else {
    meanAdd(NAN, NAN, NAN, rssi);
    sensorErrors++;
    out("ERROR: no response from " SENSOR_NAME " on " SENSOR_WHERE);
    // magenta; on a plain LED a longer flash, to tell it from a publish
    flashLed(true, false, true, LED_FLASH_MS * 5);
  }

  if (lastHistory == 0 || now - lastHistory >= HISTORY_STEP_MS) {
    lastHistory = now ? now : 1;
    historyAdd(meanOf(meanDegC), meanOf(meanRh));
  }

  // the first publish comes right after connecting, with what there is so far
  if (mqtt.connected() && (!published || now - lastPublish >= PUBLISH_INTERVAL_MS)) {
    if (publishMeans()) {
      published = true;
      lastPublish = now;
    }
  }

#ifdef HAVE_RULES
  // the rules see the same means that are published, with or without a broker
  if (now - lastRuleRun >= RULE_INTERVAL_MS) {
    lastRuleRun = now;
    float rh = meanOf(meanRh), degC = meanOf(meanDegC);
    float values[RULE_VALUE_COUNT] = { degC, rh, dewPoint(degC, rh), meanOf(meanHpa), meanOf(meanRssi) };
    rulesRun(values);
  }
#endif
}
