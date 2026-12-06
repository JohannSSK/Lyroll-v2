/* POSIX sockets, threads, getifaddrs and clock_gettime sit outside strict C17. */
#define _DEFAULT_SOURCE

#include "remote/viewer_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TOKEN_LEN 32
/* A viewer that sends nothing for this long is dropped. The viewer pings every
 * 5 s, so this allows for two missed pings. */
#define IDLE_LIMIT_S 15
/* Time allowed for the HTTP upgrade request to arrive. */
#define HANDSHAKE_LIMIT_S 5
/* Socket timeouts: a recv that waits this long returns EAGAIN and the loop
 * re-checks whether to stop. */
#define RECV_TIMEOUT_S 1
#define SEND_TIMEOUT_S 2

struct ViewerServer {
  char token[TOKEN_LEN + 1];
  char pc_name[256];
  int listen_fd;
  uint16_t port;
  pthread_t accept_thread;

  pthread_mutex_t mu;
  /* Everything below is guarded by mu. */
  bool running;
  bool busy;            /* a client thread exists */
  bool authed;          /* that client passed hello; publishes go to it */
  int conn_fd;          /* the client's socket while busy, else -1 */
  pthread_t client_thread;
  bool client_joinable; /* client_thread must be joined before the next one */
  char *song_msg;       /* last song, replayed to a viewer that connects later */
  char *playhead_msg;   /* last playhead, replayed the same way */
  uint64_t seq;
};

typedef struct {
  ViewerServer *s;
  int fd;
} ClientArgs;

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool send_all(int fd, const uint8_t *data, size_t len) {
  while (len > 0) {
    const ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false; /* includes EAGAIN: the send timeout expired */
    }
    data += n;
    len -= (size_t)n;
  }
  return true;
}

static bool send_frame(int fd, uint8_t opcode, const char *payload,
                       size_t len) {
  size_t n = 0;
  uint8_t *f = viewer_frame_encode(opcode, payload, len, &n);
  if (!f) {
    return false;
  }
  const bool ok = send_all(fd, f, n);
  free(f);
  return ok;
}

/* Caller holds mu. A failed send shuts the socket down, which wakes the client
 * thread so it can clean up. */
static void send_text_locked(ViewerServer *s, const char *msg) {
  if (!s->authed || s->conn_fd < 0) {
    return;
  }
  if (!send_frame(s->conn_fd, VIEWER_OP_TEXT, msg, strlen(msg))) {
    shutdown(s->conn_fd, SHUT_RDWR);
  }
}

/* Sends one text message to the client thread's own connection. */
static bool client_send_text(ViewerServer *s, int fd, const char *msg) {
  pthread_mutex_lock(&s->mu);
  const bool ok = send_frame(fd, VIEWER_OP_TEXT, msg, strlen(msg));
  pthread_mutex_unlock(&s->mu);
  return ok;
}

static bool client_send_error(ViewerServer *s, int fd, const char *code,
                              const char *message) {
  char *msg = viewer_msg_error(code, message);
  if (!msg) {
    return false;
  }
  const bool ok = client_send_text(s, fd, msg);
  free(msg);
  return ok;
}

static bool is_running(ViewerServer *s) {
  pthread_mutex_lock(&s->mu);
  const bool run = s->running;
  pthread_mutex_unlock(&s->mu);
  return run;
}

/* ---- the HTTP upgrade request ---- */

/* Reads up to the blank line that ends the request head. */
static bool read_request_head(ViewerServer *s, int fd, char *buf, size_t cap,
                              size_t *len) {
  const double deadline = now_s() + HANDSHAKE_LIMIT_S;
  *len = 0;
  while (*len + 1 < cap) {
    if (!is_running(s) || now_s() > deadline) {
      return false;
    }
    const ssize_t n = recv(fd, buf + *len, cap - 1 - *len, 0);
    if (n == 0) {
      return false;
    }
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        continue;
      }
      return false;
    }
    *len += (size_t)n;
    buf[*len] = '\0';
    if (strstr(buf, "\r\n\r\n")) {
      return true;
    }
  }
  return false;
}

