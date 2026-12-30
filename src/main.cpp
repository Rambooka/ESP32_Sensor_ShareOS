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
// One code base for every room: the room is the PlatformIO environment that is
// built (pio run -e lounge-room -t upload). scripts/room_config.py turns it and the
// credentials in secrets.ini into the defines DEVICE_NAME, WIFI_*, MQTT_*.
//
// What is published is the mean of the last 30 s of readings, not single
// readings, so the graphs are smooth.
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
//
// New firmware can be sent over WiFi (pio run -e <room> -t upload --upload-port
// <IP address>); the password for it is the room's MQTT password.
//   sensors/<room>/status        online / offline
//
// Onboard LED, RGB on the S3 dev kit / single blue LED on the other boards:
//   red, blinking slowly      / slow blink     no WiFi
//   yellow, blinking quickly  / fast blink     WiFi up, MQTT broker not connected
//   green, steady and dim     / dark           connected
//   blue flash                / short flash    a reading was published
//   magenta flash             / 1 s flash      the sensor did not answer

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
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif

// The broker only lets a device publish below sensors/<its name>/
#define MQTT_TOPIC_PREFIX "sensors/" DEVICE_NAME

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
#define PUBLISH_INTERVAL_MS 30000 // the NAS keeps at most one point per 30 s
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

WiFiClient net;
PubSubClient mqtt(net);

static uint32_t lastRead = 0;
static uint32_t lastPublish = 0;
static uint32_t lastMqttTry = 0;
static bool wifiWasUp = false;
static bool otaStarted = false;
static bool published = false;   // nothing sent yet: send the first values at once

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

// Firmware updates over WiFi. Started once, when WiFi is up for the first time.
static void startOta()
{
  ArduinoOTA.setHostname("sensor-" DEVICE_NAME);
  ArduinoOTA.setPassword(MQTT_PASSWORD);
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

// Keeps WiFi and MQTT connected without ever blocking the sensor loop for long.
static void serviceNetwork()
{
  bool wifiUp = WiFi.status() == WL_CONNECTED;
  if (wifiUp != wifiWasUp) {
    wifiWasUp = wifiUp;
    if (wifiUp) outf("WiFi connected, IP %s", WiFi.localIP().toString().c_str());
    else out("WiFi lost, reconnecting...");
  }
  if (!wifiUp) return;   // the WiFi stack reconnects by itself

  if (!otaStarted) {
    otaStarted = true;
    startOta();
  }
  ArduinoOTA.handle();   // an update that comes in is received in here

  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }
  uint32_t now = millis();
  if (lastMqttTry != 0 && now - lastMqttTry < RETRY_INTERVAL_MS) return;
  lastMqttTry = now ? now : 1;

  // "status" is retained and set to "offline" by the broker if we vanish
  if (mqtt.connect(DEVICE_NAME, DEVICE_NAME, MQTT_PASSWORD,
                   MQTT_TOPIC_PREFIX "/status", 0, true, "offline")) {
    mqtt.publish(MQTT_TOPIC_PREFIX "/status", "online", true);
    // where to send a firmware update to (tools/ota.py reads this)
    mqtt.publish(MQTT_TOPIC_PREFIX "/ip", WiFi.localIP().toString().c_str(), true);
    mqtt.publish(MQTT_TOPIC_PREFIX "/version", FW_VERSION, true);
    mqtt.publish(MQTT_TOPIC_PREFIX "/board", CHIP_NAME, true);
    mqtt.publish(MQTT_TOPIC_PREFIX "/sensor_type", SENSOR_NAME, true);
    outf("MQTT connected to %s:%d", MQTT_HOST, MQTT_PORT);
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
  bool ok = mqtt.publish(MQTT_TOPIC_PREFIX "/temperature", value, true);
  snprintf(value, sizeof(value), "%.2f", rh);
  ok = mqtt.publish(MQTT_TOPIC_PREFIX "/humidity", value, true) && ok;
  float dew = dewPoint(degC, rh);
  if (!isnan(dew)) {
    snprintf(value, sizeof(value), "%.2f", dew);
    ok = mqtt.publish(MQTT_TOPIC_PREFIX "/dewpoint", value, true) && ok;
  }
  if (!isnan(hPa)) {
    snprintf(value, sizeof(value), "%.2f", hPa);
    ok = mqtt.publish(MQTT_TOPIC_PREFIX "/pressure", value, true) && ok;
  }
  // WiFi signal of this board: closer to 0 is stronger, below about -80 is weak
  int dBm = isnan(rssi) ? WiFi.RSSI() : (int)lroundf(rssi);
  snprintf(value, sizeof(value), "%d", dBm);
  ok = mqtt.publish(MQTT_TOPIC_PREFIX "/rssi", value, true) && ok;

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

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("sensor-" DEVICE_NAME);   // name shown in the router
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setSocketTimeout(3);

  delay(2000);              // sensor needs time to settle after power-up
  outf(SENSOR_NAME " sensor \"%s\" firmware %s ready, joining WiFi \"%s\"", DEVICE_NAME, FW_VERSION, WIFI_SSID);
}

void loop()
{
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
  if (sensorRead(rh, degC, hPa)) {
    meanAdd(rh, degC, hPa, rssi);
    if (isnan(hPa)) outf("RH=%.1f %%  T=%.1f C", rh, degC);
    else outf("RH=%.1f %%  T=%.1f C  P=%.1f hPa", rh, degC, hPa);
  } else {
    meanAdd(NAN, NAN, NAN, rssi);
    out("ERROR: no response from " SENSOR_NAME " on " SENSOR_WHERE);
    // magenta; on a plain LED a longer flash, to tell it from a publish
    flashLed(true, false, true, LED_FLASH_MS * 5);
  }

  // the first publish comes right after connecting, with what there is so far
  if (mqtt.connected() && (!published || now - lastPublish >= PUBLISH_INTERVAL_MS)) {
    if (publishMeans()) {
      published = true;
      lastPublish = now;
    }
  }
}
