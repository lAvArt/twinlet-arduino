// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// The Arduino layer: transports (USB serial, any Stream, any network Client), the network state
// machine (find the host, connect, back off), pairing-key handling and the board's identity. Wi-Fi,
// mDNS, key storage and over-the-air updates for ESP32/ESP8266 are in twinlet_wifi.cpp and are only
// linked into sketches that use Wi-Fi. The protocol itself is in twinlet_core.cpp.

#include "Twinlet.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "twinlet_net.h"

#if defined(ARDUINO_ARCH_ESP32)
#include <esp_random.h>
#endif

TwinletClass Twinlet;
TwNet tw_net = {0, 0, 0, 0, 0, 0, 0, {0}, false};
bool (*tw_wifi_start)(const char* ssid, const char* pass) = 0;

// Constant-initialised, so the sketch's registration (a static initialiser in another file) is
// never overwritten, whatever order the initialisers run in.
static const TwinletConfig* g_cfg = 0;
static const char* g_sketch = 0;

bool Twinlet_useConfig(const TwinletConfig* cfg) {
  g_cfg = cfg;
  return true;
}

bool Twinlet_sketchName(const char* baseFile) {
  // Only the sketch's own file ("…/blink-report.ino.cpp") names the firmware.
  size_t n = strlen(baseFile);
  if (n > 8 && strcmp(baseFile + n - 8, ".ino.cpp") == 0) g_sketch = baseFile;
  return true;
}

static uint32_t tw_millis() { return (uint32_t)millis(); }

static uint32_t tw_random() {
#if defined(ARDUINO_ARCH_ESP32)
  return esp_random();
#elif defined(ARDUINO_ARCH_ESP8266)
  return (uint32_t)RANDOM_REG32;
#else
  return (uint32_t)random(0x7fffffffL) ^ (uint32_t)micros();
#endif
}

// --- links ----------------------------------------------------------------------------------------

class TwStreamIo : public TwIo {
 public:
  Stream* s = 0;
  int read() override { return s && s->available() > 0 ? s->read() : -1; }
  size_t write(const uint8_t* d, size_t n) override { return s ? s->write(d, n) : 0; }
};

class TwClientIo : public TwIo {
 public:
  Client* c = 0;
  int read() override { return c && c->available() > 0 ? c->read() : -1; }
  size_t write(const uint8_t* d, size_t n) override { return c ? c->write(d, n) : 0; }
};

// ESP32-S3/C3/C5/C6/H2 boards plugged in through the chip's own USB port (USB-Serial/JTAG): with
// the core's default "USB CDC On Boot: Disabled", Serial is UART0 and the USB port stays silent.
// The library then speaks on both, so the board works whichever connector is used.
#if defined(ARDUINO_ARCH_ESP32) && defined(SOC_USB_SERIAL_JTAG_SUPPORTED) && SOC_USB_SERIAL_JTAG_SUPPORTED && \
    defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE && !ARDUINO_USB_CDC_ON_BOOT
#define TW_DUAL_USB 1
static HWCDC& tw_usb() {
  static HWCDC usb;  // constructed on first use only
  return usb;
}
class TwDualIo : public TwIo {
 public:
  int read() override {
    if (tw_usb().available() > 0) return tw_usb().read();
    return Serial.available() > 0 ? Serial.read() : -1;
  }
  size_t write(const uint8_t* d, size_t n) override {
    Serial.write(d, n);
    tw_usb().write(d, n);
    return n;
  }
};
static TwDualIo g_dualIo;
#endif

static TwStreamIo g_streamIo;
static TwClientIo g_clientIo;

enum { M_NONE, M_STREAM, M_NET };

// --- network state ----------------------------------------------------------------------------------

enum { N_JOIN, N_FIND, N_CONNECT, N_SESSION, N_WAIT };
static uint8_t g_net = N_WAIT;
static uint32_t g_netAt = 0;       // when the current session started
static uint32_t g_retryAt = 0;     // N_WAIT until then
static uint32_t g_backoff = 1000;  // ms, doubles up to 30 s
static IPAddress g_hostIp;
static uint16_t g_hostPort = 4810;
static const char* g_hostName = "";