/* Checks the request line and headers, and copies the client key. */
static bool parse_upgrade(const char *req, char *key, size_t key_cap) {
  static const char request_line[] = "GET /viewer HTTP/1.1\r\n";
  if (strncmp(req, request_line, sizeof request_line - 1) != 0) {
    return false;
  }
  bool upgrade_ok = false;
  bool have_key = false;
  const char *line = req + sizeof request_line - 1;
  while (line[0] != '\0' && line[0] != '\r') {
    const char *eol = strstr(line, "\r\n");
    if (!eol) {
      break;
    }
    if (strncasecmp(line, "Upgrade:", 8) == 0) {
      const char *v = line + 8;
      while (v < eol && *v == ' ') v++;
      if ((size_t)(eol - v) == 9 && strncasecmp(v, "websocket", 9) == 0) {
        upgrade_ok = true;
      }
    } else if (strncasecmp(line, "Sec-WebSocket-Key:", 18) == 0) {
      const char *v = line + 18;
      while (v < eol && *v == ' ') v++;
      const size_t vl = (size_t)(eol - v);
      if (vl == 0 || vl >= key_cap) {
        return false;
      }
      memcpy(key, v, vl);
      key[vl] = '\0';
      have_key = true;
    }
    line = eol + 2;
  }
  return upgrade_ok && have_key;
}

/* ---- one client session ---- */

/* Handles a hello. On success, publishes to this client and sends the current
 * song and playhead. Returns false if the client must be disconnected. */
static bool handle_hello(ViewerServer *s, int fd, const char *payload) {
  int64_t version = 0;
  if (!viewer_json_get_int(payload, "version", &version) ||
      version != VIEWER_PROTOCOL_VERSION) {
    client_send_error(s, fd, "bad_version", "this desktop speaks version 1");
    return false;
  }
  char token[128];
  if (!viewer_json_get_string(payload, "token", token, sizeof token)) {
    client_send_error(s, fd, "bad_token", "missing token");
    return false;
  }
  /* Constant-time comparison, so the response time does not reveal the token. */
  const size_t want = strlen(s->token);
  const size_t got = strlen(token);
  unsigned diff = (unsigned)(want ^ got);
  for (size_t i = 0; i < want; i++) {
    diff |= (unsigned)(s->token[i] ^ (i < got ? token[i] : 0));
  }
  if (diff != 0) {
    client_send_error(s, fd, "bad_token", "wrong token");
    return false;
  }

  char *welcome = viewer_msg_welcome(s->pc_name);
  if (!welcome) {
    return false;
  }
  pthread_mutex_lock(&s->mu);
  s->authed = true;
  bool ok = send_frame(fd, VIEWER_OP_TEXT, welcome, strlen(welcome));
  if (ok && s->song_msg) {
    ok = send_frame(fd, VIEWER_OP_TEXT, s->song_msg, strlen(s->song_msg));
  }
  if (ok && s->playhead_msg) {
    ok = send_frame(fd, VIEWER_OP_TEXT, s->playhead_msg,
                    strlen(s->playhead_msg));
  }
  if (!ok) {
    s->authed = false;
  }
  pthread_mutex_unlock(&s->mu);
  free(welcome);
  return ok;
}

