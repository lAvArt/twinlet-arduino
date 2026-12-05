// Copyright (c) 2026 Twinise and LAS Leicester Ltd
// SPDX-License-Identifier: MIT
//
// TLP v1 engine. See twinlet_core.h for what it is and docs/design/02-protocols.md for the protocol.

#include "twinlet_core.h"

#include <string.h>

// ------------------------------------------------------------------------------------------------
// JSON reading, in place. Spans are [start, end) offsets into the line.

static uint16_t tw_ws(const char* s, uint16_t i, uint16_t n) {
  while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
  return i;
}

static int32_t tw_skip_str(const char* s, uint16_t i, uint16_t n) {
  for (i++; i < n; i++) {
    if (s[i] == '\\') {
      i++;
    } else if (s[i] == '"') {
      return i + 1;
    }
  }
  return -1;
}

static int32_t tw_skip_val(const char* s, uint16_t i, uint16_t n) {
  i = tw_ws(s, i, n);
  if (i >= n) return -1;
  char c = s[i];
  if (c == '"') return tw_skip_str(s, i, n);
  if (c == '{' || c == '[') {
    int depth = 0;
    while (i < n) {
      char d = s[i];
      if (d == '"') {
        int32_t j = tw_skip_str(s, i, n);
        if (j < 0) return -1;
        i = (uint16_t)j;
        continue;
      }
      if (d == '{' || d == '[') depth++;
      if (d == '}' || d == ']') {
        if (--depth == 0) return i + 1;
      }
      i++;
    }
    return -1;
  }
  uint16_t j = i;
  while (j < n && s[j] != ',' && s[j] != '}' && s[j] != ']' && s[j] != ' ' && s[j] != '\t' && s[j] != '\r' &&
         s[j] != '\n')
    j++;
  return j > i ? j : -1;
}

bool tw_json_find(const char* s, uint16_t n, const char* key, uint16_t* vs, uint16_t* ve) {
  uint16_t i = tw_ws(s, 0, n);
  if (i >= n || s[i] != '{') return false;
  i++;
  size_t kl = strlen(key);
  for (;;) {
    i = tw_ws(s, i, n);
    if (i >= n || s[i] != '"') return false;
    int32_t ke = tw_skip_str(s, i, n);
    if (ke < 0) return false;
    bool match = (size_t)(ke - i - 2) == kl && memcmp(s + i + 1, key, kl) == 0;
    i = tw_ws(s, (uint16_t)ke, n);
    if (i >= n || s[i] != ':') return false;
    i = tw_ws(s, i + 1, n);
    int32_t e = tw_skip_val(s, i, n);
    if (e < 0) return false;
    if (match) {
      *vs = i;
      *ve = (uint16_t)e;
      return true;
    }
    i = tw_ws(s, (uint16_t)e, n);
    if (i < n && s[i] == ',') {
      i++;
      continue;
    }
    return false;
  }
}

// A JSON string value equal to a literal (no escapes in either).
static bool tw_is(const char* s, uint16_t vs, uint16_t ve, const char* lit) {
  size_t l = strlen(lit);
  return (size_t)(ve - vs) == l + 2 && s[vs] == '"' && memcmp(s + vs + 1, lit, l) == 0;
}

