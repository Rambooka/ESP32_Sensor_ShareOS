// AM2302 (DHT22) temperature / humidity sensor -> serial + MQTT
//
// Wiring:
//   AM2302 pin 1 (VCC)  -> 3V3   (not 5V: the data line would then sit at 5 V)
//   AM2302 pin 2 (DATA) -> GPIO 4, plus a 4.7k-10k pull-up from DATA to 3V3
//                          (breakout-board modules already have the pull-up)
//   AM2302 pin 3        -> not connected
//   AM2302 pin 4 (GND)  -> GND
//
// One code base for every room: the room is the PlatformIO environment that is
// built (pio run -e kitchen -t upload). scripts/room_config.py turns it and the
// credentials in secrets.ini into the defines DEVICE_NAME, WIFI_*, MQTT_*.
//
// MQTT topics (plain numbers, retained), as the ShareOS sensor history expects:
//   sensors/<room>/temperature   e.g. 24.6
//   sensors/<room>/humidity      e.g. 60.8
//   sensors/<room>/status        online / offline
//
// Onboard RGB LED:
//   red, blinking slowly      no WiFi
//   yellow, blinking quickly  WiFi up, MQTT broker not connected
//   green, steady and dim     connected
//   blue flash                a reading was published
//   magenta flash             the sensor did not answer

#include <Arduino.h>
#include <DHT.h>
#include <PubSubClient.h>
#include <WiFi.h>

// The broker only lets a device publish below sensors/<its name>/
#define MQTT_TOPIC_PREFIX "sensors/" DEVICE_NAME

#define DHT_PIN 4                 // change this if you wire DATA to another GPIO
#define READ_INTERVAL_MS 2000     // AM2302 can't be read faster than every 2 s
#define PUBLISH_INTERVAL_MS 30000 // the NAS keeps at most one point per 30 s
#define RETRY_INTERVAL_MS 5000    // between MQTT connection attempts

#define RGB_LED_PIN 48            // onboard WS2812; some board versions use 38
#define LED_BRIGHTNESS 16         // 0-255; 0 switches the LED off altogether
#define LED_FLASH_MS 200          // length of the publish / sensor-error flash

DHT dht(DHT_PIN, DHT22);
WiFiClient net;
PubSubClient mqtt(net);

static uint32_t lastRead = 0;
static uint32_t lastPublish = 0;
static uint32_t lastMqttTry = 0;
static bool wifiWasUp = false;
static bool published = false;   // nothing sent yet: send the first reading at once

// Print the same line on the native USB port and on the UART port.
static void out(const char *line) {
  Serial.println(line);
  Serial0.println(line);
}

static void outf(const char *fmt, ...) {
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
static void setLed(uint8_t r, uint8_t g, uint8_t b) {
  static uint32_t showing = 0xFFFFFFFF;
  uint32_t colour = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
  if (colour == showing) return;
  showing = colour;
  neopixelWrite(RGB_LED_PIN, r, g, b);
}

// Shows a colour for LED_FLASH_MS, then the LED goes back to the status.
static void flashLed(bool r, bool g, bool b) {
  flashR = r ? 255 : 0;   // flashes are at full brightness so they stand out
  flashG = g ? 255 : 0;
  flashB = b ? 255 : 0;
  flashUntil = millis() + LED_FLASH_MS;
}

static void updateLed() {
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
    setLed(0, on / 4 + 1, 0);
  }
}

// Keeps WiFi and MQTT connected without ever blocking the sensor loop for long.
static void serviceNetwork() {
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

static void publishReading(float rh, float degC) {
  char value[16];
  snprintf(value, sizeof(value), "%.1f", degC);
  bool ok = mqtt.publish(MQTT_TOPIC_PREFIX "/temperature", value, true);
  snprintf(value, sizeof(value), "%.1f", rh);
  ok = mqtt.publish(MQTT_TOPIC_PREFIX "/humidity", value, true) && ok;
  out(ok ? "  -> published to MQTT" : "  -> MQTT publish failed");
  if (ok) flashLed(false, false, true);   // blue
}

void setup() {
  Serial.begin(115200);     // native USB CDC
  Serial.setTxTimeoutMs(0); // don't stall when nothing is listening on USB
  Serial0.begin(115200);    // UART0 (USB-serial chip)
  dht.begin();
  neopixelWrite(RGB_LED_PIN, 0, 0, 0);   // off, whatever it showed before a reset

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("sensor-" DEVICE_NAME);   // name shown in the router
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setSocketTimeout(3);

  delay(2000);              // sensor needs time to settle after power-up
  outf("AM2302 sensor \"%s\" ready, joining WiFi \"%s\"", DEVICE_NAME, WIFI_SSID);
}

void loop() {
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
    outf("ERROR: no response from AM2302 on GPIO %d", DHT_PIN);
    flashLed(true, false, true);   // magenta
    return;
  }
  outf("RH=%.1f %%  T=%.1f C", rh, degC);

  if (mqtt.connected() && (!published || now - lastPublish >= PUBLISH_INTERVAL_MS)) {
    published = true;
    lastPublish = now;
    publishReading(rh, degC);
  }
}