/* Handles one complete frame. Returns false to close the connection. */
static bool handle_frame(ViewerServer *s, int fd, const ViewerFrame *f,
                         bool *authed) {
  if (!f->masked) {
    client_send_error(s, fd, "bad_message", "frames from a viewer must be masked");
    return false;
  }
  switch (f->opcode) {
    case VIEWER_OP_CLOSE:
      return false;
    case VIEWER_OP_PING: {
      /* WebSocket-level ping: answer with the same payload. */
      pthread_mutex_lock(&s->mu);
      const bool ok =
          send_frame(fd, VIEWER_OP_PONG, f->payload, f->payload_len);
      pthread_mutex_unlock(&s->mu);
      return ok;
    }
    case VIEWER_OP_PONG:
      return true;
    case VIEWER_OP_TEXT:
      break;
    default:
      client_send_error(s, fd, "bad_message", "binary frames are not used");
      return false;
  }

  char type[32];
  if (!viewer_json_get_string(f->payload, "type", type, sizeof type)) {
    client_send_error(s, fd, "bad_message", "missing type");
    return false;
  }
  if (!*authed) {
    if (strcmp(type, "hello") != 0) {
      client_send_error(s, fd, "bad_token", "say hello first");
      return false;
    }
    if (!handle_hello(s, fd, f->payload)) {
      return false;
    }
    *authed = true;
    return true;
  }
  if (strcmp(type, "ping") == 0) {
    char *pong = viewer_msg_pong();
    if (!pong) {
      return false;
    }
    const bool ok = client_send_text(s, fd, pong);
    free(pong);
    return ok;
  }
  /* Unknown types, and a repeated hello, are ignored. */
  return true;
}

static void run_session(ViewerServer *s, int fd) {
  char req[4096];
  size_t req_len = 0;
  if (!read_request_head(s, fd, req, sizeof req, &req_len)) {
    return;
  }
  char key[80];
  if (!parse_upgrade(req, key, sizeof key)) {
    const char *bad = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
    send_all(fd, (const uint8_t *)bad, strlen(bad));
    return;
  }
  char accept[29];
  if (!viewer_ws_accept_key(key, accept)) {
    return;
  }
  char resp[256];
  const int n = snprintf(resp, sizeof resp,
                         "HTTP/1.1 101 Switching Protocols\r\n"
                         "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                         "Sec-WebSocket-Accept: %s\r\n\r\n",
                         accept);
  if (n < 0 || (size_t)n >= sizeof resp ||
      !send_all(fd, (const uint8_t *)resp, (size_t)n)) {
    return;
  }

  /* A frame is at most the payload limit plus a 14-byte header and mask. */
  const size_t cap = VIEWER_MAX_FRAME + 16;
  uint8_t *in = malloc(cap);
  if (!in) {
    return;
  }
  size_t len = 0;
  bool authed = false;
  double last_seen = now_s();
  bool open = true;

  while (open) {
    /* Handle every complete frame already in the buffer. */
    for (;;) {
      ViewerFrame f;
      size_t used = 0;
      const ViewerFrameStatus st = viewer_frame_decode(in, len, &f, &used);
      if (st == VIEWER_FRAME_NEED_MORE) {
        break;
      }
      if (st == VIEWER_FRAME_ERROR) {
        client_send_error(s, fd, "bad_message", "malformed frame");
        open = false;
        break;
      }
      memmove(in, in + used, len - used);
      len -= used;
      const bool keep = handle_frame(s, fd, &f, &authed);
      viewer_frame_free(&f);
      if (!keep) {
        open = false;
        break;
      }
      last_seen = now_s();
    }
    if (!open) {
      break;
    }
    if (len >= cap) {
      break; /* cannot happen after decode; refuse rather than overrun */
    }

    const ssize_t r = recv(fd, in + len, cap - len, 0);
    if (r > 0) {
      len += (size_t)r;
      last_seen = now_s();
      continue;
    }
    if (r == 0) {
      break; /* the viewer closed the connection */
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      if (!is_running(s) || now_s() - last_seen > IDLE_LIMIT_S) {
        break;
      }
      continue;
    }
    break;
  }
  free(in);
}

static void *client_main(void *arg) {
  ClientArgs *a = arg;
  ViewerServer *s = a->s;
  const int fd = a->fd;
  free(a);

  run_session(s, fd);

  pthread_mutex_lock(&s->mu);
  s->authed = false;
  s->conn_fd = -1;
  s->busy = false;
  pthread_mutex_unlock(&s->mu);
  close(fd);
  return NULL;
}

