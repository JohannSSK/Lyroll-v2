#include "remote/viewer_proto.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- SHA-1 (RFC 3174) ---- */

static uint32_t rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

void viewer_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};

  /* Message, one 0x80 byte, zero padding, then the bit length in 8 bytes. */
  const size_t padded = (len + 9 + 63) / 64 * 64;
  uint8_t *m = calloc(padded, 1);
  if (!m) {
    memset(out, 0, 20);
    return;
  }
  memcpy(m, data, len);
  m[len] = 0x80;
  const uint64_t bits = (uint64_t)len * 8;
  for (int i = 0; i < 8; i++) {
    m[padded - 1 - i] = (uint8_t)(bits >> (8 * i));
  }

  for (size_t off = 0; off < padded; off += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
      const uint8_t *p = m + off + 4 * i;
      w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
             ((uint32_t)p[2] << 8) | p[3];
    }
    for (int i = 16; i < 80; i++) {
      w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }
      const uint32_t t = rol32(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rol32(b, 30);
      b = a;
      a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  free(m);

  for (int i = 0; i < 5; i++) {
    out[4 * i] = (uint8_t)(h[i] >> 24);
    out[4 * i + 1] = (uint8_t)(h[i] >> 16);
    out[4 * i + 2] = (uint8_t)(h[i] >> 8);
    out[4 * i + 3] = (uint8_t)h[i];
  }
}

/* ---- base64 ---- */

size_t viewer_base64_encode(const uint8_t *in, size_t len, char *out,
                            size_t cap) {
  static const char tbl[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const size_t need = (len + 2) / 3 * 4;
  if (cap < need + 1) {
    return 0;
  }
  size_t o = 0;
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t b0 = in[i];
    const uint32_t b1 = i + 1 < len ? in[i + 1] : 0;
    const uint32_t b2 = i + 2 < len ? in[i + 2] : 0;
    const uint32_t v = (b0 << 16) | (b1 << 8) | b2;
    out[o++] = tbl[(v >> 18) & 63];
    out[o++] = tbl[(v >> 12) & 63];
    out[o++] = i + 1 < len ? tbl[(v >> 6) & 63] : '=';
    out[o++] = i + 2 < len ? tbl[v & 63] : '=';
  }
  out[o] = '\0';
  return o;
}

bool viewer_ws_accept_key(const char *client_key, char out[29]) {
  static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  const size_t klen = strlen(client_key);
  if (klen == 0 || klen > 64) {
    return false;
  }
  char joined[128];
  const int n = snprintf(joined, sizeof joined, "%s%s", client_key, guid);
  if (n < 0 || (size_t)n >= sizeof joined) {
    return false;
  }
  uint8_t digest[20];
  viewer_sha1((const uint8_t *)joined, (size_t)n, digest);
  return viewer_base64_encode(digest, sizeof digest, out, 29) == 28;
}

/* ---- frames ---- */

ViewerFrameStatus viewer_frame_decode(const uint8_t *buf, size_t len,
                                      ViewerFrame *out, size_t *consumed) {
  if (len < 2) {
    return VIEWER_FRAME_NEED_MORE;
  }
  const uint8_t b0 = buf[0];
  const uint8_t b1 = buf[1];
  if ((b0 & 0x80) == 0 || (b0 & 0x70) != 0) {
    return VIEWER_FRAME_ERROR; /* fragmented, or reserved bits set */
  }
  const uint8_t opcode = b0 & 0x0F;
  if (opcode != VIEWER_OP_TEXT && opcode != VIEWER_OP_BINARY &&
      opcode != VIEWER_OP_CLOSE && opcode != VIEWER_OP_PING &&
      opcode != VIEWER_OP_PONG) {
    return VIEWER_FRAME_ERROR;
  }
  const bool masked = (b1 & 0x80) != 0;
  uint64_t plen = b1 & 0x7F;
  size_t pos = 2;
  if (plen == 126) {
    if (len < 4) {
      return VIEWER_FRAME_NEED_MORE;
    }
    plen = ((uint64_t)buf[2] << 8) | buf[3];
    pos = 4;
  } else if (plen == 127) {
    if (len < 10) {
      return VIEWER_FRAME_NEED_MORE;
    }
    plen = 0;
    for (int i = 0; i < 8; i++) {
      plen = (plen << 8) | buf[2 + i];
    }
    if (plen >> 63) {
      return VIEWER_FRAME_ERROR;
    }
    pos = 10;
  }
  if (plen > VIEWER_MAX_FRAME) {
    return VIEWER_FRAME_ERROR;
  }
  /* Control frames may not be fragmented and carry at most 125 bytes. */
  if (opcode >= 8 && plen > 125) {
    return VIEWER_FRAME_ERROR;
  }
  const size_t mask_len = masked ? 4 : 0;
  if (len < pos + mask_len + plen) {
    return VIEWER_FRAME_NEED_MORE;
  }
  const uint8_t *mask = buf + pos;
  pos += mask_len;

  char *payload = malloc(plen + 1);
  if (!payload) {
    return VIEWER_FRAME_ERROR;
  }
  for (uint64_t i = 0; i < plen; i++) {
    payload[i] = (char)(buf[pos + i] ^ (masked ? mask[i % 4] : 0));
  }
  payload[plen] = '\0';

  out->opcode = opcode;
  out->masked = masked;
  out->payload = payload;
  out->payload_len = (size_t)plen;
  *consumed = pos + (size_t)plen;
  return VIEWER_FRAME_OK;
}

