#pragma once

/* The desktop side of the viewer protocol (docs/PROTOCOL.md): a WebSocket
 * server on the local network that sends the playing song's lyrics to one
 * authenticated viewer.
 *
 * Threads: one accept thread, and at most one client thread at a time. The
 * publish functions may be called from any thread, including the GTK main
 * thread; they never block for longer than a socket send timeout. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "remote/viewer_proto.h"

typedef struct ViewerServer ViewerServer;

/* Starts listening on all interfaces at port (0 picks a free port). token must
 * stay valid for the server's lifetime; the server keeps its own copy.
 * Returns NULL and fills err on failure. */
ViewerServer *viewer_server_start(uint16_t port, const char *token,
                                  const char *pc_name, char *err,
                                  size_t err_cap);

uint16_t viewer_server_port(const ViewerServer *s);

/* Stops the server, disconnects any viewer, and joins its threads. */
void viewer_server_stop(ViewerServer *s);

/* True while a viewer has passed hello. */
bool viewer_server_has_viewer(ViewerServer *s);

/* Sends the song to the viewer now, and to any viewer that connects later. */
void viewer_server_publish_song(ViewerServer *s, const char *id,
                                const char *title,
                                const ViewerLetter *letters, size_t n_letters);

/* Sends a playhead update; the server numbers it with the next seq. */
void viewer_server_publish_playhead(ViewerServer *s, int64_t t_ms,
                                    bool playing, double rate);

/* Writes lyroll://pair?... for the given host and port. */
bool viewer_pair_url(char *out, size_t cap, const char *host, uint16_t port,
                     const char *token);

/* Fills out with the first non-loopback IPv4 address, if any. */
bool viewer_lan_address(char *out, size_t cap);

/* Writes a new random token: 32 lowercase hex characters, 128 bits. out needs
 * 33 bytes. */
bool viewer_make_token(char out[33]);