/* ---- accepting connections ---- */

static void *accept_main(void *arg) {
  ViewerServer *s = arg;
  while (is_running(s)) {
    struct pollfd pfd = {.fd = s->listen_fd, .events = POLLIN};
    if (poll(&pfd, 1, 200) <= 0) {
      continue;
    }
    const int fd = accept(s->listen_fd, NULL, NULL);
    if (fd < 0) {
      continue;
    }
    struct timeval rt = {.tv_sec = RECV_TIMEOUT_S};
    struct timeval st = {.tv_sec = SEND_TIMEOUT_S};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof rt);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &st, sizeof st);

    pthread_mutex_lock(&s->mu);
    if (s->busy) {
      pthread_mutex_unlock(&s->mu);
      /* Only one viewer at a time. Refused before the upgrade, so it is a
       * plain HTTP answer rather than a WebSocket error. */
      const char *busy =
          "HTTP/1.1 409 Conflict\r\nConnection: close\r\n\r\n";
      send_all(fd, (const uint8_t *)busy, strlen(busy));
      close(fd);
      continue;
    }
    /* busy is false, so the previous client thread has finished (or never
     * existed). Join it before reusing the slot. */
    if (s->client_joinable) {
      const pthread_t old = s->client_thread;
      s->client_joinable = false;
      pthread_mutex_unlock(&s->mu);
      pthread_join(old, NULL);
      pthread_mutex_lock(&s->mu);
    }
    ClientArgs *a = malloc(sizeof *a);
    if (!a) {
      pthread_mutex_unlock(&s->mu);
      close(fd);
      continue;
    }
    a->s = s;
    a->fd = fd;
    s->busy = true;
    s->conn_fd = fd;
    if (pthread_create(&s->client_thread, NULL, client_main, a) != 0) {
      s->busy = false;
      s->conn_fd = -1;
      pthread_mutex_unlock(&s->mu);
      free(a);
      close(fd);
      continue;
    }
    s->client_joinable = true;
    pthread_mutex_unlock(&s->mu);
  }
  return NULL;
}

/* ---- public API ---- */

static void fail(char *err, size_t cap, const char *msg) {
  if (err && cap) {
    snprintf(err, cap, "%s", msg);
  }
}

ViewerServer *viewer_server_start(uint16_t port, const char *token,
                                  const char *pc_name, char *err,
                                  size_t err_cap) {
  if (!token || strlen(token) != TOKEN_LEN) {
    fail(err, err_cap, "viewer token must be 32 characters");
    return NULL;
  }
  ViewerServer *s = calloc(1, sizeof *s);
  if (!s) {
    fail(err, err_cap, "out of memory");
    return NULL;
  }
  memcpy(s->token, token, TOKEN_LEN + 1);
  snprintf(s->pc_name, sizeof s->pc_name, "%s", pc_name ? pc_name : "Lyroll");
  s->conn_fd = -1;
  s->running = true;
  s->listen_fd = -1;
  pthread_mutex_init(&s->mu, NULL);

  s->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (s->listen_fd < 0) {
    fail(err, err_cap, "could not create a socket");
    goto error;
  }
  const int one = 1;
  setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);
  if (bind(s->listen_fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
    fail(err, err_cap, "could not listen on that port (is it in use?)");
    goto error;
  }
  if (listen(s->listen_fd, 1) < 0) {
    fail(err, err_cap, "could not listen on that port");
    goto error;
  }
  socklen_t al = sizeof addr;
  if (getsockname(s->listen_fd, (struct sockaddr *)&addr, &al) < 0) {
    fail(err, err_cap, "could not read the listening port");
    goto error;
  }
  s->port = ntohs(addr.sin_port);

  if (pthread_create(&s->accept_thread, NULL, accept_main, s) != 0) {
    fail(err, err_cap, "could not start the server thread");
    goto error;
  }
  return s;

error:
  if (s->listen_fd >= 0) {
    close(s->listen_fd);
  }
  pthread_mutex_destroy(&s->mu);
  free(s);
  return NULL;
}

