// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// Twinlet for Arduino: make a board a Twinlet device with one include and no other library.
//
//   #include <Twinlet.h>
//
//   void setup() {
//     pinMode(LED_BUILTIN, OUTPUT);
//     Twinlet.begin();                       // USB serial; Wi-Fi when the config names a network
//     Twinlet.metric("temp", "C");
//     Twinlet.metric("led", TW_BOOL);
//     Twinlet.command("led", "on:bool", [](TwinletArgs &args, TwinletReply &reply) {
//       digitalWrite(LED_BUILTIN, args.getBool("on"));
//       reply.set("led", args.getBool("on"));
//     });
//   }
//
//   void loop() {
//     Twinlet.loop();                        // never blocks
//     if (Twinlet.due()) {                   // once per interval the host asked for
//       Twinlet.set("temp", 21.5);
//       Twinlet.set("led", (bool)digitalRead(LED_BUILTIN));
//       Twinlet.send();
//     }
//   }
//
// The full reference is in README.md next to this library.

#ifndef TWINLET_H
#define TWINLET_H

#include <Arduino.h>
#include <Client.h>
#include <Stream.h>

#include "twinlet_core.h"

// The configuration Twinlet generates at build time (device id, host, pairing key, Wi-Fi) lives in
// "twinlet_config.h" next to the sketch, in the build copy only. It is picked up here when the
// build puts the sketch folder on the include path (arduino-cli does), so it does not matter
// whether the sketch includes it before or after this header.
#if defined(__has_include)
#if __has_include("twinlet_config.h")
#include "twinlet_config.h"
#endif
#endif

#if defined(ARDUINO_ARCH_ESP32)
#include "soc/soc_caps.h"
#if SOC_WIFI_SUPPORTED || defined(CONFIG_ESP_WIFI_REMOTE_ENABLED)
#define TW_HAS_WIFI 1
#endif
#elif defined(ARDUINO_ARCH_ESP8266)
#define TW_HAS_WIFI 1
#endif
#ifndef TW_HAS_WIFI
#define TW_HAS_WIFI 0  // Serial only (AVR, ESP32-H2, everything else): begin(Client&) still works.
#endif

// Values from twinlet_config.h (all strings; port is a number).
struct TwinletConfig {
  const char* deviceId;
  const char* host;
  uint16_t port;
  const char* keyB64;
  const char* wifiSsid;
  const char* wifiPass;
  const char* fwName;
  const char* fwVersion;
  const char* fwBuild;
};

class TwinletClass {
 public:
  TwinletClass();

  // Start with the generated configuration: Wi-Fi when it names a network and the board has
  // Wi-Fi, otherwise the USB serial port at 115200 baud.
  void begin();
  // Speak the protocol on any Stream (Serial1, a SoftwareSerial, ...). The stream must be begun.
  void begin(Stream& stream);
  // Use a network client you set up yourself (Ethernet shield, ...), host from the config.
  void begin(Client& client);
  void begin(Client& client, const char* host, uint16_t port);
  // ESP32/ESP8266 without Twinlet's generated configuration: join this network and connect
  // (empty host = find it with mDNS). On boards without Wi-Fi this is begin().
  void beginWiFi(const char* ssid, const char* pass, const char* host = "", uint16_t port = 4810);

  // Declare what the device reports: at most 16 metrics (6 on AVR).
  bool metric(const char* key, const char* unit = "", TwKind kind = TW_NUMBER);
  bool metric(const char* key, TwKind kind) { return metric(key, "", kind); }
  // Declare a command: "on:bool,level:int" (types bool, int, number, string). At most 8 (4 on AVR).
  bool command(const char* name, const char* args, TwinletHandler handler);
  bool command(const char* name, TwinletHandler handler) { return command(name, "", handler); }

