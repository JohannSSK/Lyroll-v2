package app.lyroll.viewer

/**
 * Song position: the last playhead from the desktop, moved on by the local
 * clock. The desktop sends the playhead about 5 times a second, and the phone
 * fills in between messages. [nowMs] must be monotonic (elapsedRealtime).
 */
class PlayheadClock(private val nowMs: () -> Long) {
    private var last: Playhead? = null
    private var receivedAt = 0L

    fun set(p: Playhead) {
        last = p
        receivedAt = nowMs()
    }

    fun clear() {
        last = null
    }

    fun positionMs(): Long {
        val p = last ?: return 0L
        if (!p.playing) return p.tMs
        val elapsed = (nowMs() - receivedAt).coerceAtLeast(0L)
        return p.tMs + (elapsed * p.rate).toLong()
    }
}

/** What the viewer shows, built from the desktop's messages. */
class ViewerState(nowMs: () -> Long) {
    var song: Song? = null
        private set

    private val clock = PlayheadClock(nowMs)
    private var lastSeq = -1L

    fun positionMs(): Long = clock.positionMs()

    /** Applies a message. Returns true if what should be on screen may have changed. */
    fun apply(m: Message): Boolean = when (m) {
        is Message.Welcome -> {
            // A new connection: the desktop numbers from scratch, and sends the
            // song and playhead again.
            song = null
            lastSeq = -1L
            clock.clear()
            true
        }
        is Message.SongUpdate -> {
            song = m.song
            true
        }
        is Message.PlayheadUpdate -> {
            // Ignore anything older than what we already applied.
            if (m.playhead.seq <= lastSeq) {
                false
            } else {
                lastSeq = m.playhead.seq
                clock.set(m.playhead)
                true
            }
        }
        else -> false
    }
}
