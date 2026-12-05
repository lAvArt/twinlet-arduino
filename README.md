# Twinlet library for Arduino

Make a board a Twinlet device: it reports **metrics**, accepts **commands**, and shows up in Twinlet
over the USB cable (any board) or over Wi-Fi (ESP32, ESP8266). One include, no other library to
install, and `Twinlet.loop()` never blocks.

```cpp
#include <Twinlet.h>

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  Twinlet.begin();                          // USB serial; Wi-Fi when Twinlet set one up

  Twinlet.metric("temp", "C");              // what you report (a number unless you say otherwise)
  Twinlet.metric("led", TW_BOOL);

  Twinlet.command("led", "on:bool", [](TwinletArgs &args, TwinletReply &reply) {
    digitalWrite(LED_BUILTIN, args.getBool("on"));
    reply.set("led", args.getBool("on"));   // becomes the answer; reply.fail("why") refuses
  });
}

void loop() {
  Twinlet.loop();                           // first thing in loop()
  if (Twinlet.due()) {                      // once per interval the host asks for
    Twinlet.set("temp", 21.5);
    Twinlet.set("led", (bool)digitalRead(LED_BUILTIN));
    Twinlet.send();
  }
}
```

Complete sketches built on this library (start with `blink-report`) are the templates in [Twinlet](https://github.com/lAvArt/twinlet), the free desktop tool that compiles, flashes and shows your board on a 3D map.

## Reference

### Starting

| Call | What it does |
| --- | --- |
| `Twinlet.begin()` | Uses the configuration Twinlet generates when it builds your sketch (`twinlet_config.h`). With a Wi-Fi network in it and a board that has Wi-Fi: joins it, finds the host (fixed address, or mDNS `_twinlet._tcp`) and connects with the pairing key. Otherwise: the USB serial port at 115200 baud. Without any configuration (for example in the Arduino IDE): USB serial. |
| `Twinlet.begin(Stream &s)` | Speak on another serial port (`Serial1`, a `SoftwareSerial`, ...). Call `s.begin(115200)` first. |
| `Twinlet.begin(Client &c)` | Use a network client you set up yourself (an Ethernet shield's `EthernetClient`); host and port from the configuration. |
| `Twinlet.begin(Client &c, host, port)` | The same with an explicit host (an IP address, or a name) and port (normally 4810). |
| `Twinlet.beginWiFi(ssid, pass, host = "", port = 4810)` | ESP32/ESP8266 without Twinlet's generated configuration: join this network and connect. An empty host means: find it with mDNS. |

### Declaring

| Call | What it does |
| --- | --- |
| `Twinlet.metric(key, unit = "", kind = TW_NUMBER)` | Declare a metric. `key` is lowercase letters, digits and `_`, starting with a letter, up to 24 characters (`temp`, `door_open`). `kind` is `TW_NUMBER`, `TW_BOOL` or `TW_STRING`. At most 16 metrics (6 on AVR boards like the Uno). Returns false when full. |
| `Twinlet.metric(key, kind)` | Shorthand without a unit: `Twinlet.metric("led", TW_BOOL)`. |
| `Twinlet.command(name, "arg:type,...", handler)` | Declare a command. Types: `bool`, `int`, `number`, `string`. At most 8 commands (4 on AVR). The library checks that every declared argument is present with the right type before your handler runs, and answers `ok:false` otherwise. |
| `Twinlet.command(name, handler)` | A command without arguments. |
| `Twinlet.firmware(name, version)` | What the board reports as its firmware. Default: the sketch name and `0.1.0` (Twinlet's build fills in its own values). |

A handler is a function (or a lambda without captures) `void handler(TwinletArgs &args, TwinletReply &reply)`.
It runs inside `Twinlet.loop()`, and the answer is sent when it returns, so the answer means "done".
Keep it short (a `delay()` of a few seconds at most) and do not call `Twinlet.loop()` from it.

| In a handler | |
| --- | --- |
| `args.getBool("on")`, `args.getInt("ms")`, `args.getNumber("level")` | Argument values (each takes an optional fallback). |
| `args.getString("text", buf, sizeof(buf))` | Copies a string argument into your buffer and returns it. |
| `args.has("name")` | Whether an argument is present. |
| `reply.set("led", true)` | Adds a value to the answer (bool, numbers, short strings). |
| `reply.fail("why")` | Refuses the command: the answer is `ok:false` with this reason (up to 120 characters). |

### Reporting

| Call | What it does |
| --- | --- |
| `Twinlet.due()` | True once per interval. The host decides the interval (5 s unless changed), so do not add your own timer. |
| `Twinlet.set(key, value)` | Stage a value: `bool`, any integer type, `float`/`double`, or a string. A string is kept by pointer until `send()`, so pass a literal or a buffer that is still valid. A key you did not declare is still sent (and declared for you if there is room). A `NAN` value (a sensor that did not answer) is left out. |
| `Twinlet.send()` | Send the staged values as one telemetry line, stamped with the host's time. You may also call it outside `due()`, for example the moment a door opens. |
| `Twinlet.log(level, "text")` | A log line: `TW_DEBUG`, `TW_INFO`, `TW_WARN`, `TW_ERROR` (up to 500 characters). |
| `Twinlet.logf(level, "fmt", ...)` | The same with `printf` formatting (up to 255 characters, 63 on AVR). |

### State

| Call | What it does |
| --- | --- |
| `Twinlet.loop()` | Reads what the host sent, answers commands, keeps the link alive, reconnects, handles over-the-air updates. Call it on every pass of `loop()`. |
| `Twinlet.connected()` | True while approved and online. |
| `Twinlet.state()` | `TW_OFFLINE`, `TW_CONNECTING`, `TW_PENDING` (waiting for you to approve it in Twinlet), `TW_ONLINE`. |
| `Twinlet.onState(fn)` | `void fn(TwState s)`, called on every change (for example to blink while pending). |
| `Twinlet.uid()` | The stable hardware id the board reports (`esp32-a1b2c3`). |

## How it connects

**USB serial (every board, the default).** Twinlet opens the port, sends a challenge every few seconds
until the board answers, and registers it. No network, no key: the cable is the proof. Anything else you
`Serial.print` still shows up in Twinlet's serial monitor, but keep it on its own lines and do not print
lines that start with `{`. On ESP32-S3/C3/C5/C6/H2 boards plugged in through the chip's own USB port the
library speaks on both that port and `Serial` (UART0), so it works with the default "USB CDC On Boot:
Disabled" setting; your own `Serial.print` goes to UART0 only unless you enable that setting.

**Wi-Fi (ESP32 family except the H2, ESP8266).** When Twinlet builds the sketch for a board with a Wi-Fi
network set, `Twinlet.begin()` joins it, finds the host and proves itself with the pairing key baked into
the build (`hello.mac`, HMAC-SHA256); it checks the host's proof too and disconnects from an impostor.
A board without a key can still connect: it waits as "pending" until you approve it in Twinlet, then
stores the key it receives (ESP32: Preferences, ESP8266: EEPROM) and uses it from then on. With a key,
over-the-air updates are enabled with a password derived from it, which is how Twinlet can flash the
board without the cable. The link pings the host after 15 s of silence and reconnects after 45 s, with
back-off (1, 2, 4 ... 30 s).

**Anything else.** `begin(Stream&)` and `begin(Client&)` work on any board whose core provides `Stream`
and `Client`.

## Board support

| Tier | Boards | Status |
| --- | --- | --- |
| A | ESP32, ESP32-S2, S3, C3, C5, C6, P4 (serial and Wi-Fi), ESP32-H2 (serial only: no Wi-Fi) | Compiled with the installed `esp32:esp32` core for every listed chip; the protocol core is unit-tested on the host. |
| B | ESP8266 (serial and Wi-Fi), AVR: Uno, Nano, Mega (serial) | Written for them and within the Uno's RAM budget (measured on the host), not yet compiled: their cores are not installed on the build machine. |
| C | Everything else (RP2040/RP2350, SAMD, Renesas Uno R4, ...) | Serial via `begin()`/`begin(Stream&)`, network via `begin(Client&)`: best effort. |

ESP32-C2 is not offered by the Arduino ESP32 core and is therefore not covered.

## Limits and memory

| | AVR (Uno) | Others |
| --- | --- | --- |
| Longest line received (`hello.max_line`) | 191 bytes | 1023 bytes |
| Metrics / commands | 6 / 4 | 16 / 8 |
| Answer of one command (`reply.set`) | 63 bytes | 255 bytes |
| Decimals sent | 3 | 4 |
| Static RAM of the library | under 500 bytes | about 2.2 KB |

Define `TW_MAX_METRICS`, `TW_MAX_COMMANDS`, `TW_LINE_MAX` before `#include <Twinlet.h>` to change them.
The library uses no heap and no `String`, only static buffers.

## Testing without a board

`firmware/arduino/tests/host/run.sh` compiles the protocol core with `g++` against a fake serial port and
checks the handshake (repeated challenge, boot noise), telemetry, commands, `cfg`, heartbeat, pairing and
the authentication test vector, with both the ESP32 and the AVR limits. `twinlet sim host --serial PTY`
plays the host on a pseudo-terminal or, on the bench, on a real port.

Licence: MIT. Copyright (c) 2026 Twinise and LAS Leicester Ltd.

---

Free and open source (MIT). Powered by [Twinise](https://twinise.com/?utm_source=twinlet&utm_medium=oss&utm_campaign=powered-by&utm_content=readme-top) · A Twinise open-source project.
