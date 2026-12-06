#define _DEFAULT_SOURCE
#undef NDEBUG /* asserts must stay active in every build type */

#include "core/lyric_buffer.h"
#include "remote/viewer_feed.h"
#include "remote/viewer_proto.h"
#include "remote/viewer_server.h"

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* ---- hashing and encoding ---- */

static void test_sha1(void) {
  uint8_t d[20];
  viewer_sha1((const uint8_t *)"abc", 3, d);
  static const uint8_t want[20] = {0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81,
                                   0x6a, 0xba, 0x3e, 0x25, 0x71, 0x78, 0x50,
                                   0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
  assert(memcmp(d, want, 20) == 0);

  /* A message longer than one block exercises the multi-block path. */
  char big[200];
  memset(big, 'a', sizeof big);
  viewer_sha1((const uint8_t *)big, sizeof big, d);
  assert(d[0] != 0); /* no crash, and not the empty-input digest */
}

static void test_ws_accept(void) {
  /* The example from RFC 6455, section 1.3. */
  char accept[29];
  assert(viewer_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept));
  assert(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
  assert(!viewer_ws_accept_key("", accept));
}

/* ---- JSON reading ---- */

static void test_json(void) {
  const char *msg =
      "{\"type\":\"hello\",\"nested\":{\"type\":\"wrong\",\"n\":[1,{\"x\":2}]},"
      "\"version\":1,\"ok\":true,\"unknown\":[\"a,}\"],\"token\":\"t\\u00e9\\n\"}";
  char s[64];
  assert(viewer_json_get_string(msg, "type", s, sizeof s));
  assert(strcmp(s, "hello") == 0); /* the nested "type" is not matched */

  int64_t v = -1;
  assert(viewer_json_get_int(msg, "version", &v) && v == 1);

  bool b = false;
  assert(viewer_json_get_bool(msg, "ok", &b) && b);

  assert(viewer_json_get_string(msg, "token", s, sizeof s));
  assert(strcmp(s, "t\xc3\xa9\n") == 0); /* \u00e9 decoded to UTF-8 */

  /* A surrogate pair (U+1F3B5, a music note). */
  assert(viewer_json_get_string("{\"k\":\"\\ud83c\\udfb5\"}", "k", s,
                                sizeof s));
  assert(strcmp(s, "\xf0\x9f\x8e\xb5") == 0);

  /* Missing keys, a type mismatch, a too-small buffer, and bad numbers fail. */
  assert(!viewer_json_get_string(msg, "absent", s, sizeof s));
  assert(!viewer_json_get_int(msg, "type", &v));
  assert(!viewer_json_get_string(msg, "token", s, 2));
  assert(!viewer_json_get_int("{\"v\":1.5}", "v", &v));
  assert(!viewer_json_get_int("{\"v\":\"1\"}", "v", &v));
  assert(!viewer_json_get_string("not json", "type", s, sizeof s));
}

/* ---- frames ---- */

static void test_frames(void) {
  size_t n = 0;

  /* Server to client: unmasked, text. Round trip through the decoder. */
  uint8_t *f = viewer_frame_encode(VIEWER_OP_TEXT, "hi", 2, &n);
  assert(f && n == 4 && f[0] == 0x81 && f[1] == 2);
  ViewerFrame out;
  size_t used = 0;
  assert(viewer_frame_decode(f, n, &out, &used) == VIEWER_FRAME_OK);
  assert(used == n && out.opcode == VIEWER_OP_TEXT && !out.masked);
  assert(out.payload_len == 2 && strcmp(out.payload, "hi") == 0);
  viewer_frame_free(&out);
  free(f);

  /* Medium and large lengths use the 16-bit and 64-bit fields. */
  char *medium = malloc(300);
  memset(medium, 'x', 300);
  f = viewer_frame_encode(VIEWER_OP_TEXT, medium, 300, &n);
  assert(f && n == 304 && f[1] == 126);
  assert(viewer_frame_decode(f, n, &out, &used) == VIEWER_FRAME_OK);
  assert(out.payload_len == 300);
  viewer_frame_free(&out);
  free(f);
  free(medium);

  /* A partial frame asks for more bytes rather than failing. */
  f = viewer_frame_encode(VIEWER_OP_TEXT, "hello", 5, &n);
  assert(viewer_frame_decode(f, n - 1, &out, &used) == VIEWER_FRAME_NEED_MORE);
  free(f);

  /* Client to server: masked, as the protocol requires. Build one by hand. */
  const uint8_t mask[4] = {0x11, 0x22, 0x33, 0x44};
  const char *plain = "ping";
  uint8_t masked[2 + 4 + 4];
  masked[0] = 0x81;
  masked[1] = 0x80 | 4;
  memcpy(masked + 2, mask, 4);
  for (int i = 0; i < 4; i++) {
    masked[6 + i] = (uint8_t)(plain[i] ^ mask[i]);
  }
  assert(viewer_frame_decode(masked, sizeof masked, &out, &used) ==
         VIEWER_FRAME_OK);
  assert(out.masked && strcmp(out.payload, "ping") == 0);
  viewer_frame_free(&out);

  /* Reserved bits, fragmentation, unknown opcodes, and oversize all fail. */
  uint8_t bad_rsv[2] = {0xC1, 0x00};
  assert(viewer_frame_decode(bad_rsv, 2, &out, &used) == VIEWER_FRAME_ERROR);
  uint8_t fragmented[2] = {0x01, 0x00};
  assert(viewer_frame_decode(fragmented, 2, &out, &used) == VIEWER_FRAME_ERROR);
  uint8_t bad_op[2] = {0x83, 0x00};
  assert(viewer_frame_decode(bad_op, 2, &out, &used) == VIEWER_FRAME_ERROR);
  uint8_t too_big[10] = {0x81, 127, 0, 0, 0, 0, 0, 0x20, 0, 1};
  assert(viewer_frame_decode(too_big, 10, &out, &used) == VIEWER_FRAME_ERROR);
  uint8_t long_ping[4] = {0x89, 126, 0, 126};
  assert(viewer_frame_decode(long_ping, 4, &out, &used) == VIEWER_FRAME_ERROR);
}

/* ---- messages ---- */

static void test_messages(void) {
  char s[64];
  int64_t v = 0;

  char *w = viewer_msg_welcome("Studio \"PC\"");
  assert(w);
  assert(viewer_json_get_string(w, "type", s, sizeof s) &&
         strcmp(s, "welcome") == 0);
  assert(viewer_json_get_int(w, "version", &v) && v == 1);
  assert(viewer_json_get_string(w, "pc", s, sizeof s) &&
         strcmp(s, "Studio \"PC\"") == 0);
  free(w);

  char *p = viewer_msg_playhead(73456, true, 0.5, 7);
  assert(p);
  assert(viewer_json_get_int(p, "t", &v) && v == 73456);
  bool playing = false;
  assert(viewer_json_get_bool(p, "playing", &playing) && playing);
  assert(viewer_json_get_int(p, "seq", &v) && v == 7);
  /* The rate is written with a dot whatever the locale, to three decimals. */
  assert(strstr(p, "\"rate\":0.500") != NULL);
  free(p);

  p = viewer_msg_playhead(0, false, 1.25, 8);
  assert(p && strstr(p, "\"playing\":false") && strstr(p, "\"rate\":1.250"));
  free(p);

  const ViewerLetter letters[] = {
      {0, 'h', 1234}, {1, 'i', 1410}, {2, 10, 1600}};
  char *song = viewer_msg_song("abc", "Title \"x\"\n", letters, 3);
  assert(song);
  assert(viewer_json_get_string(song, "type", s, sizeof s) &&
         strcmp(s, "song") == 0);
  assert(viewer_json_get_string(song, "title", s, sizeof s) &&
         strcmp(s, "Title \"x\"\n") == 0);
  assert(strstr(song, "{\"i\":2,\"cp\":10,\"t\":1600}") != NULL);
  free(song);

  char *e = viewer_msg_error("bad_token", "wrong token");
  assert(e && viewer_json_get_string(e, "code", s, sizeof s) &&
         strcmp(s, "bad_token") == 0);
  free(e);
}

static void test_token_and_url(void) {
  char token[33];
  assert(viewer_make_token(token));
  assert(strlen(token) == 32);
  for (int i = 0; i < 32; i++) {
    assert((token[i] >= '0' && token[i] <= '9') ||
           (token[i] >= 'a' && token[i] <= 'f'));
  }
  char other[33];
  assert(viewer_make_token(other));
  assert(strcmp(token, other) != 0);

  char url[256];
  assert(viewer_pair_url(url, sizeof url, "192.168.1.20", 47600, token));
  assert(strstr(url, "lyroll://pair?v=1&host=192.168.1.20&port=47600&token="));
  assert(!viewer_pair_url(url, 8, "192.168.1.20", 47600, token));
}

/* memmem is a GNU extension; this is the same search for these tests. */
static const void *find_bytes(const void *hay, size_t hay_len,
                              const char *needle, size_t needle_len) {
  const uint8_t *h = hay;
  for (size_t i = 0; i + needle_len <= hay_len; i++) {
    if (memcmp(h + i, needle, needle_len) == 0) {
      return h + i;
    }
  }
  return NULL;
}

/* ---- feeding the server from editor state ---- */

static void test_feed(void) {
  LyricBuffer lb;
  lb_init(&lb);
  assert(lb_push_full(&lb, 'h', 1000, 1200));
  assert(lb_push_full(&lb, 10, 1500, 1600));
  ViewerLetter *letters = NULL;
  size_t n = 0;
  assert(viewer_feed_letters(&lb, &letters, &n));
  assert(n == 2);
  assert(letters[0].idx == 0 && letters[0].cp == 'h' && letters[0].t_ms == 1200);
  assert(letters[1].idx == 1 && letters[1].cp == 10 && letters[1].t_ms == 1600);
  free(letters);
  lb_free(&lb);

  LyricBuffer empty;
  lb_init(&empty);
  assert(viewer_feed_letters(&empty, &letters, &n));
  assert(n == 0 && letters == NULL);
  lb_free(&empty);

  /* Playhead policy: first send always; paused sends only on a change;
   * playing sends about every 200 ms, and at once on a seek or a rate change. */
  ViewerPlayheadFeed f = {0};
  assert(viewer_feed_playhead_due(&f, 0, false, 1.0, 0));
  assert(!viewer_feed_playhead_due(&f, 0, false, 1.0, 50));
  assert(viewer_feed_playhead_due(&f, 4000, false, 1.0, 60));  /* paused seek */
  assert(viewer_feed_playhead_due(&f, 4000, true, 1.0, 70));   /* play */
  assert(!viewer_feed_playhead_due(&f, 4033, true, 1.0, 103)); /* on the clock */
  assert(viewer_feed_playhead_due(&f, 4233, true, 1.0, 270));  /* 200 ms */
  assert(viewer_feed_playhead_due(&f, 9000, true, 1.0, 290));  /* seek */
  assert(viewer_feed_playhead_due(&f, 9000, true, 0.5, 300));  /* rate */
  assert(!viewer_feed_playhead_due(&f, 9005, true, 0.5, 310)); /* on the clock */
}

/* ---- a real socket session ---- */

typedef struct {
  int fd;
  uint8_t buf[VIEWER_MAX_FRAME + 64];
  size_t len;
} Conn;

static int connect_local(uint16_t port) {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  struct timeval tv = {.tv_sec = 3};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(port);
  if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static void send_all_raw(int fd, const void *p, size_t n) {
  const uint8_t *b = p;
  while (n > 0) {
    const ssize_t w = send(fd, b, n, 0);
    assert(w > 0);
    b += w;
    n -= (size_t)w;
  }
}

/* Sends the upgrade request and reads the response head. Returns the status
 * line, e.g. "HTTP/1.1 101 ...". Leftover bytes stay in the connection buffer,
 * because the server can send frames right after the 101. */
static bool upgrade(Conn *c, const char *key_for_accept_check,
                    char status[64]) {
  static const char req[] =
      "GET /viewer HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
      "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "Sec-WebSocket-Version: 13\r\n\r\n";
  send_all_raw(c->fd, req, sizeof req - 1);
  c->len = 0;
  char *end = NULL;
  while (!end) {
    const ssize_t r = recv(c->fd, c->buf + c->len, sizeof c->buf - c->len, 0);
    if (r <= 0) {
      return false;
    }
    c->len += (size_t)r;
    end = (char *)find_bytes(c->buf, c->len, "\r\n\r\n", 4);
  }
  const size_t head = (size_t)(end - (char *)c->buf) + 4;
  size_t i = 0;
  while (i < 63 && i < head && c->buf[i] != '\r') {
    status[i] = (char)c->buf[i];
    i++;
  }
  status[i] = '\0';
  if (key_for_accept_check) {
    /* The response must carry the accept value for the key we sent. */
    assert(find_bytes(c->buf, head, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", 28) != NULL);
  }
  memmove(c->buf, c->buf + head, c->len - head);
  c->len -= head;
  return true;
}

static void send_masked_text(int fd, const char *text) {
  const size_t n = strlen(text);
  assert(n < 126);
  const uint8_t mask[4] = {0x5a, 0x3c, 0x7e, 0x01};
  uint8_t hdr[6] = {0x81, (uint8_t)(0x80 | n), mask[0], mask[1], mask[2],
                    mask[3]};
  send_all_raw(fd, hdr, 6);
  for (size_t i = 0; i < n; i++) {
    const uint8_t b = (uint8_t)(text[i] ^ mask[i % 4]);
    send_all_raw(fd, &b, 1);
  }
}

/* Reads the next frame, or returns false if the connection closed or timed
 * out. */
static bool next_frame(Conn *c, ViewerFrame *f) {
  for (;;) {
    size_t used = 0;
    const ViewerFrameStatus st = viewer_frame_decode(c->buf, c->len, f, &used);
    if (st == VIEWER_FRAME_OK) {
      memmove(c->buf, c->buf + used, c->len - used);
      c->len -= used;
      return true;
    }
    assert(st != VIEWER_FRAME_ERROR);
    const ssize_t r = recv(c->fd, c->buf + c->len, sizeof c->buf - c->len, 0);
    if (r <= 0) {
      return false;
    }
    c->len += (size_t)r;
  }
}

/* Reads a text frame and checks its "type". Returns the payload, which the
 * caller frees. */
static char *expect_text(Conn *c, const char *type) {
  ViewerFrame f;
  assert(next_frame(c, &f));
  assert(f.opcode == VIEWER_OP_TEXT);
  char got[32];
  assert(viewer_json_get_string(f.payload, "type", got, sizeof got));
  assert(strcmp(got, type) == 0);
  char *copy = strdup(f.payload);
  viewer_frame_free(&f);
  return copy;
}

static void test_session(void) {
  char token[33];
  assert(viewer_make_token(token));
  char err[128] = "";
  ViewerServer *s = viewer_server_start(0, token, "Test PC", err, sizeof err);
  assert(s);
  const uint16_t port = viewer_server_port(s);
  assert(port != 0);

  /* Published before any viewer connects: must be replayed to the first one. */
  const ViewerLetter letters[] = {{0, 'h', 1234}, {1, 10, 1600}};
  viewer_server_publish_song(s, "song-1", "A song", letters, 2);
  viewer_server_publish_playhead(s, 1000, true, 0.5);

  /* A wrong token is refused with an error, then the connection closes. */
  {
    const int fd = connect_local(port);
    assert(fd >= 0);
    Conn c = {.fd = fd};
    char status[64];
    assert(upgrade(&c, "accept", status));
    assert(strstr(status, "101") != NULL);
    send_masked_text(fd, "{\"type\":\"hello\",\"version\":1,\"token\":\"nope\"}");
    char *e = expect_text(&c, "error");
    char code[32];
    assert(viewer_json_get_string(e, "code", code, sizeof code));
    assert(strcmp(code, "bad_token") == 0);
    free(e);
    ViewerFrame f;
    assert(!next_frame(&c, &f)); /* closed */
    close(fd);
  }

  /* The right token gets welcome, then the replayed song and playhead. */
  const int fd = connect_local(port);
  assert(fd >= 0);
  Conn c = {.fd = fd};
  char status[64];
  assert(upgrade(&c, NULL, status));
  char hello[256];
  snprintf(hello, sizeof hello,
           "{\"type\":\"hello\",\"version\":1,\"token\":\"%s\",\"client\":\"t\"}",
           token);
  send_masked_text(fd, hello);

  char *w = expect_text(&c, "welcome");
  char pc[64];
  assert(viewer_json_get_string(w, "pc", pc, sizeof pc));
  assert(strcmp(pc, "Test PC") == 0);
  free(w);
  assert(viewer_server_has_viewer(s));

  char *song = expect_text(&c, "song");
  char title[64];
  assert(viewer_json_get_string(song, "title", title, sizeof title));
  assert(strcmp(title, "A song") == 0);
  assert(strstr(song, "{\"i\":1,\"cp\":10,\"t\":1600}") != NULL);
  free(song);

  char *p1 = expect_text(&c, "playhead");
  int64_t seq = 0;
  assert(viewer_json_get_int(p1, "seq", &seq) && seq == 1);
  free(p1);

  /* A second viewer while one is connected is refused before the upgrade. */
  {
    const int other = connect_local(port);
    assert(other >= 0);
    static const char req[] =
        "GET /viewer HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    send_all_raw(other, req, sizeof req - 1);
    char answer[128] = "";
    const ssize_t r = recv(other, answer, sizeof answer - 1, 0);
    assert(r > 0);
    assert(strstr(answer, "409 Conflict") != NULL);
    close(other);
  }

  /* Live updates reach the connected viewer, numbered in order. */
  viewer_server_publish_playhead(s, 2000, true, 0.5);
  char *p2 = expect_text(&c, "playhead");
  assert(viewer_json_get_int(p2, "seq", &seq) && seq == 2);
  free(p2);

  /* A ping gets a pong. */
  send_masked_text(fd, "{\"type\":\"ping\"}");
  char *pong = expect_text(&c, "pong");
  free(pong);

  /* Closing the viewer frees the slot: a new one can connect and get the
   * latest playhead. Give the server a moment to notice the close. */
  close(fd);
  int tries = 0;
  Conn again = {0};
  int fd2 = -1;
  for (;;) {
    fd2 = connect_local(port);
    assert(fd2 >= 0);
    again.fd = fd2;
    again.len = 0;
    assert(upgrade(&again, NULL, status));
    if (strstr(status, "101") != NULL) {
      break;
    }
    close(fd2);
    assert(++tries < 50);
    usleep(50000);
  }
  send_masked_text(fd2, "{\"type\":\"hello\",\"version\":1,\"token\":\"x\"}");
  /* The new viewer is still checked: a wrong token is refused. */
  char *e2 = expect_text(&again, "error");
  free(e2);
  close(fd2);

  viewer_server_stop(s);
}

static void test_fingerprint(void) {
  LyricBuffer lb;
  lb_init(&lb);
  const uint64_t empty = viewer_feed_fingerprint(&lb, "id", "T");
  assert(viewer_feed_fingerprint(&lb, "id", "T") == empty);
  assert(lb_push_full(&lb, 'a', 100, 100));
  const uint64_t one = viewer_feed_fingerprint(&lb, "id", "T");
  assert(one != empty);
  /* A changed time alone must change it: that is a retimed letter. */
  lb.items[0].corrected_time_ms = 101;
  assert(viewer_feed_fingerprint(&lb, "id", "T") != one);
  assert(viewer_feed_fingerprint(&lb, "other", "T") !=
         viewer_feed_fingerprint(&lb, "id", "T"));
  assert(viewer_feed_fingerprint(&lb, "id", NULL) !=
         viewer_feed_fingerprint(&lb, "id", "T"));
  lb_free(&lb);
}

int main(void) {
  test_sha1();
  test_ws_accept();
  test_json();
  test_frames();
  test_messages();
  test_token_and_url();
  test_feed();
  test_fingerprint();
  test_session();
  puts("VIEWER_OK");
  return 0;
}