static int tw_hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Unescape a JSON string value into buf (always terminated). False if it is not a string.
static bool tw_str(const char* s, uint16_t vs, uint16_t ve, char* buf, size_t cap) {
  if (cap == 0) return false;
  buf[0] = 0;
  if (ve - vs < 2 || s[vs] != '"') return false;
  size_t o = 0;
  for (uint16_t i = vs + 1; i + 1 < ve; i++) {
    char c = s[i];
    uint32_t cp = (uint8_t)c;
    if (c == '\\' && i + 2 < ve) {
      char e = s[++i];
      switch (e) {
        case 'n': cp = '\n'; break;
        case 't': cp = '\t'; break;
        case 'r': cp = '\r'; break;
        case 'b': cp = '\b'; break;
        case 'f': cp = '\f'; break;
        case 'u': {
          cp = 0;
          for (int k = 0; k < 4 && i + 1 < ve; k++) {
            int h = tw_hexval(s[++i]);
            if (h < 0) return false;
            cp = cp * 16 + (uint32_t)h;
          }
          break;
        }
        default: cp = (uint8_t)e;  // \" \\ \/
      }
    }
    // Raw bytes are already UTF-8 and pass through; \u escapes are encoded as UTF-8 (surrogate
    // pairs become two 3-byte sequences: rare in commands).
    char tmp[3];
    size_t tl;
    if (c != '\\' || cp < 0x80) {
      tmp[0] = (c != '\\') ? c : (char)cp;
      tl = 1;
    } else if (cp < 0x800) {
      tmp[0] = (char)(0xC0 | (cp >> 6));
      tmp[1] = (char)(0x80 | (cp & 0x3F));
      tl = 2;
    } else {
      tmp[0] = (char)(0xE0 | (cp >> 12));
      tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
      tmp[2] = (char)(0x80 | (cp & 0x3F));
      tl = 3;
    }
    if (o + tl >= cap) break;
    memcpy(buf + o, tmp, tl);
    o += tl;
  }
  buf[o] = 0;
  return true;
}

static bool tw_num(const char* s, uint16_t vs, uint16_t ve, double* out) {
  uint16_t i = vs;
  bool neg = false;
  if (i < ve && s[i] == '-') {
    neg = true;
    i++;
  }
  if (i >= ve || s[i] < '0' || s[i] > '9') return false;
  double v = 0;
  while (i < ve && s[i] >= '0' && s[i] <= '9') v = v * 10 + (s[i++] - '0');
  if (i < ve && s[i] == '.') {
    double scale = 0.1;
    for (i++; i < ve && s[i] >= '0' && s[i] <= '9'; i++, scale /= 10) v += (s[i] - '0') * scale;
  }
  if (i < ve && (s[i] == 'e' || s[i] == 'E')) {
    i++;
    bool eneg = false;
    if (i < ve && (s[i] == '+' || s[i] == '-')) eneg = s[i++] == '-';
    int e = 0;
    while (i < ve && s[i] >= '0' && s[i] <= '9' && e < 400) e = e * 10 + (s[i++] - '0');
    while (e-- > 0) v = eneg ? v / 10 : v * 10;
  }
  if (i != ve) return false;
  *out = neg ? -v : v;
  return true;
}

static bool tw_u64(const char* s, uint16_t vs, uint16_t ve, uint64_t* out) {
  if (vs >= ve) return false;
  uint64_t v = 0;
  for (uint16_t i = vs; i < ve; i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (uint64_t)(s[i] - '0');
  }
  *out = v;
  return true;
}

static bool tw_is_int(const char* s, uint16_t vs, uint16_t ve) {
  uint16_t i = vs;
  if (i < ve && s[i] == '-') i++;
  if (i >= ve) return false;
  for (; i < ve; i++)
    if (s[i] < '0' || s[i] > '9') return false;
  return true;
}

int tw_b64url_decode(const char* s, size_t n, uint8_t* out, size_t cap) {
  uint32_t acc = 0;
  int bits = 0;
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '-' || c == '+') v = 62;
    else if (c == '_' || c == '/') v = 63;
    else if (c == '=') break;
    else return -1;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (o >= cap) return -1;
      out[o++] = (uint8_t)(acc >> bits);
    }
  }
  return (int)o;
}

// ------------------------------------------------------------------------------------------------
// Command arguments and replies.

bool TwinletArgs::find(const char* name, uint16_t* vs, uint16_t* ve) const {
  return p_ && tw_json_find(p_, n_, name, vs, ve);
}

bool TwinletArgs::has(const char* name) const {
  uint16_t a, b;
  return find(name, &a, &b);
}

bool TwinletArgs::getBool(const char* name, bool fallback) const {
  uint16_t a, b;
  if (!find(name, &a, &b)) return fallback;
  if (b - a == 4 && memcmp(p_ + a, "true", 4) == 0) return true;
  if (b - a == 5 && memcmp(p_ + a, "false", 5) == 0) return false;
  double d;
  if (tw_num(p_, a, b, &d)) return d != 0;
  return fallback;
}

