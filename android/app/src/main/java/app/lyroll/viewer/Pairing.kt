package app.lyroll.viewer

/** Where the desktop is and the token to show it. */
data class Pairing(val host: String, val port: Int, val token: String) {
    fun wsUrl(): String = "ws://$host:$port/viewer"
}

object PairingCode {
    private val ipv4 = Regex("""\d{1,3}(\.\d{1,3}){3}""")
    private val token = Regex("""[0-9a-f]{32}""")

    /** Parses lyroll://pair?v=1&host=...&port=...&token=... Null if it is not one. */
    fun parse(text: String): Pairing? {
        val s = text.trim()
        if (!s.startsWith("lyroll://pair?")) return null
        val params = s.substringAfter('?').split('&').mapNotNull { kv ->
            val eq = kv.indexOf('=')
            if (eq < 0) null else kv.substring(0, eq) to kv.substring(eq + 1)
        }.toMap()
        if (params["v"] != "1") return null
        val host = params["host"] ?: return null
        val port = params["port"]?.toIntOrNull() ?: return null
        val tok = params["token"] ?: return null
        if (!ipv4.matches(host) || port !in 1..65535 || !token.matches(tok)) return null
        return Pairing(host, port, tok)
    }
}