  // Stage values, then send() them as one telemetry line.
  void set(const char* key, bool v) { core_.set(key, v); }
  void set(const char* key, int v) { core_.set(key, (double)v); }
  void set(const char* key, unsigned int v) { core_.set(key, (double)v); }
  void set(const char* key, long v) { core_.set(key, (double)v); }
  void set(const char* key, unsigned long v) { core_.set(key, (double)v); }
  void set(const char* key, long long v) { core_.set(key, (double)v); }
  void set(const char* key, unsigned long long v) { core_.set(key, (double)v); }
  void set(const char* key, float v) { core_.set(key, (double)v); }
  void set(const char* key, double v) { core_.set(key, v); }
  void set(const char* key, const char* v) { core_.set(key, v); }  // must stay valid until send()
  void send() { core_.send(); }
  // True once per interval the host asked for (welcome/cfg).
  bool due() { return core_.due(); }

  void log(TwLevel level, const char* msg) { core_.log(level, msg); }
  void logf(TwLevel level, const char* fmt, ...);

  bool connected() const { return core_.connected(); }
  TwState state() const { return core_.state(); }
  void onState(TwinletStateFn fn) { core_.onState(fn); }
  // Override what hello.fw reports (default: the sketch name and 0.1.0, or the generated config).
  void firmware(const char* name, const char* version);
  // The stable hardware id sent as hello.uid.
  const char* uid() const { return uid_; }

  // Reconnect, heartbeat, incoming commands, over-the-air updates. Call it every loop().
  void loop();

  // Internal: the protocol engine (tests and advanced use).
  TwinletCore& core() { return core_; }

 private:
  void setupIdentity();
  void startNet(const char* host, uint16_t port);
  void loopNet();
  TwinletCore core_;
  char uid_[24];
  char board_[61];
  uint8_t mode_;
};

extern TwinletClass Twinlet;

// Set by the sketch's copy of this header when it saw the generated configuration.
bool Twinlet_useConfig(const TwinletConfig* cfg);
// The sketch file name, as the default firmware name.
bool Twinlet_sketchName(const char* baseFile);
// Links the Wi-Fi code in (twinlet_wifi.cpp); returns false on boards without Wi-Fi.
bool Twinlet_enableWiFi();

#if defined(TWINLET_DEVICE_ID) && !defined(TWINLET_CONFIG_SEEN)
#define TWINLET_CONFIG_SEEN 1
#ifndef TWINLET_HOST
#define TWINLET_HOST ""
#endif
#ifndef TWINLET_PORT
#define TWINLET_PORT 4810
#endif
#ifndef TWINLET_KEY_B64
#define TWINLET_KEY_B64 ""
#endif
#ifndef TWINLET_WIFI_SSID
#define TWINLET_WIFI_SSID ""
#endif
#ifndef TWINLET_WIFI_PASS
#define TWINLET_WIFI_PASS ""
#endif
#ifndef TWINLET_FW_NAME
#define TWINLET_FW_NAME ""
#endif
#ifndef TWINLET_FW_VERSION
#define TWINLET_FW_VERSION ""
#endif
#ifndef TWINLET_FW_BUILD
#define TWINLET_FW_BUILD ""
#endif
static const TwinletConfig tw_sketch_config_ = {TWINLET_DEVICE_ID, TWINLET_HOST,       (uint16_t)(TWINLET_PORT),
                                                TWINLET_KEY_B64,   TWINLET_WIFI_SSID,  TWINLET_WIFI_PASS,
                                                TWINLET_FW_NAME,   TWINLET_FW_VERSION, TWINLET_FW_BUILD};
static const bool tw_sketch_config_set_ __attribute__((unused)) = Twinlet_useConfig(&tw_sketch_config_);
#if TW_HAS_WIFI
// sizeof("") == 1: a USB-only build (empty network name) never references the Wi-Fi code, so the
// compiler drops this call and the linker leaves the Wi-Fi stack out of the firmware.
static const bool tw_sketch_wifi_ __attribute__((unused)) = (sizeof(TWINLET_WIFI_SSID) > 1) ? Twinlet_enableWiFi() : false;
#endif
#endif

#if defined(__BASE_FILE__)
static const bool tw_sketch_name_set_ __attribute__((unused)) = Twinlet_sketchName(__BASE_FILE__);
#endif

#endif  // TWINLET_H