long TwinletArgs::getInt(const char* name, long fallback) const {
  double d = getNumber(name, (double)fallback);
  return (long)(d < 0 ? d - 0.5 : d + 0.5);
}

double TwinletArgs::getNumber(const char* name, double fallback) const {
  uint16_t a, b;
  double d;
  if (find(name, &a, &b) && tw_num(p_, a, b, &d)) return d;
  return fallback;
}

const char* TwinletArgs::getString(const char* name, char* buf, size_t len) const {
  uint16_t a, b;
  if (len) buf[0] = 0;
  if (find(name, &a, &b)) tw_str(p_, a, b, buf, len);
  return buf;
}

void TwinletReply::add(const char* s, size_t n) {
  if (len_ + n >= cap_) {
    overflow_ = true;
    return;
  }
  memcpy(buf_ + len_, s, n);
  len_ += n;
  buf_[len_] = 0;
}

// Room for: separator, quoted key, colon, and a value of `need` bytes.
bool TwinletReply::key(const char* k) {
  size_t need = strlen(k) + 4 + 24;
  if (failed_ || len_ + need >= cap_) {
    overflow_ = true;
    return false;
  }
  if (len_) add(",", 1);
  add("\"", 1);
  add(k, strlen(k));
  add("\":", 2);
  return true;
}

void TwinletReply::set(const char* k, bool v) {
  if (key(k)) add(v ? "true" : "false", v ? 4 : 5);
}

static size_t tw_fmt_u64(uint64_t v, char* out) {
  char tmp[21];
  size_t n = 0;
  do {
    tmp[n++] = (char)('0' + (int)(v % 10));
    v /= 10;
  } while (v);
  for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
  return n;
}

// Format a number with up to TW_DECIMALS decimals, trailing zeros removed. NaN and infinities
// (which JSON cannot carry) and magnitudes above 1e15 are written as 0. Returns the length.
static size_t tw_fmt_num(double v, char* out) {
  if (v != v || v > 1e15 || v < -1e15) {
    out[0] = '0';
    return 1;
  }
  uint32_t pow = 1;
  for (int i = 0; i < TW_DECIMALS; i++) pow *= 10;
  bool neg = v < 0;
  if (neg) v = -v;
  uint64_t sc = (uint64_t)(v * pow + 0.5);
  size_t n = 0;
  if (neg && sc) out[n++] = '-';
  n += tw_fmt_u64(sc / pow, out + n);
  uint32_t fp = (uint32_t)(sc % pow);
  if (fp) {
    out[n++] = '.';
    char d[10];
    int k = TW_DECIMALS;
    for (int i = k - 1; i >= 0; i--) {
      d[i] = (char)('0' + fp % 10);
      fp /= 10;
    }
    while (k > 0 && d[k - 1] == '0') k--;
    memcpy(out + n, d, (size_t)k);
    n += (size_t)k;
  }
  return n;
}

void TwinletReply::setNum(const char* k, double v) {
  char b[32];
  size_t n = tw_fmt_num(v, b);
  if (key(k)) add(b, n);
}

// Append a JSON string (quotes and escapes); the caller has checked there is room.
void TwinletReply::addStr(const char* v) {
  static const char hx[] = "0123456789abcdef";
  add("\"", 1);
  for (const char* p = v; *p; p++) {
    char c = *p;
    if (c == '"' || c == '\\') {
      char e[2] = {'\\', c};
      add(e, 2);
    } else if ((uint8_t)c < 0x20) {
      char e[6] = {'\\', 'u', '0', '0', hx[(c >> 4) & 0xF], hx[c & 0xF]};
      add(e, 6);
    } else {
      add(&c, 1);
    }
  }
  add("\"", 1);
}

void TwinletReply::set(const char* k, const char* v) {
  if (!v) v = "";
  size_t need = 2;
  for (const char* p = v; *p; p++) need += (*p == '"' || *p == '\\') ? 2 : ((uint8_t)*p < 0x20 ? 6 : 1);
  size_t before = len_;
  if (need > 140 || !key(k)) return;
  if (len_ + need >= cap_) {
    // Drop the whole field rather than leave half of it.
    len_ = before;
    buf_[len_] = 0;
    overflow_ = true;
    return;
  }
  addStr(v);
}