void viewer_frame_free(ViewerFrame *f) {
  if (f) {
    free(f->payload);
    f->payload = NULL;
    f->payload_len = 0;
  }
}

uint8_t *viewer_frame_encode(uint8_t opcode, const char *payload,
                             size_t payload_len, size_t *out_len) {
  if (payload_len > VIEWER_MAX_FRAME) {
    return NULL;
  }
  size_t header = 2;
  if (payload_len >= 65536) {
    header = 10;
  } else if (payload_len >= 126) {
    header = 4;
  }
  uint8_t *f = malloc(header + payload_len);
  if (!f) {
    return NULL;
  }
  f[0] = (uint8_t)(0x80 | (opcode & 0x0F));
  if (header == 2) {
    f[1] = (uint8_t)payload_len;
  } else if (header == 4) {
    f[1] = 126;
    f[2] = (uint8_t)(payload_len >> 8);
    f[3] = (uint8_t)payload_len;
  } else {
    f[1] = 127;
    for (int i = 0; i < 8; i++) {
      f[2 + i] = (uint8_t)((uint64_t)payload_len >> (8 * (7 - i)));
    }
  }
  if (payload_len > 0) {
    memcpy(f + header, payload, payload_len);
  }
  *out_len = header + payload_len;
  return f;
}

/* ---- JSON reading (top level only) ---- */

static bool json_is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static const char *json_ws(const char *p) {
  while (json_is_ws(*p)) {
    p++;
  }
  return p;
}

/* p points at an opening quote. Returns the position after the closing quote,
 * or NULL if the string is unterminated. */
static const char *json_skip_string(const char *p) {
  p++;
  while (*p) {
    if (*p == '\\') {
      if (!p[1]) {
        return NULL;
      }
      p += 2;
      continue;
    }
    if (*p == '"') {
      return p + 1;
    }
    p++;
  }
  return NULL;
}

/* Skips one value starting at p (no leading whitespace). Returns the position
 * after it, or NULL if malformed. */
static const char *json_skip_value(const char *p) {
  if (*p == '"') {
    return json_skip_string(p);
  }
  if (*p == '{' || *p == '[') {
    int depth = 0;
    while (*p) {
      if (*p == '"') {
        p = json_skip_string(p);
        if (!p) {
          return NULL;
        }
        continue;
      }
      if (*p == '{' || *p == '[') {
        depth++;
      } else if (*p == '}' || *p == ']') {
        depth--;
        if (depth == 0) {
          return p + 1;
        }
      }
      p++;
    }
    return NULL;
  }
  const char *start = p;
  while (*p && *p != ',' && *p != '}' && *p != ']' && !json_is_ws(*p)) {
    p++;
  }
  return p == start ? NULL : p;
}

/* Finds a top-level key. Returns the start of its value and sets *value_end to
 * the position after the value. NULL if absent or the object is malformed. */
static const char *json_find_top(const char *json, const char *key,
                                 const char **value_end) {
  const char *p = json_ws(json);
  if (*p != '{') {
    return NULL;
  }
  p = json_ws(p + 1);
  if (*p == '}') {
    return NULL;
  }
  const size_t klen_want = strlen(key);
  for (;;) {
    if (*p != '"') {
      return NULL;
    }
    const char *key_begin = p + 1;
    const char *after_key = json_skip_string(p);
    if (!after_key) {
      return NULL;
    }
    const size_t klen = (size_t)(after_key - 1 - key_begin);
    p = json_ws(after_key);
    if (*p != ':') {
      return NULL;
    }
    p = json_ws(p + 1);
    const char *value_begin = p;
    const char *after_value = json_skip_value(p);
    if (!after_value) {
      return NULL;
    }
    if (klen == klen_want && memcmp(key_begin, key, klen) == 0) {
      *value_end = after_value;
      return value_begin;
    }
    p = json_ws(after_value);
    if (*p == ',') {
      p = json_ws(p + 1);
      continue;
    }
    return NULL;
  }
}

