package app.lyroll.viewer

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.util.AttributeSet
import android.view.View

/**
 * Draws one line of the song in a single row, centred. Letters the song has
 * reached are bright; the rest of the line is dim.
 */
class LyricView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
) : View(context, attrs) {

    private val density = context.resources.displayMetrics.density
    private val marginPx = 32f * density
    private val minTextPx = 20f * density
    private val maxTextPx = 0.5f * resources.displayMetrics.heightPixels

    private val bright = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        textAlign = Paint.Align.LEFT
    }
    private val dim = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0x55FFFFFF
        textAlign = Paint.Align.LEFT
    }

    private var line: List<Letter> = emptyList()
    private var positionMs = 0L

    /** The line to show. Call again when the current line changes. */
    fun setLine(letters: List<Letter>, positionMs: Long) {
        line = letters
        this.positionMs = positionMs
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        canvas.drawColor(Color.BLACK)
        if (line.isEmpty()) return

        val full = buildString { line.forEach { appendCodePoint(it.cp) } }
        val reached = buildString {
            line.forEach { if (it.tMs <= positionMs) appendCodePoint(it.cp) }
        }

        // Shrink the text until the line fits the width.
        val avail = width - 2 * marginPx
        var size = maxTextPx
        bright.textSize = size
        while (bright.measureText(full) > avail && size > minTextPx) {
            size -= 2f * density
            bright.textSize = size
        }
        dim.textSize = size

        val x = (width - bright.measureText(full)) / 2f
        val y = height / 2f - (bright.descent() + bright.ascent()) / 2f
        canvas.drawText(full, x, y, dim)
        canvas.drawText(reached, x, y, bright)
    }
}