static void tw_on_key(const uint8_t k[32]) {
  memcpy(tw_net.key, k, 32);
  tw_net.haveKey = true;
  Twinlet.core().key(tw_net.key);
  if (tw_net.keyStore) tw_net.keyStore(k);
}

static void tw_wait() {
  g_net = N_WAIT;
  uint32_t jitter = g_backoff / 5;
  g_retryAt = tw_millis() + g_backoff - jitter + (tw_random() % (2 * jitter + 1));
  g_backoff = g_backoff * 2 > 30000 ? 30000 : g_backoff * 2;
}

// --- the class --------------------------------------------------------------------------------------

TwinletClass::TwinletClass() : mode_(M_NONE) {
  uid_[0] = 0;
  board_[0] = 0;
}

void TwinletClass::setupIdentity() {
  if (!uid_[0]) {
#if defined(ARDUINO_ARCH_ESP32)
    uint64_t mac = ESP.getEfuseMac();
    snprintf(uid_, sizeof(uid_), "esp32-%02x%02x%02x", (unsigned)((mac >> 24) & 0xff), (unsigned)((mac >> 32) & 0xff),
             (unsigned)((mac >> 40) & 0xff));
#elif defined(ARDUINO_ARCH_ESP8266)
    snprintf(uid_, sizeof(uid_), "esp8266-%06lx", (unsigned long)ESP.getChipId());
#else
    // No readable serial number on most other boards: a hash of the build time and device id,
    // stable for this firmware image.
    uint32_t h = 2166136261u;
    const char* parts[3] = {__DATE__, __TIME__, g_cfg ? g_cfg->deviceId : ""};
    for (int i = 0; i < 3; i++)
      for (const char* p = parts[i]; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    snprintf(uid_, sizeof(uid_), "arduino-%06lx", (unsigned long)(h & 0xffffff));
#endif
  }
#if defined(ARDUINO_FQBN)
  // vendor:arch:board without menu options, at most 60 characters.
  const char* f = ARDUINO_FQBN;
  size_t n = 0;
  int colons = 0;
  while (f[n] && n < sizeof(board_) - 1) {
    if (f[n] == ':' && ++colons == 3) break;
    board_[n] = f[n];
    n++;
  }
  board_[n] = 0;
#elif defined(ARDUINO_BOARD)
  strncpy(board_, ARDUINO_BOARD, sizeof(board_) - 1);
#endif
  core_.identity(uid_, g_cfg && *g_cfg->deviceId ? g_cfg->deviceId : 0, board_[0] ? board_ : 0);
  static char sketch[41];
  const char* name = g_cfg && *g_cfg->fwName ? g_cfg->fwName : 0;
  if (!name && g_sketch) {
    const char* b = strrchr(g_sketch, '/');
    b = b ? b + 1 : g_sketch;
    size_t len = strlen(b) - 8;  // without ".ino.cpp"
    if (len > 40) len = 40;
    memcpy(sketch, b, len);
    sketch[len] = 0;
    name = sketch;
  }
  core_.firmware(name, g_cfg && *g_cfg->fwVersion ? g_cfg->fwVersion : 0, g_cfg ? g_cfg->fwBuild : 0);
  core_.entropy(tw_random);
  core_.onKey(tw_on_key);
}

void TwinletClass::firmware(const char* name, const char* version) { core_.firmware(name, version, 0); }

bool TwinletClass::metric(const char* key, const char* unit, TwKind kind) { return core_.metric(key, unit, kind); }

bool TwinletClass::command(const char* name, const char* args, TwinletHandler handler) {
  return core_.command(name, args, handler);
}

void TwinletClass::logf(TwLevel level, const char* fmt, ...) {
#if defined(__AVR__)
  char buf[64];
#else
  char buf[256];
#endif
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  core_.log(level, buf);
}

void TwinletClass::begin(Stream& stream) {
  setupIdentity();
  g_streamIo.s = &stream;
  mode_ = M_STREAM;
  core_.attach(&g_streamIo, tw_millis, true);
}

// Common start of every network link: identity, key (generated config first, then storage), host.
void TwinletClass::startNet(const char* host, uint16_t port) {
  setupIdentity();
  tw_net.haveKey = false;
  if (g_cfg && g_cfg->keyB64 && *g_cfg->keyB64)
    tw_net.haveKey = tw_b64url_decode(g_cfg->keyB64, strlen(g_cfg->keyB64), tw_net.key, 32) == 32;
  if (!tw_net.haveKey && tw_net.keyLoad) tw_net.haveKey = tw_net.keyLoad(tw_net.key);
  core_.key(tw_net.haveKey ? tw_net.key : 0);
  g_hostName = host ? host : "";
  g_hostPort = port ? port : 4810;
  mode_ = M_NET;
  g_net = N_JOIN;
}

void TwinletClass::begin(Client& client, const char* host, uint16_t port) {
  tw_net.client = &client;
  startNet(host, port);
}

void TwinletClass::begin(Client& client) { begin(client, g_cfg ? g_cfg->host : "", g_cfg ? g_cfg->port : 4810); }

void TwinletClass::begin() {
  if (g_cfg && g_cfg->wifiSsid && *g_cfg->wifiSsid && tw_wifi_start && tw_wifi_start(g_cfg->wifiSsid, g_cfg->wifiPass)) {
    startNet(g_cfg->host, g_cfg->port);
    return;
  }
  Serial.begin(115200);
#if defined(TW_DUAL_USB)
  tw_usb().setTxTimeoutMs(0);  // never wait for a USB host that is not reading
  tw_usb().begin();
  setupIdentity();
  mode_ = M_STREAM;
  core_.attach(&g_dualIo, tw_millis, true);
#else
  begin(Serial);
#endif
}

void TwinletClass::loopNet() {
  uint32_t now = tw_millis();
  Client* c = tw_net.client;
  if (!c) return;
  bool up = !tw_net.up || tw_net.up();
  if (!up && g_net != N_JOIN) {
    if (g_net == N_SESSION) {
      c->stop();
      core_.detach();
    }
    g_net = N_JOIN;
  }
  switch (g_net) {
    case N_JOIN:
      if (up) g_net = N_FIND;
      break;
    case N_FIND: {
      // A fixed address, or the network's lookup (mDNS _twinlet._tcp, then DNS).
      bool found = g_hostName && *g_hostName && g_hostIp.fromString(g_hostName);
      if (!found && tw_net.find) found = tw_net.find(g_hostName, &g_hostIp, &g_hostPort);
      if (found) {
        g_net = N_CONNECT;
      } else {
        tw_wait();
      }
      break;
    }
    case N_CONNECT: {
      int ok = tw_net.connect ? tw_net.connect(c, g_hostIp, g_hostPort) : c->connect(g_hostIp, g_hostPort);
      if (ok) {
        g_clientIo.c = c;
        core_.attach(&g_clientIo, tw_millis, false);
        g_net = N_SESSION;
        g_netAt = now;
      } else {
        tw_wait();
      }
      break;
    }
    case N_SESSION:
      if (!c->connected() || core_.wantsReconnect()) {
        c->stop();
        core_.detach();
        if (now - g_netAt > 10000) g_backoff = 1000;  // It worked for a while: start over gently.
        tw_wait();
      }
      break;
    case N_WAIT:
      if ((int32_t)(now - g_retryAt) >= 0) g_net = N_FIND;
      break;
  }
}

void TwinletClass::loop() {
  if (mode_ == M_NET) {
    if (tw_net.poll) tw_net.poll();
    loopNet();
  }
  core_.loop();
}