void TwinletReply::fail(const char* why) {
  failed_ = true;
  len_ = 0;
  buf_[0] = 0;
  if (!why) return;
  size_t n = strlen(why);
  if (n > 120) n = 120;
  if (n >= cap_) n = cap_ - 1;
  memcpy(buf_, why, n);
  len_ = n;
  buf_[n] = 0;
}

// ------------------------------------------------------------------------------------------------
// The engine.

TwinletCore::TwinletCore()
    : io_(0),
      clock_(0),
      key_(0),
      onKey_(0),
      onState_(0),
      rand_(0),
      uid_("device"),
      deviceId_(0),
      board_(0),
      fwName_("sketch"),
      fwVer_("0.1.0"),
      fwBuild_(0),
      welcomeTime_(0),
      welcomeAt_(0),
      interval_(5000),
      lastDue_(0),
      lastRx_(0),
      lineLen_(0),
      outLen_(0),
      state_(TW_OFFLINE),
      nMetrics_(0),
      nCmds_(0),
      serial_(true),
      overflow_(false),
      dueNow_(false),
      pingSent_(false),
      reconnect_(false),
      busy_(false),
      awaitingWelcome_(false) {
#if TW_WITH_AUTH
  nonce_[0] = 0;
  cn_[0] = 0;
#endif
}

void TwinletCore::identity(const char* uid, const char* deviceId, const char* board) {
  if (uid && *uid) uid_ = uid;
  deviceId_ = deviceId;
  board_ = board;
}

void TwinletCore::firmware(const char* name, const char* version, const char* build) {
  if (name && *name) fwName_ = name;
  if (version && *version) fwVer_ = version;
  fwBuild_ = build;
}

bool TwinletCore::metric(const char* key, const char* unit, TwKind kind) {
  TwMetric* m = findMetric(key);
  if (!m) {
    if (nMetrics_ >= TW_MAX_METRICS) return false;
    m = &metrics_[nMetrics_++];
    m->key = key;
    m->staged = 0;
  }
  m->unit = unit;
  m->kind = (uint8_t)kind;
  return true;
}

bool TwinletCore::command(const char* name, const char* args, TwinletHandler fn) {
  for (uint8_t i = 0; i < nCmds_; i++) {
    if (strcmp(cmds_[i].name, name) == 0) {
      cmds_[i].args = args;
      cmds_[i].fn = fn;
      return true;
    }
  }
  if (nCmds_ >= TW_MAX_COMMANDS) return false;
  cmds_[nCmds_].name = name;
  cmds_[nCmds_].args = args;
  cmds_[nCmds_].fn = fn;
  nCmds_++;
  return true;
}

void TwinletCore::attach(TwIo* io, TwClock clock, bool serial) {
  io_ = io;
  clock_ = clock;
  serial_ = serial;
  lineLen_ = 0;
  outLen_ = 0;
  overflow_ = false;
  reconnect_ = false;
  pingSent_ = false;
  awaitingWelcome_ = false;
  welcomeTime_ = 0;
  lastRx_ = clock_ ? clock_() : 0;
  setState(TW_CONNECTING);
}

void TwinletCore::detach() {
  io_ = 0;
  awaitingWelcome_ = false;
  setState(TW_OFFLINE);
}

void TwinletCore::setState(uint8_t s) {
  if (s == state_) return;
  state_ = s;
  if (onState_) onState_((TwState)s);
}

TwMetric* TwinletCore::findMetric(const char* key) {
  for (uint8_t i = 0; i < nMetrics_; i++)
    if (strcmp(metrics_[i].key, key) == 0) return &metrics_[i];
  return 0;
}

TwMetric* TwinletCore::stage(const char* key, uint8_t kind) {
  TwMetric* m = findMetric(key);
  if (!m) {
    // Not declared: report it anyway (the host adds it to the device's metrics) if there is room.
    if (!metric(key, "", (TwKind)kind)) return 0;
    m = findMetric(key);
  }
  m->staged = 1;
  return m;
}

void TwinletCore::set(const char* key, double v) {
  TwMetric* m = stage(key, TW_NUMBER);
  if (m) {
    m->v.num = v;
    m->kind = TW_NUMBER;
  }
}

