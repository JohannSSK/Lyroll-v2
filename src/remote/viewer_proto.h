#pragma once

/* Viewer protocol, version 1 (docs/PROTOCOL.md). Pure C: stdlib only, no GLib,
 * no GTK, so the wire format can be tested without a display. Layered with
 * viewer_server.c, which owns the sockets and threads.
 *
 * Ownership: every char * returned by a viewer_msg_* or viewer_frame_* function
 * is malloc'd; free it with free(). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VIEWER_PROTOCOL_VERSION 1
/* Largest frame, in bytes of payload, that either side accepts. */
#define VIEWER_MAX_FRAME (1024u * 1024u)

typedef struct {
  int64_t idx;   /* position in the typed text, 0-based */
  uint32_t cp;   /* Unicode code point; 10 is a line break */
  int64_t t_ms;  /* corrected song time, ms */
} ViewerLetter;

/* ---- hashing and encoding (needed for the WebSocket handshake) ---- */

void viewer_sha1(const uint8_t *data, size_t len, uint8_t out[20]);

/* Writes NUL-terminated base64 of in[0..len) into out; returns the length
 * without the NUL, or 0 if cap is too small. */
size_t viewer_base64_encode(const uint8_t *in, size_t len, char *out,
                            size_t cap);

/* Sec-WebSocket-Accept for a client's Sec-WebSocket-Key. out needs 29 bytes. */
bool viewer_ws_accept_key(const char *client_key, char out[29]);

/* ---- WebSocket frames ---- */

typedef enum {
  VIEWER_OP_TEXT = 1,
  VIEWER_OP_BINARY = 2,
  VIEWER_OP_CLOSE = 8,
  VIEWER_OP_PING = 9,
  VIEWER_OP_PONG = 10,
} ViewerOpcode;

typedef struct {
  uint8_t opcode;
  bool masked;       /* clients must mask; the server refuses unmasked ones */
  char *payload;     /* NUL-terminated copy; free with viewer_frame_free */
  size_t payload_len;
} ViewerFrame;

typedef enum {
  VIEWER_FRAME_OK,
  VIEWER_FRAME_NEED_MORE, /* buf does not yet hold a whole frame */
  VIEWER_FRAME_ERROR,     /* malformed or unsupported: close the connection */
} ViewerFrameStatus;

/* Parses one frame from the front of buf. On VIEWER_FRAME_OK, *consumed is the
 * number of bytes used and out is filled. Fragmented frames are not supported. */
ViewerFrameStatus viewer_frame_decode(const uint8_t *buf, size_t len,
                                      ViewerFrame *out, size_t *consumed);
void viewer_frame_free(ViewerFrame *f);

/* Builds an unmasked frame (server to client). Returns NULL on failure. */
uint8_t *viewer_frame_encode(uint8_t opcode, const char *payload,
                             size_t payload_len, size_t *out_len);

/* ---- JSON: reading the top level of a message ----
 *
 * Only top-level keys are looked at, so a nested key with the same name is
 * never matched. Unknown keys are skipped, as the protocol requires. Keys
 * containing escape sequences do not match. */

bool viewer_json_get_string(const char *json, const char *key, char *out,
                            size_t cap);
bool viewer_json_get_int(const char *json, const char *key, int64_t *out);
bool viewer_json_get_bool(const char *json, const char *key, bool *out);

/* ---- messages (desktop to viewer) ---- */

char *viewer_msg_welcome(const char *pc_name);
char *viewer_msg_error(const char *code, const char *message);
char *viewer_msg_pong(void);
char *viewer_msg_playhead(int64_t t_ms, bool playing, double rate,
                          uint64_t seq);
char *viewer_msg_song(const char *id, const char *title,
                      const ViewerLetter *letters, size_t n_letters);
