package app.lyroll.viewer

import org.json.JSONException
import org.json.JSONObject

/** Messages from the desktop, as docs/PROTOCOL.md defines them. */
sealed class Message {
    data class Welcome(val pc: String) : Message()
    data class Error(val code: String, val message: String) : Message()
    data class SongUpdate(val song: Song) : Message()
    data class PlayheadUpdate(val playhead: Playhead) : Message()
    object Pong : Message()

    /** Malformed, or a type this version does not know. Ignored, as the spec says. */
    object Ignored : Message()
}

object Protocol {
    const val VERSION = 1

    fun hello(token: String): String =
        JSONObject()
            .put("type", "hello")
            .put("version", VERSION)
            .put("token", token)
            .put("client", "Lyroll Viewer")
            .toString()

    fun ping(): String = JSONObject().put("type", "ping").toString()

    fun parse(text: String): Message = try {
        val o = JSONObject(text)
        when (o.optString("type")) {
            "welcome" -> Message.Welcome(o.optString("pc"))
            "error" -> Message.Error(o.optString("code"), o.optString("message"))
            "song" -> Message.SongUpdate(parseSong(o))
            "playhead" -> Message.PlayheadUpdate(parsePlayhead(o))
            "pong" -> Message.Pong
            else -> Message.Ignored
        }
    } catch (e: JSONException) {
        Message.Ignored
    }

    private fun parseSong(o: JSONObject): Song {
        val arr = o.getJSONArray("letters")
        val letters = ArrayList<Letter>(arr.length())
        for (i in 0 until arr.length()) {
            val l = arr.getJSONObject(i)
            letters.add(Letter(l.getLong("i"), l.getInt("cp"), l.getLong("t")))
        }
        return Song(o.getString("id"), o.optString("title"), letters)
    }

    private fun parsePlayhead(o: JSONObject): Playhead = Playhead(
        tMs = o.getLong("t"),
        playing = o.optBoolean("playing", false),
        rate = o.optDouble("rate", 1.0),
        seq = o.getLong("seq"),
    )
}