void TwinletCore::set(const char* key, bool v) {
  TwMetric* m = stage(key, TW_BOOL);
  if (m) {
    m->v.b = v;
    m->kind = TW_BOOL;
  }
}

void TwinletCore::set(const char* key, const char* v) {
  TwMetric* m = stage(key, TW_STRING);
  if (m) {
    m->v.str = v ? v : "";
    m->kind = TW_STRING;
  }
}

// --- writer ---

void TwinletCore::outFlush() {
  if (outLen_ && io_) io_->write((const uint8_t*)out_, outLen_);
  outLen_ = 0;
}

void TwinletCore::out(char c) {
  if (outLen_ >= sizeof(out_)) outFlush();
  out_[outLen_++] = c;
}

void TwinletCore::outs(const char* s) {
  while (*s) out(*s++);
}

void TwinletCore::outStr(const char* s) {
  static const char hx[] = "0123456789abcdef";
  out('"');
  for (; s && *s; s++) {
    char c = *s;
    if (c == '"' || c == '\\') {
      out('\\');
      out(c);
    } else if ((uint8_t)c < 0x20) {
      outs("\\u00");
      out(hx[(c >> 4) & 0xF]);
      out(hx[c & 0xF]);
    } else {
      out(c);
    }
  }
  out('"');
}

void TwinletCore::outNum(double v) {
  char b[32];
  size_t n = tw_fmt_num(v, b);
  for (size_t i = 0; i < n; i++) out(b[i]);
}

void TwinletCore::outU64(uint64_t v) {
  char b[21];
  size_t n = tw_fmt_u64(v, b);
  for (size_t i = 0; i < n; i++) out(b[i]);
}

void TwinletCore::begin(const char* type) {
  outs("{\"t\":\"");
  outs(type);
  out('"');
}

void TwinletCore::field(const char* name) {
  outs(",\"");
  outs(name);
  outs("\":");
}

void TwinletCore::end() {
  out('}');
  out('\n');
  outFlush();
}

// --- session ---

void TwinletCore::loop() {
  if (!io_ || busy_) return;  // busy_: a handler called loop() from inside a command
  busy_ = true;
  int c;
  uint16_t budget = 2 * TW_LINE_MAX;  // bounded work per call, so loop() never stalls the sketch
  while (budget-- && io_ && (c = io_->read()) >= 0) {
    if (c == '\n') {
      if (!overflow_ && lineLen_) handleLine(lineLen_);
      lineLen_ = 0;
      overflow_ = false;
    } else if (c == '\r') {
      // Tolerated before the newline.
    } else if (lineLen_ < TW_LINE_MAX - 1) {
      line_[lineLen_++] = (char)c;
    } else {
      overflow_ = true;  // Longer than max_line: dropped, as the protocol says.
    }
  }
  if (io_ && clock_) {
    uint32_t now = clock_();
    if (state_ >= TW_PENDING && !pingSent_ && now - lastRx_ >= TW_HEARTBEAT_MS) {
      pingSent_ = true;
      begin("ping");
      end();
    }
    if (!serial_ && now - lastRx_ >= TW_SILENCE_MS) reconnect_ = true;
  }
  busy_ = false;
}