/* Appends one code point as UTF-8. Returns false if it does not fit. */
static bool put_utf8(char *out, size_t cap, size_t *n, uint32_t cp) {
  char tmp[4];
  size_t len;
  if (cp < 0x80) {
    tmp[0] = (char)cp;
    len = 1;
  } else if (cp < 0x800) {
    tmp[0] = (char)(0xC0 | (cp >> 6));
    tmp[1] = (char)(0x80 | (cp & 0x3F));
    len = 2;
  } else if (cp < 0x10000) {
    tmp[0] = (char)(0xE0 | (cp >> 12));
    tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    tmp[2] = (char)(0x80 | (cp & 0x3F));
    len = 3;
  } else {
    tmp[0] = (char)(0xF0 | (cp >> 18));
    tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    tmp[3] = (char)(0x80 | (cp & 0x3F));
    len = 4;
  }
  if (*n + len + 1 > cap) {
    return false;
  }
  memcpy(out + *n, tmp, len);
  *n += len;
  return true;
}

static bool hex4(const char *p, uint32_t *v) {
  uint32_t r = 0;
  for (int i = 0; i < 4; i++) {
    const char c = p[i];
    uint32_t d;
    if (c >= '0' && c <= '9') {
      d = (uint32_t)(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      d = (uint32_t)(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      d = (uint32_t)(c - 'A' + 10);
    } else {
      return false;
    }
    r = (r << 4) | d;
  }
  *v = r;
  return true;
}

bool viewer_json_get_string(const char *json, const char *key, char *out,
                            size_t cap) {
  if (cap == 0) {
    return false;
  }
  const char *value_end;
  const char *v = json_find_top(json, key, &value_end);
  if (!v || *v != '"') {
    return false;
  }
  const char *end = value_end - 1; /* closing quote */
  size_t n = 0;
  const char *p = v + 1;
  while (p < end) {
    if (*p != '\\') {
      if (n + 2 > cap) {
        return false;
      }
      out[n++] = *p++;
      continue;
    }
    const char e = p[1];
    p += 2;
    switch (e) {
      case '"': case '\\': case '/':
        if (n + 2 > cap) return false;
        out[n++] = e;
        break;
      case 'b': case 'f': case 'n': case 'r': case 't': {
        const char c = e == 'b' ? '\b' : e == 'f' ? '\f' : e == 'n' ? '\n'
                       : e == 'r' ? '\r' : '\t';
        if (n + 2 > cap) return false;
        out[n++] = c;
        break;
      }
      case 'u': {
        uint32_t cp;
        if (p + 4 > end || !hex4(p, &cp)) return false;
        p += 4;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          uint32_t lo;
          if (p + 6 > end || p[0] != '\\' || p[1] != 'u' ||
              !hex4(p + 2, &lo) || lo < 0xDC00 || lo > 0xDFFF) {
            return false;
          }
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          p += 6;
        }
        if (!put_utf8(out, cap, &n, cp)) return false;
        break;
      }
      default:
        return false;
    }
  }
  out[n] = '\0';
  return true;
}

bool viewer_json_get_int(const char *json, const char *key, int64_t *out) {
  const char *value_end;
  const char *v = json_find_top(json, key, &value_end);
  if (!v) {
    return false;
  }
  const size_t len = (size_t)(value_end - v);
  if (len == 0 || len > 20) {
    return false;
  }
  char buf[24];
  memcpy(buf, v, len);
  buf[len] = '\0';
  char *endp = NULL;
  const long long x = strtoll(buf, &endp, 10);
  if (endp != buf + len) {
    return false; /* not an integer: fractions and strings are rejected */
  }
  *out = (int64_t)x;
  return true;
}

bool viewer_json_get_bool(const char *json, const char *key, bool *out) {
  const char *value_end;
  const char *v = json_find_top(json, key, &value_end);
  if (!v) {
    return false;
  }
  const size_t len = (size_t)(value_end - v);
  if (len == 4 && memcmp(v, "true", 4) == 0) {
    *out = true;
    return true;
  }
  if (len == 5 && memcmp(v, "false", 5) == 0) {
    *out = false;
    return true;
  }
  return false;
}

/* ---- building messages ---- */

typedef struct {
  char *s;
  size_t len;
  size_t cap;
  bool oom;
} Buf;

static void buf_put(Buf *b, const char *s, size_t n) {
  if (b->oom) {
    return;
  }
  if (b->len + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 256;
    while (cap < b->len + n + 1) {
      cap *= 2;
    }
    char *grown = realloc(b->s, cap);
    if (!grown) {
      b->oom = true;
      return;
    }
    b->s = grown;
    b->cap = cap;
  }
  memcpy(b->s + b->len, s, n);
  b->len += n;
  b->s[b->len] = '\0';
}

static void buf_str(Buf *b, const char *s) { buf_put(b, s, strlen(s)); }

static void buf_printf(Buf *b, const char *fmt, ...) {
  char tmp[128];
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
  va_end(ap);
  if (n < 0 || (size_t)n >= sizeof tmp) {
    b->oom = true;
    return;
  }
  buf_put(b, tmp, (size_t)n);
}

/* Milli-precision decimal with a dot, whatever the process locale says. */
static void buf_rate(Buf *b, double v) {
  if (!(v >= 0.0) || v > 1000.0) {
    v = 1.0; /* out of any sane range: report normal speed */
  }
  const long long milli = (long long)(v * 1000.0 + 0.5); /* v >= 0 */
  buf_printf(b, "%lld.%03lld", milli / 1000, milli % 1000);
}

static void buf_json_string(Buf *b, const char *s) {
  buf_put(b, "\"", 1);
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    switch (*p) {
      case '"': buf_str(b, "\\\""); break;
      case '\\': buf_str(b, "\\\\"); break;
      case '\n': buf_str(b, "\\n"); break;
      case '\r': buf_str(b, "\\r"); break;
      case '\t': buf_str(b, "\\t"); break;
      default:
        if (*p < 0x20) {
          buf_printf(b, "\\u%04x", *p);
        } else {
          buf_put(b, (const char *)p, 1);
        }
    }
  }
  buf_put(b, "\"", 1);
}

