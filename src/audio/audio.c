#include "audio.h"

#include <gst/gst.h>
#include <glib.h>

#include "audio/stretch.h"

/* Rate changes ramp the output down and back up around the flushing seek, so
 * the cut does not click. Total time is RAMP_MS, in RAMP_STEPS steps. */
#define RAMP_MS 40
#define RAMP_STEPS 8

struct Audio {
  GstElement *pipeline;
  GstElement *src;
  GstElement *decode;
  GstElement *conv_in;
  GstElement *stretch;
  GstElement *conv_out;
  GstElement *resample;
  GstElement *volume;
  GstElement *sink;
  double rate;
  LyrollTimeMs last_ms; /* last valid song time, or the last seek target */
  LyrollTimeMs duration_ms; /* cached track length, or LYROLL_TIME_UNKNOWN */
  guint tick_id;
  AudioTickFn tick_fn;
  void *tick_data;
  bool playing;
  bool eos;
  char *error;
};

/* Create an element and add it to the pipeline (the bin owns it after). */
/* Like make_element, but a missing factory is not fatal. Some GStreamer
 * installations ship without a plugin (a static registry, a minimal embedded
 * build); the app must still play, just without that refinement. */
static GstElement *make_optional_element(GstElement *pipeline,
                                         const char *factory) {
  GstElement *e = gst_element_factory_make(factory, NULL);
  if (e != NULL) {
    gst_bin_add(GST_BIN(pipeline), e);
  }
  return e;
}

static GstElement *make_element(GstElement *pipeline, const char *factory) {
  GstElement *e = gst_element_factory_make(factory, NULL);
  if (e == NULL) {
    g_printerr("Missing GStreamer element: %s\n", factory);
    return NULL;
  }
  gst_bin_add(GST_BIN(pipeline), e);
  return e;
}

/* Apply the scaletempo settings for a rate. Set before the seek, so the seek's
 * flush is handled with the new settings. */
static void apply_stretch(Audio *a, double rate) {
  const StretchParams p = stretch_params_for_rate(rate);
  g_object_set(a->stretch, "stride", p.stride_ms, "overlap", p.overlap,
               "search", p.search_ms, NULL);
}

static void set_volume(Audio *a, double level) {
  g_object_set(a->volume, "volume", level, NULL);
}

/* Blocking ramp of the output level. Runs on the main thread, so a rate change
 * costs RAMP_MS of UI time; it is called only while playing. */
static void ramp_volume(Audio *a, double from, double to) {
  for (unsigned i = 1; i <= RAMP_STEPS; i++) {
    const double t = (double)i / (double)RAMP_STEPS;
    set_volume(a, from + (to - from) * t);
    g_usleep((gulong)(RAMP_MS * 1000 / RAMP_STEPS));
  }
}

/* decodebin creates its source pad only once it knows the stream type, so
 * it cannot be linked statically. Link the first audio pad we see. */
static void on_pad_added(GstElement *decode, GstPad *pad, gpointer user_data) {
  (void)decode;
  Audio *a = user_data;

  GstPad *sinkpad = gst_element_get_static_pad(a->conv_in, "sink");
  if (sinkpad == NULL) {
    return;
  }
  if (gst_pad_is_linked(sinkpad)) {
    gst_object_unref(sinkpad);
    return;
  }

  GstCaps *caps = gst_pad_get_current_caps(pad);
  if (caps == NULL) {
    caps = gst_pad_query_caps(pad, NULL);
  }
  if (caps != NULL && gst_caps_get_size(caps) > 0) {
    const char *name = gst_structure_get_name(gst_caps_get_structure(caps, 0));
    if (g_str_has_prefix(name, "audio/")) {
      if (GST_PAD_LINK_FAILED(gst_pad_link(pad, sinkpad))) {
        g_printerr("Failed to link decodebin to audioconvert\n");
      }
    }
  }
  if (caps != NULL) {
    gst_caps_unref(caps);
  }
  gst_object_unref(sinkpad);
}

