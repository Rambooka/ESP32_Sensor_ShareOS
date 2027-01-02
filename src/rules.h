// Rules: this board's own values switch Tuya (SmartLife) devices.
//
// Part of main.cpp (included there once, ESP32 boards only). A rule says
// "when the temperature is above 26, switch this plug on; when it is back
// below 20, switch it off; only between 17:00 and 05:00". The rules come from
// the SensorBoard Logic app on the NAS, encrypted and signed with the approval
// password of the Firmware Store, and are kept in the board's flash. The board
// checks them every 30 s against the same means it publishes and talks to the
// device itself (local Tuya protocol 3.3 / 3.4 on TCP 6668, no cloud), so they
// work with no browser open and with the NAS switched off.
//
// A rule may be limited to hours of the day (clock times, or sunrise / sunset
// of the place the app names) and to days of the week, and the app can hold
// a rule's devices on or off for a while, after which the rule decides again.

#include <mbedtls/aes.h>
#include <time.h>

#define RULES_MAX 8               // rules on one board
#define RULE_DEVICES_MAX 8        // Tuya devices they may use
#define RULE_ACTIONS_MAX 2        // devices set when a rule starts, and when it ends
#define RULE_DPS_MAX 96           // longest text of data points, e.g. {"1":true}
#define RULES_DOC_MAX 3072        // longest rules text
#define RULE_INTERVAL_MS 30000    // how often the rules are checked
#define RULE_LOG_MAX 32           // events kept in memory for the app
#define TUYA_PORT 6668
#define TUYA_CONNECT_MS 2000
#define TUYA_READ_MS 2500
#define TUYA_PUSH_MS 600          // wait for the new state after the device accepted a command
#define TUYA_MSG_MAX 1024

// ---- small helpers ----

static void hmacBytes(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t len, uint8_t *mac)
{
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, keyLen, msg, len, mac);
}

// AES-128-ECB over whole blocks; "to" may be the same place as "in"
static void aesBlocks(const uint8_t *key, bool encrypt, const uint8_t *in, size_t len, uint8_t *to)
{
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  if (encrypt) mbedtls_aes_setkey_enc(&aes, key, 128);
  else mbedtls_aes_setkey_dec(&aes, key, 128);
  for (size_t i = 0; i + 16 <= len; i += 16) {
    mbedtls_aes_crypt_ecb(&aes, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, in + i, to + i);
  }
  mbedtls_aes_free(&aes);
}

