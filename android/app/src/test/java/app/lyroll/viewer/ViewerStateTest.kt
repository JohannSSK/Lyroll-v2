package app.lyroll.viewer

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ViewerStateTest {

    private var now = 0L
    private val state = ViewerState { now }

    @Test
    fun clockAdvancesWhilePlayingAtRate() {
        state.apply(Message.PlayheadUpdate(Playhead(1000, true, 0.5, 1)))
        now += 2000
        assertEquals(2000L, state.positionMs())
    }

    @Test
    fun pausedClockHolds() {
        state.apply(Message.PlayheadUpdate(Playhead(1000, false, 1.0, 1)))
        now += 5000
        assertEquals(1000L, state.positionMs())
    }

    @Test
    fun olderPlayheadIsIgnored() {
        assertTrue(state.apply(Message.PlayheadUpdate(Playhead(2000, true, 1.0, 2))))
        assertFalse(state.apply(Message.PlayheadUpdate(Playhead(500, true, 1.0, 1))))
        assertEquals(2000L, state.positionMs())
    }

    @Test
    fun welcomeResetsSequenceAndSong() {
        state.apply(Message.SongUpdate(Song("s", "t", emptyList())))
        state.apply(Message.PlayheadUpdate(Playhead(9000, true, 1.0, 50)))
        state.apply(Message.Welcome("PC"))
        assertNull(state.song)
        // The desktop restarted: its seq begins again at 1 and must be accepted.
        assertTrue(state.apply(Message.PlayheadUpdate(Playhead(100, false, 1.0, 1))))
        assertEquals(100L, state.positionMs())
    }

    @Test
    fun currentLineFollowsTheClock() {
        val letters = listOf(
            Letter(0, 'a'.code, 100), Letter(1, LINE_BREAK, 200),
            Letter(2, 'b'.code, 300), Letter(3, LINE_BREAK, 400),
        )
        val lines = linesOf(letters)
        assertEquals(2, lines.size)
        assertEquals('a'.code, currentLine(lines, 150)[0].cp)
        assertEquals('b'.code, currentLine(lines, 350)[0].cp)
        // Before the first letter, the first line is shown.
        assertEquals('a'.code, currentLine(lines, 0)[0].cp)
    }
}
