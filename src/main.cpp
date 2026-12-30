// AM2302 (DHT22) or DHT11 temperature / humidity sensor -> serial + MQTT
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
// One code base for every room: the room is the PlatformIO environment that is
// built (pio run -e lounge-room -t upload). scripts/room_config.py turns it and the
// credentials in secrets.ini into the defines DEVICE_NAME, WIFI_*, MQTT_*.
//
// MQTT topics (plain numbers, retained), as the ShareOS sensor history expects:
//   sensors/<room>/temperature   e.g. 24.6
//   sensors/<room>/humidity      e.g. 60.8
//   sensors/<room>/status        online / offline
//
// Onboard LED, RGB on the S3 dev kit / single blue LED on the other boards:
//   red, blinking slowly      / slow blink     no WiFi
//   yellow, blinking quickly  / fast blink     WiFi up, MQTT broker not connected
//   green, steady and dim     / dark           connected
//   blue flash                / short flash    a reading was published
//   magenta flash             / 1 s flash      the sensor did not answer

#include <Arduino.h>
#include <DHT.h>
#include <PubSubClient.h>
#include <WiFi.h>

// The broker only lets a device publish below sensors/<its name>/
#define MQTT_TOPIC_PREFIX "sensors/" DEVICE_NAME

#define DHT_PIN 4                 // change this if you wire DATA to another GPIO
#define READ_INTERVAL_MS 2000     // the sensors can't be read faster than every 2 s
#define PUBLISH_INTERVAL_MS 30000 // the NAS keeps at most one point per 30 s
#define RETRY_INTERVAL_MS 5000    // between MQTT connection attempts

// Status LED, by the chip the room is built for
#if CONFIG_IDF_TARGET_ESP32C3
#define PLAIN_LED_PIN 8           // C3 SuperMini: one blue LED, lit when the pin is low
#define PLAIN_LED_ON LOW
#elif CONFIG_IDF_TARGET_ESP32
#define PLAIN_LED_PIN 2           // 38-pin ESP32 board: one blue LED, lit when the pin is high
#define PLAIN_LED_ON HIGH
#else
#define RGB_LED_PIN 48            // S3 dev kit: WS2812; some board versions use 38
#endif
#define LED_BRIGHTNESS 16         // 0-255 (RGB LED only); 0 switches the LED off altogether
#define LED_FLASH_MS 200          // length of the publish / sensor-error flash

DHT dht(DHT_PIN, SENSOR_TYPE);   // custom_sensor in platformio.ini
WiFiClient net;
PubSubClient mqtt(net);

static uint32_t lastRead = 0;
static uint32_t lastPublish = 0;
static uint32_t lastMqttTry = 0;
static bool wifiWasUp = false;
static bool published = false;   // nothing sent yet: send the first reading at once

// Print a line on serial. Boards with a native USB port (S3, C3) get it there
// and on the UART pins; the classic ESP32 has only the UART.
static void out(const char *line)
{
  Serial.println(line);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.println(line);
#endif
}

static void outf(const char *fmt, ...)
{
  char line[96];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  out(line);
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
    outf("MQTT connected to %s:%d", MQTT_HOST, MQTT_PORT);
  } else {
    // -2: broker not reachable, 4: bad user/password, 5: not authorized
    outf("MQTT connect failed (state %d), retrying", mqtt.state());
  }
}

static void publishReading(float rh, float degC)
{
  char value[16];
  snprintf(value, sizeof(value), "%.1f", degC);
  bool ok = mqtt.publish(MQTT_TOPIC_PREFIX "/temperature", value, true);
  snprintf(value, sizeof(value), "%.1f", rh);
  ok = mqtt.publish(MQTT_TOPIC_PREFIX "/humidity", value, true) && ok;
  out(ok ? "  -> published to MQTT" : "  -> MQTT publish failed");
  if (ok) flashLed(false, false, true, LED_FLASH_MS);   // blue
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
  dht.begin();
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
  outf(SENSOR_NAME " sensor \"%s\" ready, joining WiFi \"%s\"", DEVICE_NAME, WIFI_SSID);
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

  float rh = dht.readHumidity();
  float degC = dht.readTemperature();
  if (isnan(rh) || isnan(degC)) {
    outf("ERROR: no response from " SENSOR_NAME " on GPIO %d", DHT_PIN);
    // magenta; on a plain LED a longer flash, to tell it from a publish
    flashLed(true, false, true, LED_FLASH_MS * 5);
    return;
  }
  outf("RH=%.1f %%  T=%.1f C", rh, degC);

  if (mqtt.connected() && (!published || now - lastPublish >= PUBLISH_INTERVAL_MS)) {
    published = true;
    lastPublish = now;
    publishReading(rh, degC);
  }
}