static uint32_t crc32Of(const uint8_t *data, size_t len)
{
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

static void put32(uint8_t *to, uint32_t value)
{
  to[0] = value >> 24;
  to[1] = value >> 16;
  to[2] = value >> 8;
  to[3] = value;
}

static uint32_t get32(const uint8_t *from)
{
  return (uint32_t)from[0] << 24 | (uint32_t)from[1] << 16 | (uint32_t)from[2] << 8 | from[3];
}

static int hexDigit(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// "0a1b..." -> bytes; false when the text is not exactly count bytes of hex
static bool fromHex(const char *text, uint8_t *to, size_t count)
{
  for (size_t i = 0; i < count; i++) {
    int high = hexDigit(text[2 * i]);
    int low = high < 0 ? -1 : hexDigit(text[2 * i + 1]);
    if (low < 0) return false;
    to[i] = high << 4 | low;
  }
  return true;
}

// Takes the next "key":value pair out of a flat JSON object. Returns where to
// go on, or nullptr when there is no further pair. A text value keeps its
// quotes, so "1" and 1 stay different.
static const char *jsonPair(const char *at, char *key, size_t keySize, char *value, size_t valueSize)
{
  while (*at && *at != '"' && *at != '}') at++;
  if (*at != '"') return nullptr;
  at++;
  size_t n = 0;
  while (*at && *at != '"') {
    if (n + 1 < keySize) key[n++] = *at;
    at++;
  }
  key[n] = 0;
  if (*at != '"') return nullptr;
  at++;
  while (*at == ' ' || *at == ':') at++;
  n = 0;
  if (*at == '"') {
    if (n + 1 < valueSize) value[n++] = '"';
    at++;
    while (*at && *at != '"') {
      if (*at == '\\' && at[1]) {
        if (n + 1 < valueSize) value[n++] = *at;
        at++;
      }
      if (n + 1 < valueSize) value[n++] = *at;
      at++;
    }
    if (*at == '"') at++;
    if (n + 1 < valueSize) value[n++] = '"';
  } else {
    int depth = 0;
    while (*at && !((*at == ',' || *at == '}') && depth == 0)) {
      if (*at == '{' || *at == '[') depth++;
      if (*at == '}' || *at == ']') depth--;
      if (*at != ' ' && n + 1 < valueSize) value[n++] = *at;
      at++;
    }
  }
  value[n] = 0;
  return at;
}

// Does the device's answer already hold every data point of "want" with that
// value? answer: {"dps":{"1":true,"9":0}} (3.4: inside "data"), want: {"1":true}
static bool dpsMatch(const char *answer, const char *want)
{
  const char *dps = strstr(answer, "\"dps\"");
  if (!dps) return false;
  dps = strchr(dps + 5, '{');
  if (!dps) return false;
  char key[8], value[RULE_DPS_MAX + 1], haveKey[8], have[RULE_DPS_MAX + 1];
  const char *at = want;
  int pairs = 0;
  while ((at = jsonPair(at, key, sizeof(key), value, sizeof(value))) != nullptr) {
    pairs++;
    bool same = false;
    const char *in = dps + 1;
    while ((in = jsonPair(in, haveKey, sizeof(haveKey), have, sizeof(have))) != nullptr) {
      if (strcmp(haveKey, key) == 0) {
        same = strcmp(have, value) == 0;
        break;
      }
    }
    if (!same) return false;
  }
  return pairs > 0;
}

// ---- Tuya device in the home network ----
//
// A frame: 0x000055AA, sequence number, command, length, payload, check,
// 0x0000AA55. The payload is JSON, AES-128-ECB with the device's local key
// (3.3, check CRC32) or with a session key agreed at the start of the
// connection (3.4, check HMAC-SHA256).

enum { TUYA_SESS_START = 3, TUYA_SESS_RESP = 4, TUYA_SESS_FINISH = 5, TUYA_CONTROL = 7, TUYA_STATUS = 8,
       TUYA_HEART_BEAT = 9, TUYA_DP_QUERY = 10, TUYA_CONTROL_NEW = 13, TUYA_DP_QUERY_NEW = 16 };

struct RuleDevice {
  char id[33];
  char ip[16];
  uint8_t key[16];          // its local key
  bool v34;                 // protocol 3.4; otherwise 3.3
  char name[41];
};

struct TuyaLink {
  WiFiClient net;
  uint8_t key[16];          // local key; on 3.4 the session key once it is agreed
  bool v34;
  char ver[4];
  uint32_t seq;
  uint32_t readMs;
  const char *error;        // why the last call failed
};

static uint8_t tuyaFrame[TUYA_MSG_MAX + 64];   // a frame going out or coming in
static uint8_t tuyaText[TUYA_MSG_MAX + 64];    // the decrypted payload of the last frame read
static char tuyaJson[RULE_DPS_MAX + 200];      // a request being put together

// Commands whose payload carries no "3.x" + 12 zero bytes in front
static bool tuyaBare(int cmd)
{
  return cmd == TUYA_DP_QUERY || cmd == TUYA_DP_QUERY_NEW || cmd == TUYA_HEART_BEAT || cmd == TUYA_SESS_START ||
         cmd == TUYA_SESS_RESP || cmd == TUYA_SESS_FINISH;
}

static bool tuyaSend(TuyaLink &link, int cmd, const uint8_t *plain, size_t len)
{
  if (len > TUYA_MSG_MAX - 80) return false;
  uint8_t *pay = tuyaFrame + 16;
  size_t payLen = 0;
  if (!tuyaBare(cmd)) {
    memcpy(pay, link.ver, 3);
    memset(pay + 3, 0, 12);
    payLen = 15;
  }
  // 3.4 encrypts the version header with the text, 3.3 leaves it in front
  size_t from = link.v34 ? 0 : payLen;
  memcpy(pay + payLen, plain, len);
  payLen += len;
  uint8_t pad = 16 - (payLen - from) % 16;
  memset(pay + payLen, pad, pad);
  payLen += pad;
  aesBlocks(link.key, true, pay + from, payLen - from, pay + from);

  size_t check = link.v34 ? 32 : 4;
  put32(tuyaFrame, 0x000055AAu);
  put32(tuyaFrame + 4, ++link.seq);
  put32(tuyaFrame + 8, cmd);
  put32(tuyaFrame + 12, payLen + check + 4);
  if (link.v34) hmacBytes(link.key, 16, tuyaFrame, 16 + payLen, tuyaFrame + 16 + payLen);
  else put32(tuyaFrame + 16 + payLen, crc32Of(tuyaFrame, 16 + payLen));
  put32(tuyaFrame + 16 + payLen + check, 0x0000AA55u);
  size_t total = 16 + payLen + check + 4;
  return link.net.write(tuyaFrame, total) == total;
}

static bool tuyaReadBytes(TuyaLink &link, uint8_t *to, size_t count)
{
  uint32_t start = millis();
  size_t got = 0;
  while (got < count) {
    int n = link.net.read(to + got, count - got);
    if (n > 0) {
      got += n;
      continue;
    }
    if (!link.net.connected() && !link.net.available()) return false;
    if (millis() - start > link.readMs) return false;
    delay(2);
  }
  return true;
}

// Reads one frame. Returns the length of its decrypted payload in tuyaText
// (0: none), -2: nothing came, -3: not a frame, -4: the payload cannot be
// decrypted. code: the device's return code, 0 when there is none.
static int tuyaRecv(TuyaLink &link, int &cmd, uint32_t &code)
{
  uint8_t head[16];
  if (!tuyaReadBytes(link, head, 16)) return -2;
  if (get32(head) != 0x000055AAu) return -3;
  uint32_t len = get32(head + 12);
  size_t check = link.v34 ? 36 : 8;   // check value and the end mark
  if (len < check || len > TUYA_MSG_MAX) return -3;
  if (!tuyaReadBytes(link, tuyaFrame, len)) return -2;
  cmd = (int)get32(head + 8);
  int n = (int)(len - check);
  const uint8_t *at = tuyaFrame;
  code = 0;
  // A device puts a 4-byte return code first. The encrypted part is whole
  // blocks, so the code is there when 4 bytes stick out (3.3: or 4 + 15).
  if (n >= 4 && (n % 16 == 4 || (!link.v34 && n % 16 == 3))) {
    code = get32(at);
    at += 4;
    n -= 4;
  }
  if (n >= 15 && memcmp(at, link.ver, 3) == 0) {
    at += 15;
    n -= 15;
  }
  if (n == 0) return 0;
  n -= n % 16;
  if (n < 16) return -4;
  aesBlocks(link.key, false, at, n, tuyaText);
  uint8_t pad = tuyaText[n - 1];
  if (pad < 1 || pad > 16) return -4;
  for (int i = n - pad; i < n; i++) {
    if (tuyaText[i] != pad) return -4;
  }
  n -= pad;
  if (n >= 15 && memcmp(tuyaText, link.ver, 3) == 0) {
    memmove(tuyaText, tuyaText + 15, n - 15);
    n -= 15;
  }
  tuyaText[n] = 0;
  return n;
}

// 3.4: both sides send a random number; the local key encrypts the two
// XORed, and that is the key for the rest of the connection.
static bool tuyaNegotiate(TuyaLink &link)
{
  uint8_t mine[16], theirs[16], mac[32], mix[16];
  esp_fill_random(mine, sizeof(mine));
  if (!tuyaSend(link, TUYA_SESS_START, mine, sizeof(mine))) {
    link.error = "sending to the device failed";
    return false;
  }
  int cmd = 0, n = 0;
  uint32_t code;
  for (int tries = 0; tries < 5; tries++) {
    n = tuyaRecv(link, cmd, code);
    if (n < 0 || cmd == TUYA_SESS_RESP) break;
  }
  if (n < 48 || cmd != TUYA_SESS_RESP) {
    link.error = "no session with the device: wrong local key, or it does not speak protocol 3.4";
    return false;
  }
  memcpy(theirs, tuyaText, 16);
  hmacBytes(link.key, 16, mine, 16, mac);
  if (memcmp(tuyaText + 16, mac, 32) != 0) {
    link.error = "wrong local key";
    return false;
  }
  hmacBytes(link.key, 16, theirs, 16, mac);
  if (!tuyaSend(link, TUYA_SESS_FINISH, mac, 32)) {
    link.error = "sending to the device failed";
    return false;
  }
  for (int i = 0; i < 16; i++) mix[i] = mine[i] ^ theirs[i];
  uint8_t session[16];
  aesBlocks(link.key, true, mix, 16, session);
  memcpy(link.key, session, 16);
  return true;
}

static bool tuyaOpen(TuyaLink &link, const RuleDevice &dev)
{
  IPAddress ip;
  link.error = "";
  if (!ip.fromString(dev.ip)) {
    link.error = "invalid address";
    return false;
  }
  memcpy(link.key, dev.key, 16);
  link.v34 = dev.v34;
  strcpy(link.ver, dev.v34 ? "3.4" : "3.3");
  link.seq = 0;
  link.readMs = TUYA_READ_MS;
  if (!link.net.connect(ip, TUYA_PORT, TUYA_CONNECT_MS)) {
    link.error = "device not reachable";
    return false;
  }
  link.net.setNoDelay(true);
  if (link.v34 && !tuyaNegotiate(link)) {
    link.net.stop();
    return false;
  }
  return true;
}

// Waits for the device's data points after a request. Returns 1 with them in
// "dps" (as the device sent them), 0 on failure (link.error says why), 2 when
// the device turned the request down as not valid.
static int tuyaAnswer(TuyaLink &link, bool isSet, char *dps, size_t dpsSize)
{
  bool accepted = false;
  dps[0] = 0;
  for (int tries = 0; tries < 8; tries++) {
    int cmd = 0;
    uint32_t code = 0;
    int n = tuyaRecv(link, cmd, code);
    if (n == -2) {
      if (accepted) return 1;   // it took the command and had nothing new to report
      link.error = "no answer from the device: wrong local key or protocol version?";
      return 0;
    }
    if (n == -4) {
      link.error = "cannot read the device's answer: wrong local key or protocol version";
      return 0;
    }
    if (n < 0) {
      link.error = "unexpected answer from the device";
      return 0;
    }
    if (n > 0 && strstr((const char *)tuyaText, "\"dps\"") != nullptr) {
      strlcpy(dps, (const char *)tuyaText, dpsSize);
      return 1;
    }
    if (n > 0 && strstr((const char *)tuyaText, "data unvalid") != nullptr) {
      link.error = "the device refused the request (device id or local key)";
      return 2;
    }
    if (code != 0 && cmd != TUYA_HEART_BEAT) {
      link.error = "the device answered with an error";
      return 0;
    }
    if (isSet && (cmd == TUYA_CONTROL || cmd == TUYA_CONTROL_NEW)) {
      accepted = true;
      link.readMs = TUYA_PUSH_MS;
    }
  }
  link.error = "no data points in the device's answer";
  return 0;
}

// Asks the device for its data points. The link must be open.
static bool tuyaQuery(TuyaLink &link, const RuleDevice &dev, char *dps, size_t dpsSize)
{
  long t = (long)time(nullptr);
  int n;
  if (link.v34) n = snprintf(tuyaJson, sizeof(tuyaJson), "{}");
  else n = snprintf(tuyaJson, sizeof(tuyaJson), "{\"gwId\":\"%s\",\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%ld\"}", dev.id, dev.id, dev.id, t);
  if (!tuyaSend(link, link.v34 ? TUYA_DP_QUERY_NEW : TUYA_DP_QUERY, (const uint8_t *)tuyaJson, n)) {
    link.error = "sending to the device failed";
    return false;
  }
  int got = tuyaAnswer(link, false, dps, dpsSize);
  if (got != 2 || link.v34) return got == 1;
  // Some 3.3 devices (those with a 22-character id) only answer when asked
  // with the other control command and the data points wanted.
  link.net.stop();
  if (!tuyaOpen(link, dev)) return false;
  n = snprintf(tuyaJson, sizeof(tuyaJson), "{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%ld\",\"dps\":{\"1\":null}}", dev.id, dev.id, t);
  if (!tuyaSend(link, TUYA_CONTROL_NEW, (const uint8_t *)tuyaJson, n)) {
    link.error = "sending to the device failed";
    return false;
  }
  return tuyaAnswer(link, false, dps, dpsSize) == 1;
}

// Sets data points, e.g. {"1":true}. The link must be open.
static bool tuyaSet(TuyaLink &link, const RuleDevice &dev, const char *want, char *dps, size_t dpsSize)
{
  long t = (long)time(nullptr);
  int n;
  if (link.v34) n = snprintf(tuyaJson, sizeof(tuyaJson), "{\"protocol\":5,\"t\":%ld,\"data\":{\"dps\":%s}}", t, want);
  else n = snprintf(tuyaJson, sizeof(tuyaJson), "{\"devId\":\"%s\",\"uid\":\"%s\",\"t\":\"%ld\",\"dps\":%s}", dev.id, dev.id, t, want);
  if (n <= 0 || n >= (int)sizeof(tuyaJson)) {
    link.error = "the data points are too long";
    return false;
  }
  link.readMs = TUYA_READ_MS;
  if (!tuyaSend(link, link.v34 ? TUYA_CONTROL_NEW : TUYA_CONTROL, (const uint8_t *)tuyaJson, n)) {
    link.error = "sending to the device failed";
    return false;
  }
  return tuyaAnswer(link, true, dps, dpsSize) == 1;
}

// ---- the rules ----

enum { RULE_WAITING, RULE_ACTIVE, RULE_OUTSIDE, RULE_NO_CLOCK, RULE_OFF, RULE_NO_VALUE };
static const char *const RULE_STATES[] = { "waiting", "active", "outside its hours", "no clock yet", "switched off", "no value" };

static const char *const RULE_SUN[] = { "", "rise", "set" };

static const char *const RULE_VALUES[] = { "temperature", "humidity", "dewpoint", "pressure", "rssi" };
#define RULE_VALUE_COUNT 5

struct RuleAction {
  uint8_t dev;                   // index into the devices
  char dps[RULE_DPS_MAX + 1];    // what to set, as JSON
};

struct Rule {
  // what the app sent
  char id[13];
  char name[41];
  bool enabled;
  bool dry;                      // only say what it would do
  uint8_t value;                 // index into RULE_VALUES
  bool above;                    // starts above the limit; otherwise below it
  float limit;
  float back;                    // ends when the value is back past this
  uint32_t forS;                 // the value must stay past the limit this long first
  int16_t fromMin, toMin;        // only between these minutes of the day; -1: always
  uint8_t days;                  // only on these days of the week: bit 0 Sunday ... bit 6 Saturday
  uint8_t fromSun, toSun;        // 0: fromMin / toMin as they are, 1: sunrise, 2: sunset, plus ...
  int16_t fromOff, toOff;        // ... this many minutes
  uint32_t minOnS, minOffS;      // shortest time before it may end / start again
  RuleAction then[RULE_ACTIONS_MAX], after[RULE_ACTIONS_MAX];
  uint8_t thenCount, afterCount;
  // how it stands
  bool active;
  uint8_t state;
  uint8_t pending;               // 0: nothing, 1: "then" still to be done, 2: "after"
  bool failing;                  // the last try at the device failed
  uint32_t pastSince;            // millis() when the value went past the limit; 0: it is not
  uint32_t changedAt;            // millis() of the last start or end; 0: not since the board started
  float last;                    // the value at the last check
  char note[64];                 // what happened last at the device
  // held by hand from the app: its devices stay as one part says, for a while
  uint8_t holdPart;              // 0: not held, 1: as at the start ("then"), 2: as at the end ("after")
  bool holdPending;              // that part is still to be done at the devices
  uint32_t holdStart, holdMs;    // millis() when it began, and how long it lasts
};

struct RuleSet {
  uint32_t serial;               // rises with every set the app sends
  char tz[48];                   // time zone in POSIX form, e.g. NZST-12NZDT,M9.5.0,M4.1.0/3
  bool paused;
  bool hasPlace;                 // where the house is, for sunrise and sunset
  float lat, lon;                // degrees, north and east positive
  uint8_t deviceCount, ruleCount;
  RuleDevice devices[RULE_DEVICES_MAX];
  Rule rules[RULES_MAX];
};

struct RuleEvent {
  uint32_t n;                    // counts up since the board started
  uint32_t at;                   // time, 0 while the clock is not set
  uint32_t up;                   // seconds since the board started
  char rule[13];
  const char *what;
  float value;
  char note[64];
};

static RuleSet ruleSet;                       // the rules in use
static RuleSet ruleSetNew;                    // a set being read
static char rulesDoc[RULES_DOC_MAX + 1];      // the text as it came
static char rulesWork[RULES_DOC_MAX + 1];     // a copy the reader may cut up
static uint8_t rulesRaw[16 + RULES_DOC_MAX];  // an encrypted set
static char rulesError[96];
static RuleEvent ruleLog[RULE_LOG_MAX];
static uint32_t ruleEvents = 0;               // events so far
static uint32_t ruleBoot = 0;                 // tells the app that the counting started again
static uint32_t lastRuleRun = 0;
static uint32_t lastTestSerial = 0;
static char ruleAnswer[TUYA_MSG_MAX + 64];    // data points a device sent back

static bool clockSet()
{
  return time(nullptr) > 1700000000;
}

static void ruleEvent(const char *rule, const char *what, float value, const char *note)
{
  RuleEvent &e = ruleLog[ruleEvents % RULE_LOG_MAX];
  e.n = ++ruleEvents;
  e.at = clockSet() ? (uint32_t)time(nullptr) : 0;
  e.up = millis() / 1000;
  strlcpy(e.rule, rule, sizeof(e.rule));
  e.what = what;
  e.value = value;
  strlcpy(e.note, note, sizeof(e.note));
}

static int rulesCount()
{
  return ruleSet.ruleCount;
}

static int rulesActive()
{
  int n = 0;
  for (int i = 0; i < ruleSet.ruleCount; i++) {
    if (ruleSet.rules[i].active) n++;
  }
  return n;
}

// ---- reading a rules text ----
//
// One thing per line, words apart by one space; the last word of a line may
// hold spaces (data points) or is percent-encoded (names):
//
//   sensorfw-rules 1
//   room hannah-bedroom
//   serial 1798790000
//   tz NZST-12NZDT,M9.5.0,M4.1.0/3
//   paused 0
//   dev 0 <device id> <ip> <3.3|3.4> <local key as 32 hex digits> <name>
//   rule <id> <on 0|1> <dry 0|1> <value> <above|below> <limit> <back> <for s> <from min> <to min> <min on s> <min off s> <name>
//   then <rule id> <dev> <data points>
//   after <rule id> <dev> <data points>
//
// and, from firmware v1.6.0 on (GET /rules says "format": 2), after the rule
// they belong to:
//
//   place <latitude> <longitude>
//   days <rule id> <mask 1..127: 1 Sunday, 2 Monday, 4 Tuesday ... 64 Saturday>
//   sun <rule id> <-|rise|set> <minutes> <-|rise|set> <minutes>
//
// "sun" puts the start and/or the end of a rule's hours at sunrise or sunset
// plus so many minutes (-: the time of the rule line stays). A rule whose
// hours go over midnight counts for the day it began on.

static char *ruleWord(char *&at)
{
  while (*at == ' ') at++;
  if (!*at) return nullptr;
  char *start = at;
  while (*at && *at != ' ') at++;
  if (*at) *at++ = 0;
  return start;
}

// "Fan%20when%20warm" -> "Fan when warm"
static void ruleName(const char *coded, char *to, size_t size)
{
  size_t n = 0;
  while (*coded && n + 1 < size) {
    char c = *coded++;
    if (c == '%' && hexDigit(coded[0]) >= 0 && hexDigit(coded[1]) >= 0) {
      c = (char)(hexDigit(coded[0]) << 4 | hexDigit(coded[1]));
      coded += 2;
    }
    if ((uint8_t)c < 0x20) c = ' ';
    to[n++] = c;
  }
  to[n] = 0;
}

static bool ruleNumber(const char *text, float &to)
{
  if (!text || !*text) return false;
  char *end;
  to = strtof(text, &end);
  return *end == 0 && !isnan(to) && !isinf(to);
}

static bool ruleWhole(const char *text, long low, long high, long &to)
{
  if (!text || !*text) return false;
  char *end;
  to = strtol(text, &end, 10);
  return *end == 0 && to >= low && to <= high;
}

static bool ruleIdOk(const char *id)
{
  size_t n = id ? strlen(id) : 0;
  if (n < 1 || n > 12) return false;
  for (size_t i = 0; i < n; i++) {
    if (!isalnum((uint8_t)id[i]) && id[i] != '_' && id[i] != '-') return false;
  }
  return true;
}

static bool ruleDpsOk(const char *dps)
{
  size_t n = dps ? strlen(dps) : 0;
  if (n < 2 || n > RULE_DPS_MAX || dps[0] != '{' || dps[n - 1] != '}') return false;
  for (size_t i = 0; i < n; i++) {
    if ((uint8_t)dps[i] < 0x20 || (uint8_t)dps[i] > 0x7e) return false;
  }
  return true;
}

// "-": 0, "rise": 1, "set": 2, anything else: -1
static int ruleSunKind(const char *word)
{
  if (!word) return -1;
  if (strcmp(word, "-") == 0) return 0;
  if (strcmp(word, "rise") == 0) return 1;
  if (strcmp(word, "set") == 0) return 2;
  return -1;
}

static Rule *ruleById(RuleSet &set, const char *id)
{
  for (int i = 0; i < set.ruleCount; i++) {
    if (strcmp(set.rules[i].id, id) == 0) return &set.rules[i];
  }
  return nullptr;
}

// Reads the text (which it cuts up) into "set". false: rulesError says why.
static bool rulesParse(char *text, RuleSet &set)
{
  memset(&set, 0, sizeof(set));
  bool headed = false, roomOk = false;
  int lineNo = 0;
  const char *why = nullptr;
  char *line = text;
  while (line && *line && !why) {
    char *next = strchr(line, '\n');
    if (next) *next++ = 0;
    lineNo++;
    size_t len = strlen(line);
    if (len && line[len - 1] == '\r') line[len - 1] = 0;
    char *at = line;
    char *kind = ruleWord(at);
    long whole;
    if (!kind) {
      // an empty line
    } else if (!headed) {
      char *version = ruleWord(at);
      if (strcmp(kind, "sensorfw-rules") != 0 || !version || strcmp(version, "1") != 0) why = "not a rules text this firmware knows";
      headed = true;
    } else if (strcmp(kind, "room") == 0) {
      char *room = ruleWord(at);
      if (!room || strcmp(room, ident.room) != 0) why = "these rules are for another room";
      roomOk = true;
    } else if (strcmp(kind, "serial") == 0) {
      char *end;
      char *word = ruleWord(at);
      set.serial = word ? strtoul(word, &end, 10) : 0;
      if (!word || *end || set.serial == 0) why = "invalid serial";
    } else if (strcmp(kind, "tz") == 0) {
      char *tz = ruleWord(at);
      if (!tz || strlen(tz) >= sizeof(set.tz)) why = "invalid time zone";
      else strlcpy(set.tz, tz, sizeof(set.tz));
    } else if (strcmp(kind, "paused") == 0) {
      if (!ruleWhole(ruleWord(at), 0, 1, whole)) why = "invalid paused";
      else set.paused = whole == 1;
    } else if (strcmp(kind, "dev") == 0) {
      char *n = ruleWord(at), *id = ruleWord(at), *ip = ruleWord(at), *ver = ruleWord(at), *key = ruleWord(at), *name = ruleWord(at);
      IPAddress parsed;
      if (set.deviceCount >= RULE_DEVICES_MAX) {
        why = "too many devices";
      } else if (!ruleWhole(n, set.deviceCount, set.deviceCount, whole) || !id || !ip || !ver || !key || !name) {
        why = "invalid device line";
      } else {
        RuleDevice &dev = set.devices[set.deviceCount];
        size_t idLen = strlen(id);
        bool idOk = idLen >= 6 && idLen <= 32;
        for (size_t i = 0; i < idLen; i++) idOk = idOk && isalnum((uint8_t)id[i]);
        if (!idOk) why = "invalid device id";
        else if (strlen(ip) > 15 || !parsed.fromString(ip)) why = "invalid device address";
        else if (strcmp(ver, "3.3") != 0 && strcmp(ver, "3.4") != 0) why = "device protocol must be 3.3 or 3.4";
        else if (strlen(key) != 32 || !fromHex(key, dev.key, 16)) why = "invalid local key";
        else {
          strlcpy(dev.id, id, sizeof(dev.id));
          strlcpy(dev.ip, ip, sizeof(dev.ip));
          dev.v34 = strcmp(ver, "3.4") == 0;
          ruleName(name, dev.name, sizeof(dev.name));
          set.deviceCount++;
        }
      }
    } else if (strcmp(kind, "rule") == 0) {
      char *id = ruleWord(at), *on = ruleWord(at), *dry = ruleWord(at), *value = ruleWord(at), *op = ruleWord(at);
      char *limit = ruleWord(at), *back = ruleWord(at), *forS = ruleWord(at), *from = ruleWord(at), *to = ruleWord(at);
      char *minOn = ruleWord(at), *minOff = ruleWord(at), *name = ruleWord(at);
      long onN, dryN, forN, fromN, toN, minOnN, minOffN;
      int valueN = -1;
      for (int i = 0; value && i < RULE_VALUE_COUNT; i++) {
        if (strcmp(value, RULE_VALUES[i]) == 0) valueN = i;
      }
      if (set.ruleCount >= RULES_MAX) {
        why = "too many rules";
      } else if (!ruleIdOk(id) || ruleById(set, id)) {
        why = "invalid rule id";
      } else if (!name || !ruleWhole(on, 0, 1, onN) || !ruleWhole(dry, 0, 1, dryN) || valueN < 0 || !op ||
                 (strcmp(op, "above") != 0 && strcmp(op, "below") != 0) || !ruleWhole(forS, 0, 86400, forN) ||
                 !ruleWhole(from, -1, 1439, fromN) || !ruleWhole(to, -1, 1439, toN) || (fromN < 0) != (toN < 0) ||
                 !ruleWhole(minOn, 0, 86400, minOnN) || !ruleWhole(minOff, 0, 86400, minOffN)) {
        why = "invalid rule line";
      } else {
        Rule &rule = set.rules[set.ruleCount];
        rule.above = strcmp(op, "above") == 0;
        if (!ruleNumber(limit, rule.limit) || !ruleNumber(back, rule.back)) why = "invalid limit";
        else if (rule.above ? rule.back > rule.limit : rule.back < rule.limit) why = "the value a rule ends at is on the wrong side of its limit";
        else {
          strlcpy(rule.id, id, sizeof(rule.id));
          ruleName(name, rule.name, sizeof(rule.name));
          rule.enabled = onN == 1;
          rule.state = rule.enabled ? RULE_WAITING : RULE_OFF;
          rule.dry = dryN == 1;
          rule.value = valueN;
          rule.forS = forN;
          rule.fromMin = fromN;
          rule.toMin = toN;
          rule.days = 127;
          rule.minOnS = minOnN;
          rule.minOffS = minOffN;
          rule.last = NAN;
          set.ruleCount++;
        }
      }
    } else if (strcmp(kind, "then") == 0 || strcmp(kind, "after") == 0) {
      bool isThen = strcmp(kind, "then") == 0;
      char *id = ruleWord(at), *dev = ruleWord(at);
      while (*at == ' ') at++;
      Rule *rule = id ? ruleById(set, id) : nullptr;
      if (!rule) {
        why = "an action names a rule that is not there";
      } else if (!ruleWhole(dev, 0, (long)set.deviceCount - 1, whole)) {
        why = "an action names a device that is not there";
      } else if (!ruleDpsOk(at)) {
        why = "invalid data points";
      } else {
        uint8_t &count = isThen ? rule->thenCount : rule->afterCount;
        if (count >= RULE_ACTIONS_MAX) {
          why = "too many devices in one rule";
        } else {
          RuleAction &action = isThen ? rule->then[count] : rule->after[count];
          action.dev = whole;
          strlcpy(action.dps, at, sizeof(action.dps));
          count++;
        }
      }
    } else if (strcmp(kind, "place") == 0) {
      if (!ruleNumber(ruleWord(at), set.lat) || !ruleNumber(ruleWord(at), set.lon) || set.lat < -90 || set.lat > 90 ||
          set.lon < -180 || set.lon > 180) why = "invalid place";
      else set.hasPlace = true;
    } else if (strcmp(kind, "days") == 0) {
      char *id = ruleWord(at);
      Rule *rule = id ? ruleById(set, id) : nullptr;
      if (!rule) why = "days for a rule that is not there";
      else if (!ruleWhole(ruleWord(at), 1, 127, whole)) why = "invalid days";
      else rule->days = whole;
    } else if (strcmp(kind, "sun") == 0) {
      char *id = ruleWord(at), *from = ruleWord(at), *fromOff = ruleWord(at), *to = ruleWord(at), *toOff = ruleWord(at);
      Rule *rule = id ? ruleById(set, id) : nullptr;
      long fromN, toN;
      int fromSun = ruleSunKind(from), toSun = ruleSunKind(to);
      if (!rule) why = "sun times for a rule that is not there";
      else if (rule->fromMin < 0) why = "sun times for a rule without hours";
      else if (fromSun < 0 || toSun < 0 || !ruleWhole(fromOff, -720, 720, fromN) || !ruleWhole(toOff, -720, 720, toN)) why = "invalid sun times";
      else {
        rule->fromSun = fromSun;
        rule->toSun = toSun;
        rule->fromOff = fromSun ? fromN : 0;
        rule->toOff = toSun ? toN : 0;
      }
    } else {
      why = "unknown line";
    }
    line = next;
  }
  for (int i = 0; i < set.ruleCount && !why; i++) {
    if ((set.rules[i].fromSun || set.rules[i].toSun) && !set.hasPlace) why = "a rule with sunrise or sunset needs the place";
  }
  if (!why && !headed) why = "empty rules text";
  if (!why && !roomOk) why = "the rules do not say which room they are for";
  if (!why && set.serial == 0) why = "the rules have no serial";
  if (why) {
    snprintf(rulesError, sizeof(rulesError), "line %d: %s", lineNo, why);
    return false;
  }
  return true;
}

// ---- keeping rules over a restart ----

static void rulesKeepActive()
{
  struct {
    uint32_t serial;
    uint8_t mask;
  } kept = { ruleSet.serial, 0 };
  for (int i = 0; i < ruleSet.ruleCount; i++) {
    if (ruleSet.rules[i].active) kept.mask |= 1 << i;
  }
  Preferences prefs;
  prefs.begin("sensor", false);
  prefs.putBytes("ruleact", &kept, sizeof(kept));
  prefs.end();
}

static int sunDay = -1;            // day of the year sunRise and sunSet are for; -1: not worked out
static int sunRise = 0, sunSet = 0;   // minutes of the local day

static void rulesUseZone()
{
  setenv("TZ", ruleSet.tz[0] ? ruleSet.tz : "UTC0", 1);
  tzset();
  sunDay = -1;   // another place or zone: sunrise and sunset are worked out again
}

static void rulesBegin()
{
  memset(&ruleSet, 0, sizeof(ruleSet));
  ruleBoot = esp_random() | 1;
  lastRuleRun = millis();
  Preferences prefs;
  if (!prefs.begin("sensor", true)) return;
  size_t got = prefs.getBytes("rules", rulesDoc, RULES_DOC_MAX);
  struct {
    uint32_t serial;
    uint8_t mask;
  } kept = { 0, 0 };
  prefs.getBytes("ruleact", &kept, sizeof(kept));
  prefs.end();
  if (got == 0 || got > RULES_DOC_MAX) return;
  rulesDoc[got] = 0;
  memcpy(rulesWork, rulesDoc, got + 1);
  if (!rulesParse(rulesWork, ruleSetNew)) {
    outf("The rules in the flash cannot be read (%s)", rulesError);
    return;
  }
  ruleSet = ruleSetNew;
  for (int i = 0; i < ruleSet.ruleCount; i++) {
    Rule &rule = ruleSet.rules[i];
    rule.active = rule.enabled && kept.serial == ruleSet.serial && (kept.mask & (1 << i)) != 0;
    if (rule.active) rule.state = RULE_ACTIVE;   // until the first check says more
  }
  rulesUseZone();
  outf("%d rule(s) for %d device(s) from the flash", ruleSet.ruleCount, ruleSet.deviceCount);
}

// The clock for rules with hours. Called once, when WiFi first comes up.
static void rulesNetBegin()
{
  configTzTime(ruleSet.tz[0] ? ruleSet.tz : "UTC0", "pool.ntp.org", "time.google.com");
}

// ---- doing what a rule says ----

// Brings one device to the data points of "action". true: it is so now.
// already: it was so before. note: the device's answer, or why it failed.
static bool ruleSwitch(const RuleAction &action, bool &already, char *note, size_t noteSize)
{
  const RuleDevice &dev = ruleSet.devices[action.dev];
  TuyaLink link;
  already = false;
  if (WiFi.status() != WL_CONNECTED) {
    strlcpy(note, "no WiFi", noteSize);
    return false;
  }
  if (!tuyaOpen(link, dev)) {
    snprintf(note, noteSize, "%s: %s", dev.name, link.error);
    return false;
  }
  if (!tuyaQuery(link, dev, ruleAnswer, sizeof(ruleAnswer))) {
    snprintf(note, noteSize, "%s: %s", dev.name, link.error);
    link.net.stop();
    return false;
  }
  if (dpsMatch(ruleAnswer, action.dps)) {
    already = true;
    snprintf(note, noteSize, "%s was already %s", dev.name, action.dps);
    link.net.stop();
    return true;
  }
  bool ok = tuyaSet(link, dev, action.dps, ruleAnswer, sizeof(ruleAnswer));
  if (ok) snprintf(note, noteSize, "%s set to %s", dev.name, action.dps);
  else snprintf(note, noteSize, "%s: %s", dev.name, link.error);
  link.net.stop();
  return ok;
}

// Does the "then" (part 1) or "after" (part 2) of a rule. true: all its
// devices are as wanted, or there was nothing to do.
static bool ruleDo(Rule &rule, uint8_t part)
{
  const RuleAction *actions = part == 1 ? rule.then : rule.after;
  uint8_t count = part == 1 ? rule.thenCount : rule.afterCount;
  bool allOk = true;
  for (uint8_t i = 0; i < count; i++) {
    const RuleDevice &dev = ruleSet.devices[actions[i].dev];
    if (rule.dry || ruleSet.paused) {
      snprintf(rule.note, sizeof(rule.note), "would set %s to %s", dev.name, actions[i].dps);
      ruleEvent(rule.id, "would", rule.last, rule.note);
      outf("Rule \"%s\": %s (%s)", rule.name, rule.note, ruleSet.paused ? "rules are paused" : "dry run");
      continue;
    }
    bool already;
    if (ruleSwitch(actions[i], already, rule.note, sizeof(rule.note))) {
      ruleEvent(rule.id, already ? "already" : "set", rule.last, rule.note);
      outf("Rule \"%s\": %s", rule.name, rule.note);
    } else {
      allOk = false;
      if (!rule.failing) {
        // said once; it is tried again at every check until it works
        ruleEvent(rule.id, "failed", rule.last, rule.note);
        outf("Rule \"%s\" failed: %s", rule.name, rule.note);
      }
    }
  }
  rule.failing = !allOk;
  return allOk;
}

// Sunrise and sunset of the local day of "local" at the place of the rules,
// by the sunrise equation (mean anomaly, equation of the centre, declination,
// hour angle); good to a minute or two. Where the sun does not rise that day
// both are at solar noon, where it does not set they are 12 hours from it.
static void sunUpdate(const struct tm &local)
{
  if (sunDay == local.tm_yday) return;
  const double RAD = 3.14159265358979323846 / 180.0;
  struct tm noonTm = local;
  noonTm.tm_hour = 12;
  noonTm.tm_min = 0;
  noonTm.tm_sec = 0;
  double noon = (double)mktime(&noonTm);
  double lat = ruleSet.lat, lon = ruleSet.lon;
  // days since noon of 2000-01-01 (UTC): the solar noon here nearest to the clock's noon
  double n = round(noon / 86400.0 + 2440587.5 - 2451545.0 + lon / 360.0);
  double mean = n - lon / 360.0;
  double anomaly = fmod(357.5291 + 0.98560028 * mean, 360.0);
  double centre = 1.9148 * sin(anomaly * RAD) + 0.02 * sin(2 * anomaly * RAD) + 0.0003 * sin(3 * anomaly * RAD);
  double lambda = fmod(anomaly + centre + 180.0 + 102.9372, 360.0);
  double transit = 2451545.0 + mean + 0.0053 * sin(anomaly * RAD) - 0.0069 * sin(2 * lambda * RAD);
  double sinDec = sin(lambda * RAD) * sin(23.4397 * RAD);
  double cosDec = cos(asin(sinDec));
  double cosAngle = (sin(-0.833 * RAD) - sin(lat * RAD) * sinDec) / (cos(lat * RAD) * cosDec);
  double angle = cosAngle >= 1 ? 0 : cosAngle <= -1 ? 180 : acos(cosAngle) / RAD;
  for (int i = 0; i < 2; i++) {
    double julian = transit + (i ? angle : -angle) / 360.0;
    time_t at = (time_t)((julian - 2440587.5) * 86400.0 + 0.5);
    struct tm t;
    localtime_r(&at, &t);
    (i ? sunSet : sunRise) = t.tm_hour * 60 + t.tm_min;
  }
  sunDay = local.tm_yday;
}

// A rule that needs the clock: it has hours, or not every day of the week
static bool ruleTimed(const Rule &rule)
{
  return rule.fromMin >= 0 || rule.days != 127;
}

// The minute of the day a rule's hours begin (from) or end
static int ruleEdge(const Rule &rule, bool from)
{
  uint8_t sun = from ? rule.fromSun : rule.toSun;
  int minute = sun == 0 ? (from ? rule.fromMin : rule.toMin) : (sun == 1 ? sunRise : sunSet) + (from ? rule.fromOff : rule.toOff);
  return ((minute % 1440) + 1440) % 1440;
}

static bool ruleInHours(const Rule &rule)
{
  if (!ruleTimed(rule)) return true;
  time_t now = time(nullptr);
  struct tm local;
  localtime_r(&now, &local);
  bool today = (rule.days >> local.tm_wday) & 1, yesterday = (rule.days >> ((local.tm_wday + 6) % 7)) & 1;
  if (rule.fromMin < 0) return today;
  if (rule.fromSun || rule.toSun) sunUpdate(local);
  int minute = local.tm_hour * 60 + local.tm_min, from = ruleEdge(rule, true), to = ruleEdge(rule, false);
  if (from == to) return false;
  if (from < to) return today && minute >= from && minute < to;
  return (today && minute >= from) || (yesterday && minute < to);   // over midnight: the day it began on counts
}

// Is the rule held by hand? Ends a hold whose time is over: the devices go
// back to what the rule says now.
static bool ruleHeld(Rule &rule, uint32_t now)
{
  if (rule.holdPart == 0) return false;
  if (now - rule.holdStart < rule.holdMs) return true;
  rule.holdPart = 0;
  rule.holdPending = false;
  rule.pending = rule.active ? 1 : 2;
  rule.failing = false;
  ruleEvent(rule.id, "hold", rule.last, "over: back to the rule");
  outf("Rule \"%s\": the hold is over, back to the rule", rule.name);
  return false;
}

// Checks every rule against the means of the last 30 s.
static void rulesRun(const float *values)
{
  uint32_t now = millis();
  bool changed = false;
  for (int i = 0; i < ruleSet.ruleCount; i++) {
    Rule &rule = ruleSet.rules[i];
    float v = values[rule.value];
    rule.last = v;
    if (!rule.enabled) {
      rule.state = RULE_OFF;
      rule.active = false;
      rule.pending = 0;
      rule.pastSince = 0;
      rule.holdPart = 0;
      continue;
    }
    bool held = ruleHeld(rule, now);
    if (isnan(v)) {
      rule.state = RULE_NO_VALUE;
    } else if (ruleTimed(rule) && !clockSet()) {
      rule.state = RULE_NO_CLOCK;
    } else {
      bool inHours = ruleInHours(rule);
      bool past = rule.above ? v > rule.limit : v < rule.limit;
      bool isBack = rule.above ? v < rule.back : v > rule.back;
      if (!rule.active) {
        bool rested = rule.changedAt == 0 || now - rule.changedAt >= rule.minOffS * 1000u;
        if (inHours && past) {
          if (rule.pastSince == 0) rule.pastSince = now ? now : 1;
          if (now - rule.pastSince >= rule.forS * 1000u && rested) {
            rule.active = true;
            rule.changedAt = now ? now : 1;
            rule.pending = 1;
            rule.failing = false;
            changed = true;
            ruleEvent(rule.id, "started", v, held ? "held from the app: nothing is switched" : rule.name);
            outf("Rule \"%s\" started at %s %.2f", rule.name, RULE_VALUES[rule.value], v);
          }
        } else {
          rule.pastSince = 0;
        }
      } else {
        bool ran = rule.changedAt == 0 || now - rule.changedAt >= rule.minOnS * 1000u;
        if ((isBack || !inHours) && ran) {
          rule.active = false;
          rule.changedAt = now ? now : 1;
          rule.pastSince = 0;
          rule.pending = 2;
          rule.failing = false;
          changed = true;
          const char *why = isBack ? "the value is back" : "its hours are over";
          ruleEvent(rule.id, "ended", v, held ? "held from the app: nothing is switched" : why);
          outf("Rule \"%s\" ended at %s %.2f (%s)", rule.name, RULE_VALUES[rule.value], v, why);
        }
      }
      rule.state = rule.active ? RULE_ACTIVE : inHours ? RULE_WAITING : RULE_OUTSIDE;
    }
    // While it is held the rule goes on judging, but the devices stay as the
    // hold says; what the rule wants is done when the hold is over.
    if (held) {
      if (rule.holdPending && ruleDo(rule, rule.holdPart)) rule.holdPending = false;
    } else if (rule.pending != 0 && ruleDo(rule, rule.pending)) {
      rule.pending = 0;
    }
  }
  if (changed) rulesKeepActive();
}

// ---- the app's side: /rules on the board's web server ----

// Adds a text to JSON, with what must be escaped
static void jsonAdd(String &to, const char *text)
{
  to += '"';
  for (; *text; text++) {
    uint8_t c = (uint8_t)*text;
    if (c == '"' || c == '\\') {
      to += '\\';
      to += (char)c;
    } else if (c < 0x20) {
      to += ' ';
    } else {
      to += (char)c;
    }
  }
  to += '"';
}

static void jsonActions(String &to, const char *name, const RuleAction *actions, uint8_t count)
{
  to += ",\"";
  to += name;
  to += "\":[";
  for (uint8_t i = 0; i < count; i++) {
    if (i) to += ',';
    to += "{\"dev\":";
    to += actions[i].dev;
    to += ",\"dps\":";
    to += actions[i].dps;
    to += '}';
  }
  to += ']';
}

static void jsonNumber(String &to, float value)
{
  if (isnan(value)) {
    to += "null";
    return;
  }
  char text[20];
  snprintf(text, sizeof(text), "%.2f", value);
  to += text;
}

static void rulesFail(int status, const char *why)
{
  String body = "{\"ok\":false,\"error\":";
  jsonAdd(body, why);
  body += '}';
  webAllow();
  web.send(status, "application/json", body);
  outf("Rules request refused: %s", why);
}

// GET /rules: the rules and how each stands. Never a local key.
static void webRules()
{
  String body;
  body.reserve(700 + 660 * ruleSet.ruleCount + 140 * ruleSet.deviceCount);
  uint32_t now = millis();
  body += "{\"ok\":true,\"serial\":";
  body += ruleSet.serial;
  body += ",\"tz\":";
  jsonAdd(body, ruleSet.tz);
  body += ",\"paused\":";
  body += ruleSet.paused ? "true" : "false";
  body += ",\"time\":";
  body += clockSet() ? (uint32_t)time(nullptr) : 0;
  body += ",\"max_rules\":" STR(RULES_MAX) ",\"max_devices\":" STR(RULE_DEVICES_MAX) ",\"max_actions\":" STR(RULE_ACTIONS_MAX)
          ",\"max_dps\":" STR(RULE_DPS_MAX) ",\"max_text\":" STR(RULES_DOC_MAX);
  // "format": 2 says this firmware knows days, sun times, the place and holds
  body += ",\"format\":2,\"place\":";
  if (ruleSet.hasPlace) {
    char place[40];
    snprintf(place, sizeof(place), "[%.4f,%.4f]", ruleSet.lat, ruleSet.lon);
    body += place;
  } else {
    body += "null";
  }
  if (ruleSet.hasPlace && clockSet()) {
    time_t t = time(nullptr);
    struct tm local;
    localtime_r(&t, &local);
    sunUpdate(local);
    body += ",\"sunrise\":";
    body += sunRise;
    body += ",\"sunset\":";
    body += sunSet;
  } else {
    body += ",\"sunrise\":null,\"sunset\":null";
  }
  body += ",\"devices\":[";
  for (int i = 0; i < ruleSet.deviceCount; i++) {
    const RuleDevice &dev = ruleSet.devices[i];
    if (i) body += ',';
    body += "{\"id\":";
    jsonAdd(body, dev.id);
    body += ",\"ip\":";
    jsonAdd(body, dev.ip);
    body += ",\"version\":";
    body += dev.v34 ? "\"3.4\"" : "\"3.3\"";
    body += ",\"name\":";
    jsonAdd(body, dev.name);
    body += '}';
  }
  body += "],\"rules\":[";
  for (int i = 0; i < ruleSet.ruleCount; i++) {
    const Rule &rule = ruleSet.rules[i];
    if (i) body += ',';
    body += "{\"id\":";
    jsonAdd(body, rule.id);
    body += ",\"name\":";
    jsonAdd(body, rule.name);
    body += ",\"enabled\":";
    body += rule.enabled ? "true" : "false";
    body += ",\"dry\":";
    body += rule.dry ? "true" : "false";
    body += ",\"value\":\"";
    body += RULE_VALUES[rule.value];
    body += "\",\"op\":\"";
    body += rule.above ? "above" : "below";
    body += "\",\"limit\":";
    jsonNumber(body, rule.limit);
    body += ",\"back\":";
    jsonNumber(body, rule.back);
    body += ",\"for\":";
    body += rule.forS;
    body += ",\"from\":";
    body += rule.fromMin;
    body += ",\"to\":";
    body += rule.toMin;
    body += ",\"days\":";
    body += rule.days;
    body += ",\"from_sun\":\"";
    body += RULE_SUN[rule.fromSun];
    body += "\",\"from_off\":";
    body += rule.fromOff;
    body += ",\"to_sun\":\"";
    body += RULE_SUN[rule.toSun];
    body += "\",\"to_off\":";
    body += rule.toOff;
    body += ",\"min_on\":";
    body += rule.minOnS;
    body += ",\"min_off\":";
    body += rule.minOffS;
    jsonActions(body, "then", rule.then, rule.thenCount);
    jsonActions(body, "after", rule.after, rule.afterCount);
    body += ",\"state\":\"";
    body += RULE_STATES[rule.state];
    body += "\",\"active\":";
    body += rule.active ? "true" : "false";
    body += ",\"pending\":";
    body += rule.pending;
    body += ",\"failing\":";
    body += rule.failing ? "true" : "false";
    body += ",\"since\":";
    if (rule.changedAt) body += (now - rule.changedAt) / 1000;
    else body += "null";
    // how long the value has been past the limit of a rule that has not started yet
    body += ",\"past\":";
    if (!rule.active && rule.pastSince) body += (now - rule.pastSince) / 1000;
    else body += "null";
    bool held = rule.holdPart != 0 && now - rule.holdStart < rule.holdMs;
    body += ",\"hold\":\"";
    body += !held ? "" : rule.holdPart == 1 ? "then" : "after";
    body += "\",\"hold_left\":";
    body += held ? (rule.holdMs - (now - rule.holdStart)) / 1000 : 0;
    body += ",\"now\":";
    jsonNumber(body, rule.last);
    body += ",\"note\":";
    jsonAdd(body, rule.note);
    body += '}';
  }
  body += "]}";
  webAllow();
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", body);
}

// GET /rules/log: what happened since the board started, oldest first
static void webRulesLog()
{
  String body;
  body.reserve(200 + 190 * RULE_LOG_MAX);
  body += "{\"ok\":true,\"boot\":";
  body += ruleBoot;
  body += ",\"events\":[";
  uint32_t first = ruleEvents > RULE_LOG_MAX ? ruleEvents - RULE_LOG_MAX : 0;
  for (uint32_t n = first; n < ruleEvents; n++) {
    const RuleEvent &e = ruleLog[n % RULE_LOG_MAX];
    if (n != first) body += ',';
    body += "{\"n\":";
    body += e.n;
    body += ",\"time\":";
    body += e.at;
    body += ",\"up\":";
    body += e.up;
    body += ",\"rule\":";
    jsonAdd(body, e.rule);
    body += ",\"what\":\"";
    body += e.what;
    body += "\",\"value\":";
    jsonNumber(body, e.value);
    body += ",\"note\":";
    jsonAdd(body, e.note);
    body += '}';
  }
  body += "]}";
  webAllow();
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", body);
}

// Two keys made from the approval password: one to sign with (as hex text),
// one to encrypt with.
static void rulesKeys(char *signKey, uint8_t *cryptKey)
{
  uint8_t mac[32];
  hmacSha256(ident.storeKey, "sensorfw-rules-mac", mac);
  toHex(mac, sizeof(mac), signKey);
  hmacSha256(ident.storeKey, "sensorfw-rules-enc", mac);
  memcpy(cryptKey, mac, 16);
}

// HMAC-SHA256 over two texts, one after the other, as hex
static void rulesSign(const char *key, const char *first, const char *second, char *hex)
{
  uint8_t mac[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, (const uint8_t *)key, strlen(key));
  mbedtls_md_hmac_update(&ctx, (const uint8_t *)first, strlen(first));
  mbedtls_md_hmac_update(&ctx, (const uint8_t *)second, strlen(second));
  mbedtls_md_hmac_finish(&ctx, mac);
  mbedtls_md_free(&ctx);
  toHex(mac, sizeof(mac), hex);
}

// POST /rules?serial=<n>&sig=<hex>: a new set of rules. The body is hex text:
// 16 random bytes, then the rules text encrypted with AES-128-CTR (those 16
// bytes are the first counter). sig = HMAC-SHA256(sign key,
// "rules\n<room>\n<serial>\n" + body). The serial must be higher than that of
// the rules the board has, so an old set cannot be sent again.
static void webRulesSet()
{
  String body = web.arg("plain"), serialText = web.arg("serial"), sig = web.arg("sig");
  if (ident.storeKey[0] == 0) {
    rulesFail(403, "this board has no approval password: update it once from the PC");
    return;
  }
  if (sig.length() != 64 || serialText.length() == 0 || serialText.length() > 10) {
    rulesFail(400, "serial and sig are needed");
    return;
  }
  if (body.length() < 34 || body.length() % 2 != 0 || body.length() > 2 * sizeof(rulesRaw)) {
    rulesFail(body.length() > 2 * sizeof(rulesRaw) ? 413 : 400, "the rules are missing or too long");
    return;
  }
  char signKey[65], want[65], head[80];
  uint8_t cryptKey[16];
  rulesKeys(signKey, cryptKey);
  snprintf(head, sizeof(head), "rules\n%s\n%s\n", ident.room, serialText.c_str());
  rulesSign(signKey, head, body.c_str(), want);
  if (!sameText(want, sig.c_str())) {
    rulesFail(403, "not signed with this board's approval password");
    return;
  }
  char *end;
  uint32_t serial = strtoul(serialText.c_str(), &end, 10);
  if (*end || serial == 0) {
    rulesFail(400, "invalid serial");
    return;
  }
  if (serial <= ruleSet.serial) {
    rulesFail(409, "the board already has newer rules");
    return;
  }
  size_t rawLen = body.length() / 2;
  if (!fromHex(body.c_str(), rulesRaw, rawLen)) {
    rulesFail(400, "the rules are not hex text");
    return;
  }
  size_t textLen = rawLen - 16, offset = 0;
  uint8_t counter[16], stream[16];
  memcpy(counter, rulesRaw, 16);
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_enc(&aes, cryptKey, 128);
  mbedtls_aes_crypt_ctr(&aes, textLen, &offset, counter, stream, rulesRaw + 16, (uint8_t *)rulesWork);
  mbedtls_aes_free(&aes);
  rulesWork[textLen] = 0;
  if (strlen(rulesWork) != textLen) {
    rulesFail(400, "the rules cannot be read");
    return;
  }
  static char kept[RULES_DOC_MAX + 1];
  memcpy(kept, rulesWork, textLen + 1);
  if (!rulesParse(rulesWork, ruleSetNew)) {
    rulesFail(422, rulesError);
    return;
  }
  if (ruleSetNew.serial != serial) {
    rulesFail(400, "the serial in the rules is another one");
    return;
  }
  // Into the flash first: rules that would be gone after the next restart
  // must not start switching things.
  Preferences prefs;
  prefs.begin("sensor", false);
  size_t put = prefs.putBytes("rules", kept, textLen);
  prefs.end();
  if (put != textLen) {
    rulesFail(500, "the flash did not take the rules");
    return;
  }
  // A rule that is active and is deleted or switched off by the new set is
  // ended first, so that what it switched on does not stay on for good.
  for (int i = 0; i < ruleSet.ruleCount; i++) {
    Rule &old = ruleSet.rules[i];
    const Rule *stays = ruleById(ruleSetNew, old.id);
    // (the same for one that is held on by hand)
    if ((old.active || old.holdPart == 1) && (!stays || !stays->enabled)) {
      ruleEvent(old.id, "ended", old.last, stays ? "switched off in the app" : "deleted in the app");
      outf("Rule \"%s\" ended: %s", old.name, stays ? "switched off in the app" : "deleted in the app");
      ruleDo(old, 2);
    }
  }
  // a rule that stays keeps how it stands
  for (int i = 0; i < ruleSetNew.ruleCount; i++) {
    Rule &rule = ruleSetNew.rules[i];
    const Rule *old = ruleById(ruleSet, rule.id);
    if (old) {
      rule.active = old->active && rule.enabled;
      rule.changedAt = old->changedAt;
      rule.pastSince = old->pastSince;
      if (rule.enabled) {
        rule.holdPart = old->holdPart;
        rule.holdPending = old->holdPending;
        rule.holdStart = old->holdStart;
        rule.holdMs = old->holdMs;
      }
    }
  }
  ruleSet = ruleSetNew;
  memcpy(rulesDoc, kept, textLen + 1);
  rulesKeepActive();
  rulesUseZone();
  lastRuleRun = millis() - RULE_INTERVAL_MS;   // check them at once
  char note[48];
  snprintf(note, sizeof(note), "%d rule(s), %d device(s)", ruleSet.ruleCount, ruleSet.deviceCount);
  ruleEvent("", "rules", NAN, note);
  outf("New rules from the app: %s", note);
  char answer[96];
  snprintf(answer, sizeof(answer), "{\"ok\":true,\"serial\":%lu,\"rules\":%d,\"devices\":%d}", (unsigned long)ruleSet.serial,
           ruleSet.ruleCount, ruleSet.deviceCount);
  webAllow();
  web.send(200, "application/json", answer);
}

// POST /rules/test?rule=<id>&part=then|after&serial=<n>&sig=<hex>: do one
// part of a rule now, to see that the board reaches its devices.
// sig = HMAC-SHA256(sign key, "test\n<room>\n<serial>\n" + "<rule>\n<part>").
static void webRulesTest()
{
  String id = web.arg("rule"), part = web.arg("part"), serialText = web.arg("serial"), sig = web.arg("sig");
  if (ident.storeKey[0] == 0) {
    rulesFail(403, "this board has no approval password: update it once from the PC");
    return;
  }
  if (sig.length() != 64 || id.length() == 0 || id.length() > 12 || serialText.length() == 0 || serialText.length() > 10 ||
      (part != "then" && part != "after")) {
    rulesFail(400, "rule, part, serial and sig are needed");
    return;
  }
  char signKey[65], want[65], head[80], tail[24];
  uint8_t cryptKey[16];
  rulesKeys(signKey, cryptKey);
  snprintf(head, sizeof(head), "test\n%s\n%s\n", ident.room, serialText.c_str());
  snprintf(tail, sizeof(tail), "%s\n%s", id.c_str(), part.c_str());
  rulesSign(signKey, head, tail, want);
  if (!sameText(want, sig.c_str())) {
    rulesFail(403, "not signed with this board's approval password");
    return;
  }
  char *end;
  uint32_t serial = strtoul(serialText.c_str(), &end, 10);
  if (*end || serial <= lastTestSerial) {
    rulesFail(409, "this test was already run");
    return;
  }
  Rule *rule = ruleById(ruleSet, id.c_str());
  if (!rule) {
    rulesFail(404, "the board has no rule with this id: send the rules first");
    return;
  }
  lastTestSerial = serial;
  const RuleAction *actions = part == "then" ? rule->then : rule->after;
  uint8_t count = part == "then" ? rule->thenCount : rule->afterCount;
  String body = "{\"ok\":true,\"results\":[";
  for (uint8_t i = 0; i < count; i++) {
    char note[96];
    bool already;
    bool ok = ruleSwitch(actions[i], already, note, sizeof(note));
    ruleEvent(rule->id, ok ? "test" : "failed", rule->last, note);
    outf("Rule \"%s\" tried from the app: %s", rule->name, note);
    if (i) body += ',';
    body += "{\"device\":";
    jsonAdd(body, ruleSet.devices[actions[i].dev].name);
    body += ",\"ok\":";
    body += ok ? "true" : "false";
    body += ",\"note\":";
    jsonAdd(body, note);
    body += '}';
  }
  body += "]}";
  webAllow();
  web.send(200, "application/json", body);
}

// POST /rules/hold?rule=<id>&part=then|after|none&minutes=<n>&serial=<n>&sig=<hex>:
// hold a rule's devices as its start (then) or its end (after) says for so
// many minutes, whatever the value is; "none" ends a hold. Afterwards the
// devices go back to what the rule says then. A hold is kept in memory only:
// a restart ends it without switching.
// sig = HMAC-SHA256(sign key, "hold\n<room>\n<serial>\n" + "<rule>\n<part>\n<minutes>").
static void webRulesHold()
{
  String id = web.arg("rule"), part = web.arg("part"), minutesText = web.arg("minutes"), serialText = web.arg("serial"), sig = web.arg("sig");
  if (ident.storeKey[0] == 0) {
    rulesFail(403, "this board has no approval password: update it once from the PC");
    return;
  }
  long minutes = 0;
  bool none = part == "none";
  if (sig.length() != 64 || id.length() == 0 || id.length() > 12 || serialText.length() == 0 || serialText.length() > 10 ||
      minutesText.length() == 0 || minutesText.length() > 4 || (part != "then" && part != "after" && !none) ||
      !ruleWhole(minutesText.c_str(), none ? 0 : 1, 1440, minutes)) {
    rulesFail(400, "rule, part, minutes (1 to 1440), serial and sig are needed");
    return;
  }
  char signKey[65], want[65], head[80], tail[32];
  uint8_t cryptKey[16];
  rulesKeys(signKey, cryptKey);
  snprintf(head, sizeof(head), "hold\n%s\n%s\n", ident.room, serialText.c_str());
  snprintf(tail, sizeof(tail), "%s\n%s\n%s", id.c_str(), part.c_str(), minutesText.c_str());
  rulesSign(signKey, head, tail, want);
  if (!sameText(want, sig.c_str())) {
    rulesFail(403, "not signed with this board's approval password");
    return;
  }
  char *end;
  uint32_t serial = strtoul(serialText.c_str(), &end, 10);
  if (*end || serial <= lastTestSerial) {
    rulesFail(409, "this request was already made");
    return;
  }
  Rule *rule = ruleById(ruleSet, id.c_str());
  if (!rule) {
    rulesFail(404, "the board has no rule with this id: send the rules first");
    return;
  }
  if (!rule->enabled) {
    rulesFail(409, "this rule is switched off");
    return;
  }
  if (!none && (part == "then" ? rule->thenCount : rule->afterCount) == 0) {
    rulesFail(409, "this rule sets nothing at that point");
    return;
  }
  lastTestSerial = serial;
  char note[64];
  if (none) {
    if (rule->holdPart != 0) {
      rule->holdPart = 0;
      rule->holdPending = false;
      rule->pending = rule->active ? 1 : 2;
      rule->failing = false;
    }
    strlcpy(note, "ended from the app: back to the rule", sizeof(note));
  } else {
    rule->holdPart = part == "then" ? 1 : 2;
    rule->holdPending = true;
    rule->holdStart = millis();
    rule->holdMs = (uint32_t)minutes * 60000u;
    rule->failing = false;
    snprintf(note, sizeof(note), "as at its %s for %ld min, from the app", part == "then" ? "start" : "end", minutes);
  }
  ruleEvent(rule->id, "hold", rule->last, note);
  outf("Rule \"%s\" held: %s", rule->name, note);
  lastRuleRun = millis() - RULE_INTERVAL_MS;   // the devices are set at the next turn of the loop
  webAllow();
  web.send(200, "application/json", "{\"ok\":true}");
}

static void rulesWebBegin()
{
  web.on("/rules", HTTP_GET, webRules);
  web.on("/rules", HTTP_POST, webRulesSet);
  web.on("/rules/test", HTTP_POST, webRulesTest);
  web.on("/rules/hold", HTTP_POST, webRulesHold);
  web.on("/rules/log", HTTP_GET, webRulesLog);
}
