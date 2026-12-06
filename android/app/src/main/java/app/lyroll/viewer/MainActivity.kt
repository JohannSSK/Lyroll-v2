package app.lyroll.viewer

import android.content.SharedPreferences
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.ComponentActivity
import com.journeyapps.barcodescanner.ScanContract
import com.journeyapps.barcodescanner.ScanOptions

class MainActivity : ComponentActivity() {

    private lateinit var pairingPanel: LinearLayout
    private lateinit var pairInput: EditText
    private lateinit var lyric: LyricView
    private lateinit var status: TextView
    private lateinit var forget: Button

    private val prefs: SharedPreferences by lazy { getSharedPreferences("viewer", MODE_PRIVATE) }
    private val viewerState = ViewerState { SystemClock.elapsedRealtime() }
    private val handler = Handler(Looper.getMainLooper())

    private var client: ViewerClient? = null
    private var lines: List<List<Letter>> = emptyList()
    private var linesSource: Song? = null

    private val scanLauncher = registerForActivityResult(ScanContract()) { result ->
        result.contents?.let { usePairingText(it) }
    }

    private val redraw = object : Runnable {
        override fun run() {
            refresh()
            handler.postDelayed(this, FRAME_MS)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        // A viewer is for watching: the screen stays on while it is open.
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        pairingPanel = findViewById(R.id.pairing_panel)
        pairInput = findViewById(R.id.pair_input)
        lyric = findViewById(R.id.lyric_view)
        status = findViewById(R.id.status)
        forget = findViewById(R.id.forget_button)

        findViewById<Button>(R.id.scan_button).setOnClickListener {
            val options = ScanOptions()
                .setDesiredBarcodeFormats(ScanOptions.QR_CODE)
                .setBeepEnabled(false)
                .setPrompt("Scan the code shown on your computer")
            scanLauncher.launch(options)
        }
        findViewById<Button>(R.id.use_button).setOnClickListener {
            usePairingText(pairInput.text.toString())
        }
        forget.setOnClickListener { forgetComputer() }

        val saved = loadPairing()
        if (saved != null) {
            startViewer(saved)
        } else {
            showPairing()
        }
    }

    override fun onDestroy() {
        handler.removeCallbacks(redraw)
        client?.stop()
        client = null
        super.onDestroy()
    }

    private fun usePairingText(text: String) {
        val pairing = PairingCode.parse(text)
        if (pairing == null) {
            Toast.makeText(this, "That is not a Lyroll pairing code", Toast.LENGTH_LONG).show()
            return
        }
        savePairing(pairing)
        startViewer(pairing)
    }

    private fun startViewer(pairing: Pairing) {
        client?.stop()
        showViewer()
        status.text = "Connecting to ${pairing.host}…"
        val c = ViewerClient(
            pairing,
            onLink = { link, detail -> runOnUiThread { showLink(link, detail) } },
            onProtocol = { m -> runOnUiThread { onProtocolMessage(m) } },
        )
        client = c
        c.start()
        handler.removeCallbacks(redraw)
        handler.post(redraw)
    }

    private fun onProtocolMessage(m: Message) {
        if (viewerState.apply(m)) {
            refresh()
        }
    }

    private fun showLink(link: Link, detail: String) {
        status.text = when (link) {
            Link.CONNECTING -> "Connecting to $detail…"
            Link.CONNECTED -> "Connected to $detail"
            Link.RECONNECTING -> "Reconnecting… ($detail)"
            Link.BUSY -> "Another viewer is connected to this computer"
            Link.REFUSED -> "Refused: $detail. Scan a new code."
        }
        if (link == Link.REFUSED) {
            client?.stop()
            client = null
            handler.removeCallbacks(redraw)
            forget.visibility = View.VISIBLE
        }
    }

    /** Recomputes the line only when the song changes; the position moves every frame. */
    private fun refresh() {
        val song = viewerState.song
        if (song !== linesSource) {
            linesSource = song
            lines = song?.let { linesOf(it.letters) } ?: emptyList()
        }
        val pos = viewerState.positionMs()
        lyric.setLine(currentLine(lines, pos), pos)
    }

    private fun showPairing() {
        pairingPanel.visibility = View.VISIBLE
        lyric.visibility = View.GONE
        forget.visibility = View.GONE
        status.text = ""
    }

    private fun showViewer() {
        pairingPanel.visibility = View.GONE
        lyric.visibility = View.VISIBLE
        forget.visibility = View.VISIBLE
    }

    private fun forgetComputer() {
        prefs.edit().clear().apply()
        client?.stop()
        client = null
        handler.removeCallbacks(redraw)
        showPairing()
    }

    private fun loadPairing(): Pairing? {
        val host = prefs.getString("host", null) ?: return null
        val token = prefs.getString("token", null) ?: return null
        val port = prefs.getInt("port", 0)
        return PairingCode.parse("lyroll://pair?v=1&host=$host&port=$port&token=$token")
    }

    private fun savePairing(p: Pairing) {
        prefs.edit()
            .putString("host", p.host)
            .putInt("port", p.port)
            .putString("token", p.token)
            .apply()
    }

    private companion object {
        const val FRAME_MS = 33L
    }
}