void TwinletCore::handleLine(uint16_t len) {
  line_[len] = 0;
  uint16_t i = tw_ws(line_, 0, len);
  if (i >= len || line_[i] != '{') return;  // Not TLP (noise): ignore.
  uint16_t vs, ve;
  if (!tw_json_find(line_, len, "t", &vs, &ve) || line_[vs] != '"') return;
  lastRx_ = clock_ ? clock_() : 0;
  pingSent_ = false;
  const char* s = line_;

  if (tw_is(s, vs, ve, "challenge")) {
#if TW_WITH_AUTH
    nonce_[0] = 0;
    uint16_t a, b;
    if (tw_json_find(s, len, "nonce", &a, &b)) tw_str(s, a, b, nonce_, sizeof(nonce_));
    cn_[0] = 0;
    if (key_ && !serial_) {
      static const char hx[] = "0123456789abcdef";
      uint32_t r = 0;
      for (int k = 0; k < 32; k++) {
        if (k % 8 == 0) r = rand_ ? rand_() : (uint32_t)(clock_ ? clock_() : 0) * 2654435761u + (uint32_t)k;
        cn_[k] = hx[r & 0xF];
        r >>= 4;
      }
      cn_[32] = 0;
    }
#endif
    sendHello();
    awaitingWelcome_ = true;
    welcomeTime_ = 0;
    setState(TW_CONNECTING);
  } else if (tw_is(s, vs, ve, "welcome")) {
    if (!awaitingWelcome_ && state_ < TW_PENDING) return;
    uint16_t a, b;
#if TW_WITH_AUTH
    if (awaitingWelcome_ && key_ && cn_[0] && tw_json_find(s, len, "mac", &a, &b)) {
      char got[65], want[65];
      tw_str(s, a, b, got, sizeof(got));
      const char* parts[4] = {cn_, ":", nonce_, ":host"};
      tw_hmac_hex(key_, 32, parts, 4, want);
      uint8_t diff = 0;
      for (int k = 0; k < 64; k++) diff |= (uint8_t)(got[k] ^ want[k]);
      if (diff || got[64] != 0) {
        // Not our host: refuse to be commanded by it.
        outs("{\"t\":\"bye\",\"reason\":\"auth\"}\n");
        outFlush();
        awaitingWelcome_ = false;
        reconnect_ = true;
        setState(TW_CONNECTING);
        return;
      }
    }
#endif
    if (tw_json_find(s, len, "key", &a, &b) && onKey_) {
      uint8_t k[32];
      if (s[a] == '"' && tw_b64url_decode(s + a + 1, (size_t)(b - a - 2), k, sizeof(k)) == 32) onKey_(k);
    }
    double d;
    if (tw_json_find(s, len, "interval_ms", &a, &b) && tw_num(s, a, b, &d) && d >= 100) interval_ = (uint32_t)d;
    uint64_t t;
    if (tw_json_find(s, len, "time", &a, &b) && tw_u64(s, a, b, &t)) {
      welcomeTime_ = t;
      welcomeAt_ = lastRx_;
    }
    bool approved = tw_json_find(s, len, "state", &a, &b) && tw_is(s, a, b, "approved");
    if (awaitingWelcome_) {
      dueNow_ = true;  // First telemetry right away.
      lastDue_ = lastRx_;
      awaitingWelcome_ = false;
    }
    setState(approved ? TW_ONLINE : TW_PENDING);
  } else if (tw_is(s, vs, ve, "cmd")) {
    if (state_ == TW_ONLINE) runCommand(len);
  } else if (tw_is(s, vs, ve, "cfg")) {
    if (state_ < TW_PENDING) return;
    uint16_t a, b;
    char id[25];
    if (!tw_json_find(s, len, "id", &a, &b) || !tw_str(s, a, b, id, sizeof(id))) return;
    double d;
    if (tw_json_find(s, len, "interval_ms", &a, &b) && tw_num(s, a, b, &d) && d >= 100) {
      interval_ = (uint32_t)d;
      lastDue_ = lastRx_;
    }
    ack(id, true, 0, 0);
  } else if (tw_is(s, vs, ve, "ping")) {
    begin("pong");
    end();
  } else if (tw_is(s, vs, ve, "bye")) {
    awaitingWelcome_ = false;
    setState(TW_CONNECTING);
    if (!serial_) reconnect_ = true;
  }
  // Anything else (pong, unknown types) is ignored.
}

