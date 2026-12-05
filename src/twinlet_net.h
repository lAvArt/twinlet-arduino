// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// Internal: what the network state machine in Twinlet.cpp needs from a particular network (Wi-Fi in
// twinlet_wifi.cpp, or a caller-supplied Client). A plain struct of function pointers, constant-
// initialised to zero, so the Wi-Fi code is linked only when something installs it.

#ifndef TWINLET_NET_H
#define TWINLET_NET_H

#include <Client.h>
#include <IPAddress.h>

struct TwNet {
  Client* client;
  bool (*up)();     // the network layer is ready (Wi-Fi joined); null = always
  void (*poll)();   // called every loop(): join supervision, over-the-air updates
  bool (*find)(const char* name, IPAddress* ip, uint16_t* port);  // mDNS/DNS; null = IP addresses only
  int (*connect)(Client* c, const IPAddress& ip, uint16_t port);  // null = c->connect(ip, port)
  void (*keyStore)(const uint8_t key[32]);                        // null = keep in memory only
  bool (*keyLoad)(uint8_t key[32]);
  uint8_t key[32];
  bool haveKey;
};

extern TwNet tw_net;
// Installed by Twinlet_enableWiFi(): joins a network and fills tw_net.
extern bool (*tw_wifi_start)(const char* ssid, const char* pass);

#endif
