// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// The portable protocol engine of the Twinlet library: TLP v1 (one JSON object per line) on any
// byte stream. It knows nothing about Arduino, Wi-Fi or serial ports, so the same code runs on an
// Uno, an ESP32 and in the host-side unit tests (firmware/arduino/tests/host/). No heap, no String,
// no other library: a small JSON writer that streams straight to the link and a flat-object reader
// that works in place on the line buffer.

#ifndef TWINLET_CORE_H
#define TWINLET_CORE_H

#include <stddef.h>
#include <stdint.h>

// --- Limits. A sketch may define these before including Twinlet.h. -----------------------------
#if defined(__AVR__)
#ifndef TW_MAX_METRICS
#define TW_MAX_METRICS 6
#endif
#ifndef TW_MAX_COMMANDS
#define TW_MAX_COMMANDS 4
#endif
#ifndef TW_LINE_MAX
#define TW_LINE_MAX 192  // announced as hello.max_line
#endif
#ifndef TW_OUT_MAX
#define TW_OUT_MAX 32
#endif
#ifndef TW_REPLY_MAX
#define TW_REPLY_MAX 64
#endif
#ifndef TW_DECIMALS
#define TW_DECIMALS 3
#endif
#else
#ifndef TW_MAX_METRICS
#define TW_MAX_METRICS 16
#endif
#ifndef TW_MAX_COMMANDS
#define TW_MAX_COMMANDS 8
#endif
#ifndef TW_LINE_MAX
#define TW_LINE_MAX 1024
#endif
#ifndef TW_OUT_MAX
#define TW_OUT_MAX 256
#endif
#ifndef TW_REPLY_MAX
#define TW_REPLY_MAX 256
#endif
#ifndef TW_DECIMALS
#define TW_DECIMALS 4
#endif
#endif

// Pairing-key proofs (HMAC-SHA256) are only needed on network links; serial links are trusted.
#ifndef TW_WITH_AUTH
#if defined(__AVR__)
#define TW_WITH_AUTH 0
#else
#define TW_WITH_AUTH 1
#endif
#endif

#define TW_HEARTBEAT_MS 15000UL
#define TW_SILENCE_MS 45000UL

enum TwKind { TW_NUMBER = 0, TW_BOOL = 1, TW_STRING = 2 };
enum TwState { TW_OFFLINE = 0, TW_CONNECTING = 1, TW_PENDING = 2, TW_ONLINE = 3 };
enum TwLevel { TW_DEBUG = 0, TW_INFO = 1, TW_WARN = 2, TW_ERROR = 3 };

// The byte link. read() returns -1 when nothing is waiting; write() may write fewer bytes only
// when the link is gone.
class TwIo {
 public:
  virtual int read() = 0;
  virtual size_t write(const uint8_t* data, size_t len) = 0;
  virtual void flush() {}
};

// Arguments of a command: a view into the received line (valid only inside the handler).
class TwinletArgs {
 public:
  TwinletArgs(const char* json, uint16_t len) : p_(json), n_(len) {}
  bool has(const char* name) const;
  bool getBool(const char* name, bool fallback = false) const;
  long getInt(const char* name, long fallback = 0) const;
  double getNumber(const char* name, double fallback = 0) const;
  // Copies the unescaped string into buf (always terminated) and returns buf.
  const char* getString(const char* name, char* buf, size_t len) const;

 private:
  bool find(const char* name, uint16_t* vs, uint16_t* ve) const;
  const char* p_;
  uint16_t n_;
};

// What a command handler answers. set() values become ack.result; fail() sends ok:false.
class TwinletReply {
 public:
  TwinletReply(char* buf, size_t cap) : buf_(buf), cap_(cap), len_(0), failed_(false), overflow_(false) { buf_[0] = 0; }
  void set(const char* key, bool v);
  void set(const char* key, int v) { setNum(key, (double)v); }
  void set(const char* key, long v) { setNum(key, (double)v); }
  void set(const char* key, unsigned int v) { setNum(key, (double)v); }
  void set(const char* key, unsigned long v) { setNum(key, (double)v); }
  void set(const char* key, float v) { setNum(key, (double)v); }
  void set(const char* key, double v) { setNum(key, v); }
  void set(const char* key, const char* v);
  void fail(const char* why);
  bool failed() const { return failed_; }
  const char* fields() const { return buf_; }  // "k":v,... without braces
  bool overflow() const { return overflow_; }

 private:
  void setNum(const char* key, double v);
  bool key(const char* k);
  void add(const char* s, size_t n);
  void addStr(const char* v);
  char* buf_;
  size_t cap_;
  size_t len_;
  bool failed_;
  bool overflow_;
};

