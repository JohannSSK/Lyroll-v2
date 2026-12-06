package app.lyroll.viewer

/** One letter of the song, as the desktop sends it. */
data class Letter(val idx: Long, val cp: Int, val tMs: Long)

data class Song(val id: String, val title: String, val letters: List<Letter>)

data class Playhead(val tMs: Long, val playing: Boolean, val rate: Double, val seq: Long)

/** Code point the desktop uses for a line break. It is not drawn. */
const val LINE_BREAK = 10

/** Splits letters into lines at line breaks. The breaks are not letters. */
fun linesOf(letters: List<Letter>): List<List<Letter>> {
    val out = ArrayList<List<Letter>>()
    var cur = ArrayList<Letter>()
    for (l in letters) {
        if (l.cp == LINE_BREAK) {
            out.add(cur)
            cur = ArrayList()
        } else {
            cur.add(l)
        }
    }
    if (cur.isNotEmpty() || out.isEmpty()) {
        out.add(cur)
    }
    return out
}

/**
 * The line to show at song time tMs: the last line whose first letter has been
 * reached. Before the first letter, the first line.
 */
fun currentLine(lines: List<List<Letter>>, tMs: Long): List<Letter> {
    if (lines.isEmpty()) return emptyList()
    var pick = lines[0]
    for (line in lines) {
        val first = line.firstOrNull() ?: continue
        if (first.tMs <= tMs) {
            pick = line
        } else {
            break
        }
    }
    return pick
}
