package com.vibesdr.app

import android.util.Log
import okhttp3.OkHttpClient
import okhttp3.Request
import java.util.concurrent.TimeUnit

/**
 * The one HTTP GET the native side can reach — because Android has no curl.
 *
 * ★★★ WHY THIS EXISTS. Everything shared with the daemon fetches through popen()+curl: right on a
 *     Pi or a Mac, which have no TLS stack of their own, and impossible here. RadioDNS was the
 *     casualty — it was compiled into the daemon ONLY, so nothing on a phone ever registered a
 *     station-logo handler and /vibeserver/stationlogo answered {} for ever. Logos still appeared,
 *     from the NAME ladder, which is precisely the guessing game RadioDNS exists to replace
 *     (Stuart, 2026-08-22: "RadioDNS hasnt been working on android again").
 *
 * ★★ TRANSPORT ONLY. The lookup's real work — deriving the ECC for the many stations that never
 *    transmit one — stays in radiodns.cpp, unmoved and uncopied. A second implementation of that
 *    is how the browser and the app came to disagree about the same station in the first place.
 *
 * ★ Called from a native thread through JNI and BLOCKS, which is correct here: the lookup already
 *   runs off the DSP thread and its answers are cached for a day.
 */
object VibeHttp {

    private const val TAG = "VibeHttp"

    // ★ Short timeouts: this sits in front of a station logo, and a slow broadcaster host must
    //   never hold a listener's RDS panel. Failure is silent and falls back to the name search.
    private val http = OkHttpClient.Builder()
        .connectTimeout(6, TimeUnit.SECONDS)
        .readTimeout(10, TimeUnit.SECONDS)
        // ★★ VibeTls: modern roots ADDED to an old phone's store — see VibeTls.kt (B10, Android 5.1 had no RIPE/APNIC).
        .sslSocketFactory(VibeTls.socketFactory, VibeTls.trustManager)
        .build()

    /**
     * @param accept a value for the Accept header, or empty. DoH needs application/dns-json.
     * @return the body, or "" on any failure — the native side treats empty as "not found",
     *         which is the same thing curl's `-f` gives the daemon.
     */
    @JvmStatic
    fun get(url: String, accept: String): String = try {
        val b = Request.Builder().url(url).header("User-Agent", "VibeServer (+https://vibesdr.net)")
        if (accept.isNotEmpty()) b.header("Accept", accept)
        http.newCall(b.build()).execute().use { r ->
            if (r.isSuccessful) (r.body?.string() ?: "") else ""
        }
    } catch (t: Throwable) {
        Log.w(TAG, "GET failed: ${t.message}")
        ""
    }

    // ★★ 12-10 PSK Reporter's own totals: one answer an hour, ~0.3 MB gzip / 1.6 MB raw — longer timeouts than a logo
    private val statsHttp by lazy {
        http.newBuilder().readTimeout(30, TimeUnit.SECONDS).callTimeout(60, TimeUnit.SECONDS).build()
    }
    private val STATS_KEYS = arrayOf("\"rawReports\":[", "\"countriesSeen\":[")

    /**
     * ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS (vibe_spot_report.h StatsScanner parses them). STREAMED: the answer is
     * mostly a list of every active monitor (~1.6 MB raw), so it is never held whole — a 512-character window slides
     * over it and only the two small arrays ("rawReports":[…] and "countriesSeen":[…]) are kept, one a line. OkHttp asks
     * for gzip itself. Transport only: no figure is read here.
     * @return those arrays; "" on any failure; "!toobig" past `maxBytes` (decompressed).
     */
    @JvmStatic
    fun getStats(url: String, maxBytes: Int): String = try {
        val b = Request.Builder().url(url).header("User-Agent", "VibeServer (+https://vibesdr.net)")
        statsHttp.newCall(b.build()).execute().use { r ->
            val src = r.body?.source()
            if (!r.isSuccessful || src == null) return@use ""
            val got = BooleanArray(STATS_KEYS.size)
            val out = StringBuilder()
            val buf = okio.Buffer()
            var win = ""
            var total = 0L
            while (!got.all { it }) {
                val n = src.read(buf, 16384L)
                if (n < 0) break
                total += n
                if (total > maxBytes) return@use "!toobig"
                win += buf.readString(Charsets.ISO_8859_1)   // ★ byte for byte: the keys are ASCII, a split character harmless
                var keepFrom = maxOf(0, win.length - 512)
                for (i in STATS_KEYS.indices) {
                    if (got[i]) continue
                    val at = win.indexOf(STATS_KEYS[i])
                    if (at < 0) continue
                    val end = win.indexOf(']', at)
                    if (end < 0) { keepFrom = minOf(keepFrom, at); continue }
                    out.append(win, at, end + 1).append('\n')
                    got[i] = true
                }
                win = win.substring(keepFrom)
            }
            out.toString()
        }
    } catch (t: Throwable) {
        Log.w(TAG, "stats GET failed: ${t.message}")
        ""
    }
}