uint16_t viewer_server_port(const ViewerServer *s) { return s ? s->port : 0; }

void viewer_server_stop(ViewerServer *s) {
  if (!s) {
    return;
  }
  pthread_mutex_lock(&s->mu);
  s->running = false;
  if (s->busy && s->conn_fd >= 0) {
    /* Wake a client blocked in recv or send. Its thread cleans up itself. */
    shutdown(s->conn_fd, SHUT_RDWR);
  }
  pthread_mutex_unlock(&s->mu);

  pthread_join(s->accept_thread, NULL);

  pthread_mutex_lock(&s->mu);
  const bool joinable = s->client_joinable;
  s->client_joinable = false;
  pthread_mutex_unlock(&s->mu);
  if (joinable) {
    pthread_join(s->client_thread, NULL);
  }

  close(s->listen_fd);
  free(s->song_msg);
  free(s->playhead_msg);
  pthread_mutex_destroy(&s->mu);
  free(s);
}

bool viewer_server_has_viewer(ViewerServer *s) {
  if (!s) {
    return false;
  }
  pthread_mutex_lock(&s->mu);
  const bool authed = s->authed;
  pthread_mutex_unlock(&s->mu);
  return authed;
}

void viewer_server_publish_song(ViewerServer *s, const char *id,
                                const char *title,
                                const ViewerLetter *letters, size_t n_letters) {
  if (!s) {
    return;
  }
  char *msg = viewer_msg_song(id, title, letters, n_letters);
  if (!msg) {
    return;
  }
  pthread_mutex_lock(&s->mu);
  free(s->song_msg);
  s->song_msg = msg;
  send_text_locked(s, msg);
  pthread_mutex_unlock(&s->mu);
}

void viewer_server_publish_playhead(ViewerServer *s, int64_t t_ms,
                                    bool playing, double rate) {
  if (!s) {
    return;
  }
  pthread_mutex_lock(&s->mu);
  s->seq++;
  char *msg = viewer_msg_playhead(t_ms, playing, rate, s->seq);
  if (msg) {
    free(s->playhead_msg);
    s->playhead_msg = msg;
    send_text_locked(s, msg);
  }
  pthread_mutex_unlock(&s->mu);
}

bool viewer_pair_url(char *out, size_t cap, const char *host, uint16_t port,
                     const char *token) {
  const int n = snprintf(out, cap,
                         "lyroll://pair?v=%d&host=%s&port=%u&token=%s",
                         VIEWER_PROTOCOL_VERSION, host, (unsigned)port, token);
  return n > 0 && (size_t)n < cap;
}

bool viewer_lan_address(char *out, size_t cap) {
  struct ifaddrs *list = NULL;
  if (getifaddrs(&list) != 0) {
    return false;
  }
  bool found = false;
  for (struct ifaddrs *ifa = list; ifa && !found; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) {
      continue;
    }
    if (ifa->ifa_flags & IFF_LOOPBACK) {
      continue;
    }
    const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
    if (inet_ntop(AF_INET, &sin->sin_addr, out, (socklen_t)cap)) {
      found = true;
    }
  }
  freeifaddrs(list);
  return found;
}

bool viewer_make_token(char out[33]) {
  uint8_t raw[16];
  const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  size_t got = 0;
  while (got < sizeof raw) {
    const ssize_t n = read(fd, raw + got, sizeof raw - got);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) {
        continue;
      }
      close(fd);
      return false;
    }
    got += (size_t)n;
  }
  close(fd);
  static const char hex[] = "0123456789abcdef";
  for (int i = 0; i < 16; i++) {
    out[2 * i] = hex[raw[i] >> 4];
    out[2 * i + 1] = hex[raw[i] & 15];
  }
  out[32] = '\0';
  return true;
}