void TwinletCore::sendHello() {
  begin("hello");
  outs(",\"v\":1");
  field("uid");
  outStr(uid_);
  if (deviceId_ && *deviceId_) {
    field("id");
    outStr(deviceId_);
  }
  field("fw");
  outs("{\"name\":");
  outStr(fwName_);
  outs(",\"ver\":");
  outStr(fwVer_);
  if (fwBuild_ && *fwBuild_) {
    outs(",\"build\":");
    outStr(fwBuild_);
  }
  out('}');
  if (board_ && *board_) {
    field("board");
    outStr(board_);
  }
#if TW_WITH_AUTH
  if (key_ && !serial_ && nonce_[0]) {
    char mac[65];
    const char* parts[3] = {nonce_, ":", uid_};
    tw_hmac_hex(key_, 32, parts, 3, mac);
    field("mac");
    outStr(mac);
    field("cn");
    outStr(cn_);
  }
#endif
  field("metrics");
  out('[');
  for (uint8_t i = 0; i < nMetrics_; i++) {
    if (i) out(',');
    outs("{\"k\":");
    outStr(metrics_[i].key);
    if (metrics_[i].unit && *metrics_[i].unit) {
      outs(",\"u\":");
      outStr(metrics_[i].unit);
    }
    outs(",\"kind\":");
    outStr(metrics_[i].kind == TW_BOOL ? "boolean" : metrics_[i].kind == TW_STRING ? "string" : "number");
    out('}');
  }
  out(']');
  field("cmds");
  out('[');
  for (uint8_t i = 0; i < nCmds_; i++) {
    if (i) out(',');
    outs("{\"n\":");
    outStr(cmds_[i].name);
    const char* p = cmds_[i].args;
    if (p && *p) {
      // "on:bool,ms:int" -> "args":{"on":"bool","ms":"int"}
      outs(",\"args\":{");
      bool first = true;
      while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        if (!first) out(',');
        first = false;
        out('"');
        while (*p && *p != ':' && *p != ',' && *p != ' ') out(*p++);
        outs("\":\"");
        if (*p == ':') {
          p++;
          while (*p && *p != ',' && *p != ' ') out(*p++);
        } else {
          outs("string");
        }
        out('"');
      }
      out('}');
    }
    out('}');
  }
  out(']');
  field("max_line");
  outNum(TW_LINE_MAX - 1);
  end();
}

void TwinletCore::ack(const char* id, bool ok, const char* err, const char* fields) {
  begin("ack");
  field("id");
  outStr(id);
  outs(ok ? ",\"ok\":true" : ",\"ok\":false");
  if (ok && fields && *fields) {
    field("result");
    out('{');
    outs(fields);
    out('}');
  }
  if (!ok) {
    field("err");
    outStr(err && *err ? err : "failed");
  }
  end();
}

// Check one argument's JSON value against a declared type name.
static bool tw_type_ok(const char* s, uint16_t a, uint16_t b, const char* type, size_t tl) {
  double d;
  if (tl == 4 && memcmp(type, "bool", 4) == 0)
    return (b - a == 4 && memcmp(s + a, "true", 4) == 0) || (b - a == 5 && memcmp(s + a, "false", 5) == 0);
  if (tl == 3 && memcmp(type, "int", 3) == 0) return tw_is_int(s, a, b);
  if (tl == 6 && memcmp(type, "number", 6) == 0) return tw_num(s, a, b, &d);
  return s[a] == '"';  // string (and anything unknown is treated as string)
}

void TwinletCore::runCommand(uint16_t len) {
  const char* s = line_;
  uint16_t a, b;
  char id[25];
  if (!tw_json_find(s, len, "id", &a, &b) || !tw_str(s, a, b, id, sizeof(id)) || !id[0]) return;
  if (!tw_json_find(s, len, "name", &a, &b)) return;
  TwCommand* cmd = 0;
  for (uint8_t i = 0; i < nCmds_; i++)
    if (tw_is(s, a, b, cmds_[i].name)) cmd = &cmds_[i];
  if (!cmd) {
    ack(id, false, "unknown command", 0);
    return;
  }
  uint16_t as = 0, ae = 0;
  bool hasArgs = tw_json_find(s, len, "args", &as, &ae) && s[as] == '{';
  // Check the declared arguments before the handler sees them.
  const char* p = cmd->args;
  while (p && *p) {
    while (*p == ' ' || *p == ',') p++;
    if (!*p) break;
    const char* nm = p;
    while (*p && *p != ':' && *p != ',' && *p != ' ') p++;
    size_t nl = (size_t)(p - nm);
    const char* ty = "string";
    size_t tl = 6;
    if (*p == ':') {
      ty = ++p;
      while (*p && *p != ',' && *p != ' ') p++;
      tl = (size_t)(p - ty);
    }
    char name[25];
    if (nl >= sizeof(name)) nl = sizeof(name) - 1;
    memcpy(name, nm, nl);
    name[nl] = 0;
    uint16_t va, vb;
    char why[64];
    if (!hasArgs || !tw_json_find(s + as, (uint16_t)(ae - as), name, &va, &vb)) {
      strcpy(why, "missing argument ");
      strncat(why, name, sizeof(why) - strlen(why) - 1);
      ack(id, false, why, 0);
      return;
    }
    if (!tw_type_ok(s + as, va, vb, ty, tl)) {
      strcpy(why, "argument ");
      strncat(why, name, 24);
      strcat(why, " must be ");
      strncat(why, ty, tl < 8 ? tl : 8);
      ack(id, false, why, 0);
      return;
    }
  }
  char rbuf[TW_REPLY_MAX];
  TwinletReply reply(rbuf, sizeof(rbuf));
  TwinletArgs args(hasArgs ? s + as : "{}", hasArgs ? (uint16_t)(ae - as) : 2);
  if (cmd->fn) cmd->fn(args, reply);
  if (!io_) return;  // The handler closed the link.
  ack(id, !reply.failed(), reply.failed() ? reply.fields() : 0, reply.failed() ? 0 : reply.fields());
}