static char *buf_take(Buf *b) {
  if (b->oom) {
    free(b->s);
    return NULL;
  }
  if (!b->s) {
    b->s = malloc(1);
    if (!b->s) return NULL;
    b->s[0] = '\0';
  }
  return b->s;
}

char *viewer_msg_welcome(const char *pc_name) {
  Buf b = {0};
  buf_str(&b, "{\"type\":\"welcome\",\"version\":1,\"pc\":");
  buf_json_string(&b, pc_name);
  buf_str(&b, "}");
  return buf_take(&b);
}

char *viewer_msg_error(const char *code, const char *message) {
  Buf b = {0};
  buf_str(&b, "{\"type\":\"error\",\"code\":");
  buf_json_string(&b, code);
  buf_str(&b, ",\"message\":");
  buf_json_string(&b, message);
  buf_str(&b, "}");
  return buf_take(&b);
}

char *viewer_msg_pong(void) {
  Buf b = {0};
  buf_str(&b, "{\"type\":\"pong\"}");
  return buf_take(&b);
}

char *viewer_msg_playhead(int64_t t_ms, bool playing, double rate,
                          uint64_t seq) {
  Buf b = {0};
  buf_str(&b, "{\"type\":\"playhead\",\"t\":");
  buf_printf(&b, "%lld", (long long)t_ms);
  buf_str(&b, playing ? ",\"playing\":true,\"rate\":" : ",\"playing\":false,\"rate\":");
  buf_rate(&b, rate);
  buf_printf(&b, ",\"seq\":%llu}", (unsigned long long)seq);
  return buf_take(&b);
}

char *viewer_msg_song(const char *id, const char *title,
                      const ViewerLetter *letters, size_t n_letters) {
  Buf b = {0};
  buf_str(&b, "{\"type\":\"song\",\"id\":");
  buf_json_string(&b, id);
  buf_str(&b, ",\"title\":");
  buf_json_string(&b, title);
  buf_str(&b, ",\"letters\":[");
  for (size_t i = 0; i < n_letters; i++) {
    if (i) {
      buf_str(&b, ",");
    }
    buf_printf(&b, "{\"i\":%lld,\"cp\":%u,\"t\":%lld}",
               (long long)letters[i].idx, (unsigned)letters[i].cp,
               (long long)letters[i].t_ms);
  }
  buf_str(&b, "]}");
  return buf_take(&b);
}
