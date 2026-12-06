package app.lyroll.viewer

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class PairingTest {

    private val token = "0123456789abcdef0123456789abcdef"

    @Test
    fun validCode() {
        val p = PairingCode.parse("lyroll://pair?v=1&host=192.168.1.20&port=47600&token=$token")
        assertEquals(Pairing("192.168.1.20", 47600, token), p)
        assertEquals("ws://192.168.1.20:47600/viewer", p!!.wsUrl())
    }

    @Test
    fun rejectsWrongVersionOrShape() {
        assertNull(PairingCode.parse("https://example.com/?v=1"))
        assertNull(PairingCode.parse("lyroll://pair?v=2&host=192.168.1.20&port=47600&token=$token"))
        assertNull(PairingCode.parse("lyroll://pair?v=1&host=example.com&port=47600&token=$token"))
    }

    @Test
    fun rejectsBadPortOrToken() {
        assertNull(PairingCode.parse("lyroll://pair?v=1&host=192.168.1.20&port=0&token=$token"))
        assertNull(PairingCode.parse("lyroll://pair?v=1&host=192.168.1.20&port=x&token=$token"))
        assertNull(PairingCode.parse("lyroll://pair?v=1&host=192.168.1.20&port=47600&token=short"))
        assertNull(PairingCode.parse("lyroll://pair?v=1&host=192.168.1.20&port=47600&token=${token.uppercase()}"))
    }
}