bool TwinletCore::due() {
  if (state_ < TW_PENDING || !clock_) return false;
  uint32_t now = clock_();
  if (dueNow_) {
    dueNow_ = false;
    lastDue_ = now;
    return true;
  }
  if (now - lastDue_ >= interval_) {
    lastDue_ += interval_;
    if (now - lastDue_ >= interval_) lastDue_ = now;  // Far behind (long blocking code): do not burst.
    return true;
  }
  return false;
}

void TwinletCore::send() {
  uint8_t count = 0;
  for (uint8_t i = 0; i < nMetrics_; i++) {
    TwMetric& m = metrics_[i];
    if (m.staged && !(m.kind == TW_NUMBER && m.v.num != m.v.num)) count++;
  }
  if (state_ < TW_PENDING || !io_ || count == 0) {
    for (uint8_t i = 0; i < nMetrics_; i++) metrics_[i].staged = 0;
    return;
  }
  begin("tel");
  if (welcomeTime_ && clock_) {
    field("ts");
    outU64(welcomeTime_ + (uint32_t)(clock_() - welcomeAt_));
  }
  field("m");
  out('{');
  bool first = true;
  for (uint8_t i = 0; i < nMetrics_; i++) {
    TwMetric& m = metrics_[i];
    if (!m.staged) continue;
    m.staged = 0;
    if (m.kind == TW_NUMBER && m.v.num != m.v.num) continue;  // NaN: a sensor read failed; skip it.
    if (!first) out(',');
    first = false;
    outStr(m.key);
    out(':');
    if (m.kind == TW_BOOL) {
      outs(m.v.b ? "true" : "false");
    } else if (m.kind == TW_STRING) {
      outStr(m.v.str);
    } else {
      outNum(m.v.num);
    }
  }
  out('}');
  end();
}

void TwinletCore::log(TwLevel level, const char* msg) {
  if (state_ < TW_PENDING || !io_) return;
  static const char* const names[] = {"debug", "info", "warn", "error"};
  begin("log");
  field("lvl");
  outStr(names[level & 3]);
  field("msg");
  // At most 500 characters, as the protocol allows.
  char part[64];
  size_t n = msg ? strlen(msg) : 0;
  if (n > 500) n = 500;
  out('"');
  for (size_t i = 0; i < n;) {
    size_t k = n - i < sizeof(part) - 1 ? n - i : sizeof(part) - 1;
    memcpy(part, msg + i, k);
    part[k] = 0;
    // Reuse the escaping of outStr without its quotes.
    for (size_t j = 0; j < k; j++) {
      char c = part[j];
      if (c == '"' || c == '\\') {
        out('\\');
        out(c);
      } else if ((uint8_t)c < 0x20) {
        out(' ');
      } else {
        out(c);
      }
    }
    i += k;
  }
  out('"');
  end();
}

void TwinletCore::bye(const char* reason) {
  if (!io_) return;
  begin("bye");
  field("reason");
  outStr(reason);
  end();
}
