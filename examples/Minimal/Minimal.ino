// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// The smallest Twinlet device: reports how long it has been running, over the USB cable.
// More complete sketches are Twinlet's templates (blink-report is the place to start).

#include <Twinlet.h>

void setup() {
  Twinlet.begin();
  Twinlet.metric("uptime_s", "s");
}

void loop() {
  Twinlet.loop();
  if (Twinlet.due()) {
    Twinlet.set("uptime_s", millis() / 1000);
    Twinlet.send();
  }
}
