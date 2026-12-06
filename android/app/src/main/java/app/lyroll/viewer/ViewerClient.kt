package app.lyroll.viewer

import android.os.SystemClock
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit

enum class Link { CONNECTING, CONNECTED, RECONNECTING, BUSY, REFUSED }

/**
 * One WebSocket to the desktop: says hello, pings every 2 s, drops the link
 * after 6 s of silence, and reconnects with back-off. Keeps to docs/PROTOCOL.md.
 *
 * Callbacks run on background threads. The caller posts to the UI thread.
 */
class ViewerClient(
    private val pairing: Pairing,
    private val onLink: (Link, String) -> Unit,
    private val onProtocol: (Message) -> Unit,
) {
    private val http = OkHttpClient.Builder().build()
    private val timer: ScheduledExecutorService = Executors.newSingleThreadScheduledExecutor()

    @Volatile private var socket: WebSocket? = null
    @Volatile private var stopped = false
    @Volatile private var connected = false
    @Volatile private var lastRx = 0L
    private var attempt = 0
    private var ticks = 0

    fun start() {
        timer.execute { connect() }
        timer.scheduleAtFixedRate({ tick() }, 1, 1, TimeUnit.SECONDS)
    }

    fun stop() {
        stopped = true
        socket?.close(1000, "viewer closed")
        socket = null
        timer.shutdownNow()
    }

    private fun connect() {
        if (stopped) return
        onLink(if (attempt == 0) Link.CONNECTING else Link.RECONNECTING, pairing.host)
        lastRx = SystemClock.elapsedRealtime()
        val req = Request.Builder().url(pairing.wsUrl()).build()
        socket = http.newWebSocket(req, listener)
    }

    private fun scheduleReconnect(delayMs: Long) {
        if (stopped) return
        try {
            timer.schedule({ connect() }, delayMs, TimeUnit.MILLISECONDS)
        } catch (_: RejectedExecutionException) {
            // Stopped in the meantime.
        }
    }

    private fun backoffMs(): Long = minOf(1000L shl minOf(attempt, 3), 5000L)

    /** Once a second. Pings every second tick (2 s), and drops a silent link. */
    private fun tick() {
        if (stopped || !connected) return
        val ws = socket ?: return
        ticks++
        if (ticks % 2 == 0) {
            ws.send(Protocol.ping())
        }
        if (SystemClock.elapsedRealtime() - lastRx > STALE_MS) {
            // Cancelling fires onFailure, which schedules the reconnect.
            ws.cancel()
        }
    }

    private val listener = object : WebSocketListener() {
        override fun onOpen(webSocket: WebSocket, response: Response) {
            webSocket.send(Protocol.hello(pairing.token))
        }

        override fun onMessage(webSocket: WebSocket, text: String) {
            if (webSocket !== socket) return
            lastRx = SystemClock.elapsedRealtime()
            val m = Protocol.parse(text)
            when (m) {
                is Message.Welcome -> {
                    connected = true
                    attempt = 0
                    onLink(Link.CONNECTED, m.pc)
                }
                is Message.Error -> if (m.code == "bad_token" || m.code == "bad_version") {
                    // Retrying cannot help: the code is wrong or out of date.
                    stopped = true
                    onLink(Link.REFUSED, m.message)
                    webSocket.close(1000, "refused")
                }
                else -> Unit
            }
            onProtocol(m)
        }

        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
            if (webSocket !== socket) return
            connected = false
            socket = null
            if (stopped) return
            if (response?.code == 409) {
                onLink(Link.BUSY, "another viewer is connected")
                scheduleReconnect(5000L)
            } else {
                onLink(Link.RECONNECTING, t.message ?: "connection lost")
                attempt++
                scheduleReconnect(backoffMs())
            }
        }

        override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
            if (webSocket !== socket) return
            connected = false
            socket = null
            if (stopped) return
            onLink(Link.RECONNECTING, "closed by the computer")
            attempt++
            scheduleReconnect(backoffMs())
        }
    }

    private companion object {
        const val STALE_MS = 6_000L
    }
}
