// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// Wi-Fi for ESP32 and ESP8266: join the network, find the host with mDNS, keep the pairing key
// (ESP32: Preferences, ESP8266: EEPROM) and accept over-the-air updates. Nothing here is referenced
// unless the sketch uses Wi-Fi (Twinlet's generated config names a network, or the sketch calls
// Twinlet.beginWiFi), so USB-only sketches do not carry the Wi-Fi stack.

#include "Twinlet.h"
#include "twinlet_net.h"

#if TW_HAS_WIFI

#include <ArduinoOTA.h>
#include <string.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#else
#include <EEPROM.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#endif

static const char* s_ssid = "";
static const char* s_pass = "";
static uint32_t s_joinAt = 0;
static bool s_ota = false;
static char s_otaPass[17];

static WiFiClient& wifiClient() {
  static WiFiClient c;  // constructed on first use: no static constructor in USB-only sketches
  return c;
}

static bool wifiUp() { return WiFi.status() == WL_CONNECTED; }

static void wifiPoll() {
  if (!wifiUp()) {
    if (millis() - s_joinAt > 20000) {  // not joined after 20 s: start over
      WiFi.disconnect();
      WiFi.begin(s_ssid, s_pass);
      s_joinAt = millis();
    }
    return;
  }
  if (tw_net.haveKey && !s_ota) {
    // Over-the-air updates, password = first 16 hex digits of HMAC(key, "ota") (what sketch_flash uses).
    const char* parts[1] = {"ota"};
    char mac[65];
    tw_hmac_hex(tw_net.key, 32, parts, 1, mac);
    memcpy(s_otaPass, mac, 16);
    s_otaPass[16] = 0;
    ArduinoOTA.setHostname(Twinlet.uid());
    ArduinoOTA.setPassword(s_otaPass);
    ArduinoOTA.onStart([]() { Twinlet.core().bye("update"); });
    ArduinoOTA.begin();
    s_ota = true;
  }
  if (s_ota) ArduinoOTA.handle();
}

// mDNS _twinlet._tcp (only the host whose TXT host= matches `name`, when a name is set), then DNS.
// Blocks for about a second at most.
static bool wifiFind(const char* name, IPAddress* ip, uint16_t* port) {
  static bool mdns = false;
  if (!mdns) mdns = MDNS.begin(Twinlet.uid());
  int n = mdns ? MDNS.queryService("twinlet", "tcp") : 0;
  for (int i = 0; i < n; i++) {
#if defined(ARDUINO_ARCH_ESP32)
    // ESP32 can read the TXT record, so a board only pairs with the host it was built for. The ESP8266 mDNS library
    // has no TXT lookup: there it takes the first Twinlet host it finds (pairing is still signed with the device key).
    if (name && *name && !(MDNS.hasTxt(i, "host") && MDNS.txt(i, "host") == name)) continue;
#endif
#if defined(ARDUINO_ARCH_ESP32)
    *ip = MDNS.address(i);
#else
    *ip = MDNS.IP(i);
#endif
    *port = MDNS.port(i);
    return true;
  }
  return name && *name && WiFi.hostByName(name, *ip) == 1;
}

static int wifiConnect(Client* c, const IPAddress& ip, uint16_t port) {
#if defined(ARDUINO_ARCH_ESP32)
  return static_cast<WiFiClient*>(c)->connect(ip, port, 3000);
#else
  return c->connect(ip, port);
#endif
}

static void keyStore(const uint8_t k[32]) {
#if defined(ARDUINO_ARCH_ESP32)
  Preferences p;
  if (p.begin("twinlet", false)) {
    p.putBytes("key", k, 32);
    p.end();
  }
#else
  EEPROM.begin(64);
  EEPROM.write(0, 'T');
  EEPROM.write(1, 'W');
  for (int i = 0; i < 32; i++) EEPROM.write(2 + i, k[i]);
  EEPROM.commit();
#endif
}

static bool keyLoad(uint8_t k[32]) {
#if defined(ARDUINO_ARCH_ESP32)
  Preferences p;
  bool ok = false;
  if (p.begin("twinlet", true)) {
    ok = p.getBytes("key", k, 32) == 32;
    p.end();
  }
  return ok;
#else
  EEPROM.begin(64);
  if (EEPROM.read(0) != 'T' || EEPROM.read(1) != 'W') return false;
  for (int i = 0; i < 32; i++) k[i] = EEPROM.read(2 + i);
  return true;
#endif
}

static bool wifiStart(const char* ssid, const char* pass) {
  s_ssid = ssid ? ssid : "";
  s_pass = pass ? pass : "";
  WiFi.mode(WIFI_STA);
  WiFi.begin(s_ssid, s_pass);
  s_joinAt = millis();
  tw_net.client = &wifiClient();
  tw_net.up = wifiUp;
  tw_net.poll = wifiPoll;
  tw_net.find = wifiFind;
  tw_net.connect = wifiConnect;
  tw_net.keyStore = keyStore;
  tw_net.keyLoad = keyLoad;
  return true;
}

bool Twinlet_enableWiFi() {
  tw_wifi_start = wifiStart;
  return true;
}

void TwinletClass::beginWiFi(const char* ssid, const char* pass, const char* host, uint16_t port) {
  wifiStart(ssid, pass);
  startNet(host, port);
}

#else  // No Wi-Fi on this board.

bool Twinlet_enableWiFi() { return false; }

void TwinletClass::beginWiFi(const char*, const char*, const char*, uint16_t) { begin(); }

#endif