Audio *audio_new(void) {
  gst_init(NULL, NULL);

  Audio *a = g_new0(Audio, 1);
  a->rate = 1.0;
  a->pipeline = gst_pipeline_new("lyroll");

  a->src = make_element(a->pipeline, "filesrc");
  a->decode = make_element(a->pipeline, "decodebin");
  a->conv_in = make_element(a->pipeline, "audioconvert");
  a->stretch = make_element(a->pipeline, "scaletempo");
  a->conv_out = make_element(a->pipeline, "audioconvert");
  /* audioconvert does not change the sample rate. The resampler gives the sink
   * a rate it accepts, which matters on devices with a fixed rate. It is
   * optional: without it the sink negotiates whatever the file has, which
   * works on most devices and is far better than refusing to play at all.
   *
   * This used to be required, which made the whole app fail to start on any
   * machine whose GStreamer lacked the plugin — a total outage from a
   * refinement. */
  a->resample = make_optional_element(a->pipeline, "audioresample");
  a->volume = make_element(a->pipeline, "volume");
  a->sink = make_element(a->pipeline, "autoaudiosink");

  if (!a->src || !a->decode || !a->conv_in || !a->stretch || !a->conv_out ||
      !a->volume || !a->sink) {
    audio_free(a);
    return NULL;
  }

  if (!gst_element_link(a->src, a->decode)) {
    g_printerr("Failed to link the source to decodebin\n");
    audio_free(a);
    return NULL;
  }
  /* Link through the resampler when it exists, and straight past it when it
   * does not, so one missing optional element cannot break the chain. */
  bool linked =
      (a->resample == NULL)
          ? gst_element_link_many(a->conv_in, a->stretch, a->conv_out,
                                  a->volume, a->sink, NULL)
          : gst_element_link_many(a->conv_in, a->stretch, a->conv_out,
                                  a->resample, a->volume, a->sink, NULL);
  if (!linked) {
    g_printerr("Failed to link static part of the pipeline\n");
    audio_free(a);
    return NULL;
  }

  apply_stretch(a, 1.0);
  set_volume(a, 1.0);
  g_signal_connect(a->decode, "pad-added", G_CALLBACK(on_pad_added), a);
  return a;
}

void audio_free(Audio *a) {
  if (a == NULL) {
    return;
  }
  audio_set_tick(a, 0, NULL, NULL);
  if (a->pipeline != NULL) {
    gst_element_set_state(a->pipeline, GST_STATE_NULL);
    gst_object_unref(a->pipeline); /* also frees the elements it owns */
  }
  g_free(a->error);
  g_free(a);
}

bool audio_open(Audio *a, const char *path) {
  g_return_val_if_fail(a != NULL && path != NULL, false);

  if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
    g_printerr("File not found: %s\n", path);
    return false;
  }

  gst_element_set_state(a->pipeline, GST_STATE_NULL);
  g_object_set(a->src, "location", path, NULL);
  a->rate = 1.0;
  apply_stretch(a, 1.0);
  set_volume(a, 1.0);
  a->last_ms = 0;
  a->duration_ms = LYROLL_TIME_UNKNOWN;
  a->eos = false;
  a->playing = false;

  if (gst_element_set_state(a->pipeline, GST_STATE_PAUSED) ==
      GST_STATE_CHANGE_FAILURE) {
    audio_poll(a);
    return false;
  }

  /* Wait for preroll, otherwise an early seek is rejected. */
  GstState state = GST_STATE_NULL;
  GstStateChangeReturn r =
      gst_element_get_state(a->pipeline, &state, NULL, 5 * GST_SECOND);
  if (r != GST_STATE_CHANGE_SUCCESS) {
    audio_poll(a);
    g_printerr("Pipeline did not preroll (is an MP3 decoder installed?)\n");
    return false;
  }

  /* Preroll alone does not always make the duration queryable: some demuxers
   * only answer once the pipeline has actually run. Try now, and let the tick
   * keep trying (see on_tick) without ever overwriting a known length. */
  gint64 dur = 0;
  if (gst_element_query_duration(a->pipeline, GST_FORMAT_TIME, &dur) &&
      dur > 0) {
    a->duration_ms = dur / GST_MSECOND;
  }
  return true;
}

bool audio_play(Audio *a) {
  g_return_val_if_fail(a != NULL, false);
  if (gst_element_set_state(a->pipeline, GST_STATE_PLAYING) ==
      GST_STATE_CHANGE_FAILURE) {
    return false;
  }
  a->playing = true;
  return true;
}

bool audio_pause(Audio *a) {
  g_return_val_if_fail(a != NULL, false);
  if (gst_element_set_state(a->pipeline, GST_STATE_PAUSED) ==
      GST_STATE_CHANGE_FAILURE) {
    return false;
  }
  a->playing = false;
  return true;
}

bool audio_is_playing(const Audio *a) {
  g_return_val_if_fail(a != NULL, false);
  return a->playing;
}