typedef void (*TwinletHandler)(TwinletArgs& args, TwinletReply& reply);
typedef void (*TwinletStateFn)(TwState state);
typedef void (*TwinletKeyFn)(const uint8_t key[32]);
typedef uint32_t (*TwClock)();

struct TwMetric {
  const char* key;
  const char* unit;
  uint8_t kind;
  uint8_t staged;
  union {
    double num;
    bool b;
    const char* str;
  } v;
};

struct TwCommand {
  const char* name;
  const char* args;  // "on:bool,ms:int"
  TwinletHandler fn;
};

class TwinletCore {
 public:
  TwinletCore();

  // Identity (pointers must stay valid: string literals or static buffers).
  void identity(const char* uid, const char* deviceId, const char* board);
  void firmware(const char* name, const char* version, const char* build = 0);
  // A 32-byte pairing key (kept by pointer), or 0.
  void key(const uint8_t* key32) { key_ = key32; }
  void onKey(TwinletKeyFn fn) { onKey_ = fn; }
  // Source of random numbers for the device nonce (hello.cn).
  void entropy(uint32_t (*fn)()) { rand_ = fn; }
  void onState(TwinletStateFn fn) { onState_ = fn; }

  bool metric(const char* key, const char* unit, TwKind kind);
  bool command(const char* name, const char* args, TwinletHandler fn);

  // Start a session on a link. serial = trusted cable (no proofs, never times out on silence).
  void attach(TwIo* io, TwClock clock, bool serial);
  void detach();

  // Read and handle everything waiting, keep the link alive. Never blocks.
  void loop();
  bool due();
  void set(const char* key, double v);
  void set(const char* key, bool v);
  void set(const char* key, const char* v);  // pointer kept until send()
  void send();
  void log(TwLevel level, const char* msg);
  void bye(const char* reason);

  TwState state() const { return (TwState)state_; }
  bool connected() const { return state_ == TW_ONLINE; }
  // True once the link should be closed and opened again (network: host gone, bye, bad proof).
  bool wantsReconnect() const { return reconnect_; }
  uint32_t intervalMs() const { return interval_; }
  uint8_t metricCount() const { return nMetrics_; }

 private:
  void handleLine(uint16_t len);
  void sendHello();
  void setState(uint8_t s);
  TwMetric* findMetric(const char* key);
  TwMetric* stage(const char* key, uint8_t kind);
  void runCommand(uint16_t len);
  void ack(const char* id, bool ok, const char* err, const char* fields);

  // Writer.
  void out(char c);
  void outs(const char* s);
  void outStr(const char* s);  // JSON string with quotes and escapes
  void outNum(double v);
  void outU64(uint64_t v);
  void outFlush();
  void begin(const char* type);  // {"t":"type"
  void field(const char* name);  // ,"name":
  void end();                    // }\n and flush

  TwIo* io_;
  TwClock clock_;
  const uint8_t* key_;
  TwinletKeyFn onKey_;
  TwinletStateFn onState_;
  uint32_t (*rand_)();
  const char* uid_;
  const char* deviceId_;
  const char* board_;
  const char* fwName_;
  const char* fwVer_;
  const char* fwBuild_;
  uint64_t welcomeTime_;
  uint32_t welcomeAt_;
  uint32_t interval_;
  uint32_t lastDue_;
  uint32_t lastRx_;
  uint16_t lineLen_;
  uint16_t outLen_;
  uint8_t state_;
  uint8_t nMetrics_;
  uint8_t nCmds_;
  bool serial_;
  bool overflow_;
  bool dueNow_;
  bool pingSent_;
  bool reconnect_;
  bool busy_;
  bool awaitingWelcome_;
#if TW_WITH_AUTH
  char nonce_[33];
  char cn_[33];
#endif
  TwMetric metrics_[TW_MAX_METRICS];
  TwCommand cmds_[TW_MAX_COMMANDS];
  char line_[TW_LINE_MAX];
  char out_[TW_OUT_MAX];
};

// Helpers shared with the Arduino layer and the tests.
// Find a top-level member of a JSON object; value span [*vs, *ve). Returns false if absent.
bool tw_json_find(const char* s, uint16_t n, const char* key, uint16_t* vs, uint16_t* ve);
// Decode a base64url (padding optional) string into out; returns the byte count or -1.
int tw_b64url_decode(const char* s, size_t n, uint8_t* out, size_t cap);

#if TW_WITH_AUTH
// hex(HMAC-SHA256(key, parts[0] + parts[1] + ...)) into out (64 hex digits and a terminator).
void tw_hmac_hex(const uint8_t* key, size_t keyLen, const char* const* parts, uint8_t nparts, char out[65]);
#endif

#endif  // TWINLET_CORE_H
