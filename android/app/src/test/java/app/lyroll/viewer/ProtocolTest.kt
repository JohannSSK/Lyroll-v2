package app.lyroll.viewer

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ProtocolTest {

    @Test
    fun welcome() {
        val m = Protocol.parse("""{"type":"welcome","version":1,"pc":"Studio"}""")
        assertEquals(Message.Welcome("Studio"), m)
    }

    @Test
    fun songWithLineBreakAndNestedKeysIgnored() {
        val text = """{"type":"song","id":"abc","title":"T \"x\"",
            "letters":[{"i":0,"cp":104,"t":1234},{"i":1,"cp":10,"t":1600}]}"""
        val m = Protocol.parse(text) as Message.SongUpdate
        assertEquals("abc", m.song.id)
        assertEquals("T \"x\"", m.song.title)
        assertEquals(listOf(Letter(0, 104, 1234), Letter(1, 10, 1600)), m.song.letters)
        assertEquals(1, linesOf(m.song.letters).size)
    }

    @Test
    fun playhead() {
        val m = Protocol.parse(
            """{"type":"playhead","t":73456,"playing":true,"rate":0.5,"seq":7}"""
        ) as Message.PlayheadUpdate
        assertEquals(Playhead(73456, true, 0.5, 7), m.playhead)
    }

    @Test
    fun unknownTypeAndMalformedAreIgnored() {
        assertEquals(Message.Ignored, Protocol.parse("""{"type":"future"}"""))
        assertEquals(Message.Ignored, Protocol.parse("not json"))
        assertEquals(Message.Ignored, Protocol.parse("""{"type":"song"}"""))
    }

    @Test
    fun errorAndPong() {
        assertEquals(
            Message.Error("bad_token", "wrong token"),
            Protocol.parse("""{"type":"error","code":"bad_token","message":"wrong token"}""")
        )
        assertEquals(Message.Pong, Protocol.parse("""{"type":"pong"}"""))
    }

    @Test
    fun helloCarriesVersionAndToken() {
        val h = Protocol.hello("0123456789abcdef0123456789abcdef")
        assertTrue(h.contains("\"version\":1"))
        assertTrue(h.contains("\"token\":\"0123456789abcdef0123456789abcdef\""))
    }
}