bool audio_set_rate(Audio *a, double rate) {
  g_return_val_if_fail(a != NULL && rate > 0.0, false);

  gint64 pos = 0;
  if (gst_element_query_position(a->pipeline, GST_FORMAT_TIME, &pos)) {
    a->last_ms = pos / GST_MSECOND;
  } else {
    pos = a->last_ms * GST_MSECOND; /* right after a seek: use its target */
  }

  /* Ramp only while playing. Paused, there is no output to click. */
  const bool ramp = a->playing;
  if (ramp) {
    ramp_volume(a, 1.0, 0.0);
  }
  apply_stretch(a, rate);
  gboolean ok = gst_element_seek(
      a->pipeline, rate, GST_FORMAT_TIME,
      (GstSeekFlags)(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
      GST_SEEK_TYPE_SET, pos, GST_SEEK_TYPE_NONE, -1);
  if (ok) {
    a->rate = rate;
    a->eos = false;
  } else {
    g_printerr("Seek with rate %.2f was rejected\n", rate);
    apply_stretch(a, a->rate); /* keep the settings matching the rate kept */
  }
  if (ramp) {
    ramp_volume(a, 0.0, 1.0);
  }
  return ok;
}

double audio_get_rate(const Audio *a) {
  g_return_val_if_fail(a != NULL, 1.0);
  return a->rate;
}

bool audio_seek_ms(Audio *a, LyrollTimeMs ms) {
  g_return_val_if_fail(a != NULL, false);
  if (ms < 0) {
    ms = 0;
  }
  gboolean ok = gst_element_seek(
      a->pipeline, a->rate, GST_FORMAT_TIME,
      (GstSeekFlags)(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
      GST_SEEK_TYPE_SET, ms * GST_MSECOND, GST_SEEK_TYPE_NONE, -1);
  if (ok) {
    a->last_ms = ms; /* the position query reads -1 for ~200 ms after this */
    a->eos = false;
  } else {
    g_printerr("Seek to %lld ms was rejected\n", (long long)ms);
  }
  return ok;
}

LyrollTimeMs audio_position_ms(Audio *a) {
  g_return_val_if_fail(a != NULL, LYROLL_TIME_UNKNOWN);
  gint64 pos = 0;
  if (!gst_element_query_position(a->pipeline, GST_FORMAT_TIME, &pos)) {
    return LYROLL_TIME_UNKNOWN;
  }
  a->last_ms = pos / GST_MSECOND;
  return a->last_ms;
}

LyrollTimeMs audio_song_ms(const Audio *a) {
  g_return_val_if_fail(a != NULL, 0);
  return a->last_ms;
}

LyrollTimeMs audio_duration_ms(Audio *a) {
  g_return_val_if_fail(a != NULL, LYROLL_TIME_UNKNOWN);
  if (a->duration_ms == LYROLL_TIME_UNKNOWN) {
    /* The demuxer may only know the length after playback started. */
    gint64 dur = 0;
    if (gst_element_query_duration(a->pipeline, GST_FORMAT_TIME, &dur) &&
        dur > 0) {
      a->duration_ms = dur / GST_MSECOND;
    }
  }
  return a->duration_ms;
}

static gboolean on_tick(gpointer user_data) {
  Audio *a = user_data;
  audio_poll(a);
  const bool valid = audio_position_ms(a) != LYROLL_TIME_UNKNOWN;
  if (a->tick_fn != NULL) {
    a->tick_fn(a->last_ms, valid, a->tick_data);
  }
  return G_SOURCE_CONTINUE;
}

void audio_set_tick(Audio *a, unsigned interval_ms, AudioTickFn fn,
                    void *user_data) {
  g_return_if_fail(a != NULL);
  if (a->tick_id != 0) {
    g_source_remove(a->tick_id);
    a->tick_id = 0;
  }
  a->tick_fn = fn;
  a->tick_data = user_data;
  if (fn != NULL && interval_ms > 0) {
    a->tick_id = g_timeout_add(interval_ms, on_tick, a);
  }
}

void audio_poll(Audio *a) {
  g_return_if_fail(a != NULL);

  GstBus *bus = gst_element_get_bus(a->pipeline);
  GstMessage *msg;
  while ((msg = gst_bus_pop_filtered(
              bus, (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS))) !=
         NULL) {
    switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
      GError *err = NULL;
      gchar *debug = NULL;
      gst_message_parse_error(msg, &err, &debug);
      g_printerr("GStreamer error: %s\n  (%s)\n", err->message,
                 debug != NULL ? debug : "no debug info");
      g_free(a->error);
      a->error = g_strdup(err->message);
      a->playing = false;
      g_clear_error(&err);
      g_free(debug);
      break;
    }
    case GST_MESSAGE_EOS:
      a->eos = true;
      a->playing = false;
      break;
    default:
      break;
    }
    gst_message_unref(msg);
  }
  gst_object_unref(bus);
}

bool audio_at_eos(const Audio *a) {
  g_return_val_if_fail(a != NULL, false);
  return a->eos;
}

const char *audio_error(const Audio *a) {
  g_return_val_if_fail(a != NULL, NULL);
  return a->error;
}
