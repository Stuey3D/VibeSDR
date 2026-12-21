package com.vibesdr.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Intent
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioTimestamp
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Base64
import android.support.v4.media.MediaBrowserCompat
import android.support.v4.media.MediaDescriptionCompat
import android.support.v4.media.MediaMetadataCompat
import android.support.v4.media.session.MediaSessionCompat
import android.support.v4.media.session.PlaybackStateCompat
import android.util.Log
import androidx.car.app.connection.CarConnection
import androidx.core.app.NotificationCompat
import androidx.lifecycle.Observer
import androidx.media.MediaBrowserServiceCompat
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.modules.core.DeviceEventManagerModule
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import org.json.JSONObject
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.LinkedBlockingDeque
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.abs
import kotlin.math.min

/**
 * Native audio engine + foreground service — Android mirror of the iOS
 * VibePowerModule pipeline (the old ExoPlayer /audio/stream HTTP path cannot
 * connect to v2 servers; audio rides the session WebSocket now).
 *
 * Packet layout (version=2, always 21-byte header):
 *   [0:8]   uint64 LE  timestamp
 *   [8:12]  uint32 LE  sample rate (encoder input rate — informational)
 *   [12]    uint8      channels
 *   [13:17] float32 LE baseband power
 *   [17:21] float32 LE noise density
 *   [21:]   Opus payload
 *
 * Design notes:
 *  - MediaCodec "audio/opus" decoder configured ONCE at 48 kHz. Opus payloads
 *    are rate-agnostic, so the server's per-mode sample-rate flips (linear
 *    12k / FM 24k) need no decoder or AudioTrack rebuilds — the half-speed
 *    race the iOS engine had cannot exist here by construction.
 *  - Single decode thread owns codec + AudioTrack; the WS callback only
 *    enqueues. Bounded deque drops OLDEST on overflow so playback hugs the
 *    live edge (iOS queuedSeconds parity).
 *  - Watchdog: packets flow ~50/s; >8s stale or dead socket → reopen with
 *    the SAME session uuid (a fresh one orphans decoders/spectrum WS
 *    server-side — "no active audio session").
 */
class VibeStreamService : MediaBrowserServiceCompat() {

    companion object {
        /** ★★ the NR's MODE + BAND hint as last set from JS, so a service started later begins with it */
        @Volatile var nrMusicWanted = false
        /** ★★ V12 RECORD BUFFER — process-wide, so the setting reaches it before the service exists (JS sends it
         *  when a screen mounts) and it outlives a service restart like the iOS module does. RecordBufferRing.kt. */
        @JvmStatic val recRing = RecordBufferRing()
        const val CHANNEL_ID = "vibesdr_audio"
        const val NOTIF_ID = 1
        // Media-browser node ids (Android Auto / CarPlay-style browse tree)
        const val MEDIA_ROOT_ID = "vibesdr_root"
        const val BOOKMARKS_ID = "bookmarks"
        const val BANDS_ID = "bands"
        /** ★ The per-process control token — see the note in onStartCommand. Regenerated on every
         *  process start, so it cannot be learned once and reused after a restart, and never
         *  written to disk or a log. */
        @JvmStatic
        val CONTROL_TOKEN: String = java.util.UUID.randomUUID().toString()
        const val EXTRA_CONTROL_TOKEN = "vibesdr_control_token"
        const val ACTION_PLAY = "com.vibesdr.app.PLAY"
        const val ACTION_PAUSE = "com.vibesdr.app.PAUSE"
        const val ACTION_STOP = "com.vibesdr.app.STOP"
        const val ACTION_NEXT = "com.vibesdr.app.NEXT"
        const val ACTION_PREV = "com.vibesdr.app.PREV"
        const val ACTION_START = "com.vibesdr.app.START"
        const val ACTION_START_EXTERNAL = "com.vibesdr.app.START_EXTERNAL"
        // Local hardware (V4): the on-device shim's /ws/audio consumed NATIVELY, so
        // audio + the media card survive backgrounding (JS owns only the spectrum
        // WS, which is paused in the background to save power).
        const val ACTION_START_LOCAL = "com.vibesdr.app.START_LOCAL"
        // FM-DX Webserver: the shared TEF6686 tuner's MP3-over-WS audio stream,
        // consumed + decoded (MediaCodec "audio/mpeg") NATIVELY so audio + the
        // media card survive backgrounding. Pause = stop the stream (power saving,
        // like UberSDR), play = reopen it. The /text + /chat control WS stay in JS.
        const val ACTION_START_FMDX = "com.vibesdr.app.START_FMDX"
        const val EXTRA_PORT = "port"
        const val EXTRA_TUNE = "tune"
        const val EXTRA_HOST = "host"
        const val EXTRA_AUTH = "auth"
        /** Full ws/wss base incl. any /r/<id> prefix — host+port cannot express either. */
        const val EXTRA_WSBASE = "wsbase"
        const val EXTRA_RATE = "rate"
        // External-audio pause behaviour: "release" (OWRX — pause disconnects AND
        // drops the media card; reconnect resets the server profile so play isn't
        // offered), "reconnect" (Kiwi — pause disconnects but keeps the card, play
        // reconnects, same as UberSDR), "resume" (local USB SDR — pause mutes in
        // place keeping USB/shim alive, play resumes).
        const val EXTRA_PAUSE_MODE = "pauseMode"
        const val EXTRA_BASE_URL = "baseUrl"
        const val EXTRA_FREQUENCY = "frequency"
        const val EXTRA_MODE = "mode"
        const val EXTRA_UUID = "uuid"
        const val EXTRA_PASSWORD = "password"
        /** ★★★ THE OWNER'S ADMIN CREDENTIAL FOR THE AUDIO SOCKET — "&vs_admin_ticket=…" or the
         *  nonce pair. STATIC because the JS side must be able to set it whether or not the
         *  service is running: it is proved during a takeover, which is exactly when the engine is
         *  being torn down and restarted, and an instance field would be lost in that gap.
         *  ★★ It exists at all because this socket is opened HERE rather than by the JS client, so
         *     it carried only the bypass PIN — and on a busy receiver was refused for having no
         *     credential while the spectrum socket evicted the occupant and took the slot. The
         *     owner held their own radio in silence. The browser and Jr put it on BOTH sockets;
         *     the phone had nowhere to put it (2026-08-15). */
        @Volatile @JvmStatic var adminSuffix: String = ""

        private const val TAG = "VibeStream"
        private const val HEADER_LEN = 21

        var reactContext: ReactApplicationContext? = null
        @Volatile var instance: VibeStreamService? = null
        /** ★★ JS switches ⏮⏭ OFF on a SHARED DIAL with others listening — the same treatment FM-DX
         *  gets from `fmdxAudio`, for the same reason: a blind skip retunes every listener (Stuart,
         *  2026-09-30). JS owns the rule (services/blindTuneGate); native drops the actions and
         *  refuses a stale press. ★ In the COMPANION, not the instance: JS may push it before the
         *  service exists (or while it is being recreated), and an instance field would come back
         *  `true` — a live button over a refusal, i.e. a dead control. Never reset by stopEngine. */
        @Volatile var skipAllowedGlobal = true
            private set
        fun setSkipAllowed(allowed: Boolean) {
            if (skipAllowedGlobal == allowed) return
            skipAllowedGlobal = allowed
            instance?.refreshSkipControls()
        }

        /** ★ ICON & ART (2026-10-05): the art base and our VibeServer inlay in the user's colour — artwork_<c> and
         *  logo_vibeserver_<c> in drawable-nodpi (assets/brand/colour_icons.py); "green" = the shipped
         *  artwork_base + logo_vibeserver. In the COMPANION for the same reason as skipAllowedGlobal: JS pushes it
         *  at launch, usually before the service exists. */
        @Volatile var artColour = "green"
            private set
        fun setArtColour(colour: String) {
            if (artColour == colour) return
            artColour = colour
            instance?.scheduleNowPlaying()
        }

        // IMA-ADPCM tables (VibeServer compressed-audio decode).
        private val ADPCM_STEP = intArrayOf(
            7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,
            88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,
            544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,
            2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,
            10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767)
        private val ADPCM_INDEX = intArrayOf(-1,-1,-1,-1,2,4,6,8,-1,-1,-1,-1,2,4,6,8)

        /** The shim's refusals and endings on the local audio socket — the same terminal cases
         *  VibeServerWsClient meets on the spectrum socket and answers with `refused`. A socket that
         *  closes after one of these is NOT reopened (see scheduleLocalAudioReconnect).
         *  ★ One rule, two readers: mirror of VibePowerModule.laTerminalTypes — change both. */
        private val LA_TERMINAL_TYPES = setOf(
            "busy", "evicted", "kicked", "banned", "cooldown", "session_expired", "elsewhere",
            "needs_codec", "idle_closed",
        )
    }

    private var mediaSession: MediaSessionCompat? = null
    private val mainHandler = Handler(Looper.getMainLooper())

    // ── Engine state ─────────────────────────────────────────────────────────
    @Volatile private var running = false
    @Volatile private var externalAudio = false   // OWRX/Kiwi/local: raw PCM pushed from JS
    @Volatile private var externalPauseMode = "release"  // see EXTRA_PAUSE_MODE
    @Volatile private var muted = false
    @Volatile private var volume = 1f
    @Volatile private var currentFreq = 14_074_000L
    @Volatile private var currentMode = "usb"
    @Volatile private var currentStep = 1_000L

    /* ★★★ EVERY REOPEN OF THIS SOCKET IS A NEW UberSDR SESSION, AND IT STARTS ON THE MODE DEFAULTS.
     *  UberSDR reads a session's opening state from the URL query and keeps the rest in the session
     *  behind the socket (websocket.go: `frequency` ~535, `mode` ~552, `bandwidthLow`/`High`
     *  ~650-672 applied ~779, `min_snr`/`min_power` ~683-700, `min_margin` ~463). Squelch, the SNR
     *  gate, server NR, AGC and mute arrive as live messages and live only for THAT socket.
     *  ★★ And it is reopened constantly, invisibly: the opus sample-rate flip cycle in openWs (any
     *     AM↔USB style mode change), the watchdog/revive, an engine restart, every network drop.
     *     4530cb06 put frequency+mode back on the URL; the rest was still lost silently while the
     *     UI kept showing the listener's own setting.
     *  ★ So we remember what we last SENT — captured in sendRawCommand/sendWsJson, the two places
     *    every audio-socket command passes — put on the reopen URL what the server accepts there,
     *    and replay the remainder on the FIRST AUDIO PACKET (a 101 is not proof of a live session;
     *    a send into the handshake window is lost with no error). iOS parity: VibePowerModule
     *    noteSessionCommand / replaySessionCommands. NOT tested on a receiver yet (2026-09-22). */
    private val wsSessionCmds = java.util.concurrent.ConcurrentHashMap<String, String>()
    @Volatile private var wsSessionBwLow: Long? = null
    @Volatile private var wsSessionBwHigh: Long? = null
    @Volatile private var wsSessionMinSnr: Double? = null
    /** Armed on every (re)open, spent by the first audio packet — the old iOS `wsNeedsTuneAssert`
     *  point, which is the only moment the session is known to be real. */
    @Volatile private var wsNeedsStateReplay = false
    private var currentBase = ""
    private var currentUuid = ""
    // Bypass password (rate-limit/ban bypass) — appended to the audio WS URL
    private var bypassPassword = ""
    private var instanceName = ""
    /** Log an unknown audio frame format ONCE — it would otherwise fire per packet. */
    private val unknownFormatLogged = AtomicBoolean(false)
    @Volatile private var lastPacketAt = 0L
    @Volatile private var packetCount = 0

    private var httpClient: OkHttpClient? = null
    @Volatile private var ws: WebSocket? = null
    private val packetQueue = LinkedBlockingDeque<ByteArray>(32)
    private var decodeThread: Thread? = null

    // SERVER BUG WORKAROUND (FM half-speed): ubersdr creates its opus encoder
    // ONCE per WS at the then-current sample rate; a mode change flips radiod
    // to a new rate but keeps the old encoder → audio time-stretched INSIDE
    // the opus stream. A header-rate flip cycles the WS so the server builds
    // a fresh encoder (3-packet confirm + 4s cooldown for flip stragglers).
    @Volatile private var wsBaseSr = 0
    @Volatile private var srFlipCount = 0
    @Volatile private var lastSrCycleAt = 0L

    // ── Client noise DSP: VibeSDR's own NR and NOISE BLANKER (vibedsp/voice_clean through VibeVoiceClean) ─────────
    // The same C++ objects iOS and VibeServer run. They work at ANY rate with the same time constants, so they run on the
    // decoded PCM at its own rate (48 kHz from the opus decoder) — no decimate-and-interpolate round trip (the boxcar /
    // linear pair the old engines needed, which aliased and imaged). All DSP state is decode-thread-only.
    @Volatile var nrMode = "off"        // "off" | anything else = NR on (older JS sent "nr" / "nr2")
    @Volatile var nbOn = false
    @Volatile var nrMusic = nrMusicWanted   // ★★ the NR's MODE + BAND hint (VibeStreamModule.setNrContext)

    // Client-side auto notch (NLMS), network backends only — local/RTL-TCP audio
    // arrives already notched from the shim. One filter per channel.
    @Volatile private var notchOn = false
    private val notchCh = arrayOfNulls<AutoNotch>(2)
    private var notchF0 = FloatArray(0)
    private var notchF1 = FloatArray(0)
    fun setNotchOn(on: Boolean) { notchOn = on }

    // Client-side audio squelch gate (network backends, e.g. Kiwi). JS drives it
    // from the S-meter level vs the threshold; closed → output silence (the track
    // keeps flowing — distinct from pause/muted). Defaults open.
    @Volatile private var squelchOpen = true
    fun setSquelchOpen(open: Boolean) { squelchOpen = open }
    @Volatile private var dspResetRequested = false
    private var dspRate = 0
    private var voiceClean: VibeVoiceClean? = null
    /** ★★★ b101 client NR on a VibeServer shared tuner — the local-audio reader's thread only (VibeClientNr.kt). */
    private val clientNr = VibeClientNr { fresh, live ->
        emitEvent("VibeClientNrState") { it.putBoolean("fresh", fresh); it.putDouble("live", live.toDouble()) }
    }
    /** ★★ 12-10 NR on an FM-DX server's MP3 audio — the MP3 thread's only (VibeFmdxNr.kt). */
    /** ★★ 12-10 the TEF / FM-DX screen's hi-fi analyser (VibeAudioAnalyser.kt) — fed what the listener hears. */
    private val analyser = VibeAudioAnalyser({ l, r, pl, pr, t ->
        emitEvent("VibeAudioBands") {
            val la = com.facebook.react.bridge.Arguments.createArray(); l.forEach { v -> la.pushDouble(v) }
            val ra = com.facebook.react.bridge.Arguments.createArray(); r.forEach { v -> ra.pushDouble(v) }
            it.putArray("l", la); it.putArray("r", ra); it.putDouble("pl", pl); it.putDouble("pr", pr)
            it.putDouble("t", t)   // ★★ 12-12 ms into the buffer it was measured in (JS paces: hifiAnalyser.ts paceIn)
        }
    }, { sd -> emitEvent("VibeAudioSide") { it.putDouble("sd", sd) } })   // ★★ 12-12 measured stereo (the TEF screen)
    private val fmdxNr = VibeFmdxNr { live -> emitEvent("VibeFmdxNrState") { it.putDouble("live", live.toDouble()) } }
    private var dspBuf = FloatArray(0)
    @Volatile private var streamSr = 12_000   // latest packet-header rate

    // ── Recorder (its own thread) ────────────────────────────────────────────
    // Taps the post-DSP PCM (what the listener hears, binaural included) into MediaCodec AAC + MediaMuxer .m4a;
    // records through mutes.
    // ★★ V12: the encoder lives on recExec, a single thread of its own, NOT the decode/ext audio threads. Starting a
    //    recording with up to 60 s in the record buffer means encoding that much at once, and the audio thread must
    //    never wait for it (Network > Audio > Spectrum > Decoders). The audio threads hand over a copy of each buffer;
    //    one thread means MediaCodec is still only ever touched from one place, in submission order.
    @Volatile var recArmed = false
    private val recExec = java.util.concurrent.Executors.newSingleThreadExecutor { r ->
        Thread(r, "vibesdr-rec").apply { priority = Thread.NORM_PRIORITY; isDaemon = true }
    }
    private var recEncoder: android.media.MediaCodec? = null
    private var recMuxer: android.media.MediaMuxer? = null
    private var recTrackIndex = -1
    private var recMuxerStarted = false
    private var recChannels = 1
    // ★ Every recording is 48 kHz, whatever the source — as on iOS. The AAC encoder only takes the
    //   standard rates; a Kiwi's 12001/20250 Hz was silently written as 44.1 kHz and played 2–4× fast.
    //   RecResampler converts; see there.
    private val recRate = 48_000
    private val recResampler = RecResampler(48_000)
    private var recReqFreq = 0.0     // freq/mode from the UI for the recording filename
    private var recReqMode = ""
    private var recPtsUs = 0L
    private var recFile: java.io.File? = null
    private var recDisplayName = ""

    // Now-playing overrides — JS computes VTS-aware title/artist (station or
    // band name, user's frequency unit, tune step); native skips clear them
    // until the JS VibeTuned round-trip refreshes (sub-second).
    @Volatile private var npTitle: String? = null
    @Volatile private var npArtist: String? = null
    // Media skip routing: "step" = native tune±step; "bookmark" = emit
    // VibeSkip and let JS jump bookmarks (it owns the VTS station list)
    @Volatile var skipMode = "step"
    /** The last playback state published, so a skip on/off change can re-publish it unchanged. */
    @Volatile private var lastPbState = PlaybackStateCompat.STATE_NONE
    private val skipAllowed get() = skipAllowedGlobal

    /** Re-publish the transport actions + notification after ⏮⏭ were switched on or off. */
    fun refreshSkipControls() {
        mainHandler.post {
            if (mediaSession != null && running) updatePlaybackState(lastPbState)
            updateNotification()
        }
    }
    // Pause disconnects the SDR (server drops it on suspend anyway) and Play
    // reconnects; these track the two non-playing notification states: cleanly
    // disconnected vs a reconnect that failed (server full / rate-limited).
    @Volatile private var dataSaverDisconnected = false
    @Volatile private var reconnectFailed = false
    @Volatile private var lastSignalEmit = 0L   // throttle the SNR (VibeSignal) event
    // Audio focus — when another app takes it (parity with iOS interruption) we
    // register a mute so the UI + data saver reflect it; user presses Play to
    // return — except the local/VibeServer path, which regains on AUDIOFOCUS_GAIN
    // when the loss imposed the mute (focusMuted, iOS shouldResume parity).
    private val audioManager by lazy { getSystemService(AUDIO_SERVICE) as AudioManager }
    private var audioFocusRequest: AudioFocusRequest? = null
    private val focusListener = AudioManager.OnAudioFocusChangeListener { change ->
        // ★ A page we opened took the audio (setPageOpen): a duck, never a stop or a mute — and its return fades us in.
        if (pageOpen || pageDucked) {
            when (change) {
                AudioManager.AUDIOFOCUS_LOSS, AudioManager.AUDIOFOCUS_LOSS_TRANSIENT,
                AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK ->
                    mainHandler.post { if (running) { pageDucked = true; fadePage(0f, 250) } }
                AudioManager.AUDIOFOCUS_GAIN ->
                    mainHandler.post { if (pageDucked) { pageDucked = false; fadePage(1f, 800) } }
            }
            return@OnAudioFocusChangeListener
        }
        when (change) {
            // Permanent loss = another media app took over for good. Relinquish
            // fully like iOS does — stop the engine and tear down the foreground
            // service + Now Playing notification so VibeSDR doesn't linger in the
            // notification shade looking "still running" (GitHub #6).
            AudioManager.AUDIOFOCUS_LOSS ->
                mainHandler.post { if (running) { stopEngine(); stopSelf() } }
            // Transient loss (a call, a notification ping) = just mute; we resume.
            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT,
            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK ->
                mainHandler.post {
                    if (running && !muted && !dataSaverDisconnected) { setMutedNative(true); focusMuted = true }
                }
            /* ★★ Regained after a TRANSIENT loss — Android's interruption-ended-with-shouldResume.
             *  A VibeServer / local dongle mutes IN PLACE on the loss and nothing unmuted it, so a
             *  call or a notification left it muted until somebody found the banner. Only when the
             *  FOCUS LOSS muted it: a pause the listener chose stays paused (setMutedNative clears
             *  focusMuted on every explicit mute/unmute). setMutedNative(false) also checks the socket
             *  survived (checkLocalAudioAlive). iOS parity: VibePowerModule interruptMuted (722504ab).
             *  ★ The local path only, as on iOS's change; the other paths keep their own rules. */
            AudioManager.AUDIOFOCUS_GAIN ->
                mainHandler.post {
                    if (focusMuted && muted && externalAudio && !fmdxAudio && externalPauseMode == "resume") {
                        Log.i(TAG, "audio focus regained — lifting the mute the focus loss imposed")
                        setMutedNative(false)
                    }
                }
        }
    }
    /** The current mute was imposed by a TRANSIENT audio-focus loss, not chosen by the listener —
     *  so regaining focus may lift it. Set on main; cleared by every setMutedNative (any thread). */
    @Volatile private var focusMuted = false
    // Composited album art (app icon + server-type logo inset), cached
    private var npArtwork: android.graphics.Bitmap? = null
    private var npArtworkType = ""

    // ── Car browse tree (Android Auto) ───────────────────────────────────────
    // Bookmarks + Band Plan lists pushed from JS (setBrowseItems) and served via
    // MediaBrowserServiceCompat. Cached to prefs so a cold service start (Android
    // Auto connecting before the app has run) still shows the last known list.
    private data class BrowseItem(
        val name: String, val freq: Long, val mode: String, val step: Long, val isBand: Boolean,
    )
    @Volatile private var browseBookmarks: List<BrowseItem> = emptyList()
    @Volatile private var browseBands: List<BrowseItem> = emptyList()
    private var carConnection: CarConnection? = null
    private var carObserver: Observer<Int>? = null

    private var watchdog: Runnable? = null

    /* ★★★ SELF-HEAL — IS WHAT ARRIVES ACTUALLY BEING PLAYED? (Stuart, 2026-09-28)
     *  The watchdog reopens the socket when PACKETS STOP. Nothing caught packets ARRIVING and
     *  nothing PLAYING, and this service has latches that produce exactly that: the decode thread
     *  can DIE ("decode loop died" — a MediaCodec or AudioTrack exception ends it, and nothing
     *  restarts it, so packets fill the queue and are dropped for the rest of the session), and a
     *  blocking AudioTrack.write on a track the system stopped never returns. Waterfall fine,
     *  server sending, silence.
     *  ★★ Two counters, compared by AudioSelfHeal (the Kotlin port of the rules the web client and
     *     both Apple apps share): packets off the socket, and frames the AudioTrack's PLAYBACK HEAD
     *     advanced — the hardware's own word that sound left. Receiving and nothing played for
     *     3 s → rebuild the decode thread, codec and track; still silent → reopen the socket;
     *     round again, slower. "Nothing arriving" stays reviveIfDead's.
     *  ★ Not judged while muted (a transient focus loss mutes), paused for the data saver, or on
     *    the external (JS-owned socket) and FM-DX paths. Every repair is logged to Logcat (tag
     *    VibeStream) with its counters. */
    private val heal = AudioSelfHeal()
    private var healTicker: Runnable? = null
    private val healRx = java.util.concurrent.atomic.AtomicLong(0)
    /** Main-thread only: frames played, accumulated from the playback head (which wraps at 2^32
     *  and restarts at 0 on every new AudioTrack — see healTick). */
    private var healPlayed = 0L
    private var healTrackRef: AudioTrack? = null
    private var healLastHead = 0L
    // Tune coalescing: the velocity drum can emit 20+ steps/s; one WS tune
    // per step thrashes radiod. Leading send + 80ms trailing timer.
    private var pendingTuneFreq = 0L
    private var pendingTuneMode = ""
    private var hasPendingTune = false
    private var lastTuneSentAt = 0L
    private var tuneFlush: Runnable? = null

    // ── Service lifecycle ────────────────────────────────────────────────────

    override fun onCreate() {
        super.onCreate()
        instance = this
        createNotificationChannel()
        setupMediaSession()
        // Required so MediaBrowserServiceCompat can serve Android Auto / Wear.
        sessionToken = mediaSession?.sessionToken
        loadCachedBrowse()
        startCarConnectionWatch()
    }

    /** True when this intent came from inside VibeSDR. Notification actions and anything this
     *  process sends carry the token; a stranger's intent does not. */
    private fun isTrustedCaller(intent: Intent): Boolean =
        intent.getStringExtra(EXTRA_CONTROL_TOKEN) == CONTROL_TOKEN

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        /* ★★★ EXPORTED FOR MEDIA BROWSING, NOT FOR CONTROL. This service must be exported so
         *  Android Auto and the system media browser can BIND to it — that is what
         *  MediaBrowserServiceCompat needs. But onStartCommand is a different door, and it was
         *  wide open: any app on the device, with no permission at all, could
         *  startService(ACTION_START, EXTRA_BASE_URL="https://attacker/", EXTRA_PASSWORD=…) and
         *  point the audio engine at a server of its choosing — or stop it, or retune it.
         *  ★ The fix is a per-process token that only this app can know. It is generated in this
         *    process, handed out through VibeStreamModule, and never leaves; a control intent
         *    without it is dropped and logged. Media BROWSING is unaffected: it comes through
         *    onBind/onGetRoot, not through here. (Audit, 2026-09-10.) */
        if (intent != null && !isTrustedCaller(intent)) {
            Log.w(TAG, "ignoring ${intent.action} — no valid caller token (an app outside VibeSDR?)")
            return START_STICKY
        }
        when (intent?.action) {
            ACTION_START -> {
                val base = intent.getStringExtra(EXTRA_BASE_URL) ?: return START_STICKY
                val freq = intent.getLongExtra(EXTRA_FREQUENCY, 14_074_000L)
                val mode = intent.getStringExtra(EXTRA_MODE) ?: "usb"
                val uuid = intent.getStringExtra(EXTRA_UUID) ?: return START_STICKY
                val pw = intent.getStringExtra(EXTRA_PASSWORD) ?: ""
                startAudioEngine(base, freq, mode, uuid, pw)
            }
            ACTION_START_EXTERNAL -> startExternalAudio(intent.getIntExtra(EXTRA_RATE, 48000), intent.getStringExtra(EXTRA_PAUSE_MODE) ?: "release")
            // ★★★ EXTRA_WSBASE MUST BE READ HERE. It was put on the Intent by VibeStreamModule and
            //     never taken off it — declared at one end, written at one end, read NOWHERE — so
            //     the fifth argument fell to its default "" and the audio socket was rebuilt as
            //     ws://host:port. On a multi-radio VibeServer that is the FRONT DOOR, which owns no
            //     radio: it answers 503 and there is no sound, while the spectrum (which resolves
            //     `/r/<id>` for itself) draws perfectly. Measured on the Pi, 2026-08-26:
            //     "startLocalAudio 192.168.86.88:48000 base=''" then "503 Service Unavailable".
            //  ★★ iOS was never affected because it hands wsBase straight down the ObjC bridge to
            //     Swift. Android is the only platform that marshals through an Intent, and that
            //     extra hop is the one end nobody wired — the same shape as the notice and the
            //     connection log, both found the night before.
            ACTION_START_LOCAL -> startLocalAudio(
                intent.getStringExtra(EXTRA_HOST) ?: "127.0.0.1",
                intent.getIntExtra(EXTRA_PORT, 0),
                intent.getStringExtra(EXTRA_TUNE) ?: "",
                intent.getStringExtra(EXTRA_AUTH) ?: "",
                intent.getStringExtra(EXTRA_WSBASE) ?: "")
            ACTION_START_FMDX -> startFmdxAudio(intent.getStringExtra(EXTRA_BASE_URL) ?: return START_STICKY)
            ACTION_PLAY -> setMutedNative(false)
            ACTION_PAUSE -> setMutedNative(true)
            // stopSelf(startId) — NOT bare stopSelf() — so a reconnect (AudioPlayer
            // fires stopAudioEngine→ACTION_STOP then startAudioEngine→ACTION_START
            // back-to-back) doesn't destroy the service in the gap: if a newer START
            // is already queued, stopSelf(startId) is ignored and the service (and
            // its MediaSession/notification card) survives — startAudioEngine just
            // reconfigures it. Bare stopSelf() killed the card on every reconnect.
            ACTION_STOP -> { stopEngine(); stopSelf(startId); return START_NOT_STICKY }
            ACTION_NEXT -> tuneByStep(+1)
            ACTION_PREV -> tuneByStep(-1)
        }
        return START_STICKY
    }

    override fun onDestroy() {
        goodbyeLocalAudio("the audio service is being destroyed")   // ★ V12 PRESENCE (a no-op after onTaskRemoved)
        stopEngine()
        stopCarConnectionWatch()
        mediaSession?.release()
        instance = null
        // ★ The recorder thread finishes what is queued (a live recording's end) and then exits — one per service.
        recExec.shutdown()
        super.onDestroy()
    }

    /** User swiped VibeSDR out of the recent-apps list → fully shut down: close
     *  the audio/spectrum WS + USB, release audio focus, and remove the foreground
     *  notification (stopEngine does all of that incl. stopForeground(REMOVE)),
     *  then stop the service. Without this the foreground service (and its media
     *  notification) can survive the task swipe on many devices — the app looks
     *  "still running" in the shade (GitHub #6). stopForeground alone isn't enough
     *  on a mediaPlayback FGS; we stop the whole service. */
    override fun onTaskRemoved(rootIntent: Intent?) {
        goodbyeLocalAudio("the app was swiped away")   // ★ V12 PRESENCE — before stopEngine cancels the socket
        stopEngine()
        stopSelf()
        super.onTaskRemoved(rootIntent)
    }

    /** Start the foreground service with an EXPLICIT mediaPlayback type. The
     *  2-arg startForeground(id, notification) lets the framework INFER the type
     *  from the manifest — which the Unisoc/Moto ActivityManager fumbles to
     *  types=0x0 (service ends up isForeground=false → demoted to a cached
     *  process → /background cpuset → little cores → the DSP thread starves the
     *  audio writer → background breakup). Samsung infers 0x2 fine, so this is a
     *  device-specific framework quirk. Passing the type explicitly (the form
     *  Android recommends for targetSdk 34+) makes the Moto keep the foreground
     *  state. Guarded for API<30 where the type param doesn't exist. */
    private fun startForegroundMedia() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            androidx.core.app.ServiceCompat.startForeground(
                this, NOTIF_ID, buildNotification(),
                android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
        } else {
            startForeground(NOTIF_ID, buildNotification())
        }
    }

    // ── Engine control (called from VibeStreamModule / media controls) ───────

    fun startAudioEngine(baseUrl: String, frequency: Long, mode: String, uuid: String, password: String) {
        Log.i(TAG, "startAudioEngine $baseUrl $frequency $mode")
        stopEngine()
        currentBase = baseUrl
        currentFreq = frequency
        currentMode = mode
        currentUuid = uuid
        bypassPassword = password
        running = true
        muted = false
        // Fresh session — clear the disconnected / reconnect-failed card state.
        dataSaverDisconnected = false
        reconnectFailed = false
        lastArtworkKey = ""
        packetCount = 0
        lastPacketAt = SystemClock.elapsedRealtime()
        packetQueue.clear()
        requestAudioFocus()
        startDecodeThread()
        openWs()
        startWatchdog()
        startHealTicker()
        mediaSession?.isActive = true
        updateMetadataSession()
        updatePlaybackState(PlaybackStateCompat.STATE_PLAYING)
        startForegroundMedia()
    }

    fun stopEngine() {
        running = false
        // ★ V12: a live recording ends with the engine on EVERY path — the external feed (local/Kiwi/OWRX) never had
        //   a decode thread whose finally would finalise it.
        if (recArmed) finishRecorderAsync(null)
        // Reset external state too, so switching OWRX→UberSDR doesn't leave the
        // engine in external mode (which made UberSDR pause take the external path
        // → media-control "pause springs back to play").
        externalAudio = false
        externalPauseMode = "release"
        // FM-DX teardown (switching FM-DX → another backend)
        fmdxAudio = false
        closeFmdxWs()
        mp3Thread?.interrupt(); mp3Thread = null
        mp3Queue.clear()
        laWanted = false; closeLocalAudioConn(); lastLocalTune = null
        // ★★ The writer owns its AudioTrack and releases it itself (see startExtWriter) — releasing the
        //    shared field here, while that thread could be inside write(), was the IllegalStateException.
        extGen++
        extThread?.interrupt(); extThread = null
        extQueue.clear()
        abandonAudioFocus()
        watchdog?.let { mainHandler.removeCallbacks(it) }
        watchdog = null
        healTicker?.let { mainHandler.removeCallbacks(it) }
        healTicker = null
        tuneFlush?.let { mainHandler.removeCallbacks(it) }
        tuneFlush = null
        ws?.close(1001, "going away")
        ws = null
        packetQueue.clear()
        decodeThread?.interrupt()
        decodeThread = null
        mediaSession?.isActive = false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            stopForeground(STOP_FOREGROUND_REMOVE)
        } else {
            @Suppress("DEPRECATION")
            stopForeground(true)
        }
    }

    fun sendTuneCommand(frequency: Long, mode: String) {
        currentFreq = frequency
        currentMode = mode
        mainHandler.post {
            pendingTuneFreq = frequency
            pendingTuneMode = mode
            hasPendingTune = true
            val since = SystemClock.elapsedRealtime() - lastTuneSentAt
            if (since >= 80) {
                flushPendingTune()
            } else if (tuneFlush == null) {
                val r = Runnable { tuneFlush = null; flushPendingTune() }
                tuneFlush = r
                mainHandler.postDelayed(r, 80 - since)
            }
            scheduleNowPlaying()   // ★ was a direct push on EVERY tune step (34 per 10 s on the G35 after the first fix)
        }
    }

    private fun flushPendingTune() {
        if (!hasPendingTune) return
        hasPendingTune = false
        lastTuneSentAt = SystemClock.elapsedRealtime()
        sendWsJson(JSONObject().put("type", "tune")
            .put("frequency", pendingTuneFreq).put("mode", pendingTuneMode))
        // Drop queued (pre-tune) audio so what you HEAR snaps to the new
        // frequency — fine-tuning SSB through a stale backlog is impossible.
        packetQueue.clear()
    }

    fun sendBandwidth(low: Long, high: Long) {
        sendWsJson(JSONObject().put("type", "tune")
            .put("bandwidthLow", low).put("bandwidthHigh", high))
    }

    fun setStep(hz: Long) { currentStep = hz }

    fun setInstanceNameNative(name: String) {
        instanceName = name
        scheduleNowPlaying()
    }

    fun setMutedNative(m: Boolean) {
        // ★ Any explicit mute or unmute settles who muted us — see focusMuted. Synchronous, NOT
        //   posted: the focus listener sets it straight after calling us, and a posted clear would
        //   land after that and erase it.
        focusMuted = false
        muted = m
        VibeDualMix.primaryMuted = m   // ★ V12 two servers: ⏸ pauses BOTH — the second voice follows this one
        if (m) packetQueue.clear()
        emitEvent("VibeMuted") { it.putBoolean("muted", m) }
        // FM-DX power-saving pause: STOP the MP3 audio stream (close the /audio WS)
        // so it isn't draining battery/network in the background (AirPods out /
        // Bluetooth off) — the same intent as UberSDR's disconnect-on-pause. ▶
        // reopens FM-DX's OWN audio WS. The media card stays (the /text control WS
        // in JS is untouched — it self-throttles in the background).
        if (fmdxAudio) {
            mainHandler.post {
                if (m) closeFmdxWs() else openFmdxWs()
                updatePlaybackState(if (m) PlaybackStateCompat.STATE_PAUSED else PlaybackStateCompat.STATE_PLAYING)
                updateNotification()
            }
            return
        }
        // OWRX/Kiwi (external): an OWRX reconnect resets the server to its default
        // profile, so we don't offer play-to-reconnect. PAUSE fully releases the
        // media controls (stopExternalAudio clears the notification); JS closes its
        // WS on the VibeMuted event and shows an in-app reconnect prompt, so a
        // (profile-resetting) reconnect is always a deliberate user action.
        if (externalAudio) {
            when (externalPauseMode) {
                "resume" -> {
                    // Local USB SDR: no server to disconnect. The RTL/shim keep
                    // running and pushExternalPcm drops samples while muted, so just
                    // mute in place and keep the media card (▶ resumes). Preserves
                    // USB state — no teardown.
                    mainHandler.post {
                        updatePlaybackState(if (m) PlaybackStateCompat.STATE_PAUSED else PlaybackStateCompat.STATE_PLAYING)
                        updateNotification()
                        /* ★★★ AND CHECK THERE IS STILL SOMETHING TO PLAY. A mute-in-place keeps the
                         *  SOCKET, and a mute is exactly when the server may drop it — so unmuting a
                         *  player whose stream died is silence for ever. No-op unless the local pump
                         *  is running (laWanted). iOS parity: setMuted → checkLocalAudioAlive. */
                        if (!m) checkLocalAudioAlive("unmute")
                    }
                }
                "reconnect" -> {
                    // Kiwi: behave like UberSDR — pause disconnects but keeps the
                    // disconnect card (▶), play does a full reconnect. JS closes/
                    // reopens its WS off the VibeDataSaver* events these emit.
                    mainHandler.post { if (m) disconnectForPause() else resumeFromDataSaver() }
                }
                else -> {
                    // OWRX ("release"): pause disconnects AND drops the card (an
                    // OWRX reconnect resets the server profile, so no play-to-
                    // reconnect). JS closes its WS off VibeMuted + shows a prompt.
                    if (m) mainHandler.post { stopExternalAudio() }
                }
            }
            return
        }
        // UberSDR — Pause = disconnect, Play = reconnect (disconnect card + ▶).
        mainHandler.post {
            if (m && recArmed) {
                /* ★★ beta93 A RECORDING KEEPS THE STREAM (Stuart 11-24: APRS muted, the pause closed the audio WS and a
                 *  90 s recording came out 5 s long): the speaker is silent (muted) and the recorder keeps writing. */
                updatePlaybackState(PlaybackStateCompat.STATE_PAUSED)
                updateNotification()
            } else if (m) {
                disconnectForPause()
            } else if (dataSaverDisconnected) {
                resumeFromDataSaver()
            } else {
                updatePlaybackState(PlaybackStateCompat.STATE_PLAYING)
                updateNotification()
            }
        }
    }

    // ── Pause = disconnect / Play = reconnect ────────────────────────────────

    private fun disconnectForPause() {
        if (dataSaverDisconnected) return
        dataSaverDisconnected = true
        abandonAudioFocus()                       // release the audio route
        ws?.close(1001, "paused"); ws = null
        packetQueue.clear()
        // Keep the foreground notification + session so ▶ reconnects; show it as
        // a clearly "Disconnected" card (see nowPlaying* / refreshArtwork).
        mainHandler.post {
            updatePlaybackState(PlaybackStateCompat.STATE_PAUSED)
            updateMetadataSession(); updateNotification()
        }
        emitEvent("VibeDataSaverDisconnect") { }
    }

    private fun resumeFromDataSaver() {
        if (!dataSaverDisconnected) return
        // Don't reopen the old session — a partial reopen lands in a broken
        // half-state. Hand off to JS for a full from-scratch reconnect (new uuid
        // → fresh startAudioEngine, which clears the disconnected state). The flag
        // stays set until then so the watchdog won't revive the stale socket.
        emitEvent("VibeDataSaverResume") { }
    }

    /** JS calls this when a reconnect attempt fails (server full / rate-limited)
     *  so the notification tells the user to open the app. */
    fun setReconnectFailedNative(failed: Boolean) {
        reconnectFailed = failed
        if (failed) dataSaverDisconnected = false
        mainHandler.post {
            // COMPUTE the state (matching iOS updateNowPlaying) — don't hardcode
            // PAUSED. JS calls setReconnectFailed(false) on every successful
            // connect, which used to flip a freshly-PLAYING session to PAUSED
            // (the media card stuck on a play button / pause-play spring). Only
            // pause when actually failed / disconnected / muted.
            val playing = !reconnectFailed && !dataSaverDisconnected && !muted
            updatePlaybackState(if (playing) PlaybackStateCompat.STATE_PLAYING else PlaybackStateCompat.STATE_PAUSED)
            updateMetadataSession(); updateNotification()
        }
    }

    private fun requestAudioFocus() {
        val attrs = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
            .build()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val req = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(attrs)
                .setOnAudioFocusChangeListener(focusListener, mainHandler)
                .build()
            audioFocusRequest = req
            audioManager.requestAudioFocus(req)
        } else {
            @Suppress("DEPRECATION")
            audioManager.requestAudioFocus(
                focusListener, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN)
        }
    }

    private fun abandonAudioFocus() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            audioFocusRequest?.let { audioManager.abandonAudioFocusRequest(it) }
            audioFocusRequest = null
        } else {
            @Suppress("DEPRECATION")
            audioManager.abandonAudioFocus(focusListener)
        }
    }

    // ── External PCM audio (OWRX/Kiwi) ───────────────────────────────────────
    // The WS + decode live in JS; JS pushes raw 16-bit mono PCM and we just play
    // it. A dedicated AudioTrack (recreated when the rate changes) plays at the
    // pushed rate — Android resamples to the device rate, so the DAB speed
    // correction (JS under-states the rate) works the same as on iOS. Background
    // audio survives because the foreground service keeps the app + JS alive.
    @Volatile private var extTrack: AudioTrack? = null
    private var extRate = 0
    private var extChannels = 1
    private var extThread: Thread? = null
    // (rate, channels, interleaved int16 samples)
    private val extQueue = LinkedBlockingDeque<Triple<Int, Int, ShortArray>>(64)
    /* ★★★ A PRE-ROLL FOR BURSTY DECODERS, AND ONLY FOR THEM.
     *  ★★★ THE FAULT: this writer polls for 250 ms and, finding nothing, writes nothing — so the
     *      AudioTrack starves and glitches. That is fine for a source that trickles, and wrong for
     *      one that BURSTS: DRM decodes in 400 ms frames, so OWRX hands over a whole frame at once
     *      and then says nothing for longer than the poll. Every frame boundary was an underrun.
     *      Michael (DL8LDN), issue #22: "using DRM have audio drop outs. Using OWRX in Browser
     *      works ok to the same time and signal." The browser buffers deeply; we had no cushion.
     *  ★★ iOS had already grown a 220 ms pre-roll for the same class of gap (an RTL gain change
     *     costs ~40 ms of hardware audio) — Android never did, which is why the two platforms
     *     behaved differently on identical streams.
     *  ★ ARMED BY MODE, at Stuart's direction: "only engage the larger buffer if DRM is actively
     *    selected". 0 = off, and every other mode keeps today's latency exactly. */
    @Volatile private var extBurstMs = 0
    private val extQueuedFrames = java.util.concurrent.atomic.AtomicInteger(0)
    @Volatile private var extPrimed = false

    fun startExternalAudio(rate: Int, pauseMode: String = "release") {
        Log.i(TAG, "startExternalAudio $rate pauseMode=$pauseMode")
        stopEngine()                       // tear down any opus path
        externalAudio = true
        externalPauseMode = pauseMode
        running = true
        muted = false
        dataSaverDisconnected = false
        reconnectFailed = false
        lastArtworkKey = ""
        packetCount = 0
        lastPacketAt = SystemClock.elapsedRealtime()
        extQueue.clear(); extQueuedFrames.set(0); extPrimed = false
        requestAudioFocus()
        startExtWriter()
        mediaSession?.isActive = true
        updateMetadataSession()
        updatePlaybackState(PlaybackStateCompat.STATE_PLAYING)
        startForegroundMedia()
    }

    // channels: 1=mono (OWRX/Kiwi, local narrow modes), 2=interleaved stereo
    // (local WFM). Samples are interleaved L,R for stereo.
    fun pushExternalPcm(base64: String, rate: Int, channels: Int = 1) {
        if (!externalAudio || muted) return
        val bytes = try { Base64.decode(base64, Base64.DEFAULT) } catch (e: Exception) { return }
        val n = bytes.size / 2
        if (n == 0) return
        val shorts = ShortArray(n)
        ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(shorts)
        lastPacketAt = SystemClock.elapsedRealtime()
        packetCount++
        val ch = if (channels == 2) 2 else 1
        if (extQueue.offer(Triple(rate, ch, shorts)))       // drop when full (backpressure)
            extQueuedFrames.addAndGet(shorts.size / ch)
    }

    /** ★ Arm or disarm the bursty-decoder pre-roll. ms <= 0 restores today's behaviour exactly.
     *  Called from the OWRX adapter on a mode change — see extBurstMs. */
    fun setAudioBurstDepth(ms: Int) {
        val v = if (ms > 0) ms.coerceIn(100, 3000) else 0
        if (v != extBurstMs) {
            Log.i(TAG, "external audio burst pre-roll ${extBurstMs}ms -> ${v}ms")
            extBurstMs = v
            extPrimed = false
        }
    }

    fun stopExternalAudio() {
        Log.i(TAG, "stopExternalAudio")
        externalAudio = false
        externalPauseMode = "release"
        laWanted = false; closeLocalAudioConn(); lastLocalTune = null
        running = false
        extGen++
        extThread?.interrupt(); extThread = null
        extQueue.clear()
        abandonAudioFocus()
        mediaSession?.isActive = false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) stopForeground(STOP_FOREGROUND_REMOVE)
        else { @Suppress("DEPRECATION") stopForeground(true) }
    }

    // ── Local hardware audio (V4) — native /ws/audio consumer ────────────────
    // The on-device shim serves demodulated PCM on ws://127.0.0.1:<port>/ws/audio.
    // We read it HERE (OkHttp, native) rather than in JS so audio + the media card
    // survive backgrounding — the foreground service keeps the process (and the
    // in-process shim) alive. JS owns only the spectrum WS, which it pauses in the
    // background to save power. Tune/mode/bandwidth changes ride this same WS as
    // JSON (sendLocalTune), since that's the shim's control channel.
    @Volatile private var localAudioWs: WebSocket? = null
    /** Full ws/wss base incl. any /r/<id> prefix; "" = build it from host:port. */
    @Volatile private var localWsBase: String = ""
    @Volatile private var lastLocalTune: String? = null

    private var laBytes = 0            // bytes since the last report (see onMessage)
    private var laBytesAt = 0L
    /** startLocalAudio has been asked for and nothing has ended it — the ONLY licence to reconnect. */
    @Volatile private var laWanted = false
    /** The socket's full URL, kept so a reopen reaches the same radio with the same credentials. */
    @Volatile private var laUrl: String? = null
    /** ★★★ MAY A REOPEN SAY `tune`? Only where the FIRST open was allowed to — JS sends an EMPTY
     *  initial tune on a SHARED DIAL. Recovery is not a user action (the shared-dial contract), so
     *  a reopened socket on a room's dial says nothing; on the listener's own dial it restates
     *  their tune exactly as the first hello did. */
    @Volatile private var laAssert = false
    /** The server refused or ended this listener (busy, evicted, cooldown…). JS owns the next step. */
    @Volatile private var laTerminal = false
    /** Consecutive reopens with no audio since — drives the back-off; the first frame clears it. Main. */
    @Volatile private var laRetries = 0
    /** Bumped on every open/close; a callback from a superseded socket finds a stale value. */
    private val laGen = java.util.concurrent.atomic.AtomicInteger(0)
    private val laLock = Any()
    /** Bumped by every liveness check, so only the latest one's deferred verdict acts. Main. */
    private var laReviveGen = 0
    /** elapsedRealtime of the last binary frame (written on OkHttp's reader thread). */
    @Volatile private var laLastFrameAt = 0L

    /** ★★★ NO DEFAULT ON wsBase. It had one, and the default is precisely why a caller that never
     *      passed it compiled cleanly and shipped: onStartCommand dropped the value and Kotlin
     *      quietly supplied "". An empty base is still MEANINGFUL — local hardware on loopback has
     *      no `/r/<id>` prefix and no TLS — so the empty string must be passed DELIBERATELY by
     *      every caller rather than arrived at by omission. Required here, the compiler is the
     *      thing that notices next time. */
    fun startLocalAudio(host: String, port: Int, initialTune: String, authSuffix: String,
                        wsBase: String) {
        // ★ Trailing slash removed once, here: the caller may hand us either form and
        //   "$base//ws/audio" is a 404 that reads as "the server has no audio".
        localWsBase = wsBase.trimEnd('/')
        Log.i(TAG, "startLocalAudio $host:$port base='$localWsBase'")
        if (port <= 0) return
        val h = if (host.isNotEmpty()) host else "127.0.0.1"
        startExternalAudio(48_000, "resume")   // external PCM engine; local pause = mute
        lastLocalTune = if (initialTune.isNotEmpty()) initialTune else null
        // authSuffix is "&vs_nonce=…&vs_auth=…"; /ws/audio has no query so it needs
        // a leading "?" rather than "&".
        val authQ = if (authSuffix.isNotEmpty()) "?" + authSuffix.removePrefix("&") else ""
        // ★ wsBase wins when supplied — it already carries scheme, host, port and any
        //   /r/<id> prefix. The host:port form remains for local hardware on loopback.
        laUrl = if (localWsBase.isNotEmpty()) "$localWsBase/ws/audio$authQ"
                else "ws://$h:$port/ws/audio$authQ"
        laAssert = initialTune.isNotEmpty()
        laTerminal = false
        laRetries = 0
        // ★ AFTER startExternalAudio: its stopEngine withdraws the licence (see laWanted).
        laWanted = true
        openLocalAudioConn(reconnect = false)
    }

    /** The same socket address with a new query — a renewed admin ticket for the NEXT open only.
     *  The socket that is open now is left alone. */
    fun refreshLocalAudioAuth(authSuffix: String) {
        val cur = laUrl ?: return
        val root = cur.substringBefore("/ws/audio")
        val authQ = if (authSuffix.isNotEmpty()) "?" + authSuffix.removePrefix("&") else ""
        laUrl = "$root/ws/audio$authQ"
    }

    /** Open (or reopen) the local audio socket to `laUrl`. `reconnect` = recovery, not a start: the
     *  hello `tune` is then sent only where the first open was allowed to send one (see laAssert).
     *  iOS parity: VibePowerModule.openLocalAudioConn. */
    private fun openLocalAudioConn(reconnect: Boolean) {
        val url = laUrl ?: return
        val client = httpClient ?: OkHttpClient.Builder()
            .pingInterval(20, TimeUnit.SECONDS)
            .also { VibePinnedTls.applyTo(it) }   // ★ the server's certificate pin, if the user made one (GitHub #52)
            .build().also { httpClient = it }
        if (reconnect) Log.i(TAG, "local audio socket reopening: $url")
        // ★ Under laLock: stopLocalAudio arrives on the JS module thread while a reopen runs on
        //   main, and an unlocked swap can leave the NEW socket open after the stop cancelled the
        //   old one — an orphan the server still counts as a listener.
        synchronized(laLock) {
            if (!laWanted) return
            closeLocalAudioConnLocked()
            val gen = laGen.get()
            localAudioWs = client.newWebSocket(Request.Builder().url(url).build(),
                localAudioListener(gen, reconnect, url))
        }
    }

    /** Supersede the current socket (every callback it still delivers finds a stale generation)
     *  and cancel it. Does NOT withdraw the licence — callers that end the session clear laWanted. */
    private fun closeLocalAudioConn() { synchronized(laLock) { closeLocalAudioConnLocked() } }

    /* ★★ V12 PRESENCE — THE GOODBYE WHEN THE APP IS CLOSED (Stuart 2026-11-24: "i also closed down the app a minute ago
     *  but its still holding a slot on the xcover"). A VibeServer holds a session whose sockets all drop for three
     *  minutes, because a suspended phone looks the same as a closed app. JS says `leave` when the person leaves the
     *  server screen (VibeServerWsClient.destroy), but a swipe from Recents never reaches JS. So the audio pump — the one
     *  VibeServer socket that is ours here, and the one still open in the background — says it, and closes with 1001
     *  "going away" (closeLocalAudioConn's cancel() would drop the queued frame). The server releases the place at once.
     *  ★ Only while a session is wanted (laWanted): a pause (data saver, the silent-decoder mute) never comes here.
     *  ★ Bounded: up to 300 ms for OkHttp's writer to put the frames on the wire — the process may die soon after. */
    private fun goodbyeLocalAudio(why: String) {
        val w: WebSocket = synchronized(laLock) {
            val cur = if (laWanted) localAudioWs else null
            if (cur != null) {
                laWanted = false
                laGen.incrementAndGet()      // ★ supersede its callbacks — nothing reopens it
                localAudioWs = null
            }
            cur
        } ?: return
        Log.i(TAG, "presence: $why — telling the server we are leaving")
        w.send("{\"type\":\"leave\"}")
        w.close(1001, "going away")
        val until = android.os.SystemClock.uptimeMillis() + 300
        while (w.queueSize() > 0 && android.os.SystemClock.uptimeMillis() < until) {
            try { Thread.sleep(20) } catch (_: InterruptedException) { break }
        }
    }
    private fun closeLocalAudioConnLocked() {
        laGen.incrementAndGet()
        localAudioWs?.cancel(); localAudioWs = null
    }

    private fun localAudioListener(gen: Int, reconnect: Boolean, url: String) =
            object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) {
                    if (gen != laGen.get()) return
                    Log.i(TAG, "local audio WS ready${if (reconnect) " (reopened)" else ""}: $url")
                    clientNr.onConnectionOpen()   // ★★★ b101: values must arrive on THIS connection before NR runs here
                    emitEvent("VibeLocalAudioState") {
                        it.putString("state", if (reconnect) "ready (reopened)" else "ready")
                    }
                    // ★★ The hello. A REOPEN on a shared dial says nothing — see laAssert.
                    if (!reconnect || laAssert) lastLocalTune?.let { webSocket.send(it) }
                }
                /** ★ The shim explains a refusal in TEXT on this socket before it closes — note it,
                 *  so the close that follows is not retried (LA_TERMINAL_TYPES). */
                override fun onMessage(webSocket: WebSocket, text: String) {
                    if (gen != laGen.get()) return
                    // ★★ V12 TWO SERVERS: every text frame to JS too — rare (refusals, STILL LISTENING?), never audio. With
                    //   its screen gone, a background server can say nothing anywhere else (dualServer.ts watchNativeText).
                    if (text.length < 4096) emitEvent("VibeLocalAudioText") { it.putString("text", text) }
                    val type = try { JSONObject(text).optString("type", "") } catch (_: Exception) { "" }
                    if (type in LA_TERMINAL_TYPES) {
                        Log.i(TAG, "local audio socket: the server said '$type' — will not reopen")
                        laTerminal = true
                    }
                }
                override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                    webSocket.close(1000, null)
                    scheduleLocalAudioReconnect(gen,
                        "closed by the server ($code${if (reason.isNotEmpty()) " $reason" else ""})")
                }
                override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                    scheduleLocalAudioReconnect(gen, "closed ($code)")
                }
                override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                    if (gen != laGen.get()) return
                    // ★ Proof of life for checkLocalAudioAlive — stamped BEFORE the mute drop below:
                    //   the server keeps sending while we are muted, so a frame is a frame.
                    laLastFrameAt = SystemClock.elapsedRealtime()
                    if (laRetries != 0) mainHandler.post { laRetries = 0 }   // main owns it
                    try {
                    // ★★ COUNT EVERY BYTE THAT CROSSED THE LINK — BEFORE any early return, because
                    //    a frame we drop still cost bandwidth. Without this the connection readout
                    //    is SPECTRUM ONLY: it once showed 12 KB/s while the link carried 198, and
                    //    that hid the real problem for months (see LocalAudioPlayer.onBytes).
                    //    Android has never reported this — the JS reader that used to do the
                    //    counting is the iOS path, and Android has always used this native pump.
                    //    iOS gained it 2026-08-02 when its socket went native too; this is Android
                    //    catching up so both platforms tell the truth.
                    // ★ ~2 Hz, not per packet: the readout updates about once a second, and fifty
                    //   bridge events a second to feed it would cost more than it reports.
                    laBytes += bytes.size
                    val nowMs = System.currentTimeMillis()
                    if (nowMs - laBytesAt >= 500) {
                        val n = laBytes
                        laBytes = 0
                        laBytesAt = nowMs
                        emitEvent("VibeLocalAudioBytes") { it.putInt("bytes", n) }
                    }
                    if (!externalAudio || muted) return
                    val b = bytes.toByteArray()
                    if (b.size <= 6) return
                    // Frame: [0]=channels, [1]=format, [2..5]=rate LE, then payload.
                    // Formats: 0 = raw int16 PCM, 1 = IMA-ADPCM mono, 2 = IMA-ADPCM mid/side,
                    //          3 = OPUS.
                    // ★★★ EVERY FORMAT IS NAMED, and an unknown one is DROPPED. This used to be
                    // "1, 2 -> adpcm, else -> raw PCM", which was true while raw was the only
                    // other case. Opus then arrived as format 3, landed in `else`, and its
                    // compressed bytes were played as samples — a loud buzz on every local radio
                    // on Android, with a normal spectrum beside it (Stuart, 2026-07-27).
                    // ★★ An `else` that means "the other one" cannot survive a third case. Decode
                    // what we know and drop what we do not: silence is a bug you go and look for,
                    // a buzz is one you blame on the radio.
                    val rate = ByteBuffer.wrap(b, 2, 4).order(ByteOrder.LITTLE_ENDIAN).int
                    if (rate <= 0) return
                    var format = b[1].toInt() and 0xFF
                    /* ★★★ b101 FORMAT 6 = format 3/0 with the server's per-frame NR values in front (vibe_nr_side.h) — only
                     *  ever sent to a socket that asked (nrside=1). Unwrapped here; the values drive VibeClientNr below. */
                    var off = 6
                    var side: VibeClientNr.Parsed? = null
                    if (format == VibeClientNr.FORMAT) {
                        side = VibeClientNr.parse(b) ?: return
                        format = side.inner; off = side.payloadOffset
                        if (format != 3 && format != 0) return
                    }
                    if (format == 0 || format == 3) clientNr.noteFrame(side != null, SystemClock.elapsedRealtime())
                    // ★★★ V12 PER-VFO RECORDING (format 5): one VFO's own audio — never played; its track decodes and
                    //     writes it on its own thread (VfoTrack.kt)
                    if (format == 5) {
                        if (b.size > 8) { val v = b[6].toInt() and 0xFF; if (v in 0..2) VfoTrack.tracks[v].feed(b) }   // ★★ V12 2 = the clean minute (EXPORT FOR ANALYSIS)
                        return
                    }
                    val out: Triple<Int, Int, ShortArray>? = when (format) {
                        1, 2 -> {
                            val count = if (b.size >= 8) (b[6].toInt() and 0xFF) or ((b[7].toInt() and 0xFF) shl 8) else 0
                            // ★ The header's sample count must fit the bytes that actually arrived —
                            //   a truncated frame is dropped and counted, never read past its end.
                            if (count > 0 && b.size < 8 + 4 + (count + 1) / 2) {
                                noteBadAudioFrame("local", IllegalArgumentException(
                                    "truncated ADPCM frame: count=$count size=${b.size}"))
                                null
                            } else if (count <= 0) null else {
                                val nb = (count + 1) / 2
                                val mid = adpcmDecodeBlock(b, 8, count)
                                if (format == 2 && b.size >= 8 + 4 + nb + 4 + nb) {
                                    val side = adpcmDecodeBlock(b, 8 + 4 + nb, count)
                                    val s = ShortArray(count * 2)
                                    for (i in 0 until count) {
                                        val m = mid[i].toInt(); val sd = side[i].toInt()
                                        s[i * 2]     = (m + sd).coerceIn(-32768, 32767).toShort()
                                        s[i * 2 + 1] = (m - sd).coerceIn(-32768, 32767).toShort()
                                    }
                                    Triple(rate, 2, s)
                                } else Triple(rate, 1, mid)
                            }
                        }
                        3 -> {
                            // OPUS — decoded by libopus in our own native lib (the same one that
                            // encodes it server-side). Stateful across packets, so no per-frame
                            // decoder churn and no click at frame boundaries.
                            val channels = if ((b[0].toInt() and 0xFF) == 2) 2 else 1
                            val pkt = b.copyOfRange(off, b.size)
                            val pcm = VibeLocalSDR.opusDecode(pkt, rate, channels)
                            if (pcm == null) null else {
                                clientNr.process(pcm, channels, rate, side, SystemClock.elapsedRealtime())   // ★★★ b101 client NR
                                Triple(rate, channels, pcm)
                            }
                        }
                        0 -> {
                            val channels = b[0].toInt() and 0xFF
                            val n = (b.size - off) / 2
                            if (n <= 0) null else {
                                val shorts = ShortArray(n)
                                ByteBuffer.wrap(b, off, n * 2).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(shorts)
                                clientNr.process(shorts, if (channels == 2) 2 else 1, rate, side, SystemClock.elapsedRealtime())   // ★★★ b101 client NR
                                Triple(rate, if (channels == 2) 2 else 1, shorts)
                            }
                        }
                        4 -> {
                            /* ★★★ DAB+ AAC, AND IT IS NOT OURS TO DECODE. Stuart, 2026-09-08:
                             * "dab+ audio should always be handled on the server the client
                             * shouldnt do anything other then play the Opus audio."
                             * The server decodes DAB+ with the platform's own decoder and fans it
                             * out as PCM or Opus exactly like MP2 and FM, so this frame arriving
                             * at all means that server has no working AAC decoder. The fix belongs
                             * THERE — a client-side decoder would be the third copy of a job that
                             * is already done once, with the same class of bug each time.
                             * ★ Named rather than left to the `else`, so the log says what is
                             *   actually wrong instead of "unknown format". */
                            if (unknownFormatLogged.compareAndSet(false, true)) {
                                Log.w(TAG, "local audio: server sent DAB+ AAC (format 4) — it has "
                                         + "no server-side AAC decoder; DAB+ audio is silent")
                            }
                            null
                        }
                        else -> {
                            // A format this build does not know. Dropping it is the only safe
                            // answer — see the note above.
                            if (unknownFormatLogged.compareAndSet(false, true)) {
                                Log.w(TAG, "local audio: unknown frame format $format — dropping")
                            }
                            null
                        }
                    } ?: return
                    lastPacketAt = SystemClock.elapsedRealtime()
                    packetCount++
                    extQueue.offer(out)  // drop when full
                    } catch (e: Exception) {
                        // ★★★ ONE BAD FRAME COSTS ONE FRAME. An exception here is thrown on OkHttp's
                        //     reader thread, where it is UNCAUGHT — and an uncaught exception on any
                        //     thread kills the whole Android process. A truncated ADPCM frame did
                        //     exactly that (b[7] on a 7-byte frame; a count larger than its data).
                        //     Now it is dropped, counted and logged at most every 10 s.
                        noteBadAudioFrame("local", e)
                    }
                }
                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                    if (gen != laGen.get()) return
                    Log.w(TAG, "local audio WS failure: ${t.message}")
                    emitEvent("VibeLocalAudioState") { it.putString("state", "failed: ${t.message}") }
                    scheduleLocalAudioReconnect(gen, "failure: ${t.message}")
                }
            }

    /* ★★★ A DEAD SOCKET IS REOPENED — ONCE PER DEATH, WITH A BACK-OFF (2, 4, 8, 15, 15… s).
     *  iOS parity: VibePowerModule.scheduleLocalAudioReconnect (722504ab, the DAB "resumed but
     *  silent" fault). Here onFailure only LOGGED, so a socket the server dropped stayed dead until
     *  the user left the server and came back — the only thing that ever called startLocalAudio.
     *  Reached from onFailure, onClosing and onClosed, several of which fire for ONE death: the
     *  first to land on main bumps laGen and the rest find a stale generation. Posted to main, so
     *  OkHttp's reader thread never waits on anything here.
     *  ★★ NOT after a refusal (busy, evicted, cooldown…, see LA_TERMINAL_TYPES): JS shows the card
     *     and owns the next step; retrying would hammer a busy radio and disturb whoever holds it.
     *  ★ Same URL, same session id, same credentials — the server re-affirms our slot. */
    private fun scheduleLocalAudioReconnect(gen: Int, why: String) {
        mainHandler.post {
            if (!laWanted || laGen.get() != gen) return@post
            closeLocalAudioConn()                 // supersede this connection's remaining callbacks
            val next = laGen.get()
            if (laTerminal) {
                Log.i(TAG, "local audio socket ended ($why) after a refusal — not reopening")
                return@post
            }
            val attempt = laRetries
            laRetries += 1
            val delayMs = min(15_000L, 2_000L shl min(attempt, 3))   // 2, 4, 8, 15, 15…
            Log.i(TAG, "local audio socket lost ($why) — reopening in ${delayMs / 1000} s")
            mainHandler.postDelayed({
                if (laWanted && laGen.get() == next) openLocalAudioConn(reconnect = true)
            }, delayMs)
        }
    }

    /** ★★★ IS THE LOCAL AUDIO SOCKET ACTUALLY DELIVERING? Asked when the app comes back to the
     *  front (JS) and on an unmute. The server sends a frame every ~20 ms whether or not we play
     *  it, so two seconds of NOTHING after asking is a dead or half-open socket. Reopen it once; a
     *  further death is scheduleLocalAudioReconnect's. Deferred, never judged on the spot: the
     *  instant we return, the last frame is necessarily old even on a healthy socket.
     *  iOS parity: VibePowerModule.reviveLocalAudio / checkLocalAudioAlive. */
    fun reviveLocalAudio() {
        mainHandler.post { checkLocalAudioAlive("app returned to the foreground") }
    }

    /** ★★ A session that is playing must be a FOREGROUND service — if Android demoted it (a "Restricted" phone), the next
     *  step is "Stopping service due to app idle" and silence (the G35, 2026-10-11). Asked only as the app returns to the
     *  front, when a foreground start is allowed; caught anyway, as a refused start must never take the app down. */
    fun reassertForeground() {
        mainHandler.post {
            if (!running || !laWanted) return@post
            try { startForegroundMedia() } catch (e: Exception) {
                Log.w(TAG, "could not put the audio service back in the foreground: ${e.javaClass.simpleName}")
            }
        }
    }

    /** Main thread. */
    private fun checkLocalAudioAlive(why: String) {
        if (!laWanted || laTerminal) return
        laReviveGen += 1
        val rg = laReviveGen
        val asked = SystemClock.elapsedRealtime()
        mainHandler.postDelayed({
            if (!laWanted || laTerminal || laReviveGen != rg) return@postDelayed
            if (laLastFrameAt >= asked) return@postDelayed       // frames are flowing
            Log.i(TAG, "no local audio for 2 s after: $why — reopening the socket")
            laRetries = 0
            openLocalAudioConn(reconnect = true)
        }, 2_000)
    }

    // ── Contained bad frames ────────────────────────────────────────────────
    // ★★ Counted per source, logged at most once per 10 s per source, so a flood of bad frames can
    //    neither crash the process (see the catch in the local audio onMessage) nor drown logcat.
    private val badFrameCounts = java.util.concurrent.ConcurrentHashMap<String, java.util.concurrent.atomic.AtomicLong>()
    private val badFrameLoggedAt = java.util.concurrent.ConcurrentHashMap<String, Long>()
    private fun noteBadAudioFrame(source: String, e: Throwable) {
        val n = badFrameCounts.getOrPut(source) { java.util.concurrent.atomic.AtomicLong() }.incrementAndGet()
        val now = SystemClock.elapsedRealtime()
        val last = badFrameLoggedAt[source] ?: 0L
        if (last == 0L || now - last >= 10_000) {
            badFrameLoggedAt[source] = now
            Log.e(TAG, "[fault] $source audio: dropped bad frame ($n total): ${e.message}", e)
        }
    }

    // IMA-ADPCM ('kiwi' flavour) — decode one self-seeded VibeServer block:
    // [predictor int16 LE][index u8][pad] + ceil(count/2) nibble bytes (low nibble
    // first). Matches the shim's adpcmEncodeBlock() and imaAdpcm.ts decoder.
    private fun adpcmDecodeBlock(b: ByteArray, off: Int, count: Int): ShortArray {
        var predictor = ((b[off].toInt() and 0xFF) or ((b[off + 1].toInt() and 0xFF) shl 8)).toShort().toInt()
        var index = (b[off + 2].toInt() and 0xFF).coerceIn(0, 88)
        val out = ShortArray(count)
        var bi = off + 4
        var s = 0
        while (s < count) {
            val byte = b[bi].toInt() and 0xFF; bi++
            var half = 0
            while (half < 2 && s < count) {
                val nib = if (half == 0) byte and 0x0F else (byte ushr 4) and 0x0F
                val step = ADPCM_STEP[index]
                var diff = step shr 3
                if (nib and 1 != 0) diff += step shr 2
                if (nib and 2 != 0) diff += step shr 1
                if (nib and 4 != 0) diff += step
                if (nib and 8 != 0) diff = -diff
                predictor = (predictor + diff).coerceIn(-32768, 32767)
                index = (index + ADPCM_INDEX[nib]).coerceIn(0, 88)
                out[s++] = predictor.toShort()
                half++
            }
        }
        return out
    }

    /** Forward a tune/mode/bandwidth change to the shim over the audio WS. Also
     *  refresh the media metadata from the tune itself (frequency/mode) so the
     *  now-playing title updates instantly when skipping in the BACKGROUND — JS's
     *  setNowPlaying is debounced and Android throttles its timers when backgrounded,
     *  so the title would otherwise lag. JS still refines it (station name) on the
     *  next foreground tick. Mirrors the UberSDR tuneByStep behaviour. */
    /** ★★ V12 TWO SERVERS: say something on the local audio socket WITHOUT it becoming the tune a reopen repeats — the
     *  card's "I'm still here" (a ping) to a background server. A person's tap, never automatic. */
    fun sendLocalText(json: String) { localAudioWs?.send(json) }

    /** ★★ beta73: replace the hello a reconnect replays with the SERVER's dial, sending nothing. Only a tune through
     *  sendLocalTune ever updated it, so a band moved from the server's side (ISM's BANDS) left a stale one, replayed
     *  on every return from the background (Stuart's video, 2026-11-13: 868.600 → 867.197). Only while running. */
    fun noteLocalTune(json: String) {
        if (json.isNotEmpty() && laWanted && laAssert) lastLocalTune = json   // ★ a shared dial replays nothing anyway
    }

    fun sendLocalTune(json: String) {
        lastLocalTune = json
        localAudioWs?.send(json)
        try {
            val o = JSONObject(json)
            val f = o.optLong("frequency", -1)
            val m = o.optString("mode", "")
            if (f > 0) currentFreq = f
            if (m.isNotEmpty()) currentMode = m
            npTitle = null; npArtist = null   // fall back to "freq · mode" until JS catches up
            scheduleNowPlaying()
        } catch (_: Exception) { }
    }

    fun stopLocalAudio() {
        Log.i(TAG, "stopLocalAudio")
        // ★ Withdraw the licence to reconnect FIRST, so a reopen already queued finds nothing to do.
        laWanted = false; closeLocalAudioConn()
        lastLocalTune = null
        stopExternalAudio()
    }

    // ── FM-DX Webserver audio (v7) — native MP3-over-WS consumer ──────────────
    // The FM-DX server streams headerless MP3 frames on <base>/audio (3LAS, after
    // a {"type":"fallback","data":"mp3"} handshake). We read + MediaCodec-decode
    // it HERE (native) so audio + the media card survive backgrounding, then push
    // the PCM through the shared external-audio writer/track. The /text (tune,
    // RDS, SNR) and /chat sockets stay in JS. Reuses externalAudio=true for the
    // ext writer + watchdog-skip; fmdxAudio adds the WS + power-saving pause.
    @Volatile private var fmdxAudio = false
    private var fmdxBase = ""
    @Volatile private var fmdxWs: WebSocket? = null
    @Volatile private var fmdxGen = 0                 // supersede in-flight receives/reconnects
    private var mp3Thread: Thread? = null
    private val mp3Queue = LinkedBlockingDeque<ByteArray>(64)
    private var mp3Codec: MediaCodec? = null
    private var mp3PtsUs = 0L
    private var mp3Rate = 44_100
    private var mp3Ch = 2

    fun startFmdxAudio(baseUrl: String) {
        Log.i(TAG, "startFmdxAudio $baseUrl")
        if (baseUrl.isEmpty()) return
        startExternalAudio(48_000, "resume")   // sets up the ext writer + track + media card
        fmdxAudio = true
        fmdxBase = baseUrl
        mp3Queue.clear()
        startMp3DecodeThread()
        openFmdxWs()
    }

    fun stopFmdxAudio() {
        Log.i(TAG, "stopFmdxAudio")
        fmdxAudio = false
        closeFmdxWs()
        mp3Thread?.interrupt(); mp3Thread = null
        mp3Queue.clear()
        stopExternalAudio()
    }

    private fun fmdxWsUrl(base: String): String {
        var s = base.trim().trimEnd('/')
        s = when {
            s.startsWith("https://") -> "wss://" + s.removePrefix("https://")
            s.startsWith("http://") -> "ws://" + s.removePrefix("http://")
            s.startsWith("ws://") || s.startsWith("wss://") -> s
            else -> "wss://$s"
        }
        return "$s/audio"
    }

    private fun closeFmdxWs() {
        fmdxGen++                       // any pending receive/reconnect for the old gen no-ops
        fmdxWs?.cancel(); fmdxWs = null
    }

    private fun openFmdxWs() {
        val base = fmdxBase
        if (base.isEmpty()) return
        fmdxGen++
        val gen = fmdxGen
        val client = httpClient ?: OkHttpClient.Builder()
            .readTimeout(0, TimeUnit.MILLISECONDS)
            .pingInterval(20, TimeUnit.SECONDS)
            .also { VibePinnedTls.applyTo(it) }   // ★ the server's certificate pin, if the user made one (GitHub #52)
            .build().also { httpClient = it }
        val url = fmdxWsUrl(base)
        Log.i(TAG, "opening fmdx audio WS: $url")
        fmdxWs?.cancel()
        fmdxWs = client.newWebSocket(Request.Builder().url(url).build(),
            object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) {
                    // 3LAS fallback handshake — request MP3 (matches the iOS path).
                    webSocket.send("{\"type\":\"fallback\",\"data\":\"mp3\"}")
                }
                override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                    if (gen != fmdxGen || !fmdxAudio || muted) return
                    val b = bytes.toByteArray()
                    if (b.isEmpty()) return
                    lastPacketAt = SystemClock.elapsedRealtime()
                    packetCount++
                    if (!mp3Queue.offerLast(b)) { mp3Queue.pollFirst(); mp3Queue.offerLast(b) }
                }
                override fun onMessage(webSocket: WebSocket, text: String) {
                    // Handshake acks / keepalive JSON — audio is binary only.
                }
                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                    if (gen != fmdxGen) return
                    Log.w(TAG, "fmdx audio WS failure: ${t.message} — reconnect in 2s")
                    mainHandler.postDelayed({
                        if (fmdxAudio && !muted && gen == fmdxGen) openFmdxWs()
                    }, 2_000)
                }
            })
    }

    private fun startMp3DecodeThread() {
        mp3Thread?.interrupt()
        val t = Thread({
            try { mp3DecodeLoop() }
            catch (e: InterruptedException) { /* normal shutdown */ }
            catch (e: Exception) { Log.e(TAG, "mp3 decode died: ${e.message}", e) }
            finally { releaseMp3Codec() }
        }, "vibesdr-mp3")
        t.priority = Thread.MAX_PRIORITY
        mp3Thread = t
        t.start()
    }

    private fun ensureMp3Codec() {
        if (mp3Codec != null) return
        // Raw (containerless) MP3 stream — no csd needed (unlike opus). The rate/
        // channels passed are only a hint; the decoder corrects them via
        // INFO_OUTPUT_FORMAT_CHANGED (FM-DX serves 44.1k stereo).
        val fmt = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_MPEG, 44_100, 2)
        val c = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_AUDIO_MPEG)
        c.configure(fmt, null, null, 0)
        c.start()
        mp3Codec = c
        mp3PtsUs = 0
        Log.i(TAG, "mp3 decoder created")
    }

    private fun releaseMp3Codec() {
        try { mp3Codec?.stop() } catch (_: Exception) {}
        try { mp3Codec?.release() } catch (_: Exception) {}
        mp3Codec = null
    }

    private fun mp3DecodeLoop() {
        val info = MediaCodec.BufferInfo()
        ensureMp3Codec()
        while (running && fmdxAudio) {
            val pkt = mp3Queue.poll(250, TimeUnit.MILLISECONDS) ?: continue
            if (pkt.isEmpty()) continue
            val c = mp3Codec ?: run { ensureMp3Codec(); mp3Codec } ?: continue
            var fed = false
            var attempts = 0
            while (!fed && attempts < 50 && running) {
                val inIdx = c.dequeueInputBuffer(10_000)
                if (inIdx >= 0) {
                    val ib = c.getInputBuffer(inIdx) ?: break
                    ib.clear()
                    ib.put(pkt, 0, pkt.size)
                    c.queueInputBuffer(inIdx, 0, pkt.size, mp3PtsUs, 0)
                    mp3PtsUs += 26_000   // ~26ms/frame @44.1k — PTS only needs to be monotonic
                    fed = true
                }
                drainMp3(c, info)
                attempts++
            }
            drainMp3(c, info)
        }
    }

    private fun drainMp3(c: MediaCodec, info: MediaCodec.BufferInfo) {
        while (true) {
            val outIdx = c.dequeueOutputBuffer(info, 0)
            when {
                outIdx >= 0 -> {
                    val ob = c.getOutputBuffer(outIdx)
                    if (ob != null && info.size > 0) {
                        val pcm = ByteArray(info.size)
                        ob.position(info.offset)
                        ob.get(pcm, 0, info.size)
                        val n = info.size / 2
                        val shorts = ShortArray(n)
                        ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(shorts)
                        fmdxNr.process(shorts, mp3Ch, mp3Rate, SystemClock.elapsedRealtime())   // ★★ 12-10 this listener's NR
                        extQueue.offer(Triple(mp3Rate, mp3Ch, shorts))   // drop when full (backpressure)
                    }
                    c.releaseOutputBuffer(outIdx, false)
                }
                outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    val f = c.outputFormat
                    mp3Rate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                    mp3Ch = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                    Log.i(TAG, "mp3 out ${mp3Rate}Hz ${mp3Ch}ch")
                }
                else -> return
            }
        }
    }

    /** ★★★ ONE WRITER, ONE TRACK — EACH THREAD OWNS ITS OWN. Play vitals (build 86): an IllegalStateException
     *  in this lambda. The AudioTrack lived in a field three parties released: stopEngine() on the main thread,
     *  ensureExtTrack(), and the writer's own `finally`. startExternalAudio() → stopEngine() → a NEW writer runs
     *  on every connect/reconnect while the OLD one can still be blocked in write() (up to the ~500 ms buffer);
     *  when the old one woke, its finally released the field — which by then held the NEW writer's track — and
     *  the new writer's next write() threw. Now a writer creates, writes to and releases only `mine`, and leaves
     *  the loop as soon as a newer writer exists (extGen). No join: the main thread never waits on audio. */
    @Volatile private var extGen = 0
    private fun startExtWriter() {
        val gen = ++extGen
        val t = Thread({
            // Real audio-thread priority (not just JVM MAX_PRIORITY ≈ nice -8):
            // this thread feeds the AudioTrack, and under the New Architecture the
            // Fabric/worklets/JS threads can preempt it on weak cores (Moto/Unisoc)
            // → bursty writes → AudioTrack underruns → thin/sibilant/breaking audio.
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO)
            var mine: AudioTrack? = null
            var myRate = 0; var myCh = 0
            var binOut = ShortArray(0)   // ★ V12 binaural: this writer's own stereo buffer (two writers may overlap)
            var dualOut = ShortArray(0)  // ★ V12 two servers: this writer's own placed copy (VibeDualAudio.kt)
            try {
                while (running && externalAudio && gen == extGen) {
                    /* ★ Hold back until the cushion exists. Only while a bursty mode is
                     *  selected; re-armed whenever the queue runs dry, because that is exactly
                     *  when the cushion has been spent. See extBurstMs. */
                    val burst = extBurstMs
                    if (burst > 0) {
                        val rate0 = extRate.takeIf { it > 0 } ?: 48000
                        val wantFrames = (rate0.toLong() * burst / 1000L).toInt()
                        if (!extPrimed) {
                            if (extQueuedFrames.get() < wantFrames) { Thread.sleep(10); continue }
                            extPrimed = true
                        } else if (extQueuedFrames.get() == 0) {
                            extPrimed = false
                        }
                    }
                    val item = extQueue.poll(250, TimeUnit.MILLISECONDS)
                    if (item == null) continue
                    extQueuedFrames.addAndGet(-(item.third.size / item.second))
                    /* ★★ V12 BINAURAL TUNING needs two ears, so with it on the track is STEREO whatever the source
                     *  (mono is duplicated first, in VibeBinaural). Toggling it rebuilds the track once, here, like a
                     *  rate change; off, this is the original path exactly. */
                    val bin = VibeBinaural.on
                    // ★★ V12 TWO SERVERS (VibeDualAudio.kt): while paired — or gliding back to the middle after — this
                    //   server is folded to mono and placed in its ear, so the track is stereo. Read ONCE per buffer.
                    val dual = VibeDualMix.primary.engaged()
                    val outCh = if (bin || dual) 2 else item.second
                    if (mine == null || myRate != item.first || myCh != outCh) {
                        mine?.release()
                        mine = buildExtTrack(item.first, outCh, item.second)
                        myRate = item.first; myCh = outCh
                        if (gen == extGen) { extTrack = mine; extWritten = 0L }   // volume changes reach the current writer only
                    }
                    // ★ V12: a recording or the record buffer is listening — it gets what the listener would hear,
                    //   paused or not: the notch, the squelch and binaural run for it too (once, never twice).
                    val tapOn = recArmed || recRing.isOn
                    var pcm = item.third; var pcmN = item.third.size; var pcmCh = item.second
                    if (!muted || tapOn) {
                        notchShorts(item.third, item.second)   // auto notch (network)
                        if (!squelchOpen) java.util.Arrays.fill(item.third, 0)  // squelch gate
                        // ★ Binaural AFTER the squelch and on a copy: the TRANSCRIBER below takes the plain source.
                        //   ★★ The recorder takes the binaural copy (Stuart, 2026-10-18: recordings "properly represent
                        //   what was heard by the user at the time").
                        if (bin) {
                            val frames = item.third.size / item.second
                            if (binOut.size < frames * 2) binOut = ShortArray(frames * 2)
                            pcmN = VibeBinaural.processShorts(item.third, frames, item.second, item.first, binOut)
                            pcm = binOut; pcmCh = 2
                        }
                        // ★★★ The scanner's SSB probe: a copy while binaural is off — never changes the audio
                        else if (VibeBinaural.probeOn) VibeBinaural.probeShorts(item.third, item.third.size / item.second, item.second, item.first)
                    }
                    if (!muted) {
                        // ★★ V12 two servers: placed AFTER the recorder's copy is chosen (pcm stays as heard on its own),
                        //   so a recording is this server as it is, not half of a pair.
                        var playPcm = pcm; var playN = pcmN
                        if (dual) {
                            val frames = pcmN / pcmCh
                            if (dualOut.size < frames * 2) dualOut = ShortArray(frames * 2)
                            playN = VibeDualMix.primary.process(pcm, pcmN, pcmCh, item.first, dualOut)
                            playPcm = dualOut
                        }
                        // ★ A track released under us (it should no longer happen) ends THIS writer, not the app.
                        analyser.feedShorts(pcm, pcmN, pcmCh, item.first)   // ★★ 12-10 (a volatile read when off)
                        try { mine?.write(playPcm, 0, playN); if (gen == extGen) extWritten += (playN / myCh).toLong() }  // blocking = backpressure
                        catch (e: IllegalStateException) { Log.w(TAG, "ext AudioTrack gone mid-write: ${e.message}"); break }
                    }
                    // ★ V12: the on-device transcriber — squelch applied (muted audio skips the gate above, so say so).
                    VibeTranscribeTap.feed(item.third, item.third.size, item.first, item.second, !squelchOpen)
                    // The recorder + record buffer (the UberSDR decode loop isn't running on this path).
                    if (tapOn) recTapShorts(pcm, pcmN, pcmCh, item.first)
                }
            } catch (e: InterruptedException) {
                // normal shutdown
            } finally {
                try { mine?.release() } catch (_: Throwable) {}
                if (extTrack === mine) { extTrack = null; extRate = 0 }   // only if nobody newer has replaced it
            }
        }, "vibesdr-ext")
        t.priority = Thread.MAX_PRIORITY
        extThread = t
        t.start()
    }

    /** Build and start a stream AudioTrack. The CALLER owns it (see startExtWriter) and must release it. */
    private fun buildExtTrack(rate: Int, channels: Int = 1, srcChannels: Int = channels): AudioTrack {
        val mask = if (channels == 2) AudioFormat.CHANNEL_OUT_STEREO else AudioFormat.CHANNEL_OUT_MONO
        val minBuf = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT)
        val t = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build()
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(rate)
                    .setChannelMask(mask)
                    .build()
            )
            .setBufferSizeInBytes(maxOf(minBuf * 4, rate / 2 * 2 * channels))  // ≥500ms — absorb New-Arch scheduling jitter
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
        t.setVolume(volume * pageGain)
        t.play()
        extRate = rate
        // ★ The SOURCE's channels — the recorder reads this, and it is fed the source, not the binaural copy.
        extChannels = srcChannels
        Log.i(TAG, "ext AudioTrack ${rate}Hz ch=$channels")
        return t
    }

    fun setVolumeNative(v: Float) {
        volume = v.coerceIn(0f, 1f)
        applyVolume()
    }

    /** The listener's volume times the page duck (below). Every track's level comes from here. */
    private fun applyVolume() {
        val v = volume * pageGain
        VibeDualMix.masterVolume = v   // ★ V12 two servers: the second voice plays at the same level
        track?.setVolume(v)
        extTrack?.setVolume(v)
    }

    /* ★★ A PAGE WE OPENED PLAYS ITS OWN AUDIO (the Signal Identification Wiki, 2026-10-09 — Stuart: "temporarily mute the
     *  SDR audio so the user doesnt end up with 2 audio sources mixed in together, then when the media element has
     *  finished playing we fade our audio back in"). The wiki opens in a Chrome Custom Tab (src/utils/openWebPage.ts);
     *  its media takes AUDIO FOCUS — usually a PERMANENT loss, which the listener above treats as another media app
     *  taking over for good and STOPS THE SERVICE. While such a page is open any loss is a duck instead: fade to silence
     *  with the stream still running (a shared receiver keeps our place), and fade back when focus returns or the page
     *  closes. pageGain multiplies the listener's own volume; nothing here touches `muted`. */
    @Volatile private var pageOpen = false
    @Volatile private var pageDucked = false
    @Volatile private var pageGain = 1f
    private var pageFadeGen = 0

    fun setPageOpen(open: Boolean) {
        mainHandler.post {
            pageOpen = open
            if (!open && pageDucked) {
                pageDucked = false
                requestAudioFocus()          // ★ we may have lost it for good to the tab; take it back
                fadePage(1f, 800)
            }
        }
    }

    /** Ramp pageGain to `to` over `ms` on the main thread; a newer fade supersedes an older one. */
    private fun fadePage(to: Float, ms: Long) {
        val gen = ++pageFadeGen
        val from = pageGain
        val steps = maxOf(1, (ms / 40).toInt())
        for (i in 1..steps) {
            mainHandler.postDelayed({
                if (gen != pageFadeGen) return@postDelayed
                val f = i.toFloat() / steps
                pageGain = from + (to - from) * f * f
                applyVolume()
            }, i * 40L)
        }
    }

    fun sendRawCommand(json: String) {
        // ★★ Record BEFORE the socket check: a command sent while the socket is down is exactly the
        //    one that must survive to the next one, and `ws ?: return` drops it silently.
        noteSessionCommand(json)
        val sock = ws ?: return
        sock.send(json)
    }

    /* ★★★ THE SESSION STATE IS WHAT WE LAST SAID, NOT A NEW API. Captured here rather than by
     *  asking JS to re-send on reconnect: JS does not know when native reopens this socket (the
     *  sr-flip cycle and the watchdog are native-only), and a second source of truth for socket
     *  state is how two stale copies of the tune ended up fighting over one dial (see _routeTune in
     *  UberSDRWsClient.ts).
     *  ★★ Only UberSDR's `/ws?` audio socket reaches here — a VibeServer serves /ws/audio through
     *     LocalAudioPlayer and never opens this one — so nothing here can move a shared dial. And
     *     nothing here replays a `tune`: frequency and mode ride the URL (see wsUrl). */
    private fun noteSessionCommand(json: String) {
        val obj = try { JSONObject(json) } catch (_: Exception) { return }
        when (val type = obj.optString("type")) {
            "tune" -> {
                // Frequency/mode live in currentFreq/currentMode and go out on the URL. A `tune`
                // carrying filter edges is sendBandwidth — that half we must keep.
                if (obj.has("bandwidthLow") && obj.has("bandwidthHigh")) {
                    wsSessionBwLow = obj.optLong("bandwidthLow")
                    wsSessionBwHigh = obj.optLong("bandwidthHigh")
                }
            }
            "set_audio_gate" -> {
                if (obj.has("min_snr")) wsSessionMinSnr = obj.optDouble("min_snr")
                wsSessionCmds[type] = json
            }
            "set_squelch", "set_agc", "set_dsp", "set_dsp_params", "set_mute", "set_min_margin" ->
                wsSessionCmds[type] = json
            // ★ `ping`, `get_dsp_filters` and the rest are one-shot questions, not state. An
            //   unrecognised command is deliberately NOT remembered: guessing what is state is
            //   worse than a known gap.
            else -> {}
        }
    }

    /** Replay what the URL could not carry, once per socket, from the first audio packet. */
    private fun replaySessionCommands() {
        val sock = ws ?: return
        // ★ Fixed order, not map order: `set_dsp_params` means nothing until `set_dsp` has chosen
        //   the filter the params belong to.
        var n = 0
        for (type in arrayOf("set_mute", "set_agc", "set_squelch", "set_audio_gate",
                             "set_min_margin", "set_dsp", "set_dsp_params")) {
            wsSessionCmds[type]?.let { sock.send(it); n++ }
        }
        if (n > 0) Log.i(TAG, "replayed $n session command(s) on the new audio WS")
    }

    fun revive() {
        mainHandler.post { reviveIfDead(3_000) }
    }

    /** ★★★ A PAUSE THE CALLER KNOWS ABOUT IS NOT A STALL. JS calls this at every DAB transition:
     *  frames arrive for seconds while the server acquires the multiplex and primes the decoder,
     *  and nothing plays. Judged as a fault, the heal rebuilt the pipeline and reopened the socket
     *  mid-acquisition — DAB stopped working on the Sony Lite (Stuart, 2026-09-29). Posted to main:
     *  `heal` is only ever touched there (healTick). Extends, never shortens. */
    fun holdHealing(ms: Long) {
        val m = ms.coerceAtLeast(0)
        mainHandler.post {
            heal.hold(SystemClock.elapsedRealtime(), m)
            Log.i(TAG, "self-heal held for $m ms")
        }
    }

    private fun tuneByStep(direction: Int) {
        if (fmdxAudio || !skipAllowed) return   // a stale notification / headset press — see skipAllowed
        // External (OWRX/Kiwi): tuning lives in JS — delegate so we don't tune the
        // native UberSDR WS (resurrecting a session). JS handles step vs bookmark
        // vs DAB-programme cycling from its own state.
        if (externalAudio || skipMode == "bookmark") {
            emitEvent("VibeSkip") { it.putString("direction", if (direction > 0) "next" else "prev") }
            return
        }
        val newFreq = snapStep(direction)
        currentFreq = newFreq
        // Stale VTS strings (old station name) — fall back until JS catches up
        npTitle = null
        npArtist = null
        sendWsJson(JSONObject().put("type", "tune").put("frequency", newFreq))
        emitEvent("VibeTuned") {
            it.putDouble("frequency", newFreq.toDouble())
            it.putString("mode", currentMode)
        }
        scheduleNowPlaying()
    }

    /** Snap a media-control skip to the step grid, matching the VFO drum: an
     *  off-grid frequency lands on the next/previous multiple of the step; an
     *  on-grid one moves exactly one step. direction +1 = up, -1 = down. */
    private fun snapStep(direction: Int): Long {
        val s = currentStep
        if (s <= 0) return currentFreq.coerceAtLeast(100_000L)
        val snapped = if (direction > 0) (currentFreq / s + 1) * s
                      else ((currentFreq + s - 1) / s - 1) * s
        return snapped.coerceAtLeast(100_000L)
    }

    // ── WebSocket ────────────────────────────────────────────────────────────

    private fun wsUrl(): String {
        var s = currentBase.trim().trimEnd('/')
        s = when {
            s.startsWith("https://") -> "wss://" + s.removePrefix("https://")
            s.startsWith("http://") -> "ws://" + s.removePrefix("http://")
            else -> s
        }
        /* ★★★ A RECONNECT JOINS THE DIAL; IT DOES NOT STATE ONE. `currentFreq` is this service's own
         *  copy, and putting it in the URL of every reconnect is a CONTROL ACTION FROM A CLIENT NOBODY
         *  TOUCHED: the dial may have moved since, by another listener or by this user on another device.
         *  ★★ Stuart, 2026-09-20: "I only tuned on the iPhone and the mac has fought me … There should be 0
         *     control when nothing is touched." Measured from a third socket on the Pi 2 — two apps, each
         *     re-asserting its own stale frequency on reconnect, ping-ponged the dial 96.5 ↔ 96.1 about
         *     three times a second, and it stopped the instant one app was closed.
         *  ★ The FIRST connect of a session still states a frequency: that is the remembered tune being
         *    restored, and it is the one moment this client is entitled to move the radio. */
        /* ★★★ THE URL NEVER STATES A FREQUENCY. NOT EVEN ON THE FIRST CONNECT.
         *  This used to state one when `wsEverConnected` was false, and the flag was reset by every
         *  startAudioEngine — so an ENGINE RESTART (a credential arriving, a forced restart, the
         *  watchdog) re-imposed this client's stale copy on a dial somebody else was using. That is
         *  the hole the reconnect fix did not close, and it is what Stuart measured: his tune to 97.2
         *  snapped back to the Mac's stale 96.6 within 10 ms, twice.
         *  ★★ Stuart, 2026-09-20: "The app should have always taken the servers word as gospel and
         *     never tried to force itself." So the server owns the dial and we ADOPT it. The only
         *     thing that moves the radio is a USER ACTION, which is sendTuneCommand/tuneByStep.
         *  ★ `currentFreq` is now a CACHE written by the server's config (see onMessage), kept for
         *    the lock-screen metadata and the skip grid. It is never transmitted on our behalf. */
        var url = "$s/ws?user_session_id=$currentUuid&format=opus&version=2"
        /* ★★★ …EXCEPT THAT THIS SOCKET ONLY EVER REACHES UberSDR (2026-09-22). `/ws?` is UberSDR's
         *  audio endpoint (a VibeServer serves /ws/audio, via LocalAudioPlayer), and UberSDR gives
         *  every listener their OWN VFO, tuned from this URL. With no frequency it started us on its
         *  default — FT8 audio under an MW readout (Stuart, on both his Mac and iPhone). No shared
         *  dial exists there to protect. Mirror of VibePowerModule.audioWsURL(). */
        if (currentFreq > 0) url += "&frequency=$currentFreq&mode=$currentMode"
        /* ★★★ AND THE FILTER, FOR THE SAME REASON THE FREQUENCY IS HERE. The server reads
         *  `bandwidthLow`/`bandwidthHigh` from this query (websocket.go ~650-672) and applies them
         *  as ONE command with the channel create (~779 — radiod's per-channel queue holds a single
         *  entry, which is why it must be one). Sent afterwards as a message it still lands, but the
         *  session opens on the mode default first, and if the socket dies before we send it a
         *  custom filter is simply gone while the UI still shows it.
         *  ★★ `min_snr` joins it because it is a query parameter too (~683) and a gate that opens
         *     late is audible. Everything else is replayed (replaySessionCommands).
         *  ★ Wide-IQ modes ignore URL bandwidth server-side (~677), so there is no case to add.
         *  ★ Mirror of VibePowerModule.audioWsURL() — one rule, two readers: change both or neither. */
        val bwl = wsSessionBwLow; val bwh = wsSessionBwHigh
        /* ★★★ ONLY WITHIN ±12000 Hz. UberSDR does not ignore an out-of-range bandwidth on the URL —
         *  it REFUSES THE WHOLE CONNECTION and returns (websocket.go:648-666), so a remembered wide
         *  filter would cost the listener all audio, which is far worse than the mode default this
         *  exists to preserve. Out of range: leave it off. (A bypass password lifts the limit server
         *  side, but we cannot know that here.) Mirror of VibePowerModule.audioWsURL(). */
        if (bwl != null && bwh != null &&
            kotlin.math.abs(bwl) <= 12_000L && kotlin.math.abs(bwh) <= 12_000L)
            url += "&bandwidthLow=$bwl&bandwidthHigh=$bwh"
        // -999 is the server's "disabled", which is also its default — nothing to restate.
        wsSessionMinSnr?.let { if (it > -999) url += "&min_snr=$it" }
        // ★★★ NAME OURSELVES HERE TOO, BECAUSE THIS SOCKET USUALLY ARRIVES FIRST. The JS client
        //     delays the spectrum socket a second to let the session register, so it is THIS one
        //     that claims the occupant slot — and it was anonymous, so the server stamped an empty
        //     agent and the owner's admin page listed a VibeSDR session as "browser / unknown"
        //     while the connection log, written from the spectrum socket, named it correctly
        //     (Stuart, 2026-08-14). A query parameter is the only thing a WebSocket client can
        //     always control; the header is not ours to set (see UberSDRClient's CLIENT_Q).
        // ★ Same shape as the JS USER_AGENT — operators write filter rules against this string, so
        //   only the version may move.
        url += "&client=" + java.net.URLEncoder.encode(
            "VibeSDR/" + BuildConfig.VERSION_NAME + " (+https://vibesdr.net)", "UTF-8")
        if (bypassPassword.isNotEmpty()) {
            url += "&password=" + java.net.URLEncoder.encode(bypassPassword, "UTF-8")
        }
        // ★★★ AND THE OWNER'S ADMIN CREDENTIAL. This socket is opened HERE, not by the JS client,
        //     and carried only the bypass PIN — so on a busy receiver it was refused ("audio WS
        //     refused — server busy … no credential") while the spectrum socket, which does carry
        //     one, evicted the occupant and took the slot. The owner held their own radio in
        //     silence. The browser and Jr have always put it on BOTH sockets; the phone could not,
        //     because this engine's interface had nowhere to put it.
        // ★ Already percent-safe and already carrying its leading '&' — the same string the
        //   spectrum socket appends, built once in JS so the two cannot disagree.
        url += adminSuffix
        return url
    }

    private fun openWs() {
        val client = httpClient ?: OkHttpClient.Builder()
            .readTimeout(0, TimeUnit.MILLISECONDS)
            .pingInterval(20, TimeUnit.SECONDS)
            .also { VibePinnedTls.applyTo(it) }   // ★ the server's certificate pin, if the user made one (GitHub #52)
            .build().also { httpClient = it }
        val url = wsUrl()
        Log.i(TAG, "opening audio WS: $url")
        wsBaseSr = 0
        srFlipCount = 0
        wsNeedsStateReplay = true
        val socket = client.newWebSocket(Request.Builder().url(url).build(),
            object : WebSocketListener() {
                override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                    if (!running || ws !== webSocket) return
                    packetCount++
                    lastPacketAt = SystemClock.elapsedRealtime()
                    healRx.incrementAndGet()
                    if (packetCount <= 3) Log.i(TAG, "ws pkt#$packetCount len=${bytes.size}")
                    /* ★★★ THE FIRST PACKET IS THE ONLY PROOF THE SESSION IS REAL — a 101 is equally
                     *  true of a socket the server is about to drop, and a send into that window is
                     *  lost with no error. So the session state the URL could not carry is replayed
                     *  here, and nowhere else.
                     *  ★★ This is NOT a tune and does not become one: frequency/mode ride the URL
                     *     and replaySessionCommands never sends one. Squelch/gate/NR/AGC/mute are
                     *     per-listener settings on UberSDR's own VFO — no shared dial moves. */
                    if (wsNeedsStateReplay) {
                        wsNeedsStateReplay = false
                        replaySessionCommands()
                    }
                    // Header rate flip → server encoder mismatched, cycle WS
                    if (bytes.size > HEADER_LEN) {
                        val sr = (bytes[8].toInt() and 0xFF) or ((bytes[9].toInt() and 0xFF) shl 8) or
                            ((bytes[10].toInt() and 0xFF) shl 16) or ((bytes[11].toInt() and 0xFF) shl 24)
                        if (sr in 8000..96000) {
                            if (wsBaseSr == 0) {
                                wsBaseSr = sr
                            } else if (sr != wsBaseSr) {
                                srFlipCount++
                                if (srFlipCount >= 3 &&
                                    SystemClock.elapsedRealtime() - lastSrCycleAt > 4_000) {
                                    Log.i(TAG, "sample rate $wsBaseSr→$sr — cycling WS for fresh server encoder")
                                    lastSrCycleAt = SystemClock.elapsedRealtime()
                                    webSocket.cancel()
                                    ws = null
                                    mainHandler.post { if (running) openWs() }
                                    return
                                }
                            } else {
                                srFlipCount = 0
                            }
                        }
                    }
                    // Recording keeps decoding through mutes (file taps the
                    // decoded feed); playback is gated at the AudioTrack write
                    if (!muted || recArmed) {
                        // Live-edge bound: drop OLDEST on overflow
                        val arr = bytes.toByteArray()
                        if (!packetQueue.offerLast(arr)) {
                            packetQueue.pollFirst()
                            packetQueue.offerLast(arr)
                        }
                    }
                }

                override fun onMessage(webSocket: WebSocket, text: String) {
                    if (!running || ws !== webSocket) return
                    // dsp_filters / dsp_status / dsp_error etc. — JS owns the
                    // server-NR UI (same event name as iOS)
                    emitEvent("VibeWsText") { it.putString("text", text) }
                }

                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                    if (!running || ws !== webSocket) return
                    Log.w(TAG, "ws failure: ${t.message} — reconnecting in 2s")
                    mainHandler.postDelayed({
                        // SAME uuid — decoders + spectrum WS are keyed to it
                        if (running && ws === webSocket) { ws = null; openWs() }
                    }, 2_000)
                }
            })
        ws = socket
    }

    /** ★★★ THE SERVER SAID WHERE THE DIAL IS — WRITE IT DOWN, SAY NOTHING BACK.
     *
     *  The ONLY non-user-action writer of `currentFreq`, and it is a pure copy. Before this, native's
     *  copy was written solely by our own sendTuneCommand, so when anyone else moved a shared dial
     *  our value silently went stale — and every reconnect and engine restart then re-imposed it.
     *
     *  ★★★ CALLED FROM JS, NOT FROM OUR OWN SOCKET, AND THAT IS NOT LAZINESS. The server sends
     *      `config` to SPECTRUM clients only — `for (auto& c : allSpecClients()) sendConfig(c)` in
     *      local_sdr_shim.cpp. This service owns the AUDIO socket, which never receives one, so
     *      parsing our own text frames for it would be a handler that can never fire.
     *  ★★ A STALE CACHE IS NOW HARMLESS, which is what makes this enough. It used to matter because
     *     the value was TRANSMITTED on every reconnect; now nothing but a user action transmits, so
     *     the worst a stale copy can do is mislabel the lock screen until the next config arrives.
     *     That is why it is fine that JS goes quiet when the spectrum socket sleeps in the background.
     *  ★ IT MUST NOT TRANSMIT. Adopting and then confirming would make us an owner again, and two
     *    owners ping-ponged the Pi 2's dial 96.5 ↔ 96.1 about three times a second with nobody
     *    touching a device.
     *  ★ `vfo`, not `centerFreq`: the config carries BOTH, and centreFreq is the radio's tuned centre
     *    while vfo is THIS listener's dial. They differ by the whole span on a wide capture. */
    fun noteServerFreq(frequency: Long, mode: String) {
        var changed = false
        if (frequency > 0 && frequency != currentFreq) { currentFreq = frequency; changed = true }
        if (mode.isNotEmpty() && mode != currentMode) { currentMode = mode; changed = true }
        if (!changed) return
        // Stale VTS strings belong to the old dial — let JS refill them.
        npTitle = null; npArtist = null
        scheduleNowPlaying()
    }

    private fun sendWsJson(obj: JSONObject) {
        val s = obj.toString()
        // ★ The other door into this socket — sendBandwidth comes through here, and the filter is
        //   the setting a reopen loses most visibly. See noteSessionCommand.
        noteSessionCommand(s)
        ws?.send(s)
    }

    // ── Watchdog (zombie-socket revive, iOS parity) ──────────────────────────

    private fun startWatchdog() {
        watchdog?.let { mainHandler.removeCallbacks(it) }
        val r = object : Runnable {
            override fun run() {
                if (!running) return
                reviveIfDead(8_000)
                mainHandler.postDelayed(this, 4_000)
            }
        }
        watchdog = r
        mainHandler.postDelayed(r, 4_000)
    }

    private fun reviveIfDead(staleAfterMs: Long) {
        // External (OWRX/Kiwi) has no native WS to revive — JS owns it.
        if (!running || externalAudio || dataSaverDisconnected) return  // data saver owns the closed WS
        val stale = SystemClock.elapsedRealtime() - lastPacketAt
        if (stale <= staleAfterMs && ws != null) return
        Log.i(TAG, "watchdog: stale=${stale}ms — reviving audio WS")
        lastPacketAt = SystemClock.elapsedRealtime() // debounce one revive/window
        ws?.cancel()
        ws = null
        openWs()
    }

    // ── Self-heal (received vs played — see the note on `heal`) ─────────────

    private fun startHealTicker() {
        healTicker?.let { mainHandler.removeCallbacks(it) }
        heal.reset()
        healTrackRef = null
        val r = object : Runnable {
            override fun run() {
                if (!running) return
                healTick()
                mainHandler.postDelayed(this, 1_000)
            }
        }
        healTicker = r
        mainHandler.postDelayed(r, 1_000)
    }

    /** Main thread, once a second. */
    private fun healTick() {
        // ★ The playback head: frames the hardware actually consumed. It is an UNSIGNED 32-bit
        //   count that wraps, and every new AudioTrack starts again at 0, so accumulate deltas per
        //   track and re-base (count nothing) on the tick a new track appears.
        val t = track
        if (t !== healTrackRef) {
            healTrackRef = t
            healLastHead = try { t?.playbackHeadPosition?.toLong()?.and(0xFFFFFFFFL) ?: 0L } catch (_: Exception) { 0L }
        } else if (t != null) {
            val head = try { t.playbackHeadPosition.toLong() and 0xFFFFFFFFL } catch (_: Exception) { healLastHead }
            healPlayed += (head - healLastHead) and 0xFFFFFFFFL
            healLastHead = head
        }
        val expected = running && !externalAudio && !fmdxAudio && !dataSaverDisconnected && !muted
        val rx = healRx.get()
        val d = heal.tick(SystemClock.elapsedRealtime(), rx, healPlayed, expected)
        if (d.action == AudioSelfHeal.Action.NONE) return
        val what = if (d.action == AudioSelfHeal.Action.REOPEN_SOCKET) "reopening the audio socket"
                   else "rebuilding the decode thread + codec + AudioTrack"
        val line = "SELF-HEAL #${heal.repairs} ${d.state.wire}: ${d.reason} — $what (attempt ${d.attempt}) · " +
                   "rx=$rx played=$healPlayed pkts=$packetCount queue=${packetQueue.size} " +
                   "decodeAlive=${decodeThread?.isAlive} track=${t?.playState}"
        Log.w(TAG, line)
        // ★ And into the in-app diagnostics report (AudioPlayer.tsx → audioPathLog), which is what
        //   the person holding the phone can actually send — Logcat needs a cable.
        emitEvent("VibeAudioPath") { it.putString("what", line) }
        when (d.action) {
            AudioSelfHeal.Action.REBUILD_PIPELINE -> healRebuildPipeline()
            AudioSelfHeal.Action.REOPEN_SOCKET -> healReopenSocket()
            AudioSelfHeal.Action.NONE -> {}
        }
    }

    /** ★★ RUNG ONE: the decode thread, and with it the codec and the AudioTrack (the thread's
     *  `finally` releases both, and the new thread builds fresh ones on its first packet).
     *  ★ A write wedged on a stopped track is released by pause()+flush() from here — and a thread
     *    that already DIED needs nothing but a replacement. The join happens OFF the main thread;
     *    the new thread only starts once the old one is gone, so the two never share a track. */
    private fun healRebuildPipeline() {
        val old = decodeThread
        // ★ A live RECORDING lives on this thread (its finally finalises the .m4a), and the
        //   recorder taps the decoded feed, so it can be perfectly healthy while the track is not.
        //   Ending someone's recording to fix the speaker is not a repair — unwedge the track in
        //   place instead, and leave the thread alone.
        if (recArmed && old?.isAlive == true) {
            try { track?.pause(); track?.flush(); track?.play() } catch (_: Exception) {}
            Log.w(TAG, "self-heal: recording in progress — restarted the AudioTrack in place, thread kept")
            return
        }
        try { track?.pause(); track?.flush() } catch (_: Exception) {}
        old?.interrupt()
        Thread({
            try { old?.join(1_500) } catch (_: InterruptedException) {}
            mainHandler.post {
                if (!running || decodeThread !== old) return@post
                if (old != null && old.isAlive) {
                    Log.w(TAG, "self-heal: the old decode thread would not stop — leaving it; the next rung reopens the socket")
                    return@post
                }
                packetQueue.clear()
                startDecodeThread()
            }
        }, "vibesdr-heal").start()
    }

    /** ★★ RUNG TWO: the socket — the same reopen reviveIfDead does, without its staleness test
     *  (packets ARE arriving here). Same uuid: the server sees the same listener come back. */
    private fun healReopenSocket() {
        lastPacketAt = SystemClock.elapsedRealtime()
        ws?.cancel()
        ws = null
        openWs()
    }

    // ── Decode thread: MediaCodec opus → AudioTrack ──────────────────────────

    private var codec: MediaCodec? = null
    private var codecChannels = 0
    @Volatile private var track: AudioTrack? = null
    private var trackRate = 0
    private var trackChannels = 0        // the DECODED pcm's channels (what NR, the notch, the recorder see)
    private var trackOutChannels = 0     // the AudioTrack's — 2 whenever V12 binaural tuning is on
    private var binDecOut = ByteArray(0) // binaural's stereo copy (decode thread only)

    /* ★★ V12 2026-10-30 THE WATERFALL WAITS FOR THE SOUND (src/assets/wfAvSync.ts) — iOS VibePowerModule.audioPlayoutMs'
     *  twin. Frames written to each AudioTrack since it was built (its writer's thread writes, JS reads: @Volatile), so
     *  the getter can say how far behind its arrival the audio is being HEARD. */
    @Volatile private var trackWritten = 0L
    @Volatile private var extWritten = 0L
    private val avTs = AudioTimestamp()

    /** Of what has been written to `t`, how much is still to be heard, ms. AudioTrack.getTimestamp says which frame was
     *  at the OUTPUT at a given moment (so the HAL's and the device's own latency are in it — a Bluetooth headset's
     *  included); before it has one, the playback head (the mixer's side: the output latency is then missed). */
    private fun trackPendingMs(t: AudioTrack, written: Long): Double {
        val rate = t.sampleRate
        if (rate <= 0) return 0.0
        val ok = try { t.getTimestamp(avTs) } catch (_: Exception) { false }
        val heard: Double = if (ok && avTs.nanoTime > 0)
            avTs.framePosition + (System.nanoTime() - avTs.nanoTime) * rate / 1e9
        else (try { t.playbackHeadPosition.toLong() and 0xFFFFFFFFL } catch (_: Exception) { written }).toDouble()
        return (written - heard).coerceIn(0.0, rate * 2.0) * 1000.0 / rate
    }

    /** ★★ V12 2026-10-30: the audio's playout delay, ms — how long after a packet ARRIVES its sound reaches the ear: the
     *  packets waiting for the decoder (20 ms each) or the PCM waiting for the external writer, plus what the AudioTrack
     *  still holds and the output adds. −1 when nothing is playing (the waterfall then holds nothing). JS polls it at 4 Hz
     *  (VibeStreamModule.audioPlayoutMs, synchronous). ★ Not measured: the server's own encode delay and any difference
     *  between the audio and spectrum sockets' transit — both taken as equal. */
    @Synchronized fun audioPlayoutMs(): Double {
        if (!running || muted) return -1.0
        return try {
            if (externalAudio) {
                val t = extTrack ?: return -1.0
                val rate = t.sampleRate.takeIf { it > 0 } ?: return -1.0
                extQueuedFrames.get().coerceAtLeast(0) * 1000.0 / rate + trackPendingMs(t, extWritten)
            } else {
                val t = track ?: return -1.0
                packetQueue.size * 20.0 + trackPendingMs(t, trackWritten)
            }
        } catch (_: Exception) { -1.0 }
    }

    /** Mono PCM16 LE → both ears (only reached in the instant binaural was switched off before the track rebuilt). */
    private fun upmixBytes(src: ByteArray, frames: Int, out: ByteArray): Int {
        for (i in 0 until frames) {
            val lo = src[2 * i]; val hi = src[2 * i + 1]
            out[4 * i] = lo; out[4 * i + 1] = hi; out[4 * i + 2] = lo; out[4 * i + 3] = hi
        }
        return frames * 4
    }
    private var ptsUs = 0L

    private fun startDecodeThread() {
        val t = Thread({
            try {
                decodeLoop()
            } catch (e: InterruptedException) {
                // normal shutdown
            } catch (e: Exception) {
                Log.e(TAG, "decode loop died: ${e.message}", e)
            } finally {
                releaseCodec()
                finishRecorderAsync(null)  // finalises the .m4a if a recording was live (on the recorder thread)
                track?.release()
                track = null
                trackRate = 0
                trackChannels = 0
                trackOutChannels = 0
            }
        }, "vibesdr-decode")
        t.priority = Thread.MAX_PRIORITY
        decodeThread = t
        t.start()
    }

    private fun decodeLoop() {
        val info = MediaCodec.BufferInfo()
        while (running) {
            val pkt = packetQueue.poll(250, TimeUnit.MILLISECONDS) ?: continue
            if (pkt.size <= HEADER_LEN) continue
            val ch = pkt[12].toInt() and 0xFF
            if (ch != 1 && ch != 2) continue
            val opusLen = pkt.size - HEADER_LEN
            if (opusLen < 3) continue
            // Stream sample rate from the header (encoder input rate)
            val sr = (pkt[8].toInt() and 0xFF) or ((pkt[9].toInt() and 0xFF) shl 8) or
                ((pkt[10].toInt() and 0xFF) shl 16) or ((pkt[11].toInt() and 0xFF) shl 24)
            if (sr in 8000..96000) streamSr = sr

            // SNR meter = radiod channel SNR = basebandPower − noiseDensity (both
            // dBFS, per-packet header) — the demodulator's own channel measure, so
            // independent of the spectrum/zoom (matches UberSDR).
            val bb = Float.fromBits((pkt[13].toInt() and 0xFF) or ((pkt[14].toInt() and 0xFF) shl 8) or
                ((pkt[15].toInt() and 0xFF) shl 16) or ((pkt[16].toInt() and 0xFF) shl 24))
            val nd = Float.fromBits((pkt[17].toInt() and 0xFF) or ((pkt[18].toInt() and 0xFF) shl 8) or
                ((pkt[19].toInt() and 0xFF) shl 16) or ((pkt[20].toInt() and 0xFF) shl 24))
            if (bb > -900f && nd > -900f) {
                val now = SystemClock.elapsedRealtime()
                if (now - lastSignalEmit > 200) {
                    lastSignalEmit = now
                    // ★★★ 12-18 the native meter takes it directly (meter_core.h), same throttle — as VibePowerModule.swift
                    try { VibeSpectrum.nativeMeterUberSignal((bb - nd).toDouble(), bb.toDouble()) } catch (_: Throwable) {}
                    emitEvent("VibeSignal") { it.putDouble("snr", (bb - nd).toDouble()); it.putDouble("dbfs", bb.toDouble()) }
                }
            }

            // Channel-count flip → rebuild codec synchronously (no race:
            // this thread owns codec + track exclusively)
            if (codec == null || codecChannels != ch) ensureCodec(ch)
            val c = codec ?: continue

            // Feed input (drain between attempts so the decoder never stalls)
            var fed = false
            var attempts = 0
            while (!fed && attempts < 50 && running) {
                val inIdx = c.dequeueInputBuffer(10_000)
                if (inIdx >= 0) {
                    val ib = c.getInputBuffer(inIdx) ?: break
                    ib.clear()
                    ib.put(pkt, HEADER_LEN, opusLen)
                    c.queueInputBuffer(inIdx, 0, opusLen, ptsUs, 0)
                    ptsUs += 20_000
                    fed = true
                }
                drainOutput(c, info)
                attempts++
            }
            drainOutput(c, info)
        }
    }

    private fun drainOutput(c: MediaCodec, info: MediaCodec.BufferInfo) {
        while (true) {
            val outIdx = c.dequeueOutputBuffer(info, 0)
            when {
                outIdx >= 0 -> {
                    val ob = c.getOutputBuffer(outIdx)
                    if (ob != null && info.size > 0) {
                        var pcm = ByteArray(info.size)
                        ob.position(info.offset)
                        ob.get(pcm, 0, info.size)
                        // ★★ V12 TWO SERVERS (VibeDualAudio.kt): an UberSDR on the main player while paired is placed in its
                        //   ear like every other server — this path never went through the ext writer, so it was the one
                        //   main-player feed the pan did not reach. Read ONCE per buffer, before the track's layout is chosen.
                        decDual = VibeDualMix.primary.engaged()
                        ensureTrackFor(c.outputFormat)
                        if (trackChannels == 1 && (nbOn || nrMode != "off")) {
                            pcm = dspProcess(pcm)
                        }
                        notchBytes(pcm, trackChannels)   // auto notch (network)
                        if (!squelchOpen) java.util.Arrays.fill(pcm, 0)  // squelch gate
                        // ★ V12: the on-device transcriber hears what the listener hears (VibeTranscriberModule) — the
                        //   plain audio, BEFORE binaural (speech recognition wants it mono).
                        VibeTranscribeTap.feedBytes(pcm, pcm.size, trackRate, trackChannels, false)
                        // ★★★ The scanner's SSB probe: a copy of the plain audio while binaural is off (VibeBinaural.probeBytes)
                        if (!VibeBinaural.on && VibeBinaural.probeOn) VibeBinaural.probeBytes(pcm, pcm.size / (2 * trackChannels), trackChannels, trackRate)
                        // ★ V12 binaural tuning: a stereo copy for the (stereo) track — see startExtWriter.
                        //   The track was (re)built for the setting by ensureTrackFor above; a mono pcm on a stereo
                        //   track is only possible in the instant the setting changed, and is then just upmixed.
                        //   ★★ Run when the speaker OR a recording / the record buffer wants it — a paused listener's
                        //   recording keeps binaural (Stuart, 2026-10-18) — and only once per buffer.
                        val tapOn = recArmed || recRing.isOn
                        val bin = VibeBinaural.on
                        var outN = -1   // ≥ 0 = binDecOut holds the stereo track feed
                        var binDone = false
                        if ((!muted || (tapOn && bin)) && trackOutChannels == 2 && (bin || trackChannels == 1)) {
                            val frames = pcm.size / (2 * trackChannels)
                            if (binDecOut.size < frames * 4) binDecOut = ByteArray(frames * 4)
                            outN = if (bin) VibeBinaural.processBytes(pcm, frames, trackChannels, trackRate, binDecOut)
                                   else upmixBytes(pcm, frames, binDecOut)
                            binDone = bin
                        }
                        // The recorder + record buffer: what the listener hears (binaural when on), before volume.
                        if (tapOn) {
                            if (binDone) recTapBytes(binDecOut, outN, 2, trackRate)
                            else recTapBytes(pcm, pcm.size, trackChannels, trackRate)
                        }
                        if (!muted && decDual && trackOutChannels == 2) {
                            // ★★ V12 two servers: placed AFTER the recorder's copy (a recording is this server as it is, not
                            //   half of a pair) — the ext writer's rule. The track is stereo (ensureTrackFor read decDual).
                            val srcB = if (outN >= 0) binDecOut else pcm
                            val nB = if (outN >= 0) outN else pcm.size
                            val sCh = if (outN >= 0) 2 else trackChannels
                            analyser.feedBytes(srcB, nB, sCh, trackRate)   // ★★ 12-10 this server as heard, before the pair's mix
                            val n = nB / 2
                            if (decDualIn.size < n) decDualIn = ShortArray(n)
                            ByteBuffer.wrap(srcB, 0, nB).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(decDualIn, 0, n)
                            val frames = n / sCh.coerceAtLeast(1)
                            if (decDualOut.size < frames * 2) decDualOut = ShortArray(frames * 2)
                            val w = VibeDualMix.primary.process(decDualIn, n, sCh, trackRate, decDualOut)
                            track?.write(decDualOut, 0, w)                    // blocking = backpressure
                            trackWritten += (w / 2).toLong()
                        } else if (!muted) {
                            if (outN >= 0) analyser.feedBytes(binDecOut, outN, 2, trackRate)                  // ★★ 12-10
                            else analyser.feedBytes(pcm, pcm.size, trackChannels.coerceAtLeast(1), trackRate)
                            if (outN >= 0) track?.write(binDecOut, 0, outN)  // blocking = backpressure
                            else track?.write(pcm, 0, pcm.size)              // blocking = backpressure
                            trackWritten += ((if (outN >= 0) outN else pcm.size) / (2 * trackOutChannels.coerceAtLeast(1))).toLong()
                        }
                    }
                    c.releaseOutputBuffer(outIdx, false)
                }
                outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    ensureTrackFor(c.outputFormat)
                }
                else -> return
            }
        }
    }

    // ── Client noise DSP (decode-thread only) ────────────────────────────────

    // ── Auto notch (NLMS adaptive line enhancer) ─────────────────────────────
    // Same spec as the shared C++ vibe::AutoNotch / the iOS Swift port, so all
    // backends sound identical. Applied per channel on the final PCM, after any
    // decoder taps and the existing NB/NR DSP, just before playback/record.
    private fun notchShorts(sh: ShortArray, channels: Int) {
        if (!notchOn) return
        val frames = sh.size / channels
        if (frames <= 0) return
        if (notchF0.size < frames) notchF0 = FloatArray(frames)
        if (channels >= 2 && notchF1.size < frames) notchF1 = FloatArray(frames)
        if (channels == 1) {
            val f = notchF0
            for (i in 0 until frames) f[i] = sh[i] / 32768f
            (notchCh[0] ?: AutoNotch().also { notchCh[0] = it }).process(f, frames)
            for (i in 0 until frames) sh[i] = (f[i] * 32768f).toInt().coerceIn(-32768, 32767).toShort()
        } else {
            val fl = notchF0; val fr = notchF1
            for (i in 0 until frames) { fl[i] = sh[i * 2] / 32768f; fr[i] = sh[i * 2 + 1] / 32768f }
            (notchCh[0] ?: AutoNotch().also { notchCh[0] = it }).process(fl, frames)
            (notchCh[1] ?: AutoNotch().also { notchCh[1] = it }).process(fr, frames)
            for (i in 0 until frames) {
                sh[i * 2]     = (fl[i] * 32768f).toInt().coerceIn(-32768, 32767).toShort()
                sh[i * 2 + 1] = (fr[i] * 32768f).toInt().coerceIn(-32768, 32767).toShort()
            }
        }
    }
    private fun notchBytes(pcm: ByteArray, channels: Int) {
        if (!notchOn) return
        val sh = ShortArray(pcm.size / 2)
        ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(sh)
        notchShorts(sh, channels)
        ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().put(sh)
    }
    /** ★ internal since b101: VibeClientNr.kt's notch on a VibeServer shared tuner is this same filter. */
    internal class AutoNotch {
        private val D = 8; private val L = 160; private val M = D + L
        private val buf = FloatArray(2 * M); private val w = FloatArray(L); private var p = 0
        private val mu = 0.003f; private val leak = 0.9999f; private val eps = 1e-6f
        fun process(x: FloatArray, count: Int) {
            for (n in 0 until count) {
                p = if (p == 0) M - 1 else p - 1
                val inp = x[n]
                buf[p] = inp; buf[p + M] = inp
                val base = p + D
                var fir = 0f; var pwr = 0f
                for (i in 0 until L) { val s = buf[base + i]; fir += w[i] * s; pwr += s * s }
                val err = inp - fir
                x[n] = err
                val g = mu * err / (eps + pwr)
                for (i in 0 until L) w[i] = leak * w[i] + g * buf[base + i]
            }
        }
    }

    /** 16-bit mono PCM at the track rate → NB → NR, in place (VibeVoiceClean). Same length out; the engines' own
     *  fixed latency (NB ~20 ms, NR ~21 ms) is the only change in timing. */
    private fun dspProcess(pcm: ByteArray): ByteArray {
        val rate = if (trackRate > 0) trackRate else 48_000
        val n = pcm.size / 2
        if (n == 0) return pcm
        var vc = voiceClean
        if (vc == null) { vc = VibeVoiceClean(rate); voiceClean = vc; dspRate = rate; dspResetRequested = false }
        if (!vc.ok) return pcm
        if (dspRate != rate) { dspRate = rate; dspResetRequested = false; vc.configure(rate) }
        else if (dspResetRequested) { dspResetRequested = false; vc.reset() }
        if (dspBuf.size < n) dspBuf = FloatArray(n)
        val buf = dspBuf
        var bi = 0
        for (i in 0 until n) {
            val lo = pcm[bi].toInt() and 0xFF
            val hi = pcm[bi + 1].toInt()
            buf[i] = ((hi shl 8) or lo) / 32768.0f
            bi += 2
        }
        vc.setBroadcastHint(nrMusic)
        vc.process(buf, n, nbOn, nrMode != "off")
        bi = 0
        for (i in 0 until n) {
            val v = (buf[i] * 32767.0f).toInt().coerceIn(-32768, 32767)
            pcm[bi] = (v and 0xFF).toByte()
            pcm[bi + 1] = ((v shr 8) and 0xFF).toByte()
            bi += 2
        }
        return pcm
    }

    fun requestDspReset() { dspResetRequested = true }

    // ── Recorder (decode-thread state machine) ───────────────────────────────

    /** recExec only: open the encoder + muxer for a new recording, resolve, then encode the record buffer's prefix. */
    private fun openRecorder(prefix: List<RecordBufferRing.Chunk>, prefixSec: Double, wantStereo: Boolean,
                             promise: com.facebook.react.bridge.Promise) {
        try {
            val ts = java.text.SimpleDateFormat("yyyy-MM-dd'T'HH-mm-ss", java.util.Locale.US)
                .format(java.util.Date())
            val rf = if (recReqFreq > 0) recReqFreq else currentFreq.toDouble()
            val rm = if (recReqMode.isNotEmpty()) recReqMode else currentMode
            val mhz = String.format(java.util.Locale.US, "%.4fMHz", rf / 1e6)
            recDisplayName = "VibeSDR_${ts}_${mhz}_${rm.uppercase()}.m4a"
            // filesDir == Expo's FileSystem.documentDirectory, so the JS
            // RecordingsOverlay can list/play/delete it. (Was cacheDir +
            // MediaStore publish; now the in-app browser is the home for
            // recordings on both platforms — share exports elsewhere.)
            val f = java.io.File(filesDir, recDisplayName)
            // External audio (local/Kiwi/OWRX) has its own rate/channels; encodePcm converts
            // whatever arrives to recRate, so the file plays at the right speed.
            recResampler.reset()
            // ★ V12: stereo when the source is, when binaural is on (it makes any source stereo), or when the record
            //   buffer already holds stereo — otherwise a binaural recording would be folded back to mono.
            recChannels = if (wantStereo) 2 else 1
            val fmt = MediaFormat.createAudioFormat(
                MediaFormat.MIMETYPE_AUDIO_AAC, recRate, recChannels)
            fmt.setInteger(MediaFormat.KEY_AAC_PROFILE,
                android.media.MediaCodecInfo.CodecProfileLevel.AACObjectLC)
            fmt.setInteger(MediaFormat.KEY_BIT_RATE, 128_000)
            fmt.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 65_536)
            val enc = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
            enc.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            enc.start()
            recEncoder = enc
            recMuxer = android.media.MediaMuxer(
                f.absolutePath, android.media.MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
            recTrackIndex = -1
            recMuxerStarted = false
            recPtsUs = 0
            recFile = f
            Log.i(TAG, "recording → $recDisplayName (${"%.1f".format(prefixSec)} s from the record buffer)")
            promise.resolve(Arguments.createMap().apply {
                putString("path", f.absolutePath)
                putDouble("bufferedSeconds", prefixSec)
            })
            for (c in prefix) {
                if (recEncoder == null) break
                encodePcm(shortsToBytes(c.samples, c.samples.size), c.channels, c.rate)
            }
        } catch (e: Exception) {
            Log.e(TAG, "rec start failed: ${e.message}")
            recArmed = false
            promise.reject("rec_open", e.message)
            releaseRecorder()
        }
    }

    /** Queue the end of the recording on recExec — after every buffer already handed over. */
    private fun finishRecorderAsync(promise: com.facebook.react.bridge.Promise?) {
        // ★ The record buffer starts again at the stop (Stuart, 2026-10-18): the next recording never repeats this one.
        synchronized(recRing) { recArmed = false; recRing.clear() }
        recRun {
            try {
                val enc = recEncoder
                if (enc != null) {
                    val idx = enc.dequeueInputBuffer(50_000)
                    if (idx >= 0) {
                        enc.queueInputBuffer(idx, 0, 0, recPtsUs,
                            MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                    }
                    drainEncoder(true)
                }
                val src = if (enc != null) recFile else null
                releaseRecorder()
                recFile = null
                // Keep the file in filesDir (in-app browser is its home); return
                // the bare path. Sharing wraps it in Expo's content provider JS-side.
                promise?.resolve(src?.absolutePath)
            } catch (e: Exception) {
                Log.e(TAG, "rec stop failed: ${e.message}")
                releaseRecorder()
                promise?.reject("rec_stop", e.message)
            }
        }
    }

    /** recExec.execute, except after the service has shut it down (a late decode-thread finally): dropped, logged. */
    private fun recRun(task: () -> Unit) {
        try { recExec.execute(task) }
        catch (e: java.util.concurrent.RejectedExecutionException) { Log.w(TAG, "recorder thread gone — task dropped") }
    }

    /** Audio threads: one buffer of what the listener hears → the recorder (a copy, on recExec) and the record
     *  buffer. ★ Under the ring's lock, so startRecording's snapshot-and-arm is atomic against it: every buffer
     *  lands in the prefix OR the live feed, never both, never neither. */
    private fun recTapShorts(sh: ShortArray, n: Int, ch: Int, rate: Int) {
        synchronized(recRing) {
            if (!recArmed && !recRing.isOn) return
            val copy = sh.copyOf(n)   // the caller reuses its buffer
            if (recArmed) recRun { encodePcm(shortsToBytes(copy, copy.size), ch, rate) }
            recRing.append(copy, ch, rate)
        }
    }

    private fun recTapBytes(b: ByteArray, n: Int, ch: Int, rate: Int) {
        val sh = ShortArray(n / 2)
        ByteBuffer.wrap(b, 0, n).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(sh)
        recTapShorts(sh, sh.size, ch, rate)
    }

    private fun shortsToBytes(sh: ShortArray, n: Int): ByteArray {
        val bytes = ByteArray(n * 2)
        ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().put(sh, 0, n)
        return bytes
    }

    /** recExec only. */
    private fun encodePcm(pcm: ByteArray, srcChannels: Int, srcRate: Int) {
        val enc = recEncoder ?: return
        // Source channels and rate can flip mid-recording — adapt to the encoder's
        val data = recResampler.process(matchChannels(pcm, srcChannels, recChannels),
                                        if (srcRate > 0) srcRate else recRate, recChannels)
        if (data.isEmpty()) return
        // ★★ 12-12 HEADROOM (RecordHeadroom.kt): −3 dB + a soft guard below −1 dBFS. In place — `data` is always this
        //   recording's own array (shortsToBytes / matchChannels / the resampler each make a fresh one), never a
        //   buffer the speaker plays.
        RecordHeadroom.applyPcm16le(data)
        var off = 0
        try {
            while (off < data.size) {
                val idx = enc.dequeueInputBuffer(10_000)
                if (idx < 0) { drainEncoder(false); continue }
                val ib = enc.getInputBuffer(idx) ?: break
                ib.clear()
                val chunk = min(ib.capacity(), data.size - off)
                ib.put(data, off, chunk)
                enc.queueInputBuffer(idx, 0, chunk, recPtsUs, 0)
                recPtsUs += (chunk / (2L * recChannels)) * 1_000_000L / recRate
                off += chunk
            }
            drainEncoder(false)
        } catch (e: Exception) {
            Log.e(TAG, "rec encode failed: ${e.message}")
            recArmed = false
            releaseRecorder()
        }
    }

    private fun drainEncoder(eos: Boolean) {
        val enc = recEncoder ?: return
        val muxer = recMuxer ?: return
        val info = MediaCodec.BufferInfo()
        while (true) {
            val outIdx = enc.dequeueOutputBuffer(info, if (eos) 50_000 else 0)
            when {
                outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    recTrackIndex = muxer.addTrack(enc.outputFormat)
                    muxer.start()
                    recMuxerStarted = true
                }
                outIdx >= 0 -> {
                    val ob = enc.getOutputBuffer(outIdx)
                    if (ob != null && info.size > 0 && recMuxerStarted &&
                        (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        muxer.writeSampleData(recTrackIndex, ob, info)
                    }
                    enc.releaseOutputBuffer(outIdx, false)
                    if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) return
                }
                else -> return
            }
        }
    }

    private fun matchChannels(pcm: ByteArray, from: Int, to: Int): ByteArray {
        if (from == to) return pcm
        val frames = pcm.size / (2 * from)
        val out = ByteArray(frames * 2 * to)
        var ii = 0; var oi = 0
        for (f in 0 until frames) {
            if (from == 1) { // mono → stereo: duplicate
                out[oi] = pcm[ii]; out[oi + 1] = pcm[ii + 1]
                out[oi + 2] = pcm[ii]; out[oi + 3] = pcm[ii + 1]
                ii += 2; oi += 4
            } else {         // stereo → mono: average
                val l = ((pcm[ii + 1].toInt() shl 8) or (pcm[ii].toInt() and 0xFF))
                val r = ((pcm[ii + 3].toInt() shl 8) or (pcm[ii + 2].toInt() and 0xFF))
                val m = (l + r) / 2
                out[oi] = (m and 0xFF).toByte(); out[oi + 1] = ((m shr 8) and 0xFF).toByte()
                ii += 4; oi += 2
            }
        }
        return out
    }

    private fun releaseRecorder() {
        try { recEncoder?.stop() } catch (_: Exception) {}
        try { recEncoder?.release() } catch (_: Exception) {}
        recEncoder = null
        try { if (recMuxerStarted) recMuxer?.stop() } catch (_: Exception) {}
        try { recMuxer?.release() } catch (_: Exception) {}
        recMuxer = null
        recMuxerStarted = false
        recTrackIndex = -1
    }

    /** Copy the finished .m4a into MediaStore (Music/VibeSDR) so it's visible
     *  in music/file apps; returns a shareable content:// URI (or the raw
     *  file path below API 29). */
    private fun publishRecording(src: java.io.File): String {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return src.absolutePath
        return try {
            val values = android.content.ContentValues().apply {
                put(android.provider.MediaStore.Audio.Media.DISPLAY_NAME, recDisplayName)
                put(android.provider.MediaStore.Audio.Media.MIME_TYPE, "audio/mp4")
                put(android.provider.MediaStore.Audio.Media.RELATIVE_PATH, "Music/VibeSDR")
                put(android.provider.MediaStore.Audio.Media.IS_PENDING, 1)
            }
            val uri = contentResolver.insert(
                android.provider.MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, values)
                ?: return src.absolutePath
            contentResolver.openOutputStream(uri)?.use { out ->
                java.io.FileInputStream(src).use { it.copyTo(out) }
            }
            values.clear()
            values.put(android.provider.MediaStore.Audio.Media.IS_PENDING, 0)
            contentResolver.update(uri, values, null, null)
            src.delete()
            uri.toString()
        } catch (e: Exception) {
            Log.w(TAG, "MediaStore publish failed: ${e.message}")
            src.absolutePath
        }
    }

    fun startRecordingNative(frequency: Double, mode: String, promise: com.facebook.react.bridge.Promise) {
        if (!running) { promise.reject("not_running", "Audio engine is not running"); return }
        // Use the frequency/mode the UI passes (accurate for every backend,
        // including local/Kiwi where the service's currentFreq isn't synced).
        if (frequency > 0) recReqFreq = frequency
        if (mode.isNotEmpty()) recReqMode = mode
        /* ★★ V12 RECORD BUFFER: snapshot the buffer and arm the live tap under ONE lock (see recTapShorts), then
         *    everything else is recExec's — open, resolve with the buffered seconds (the timer starts there), encode
         *    the prefix, then the live buffers queued behind it. "Recording must always respond instantly regardless
         *    of the buffer set" (Stuart): nothing here waits for an encode, and the open no longer waits for the
         *    decode thread's next loop either. */
        synchronized(recRing) {
            val prefix = if (recRing.isOn) recRing.snapshot() else emptyList()
            val prefixSec = prefix.sumOf { it.micros } / 1e6
            val srcStereo = if (externalAudio) extChannels == 2 else trackChannels == 2
            val wantStereo = srcStereo || VibeBinaural.on || prefix.any { it.channels == 2 }
            recArmed = true
            recRun { openRecorder(prefix, prefixSec, wantStereo, promise) }
        }
    }

    fun stopRecordingNative(promise: com.facebook.react.bridge.Promise) {
        finishRecorderAsync(promise)
    }

    /** System share sheet for the finished recording (content:// URI). */
    fun shareRecordingNative(uriOrPath: String) {
        try {
            val uri = if (uriOrPath.startsWith("content:")) android.net.Uri.parse(uriOrPath)
                      else return  // bare paths (pre-Q fallback) aren't shareable without a provider
            val send = Intent(Intent.ACTION_SEND).apply {
                // ★★ V12 EXPORT FOR ANALYSIS shares a .zip through the same sheet
                type = if (uriOrPath.endsWith(".zip", ignoreCase = true)) "application/zip" else "audio/mp4"
                putExtra(Intent.EXTRA_STREAM, uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            val chooser = Intent.createChooser(send, "Share recording").apply {
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            startActivity(chooser)
        } catch (e: Exception) {
            Log.w(TAG, "share failed: ${e.message}")
        }
    }

    private fun ensureCodec(ch: Int) {
        releaseCodec()
        val format = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_OPUS, 48_000, ch)
        format.setByteBuffer("csd-0", ByteBuffer.wrap(opusHead(ch)))
        format.setByteBuffer("csd-1", ByteBuffer.wrap(le64(0)))           // pre-skip ns
        format.setByteBuffer("csd-2", ByteBuffer.wrap(le64(80_000_000)))  // seek pre-roll ns
        val c = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_AUDIO_OPUS)
        c.configure(format, null, null, 0)
        c.start()
        codec = c
        codecChannels = ch
        ptsUs = 0
        Log.i(TAG, "opus decoder created ch=$ch")
    }

    private fun releaseCodec() {
        try { codec?.stop() } catch (_: Exception) {}
        try { codec?.release() } catch (_: Exception) {}
        codec = null
        codecChannels = 0
    }

    /** OpusHead identification header (RFC 7845 §5.1) for MediaCodec csd-0. */
    private fun opusHead(ch: Int): ByteArray {
        val b = ByteBuffer.allocate(19).order(ByteOrder.LITTLE_ENDIAN)
        b.put("OpusHead".toByteArray(Charsets.US_ASCII))
        b.put(1)                 // version
        b.put(ch.toByte())       // channel count
        b.putShort(0)            // pre-skip
        b.putInt(48_000)         // input sample rate (informational)
        b.putShort(0)            // output gain
        b.put(0)                 // mapping family
        return b.array()
    }

    private fun le64(v: Long): ByteArray =
        ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(v).array()

    /** ★ V12 two servers: the decode thread's per-buffer read of VibeDualMix.primary.engaged() (decode thread only), and
     *  its own buffers for the placed copy. */
    private var decDual = false
    private var decDualIn = ShortArray(0)
    private var decDualOut = ShortArray(0)

    private fun ensureTrackFor(format: MediaFormat) {
        val rate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE)
        val ch = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
        // ★ V12 binaural tuning plays in two ears whatever the codec decodes — see startExtWriter. ★ So does a server
        //   placed in its ear by the pairing (decDual).
        val outCh = if (VibeBinaural.on || decDual) 2 else ch
        if (track != null && trackRate == rate && trackChannels == ch && trackOutChannels == outCh) return
        track?.release()
        val mask = if (outCh == 2) AudioFormat.CHANNEL_OUT_STEREO else AudioFormat.CHANNEL_OUT_MONO
        val minBuf = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT)
        val t = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build()
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(rate)
                    .setChannelMask(mask)
                    .build()
            )
            .setBufferSizeInBytes(maxOf(minBuf * 2, 9_600 * outCh)) // ≥100ms
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
        t.setVolume(volume * pageGain)
        t.play()
        trackWritten = 0L
        track = t
        trackRate = rate
        trackChannels = ch
        trackOutChannels = outCh
        Log.i(TAG, "AudioTrack ${rate}Hz ${ch}ch")
    }

    // ── Events to JS ─────────────────────────────────────────────────────────

    private fun emitEvent(name: String, fill: (com.facebook.react.bridge.WritableMap) -> Unit) {
        val ctx = reactContext ?: return
        try {
            val map = Arguments.createMap()
            fill(map)
            ctx.getJSModule(DeviceEventManagerModule.RCTDeviceEventEmitter::class.java)
                .emit(name, map)
        } catch (e: Exception) {
            Log.w(TAG, "emit $name failed: ${e.message}")
        }
    }

    // ── Car browse tree (MediaBrowserServiceCompat) ──────────────────────────

    override fun onGetRoot(
        clientPackageName: String, clientUid: Int, rootHints: Bundle?,
    ): BrowserRoot? {
        // Opt OUT of Android 11+ media resumption (the system "resume" query sets
        // EXTRA_RECENT). On some skins (HyperOS/MIUI) the resume card hijacks the
        // LIVE MediaSession when the app is backgrounded — showing a paused card
        // while audio plays, failing to resume ("Cannot resume"), so the lock-screen
        // play/pause springs and never reaches our onPause/onPlay. Returning null
        // here keeps the live session controls in charge. Live SDR isn't a
        // resumable on-demand stream anyway.
        if (rootHints?.getBoolean(BrowserRoot.EXTRA_RECENT) == true) return null
        // Any other caller may browse — the tree is just public bookmarks + the
        // band plan (no user data). Android Auto / Wear connect here.
        return BrowserRoot(MEDIA_ROOT_ID, null)
    }

    override fun onLoadChildren(
        parentId: String, result: Result<MutableList<MediaBrowserCompat.MediaItem>>,
    ) {
        val items = ArrayList<MediaBrowserCompat.MediaItem>()
        when (parentId) {
            MEDIA_ROOT_ID -> {
                items.add(browsableFolder(BOOKMARKS_ID, "Bookmarks"))
                items.add(browsableFolder(BANDS_ID, "Band Plan"))
            }
            BOOKMARKS_ID -> browseBookmarks.forEach { items.add(playableItem(it)) }
            BANDS_ID -> browseBands.forEach { items.add(playableItem(it)) }
        }
        result.sendResult(items)
    }

    private fun browsableFolder(id: String, title: String): MediaBrowserCompat.MediaItem {
        val desc = MediaDescriptionCompat.Builder().setMediaId(id).setTitle(title).build()
        return MediaBrowserCompat.MediaItem(desc, MediaBrowserCompat.MediaItem.FLAG_BROWSABLE)
    }

    private fun playableItem(it: BrowseItem): MediaBrowserCompat.MediaItem {
        val mhz = String.format(java.util.Locale.US, "%.3f MHz", it.freq / 1_000_000.0)
        val sub = if (it.mode.isNotEmpty()) "$mhz · ${it.mode.uppercase()}" else mhz
        val desc = MediaDescriptionCompat.Builder()
            // id = freq|mode|step|isBand — parsed back in playFromBrowseId
            .setMediaId("${it.freq}|${it.mode}|${it.step}|${if (it.isBand) 1 else 0}")
            .setTitle(it.name)
            .setSubtitle(sub)
            .build()
        return MediaBrowserCompat.MediaItem(desc, MediaBrowserCompat.MediaItem.FLAG_PLAYABLE)
    }

    private fun playFromBrowseId(mediaId: String?) {
        val parts = mediaId?.split("|") ?: return
        if (parts.size < 4) return
        val freq = parts[0].toLongOrNull() ?: return
        val mode = parts[1]
        val isBand = parts[3] == "1"
        emitEvent("VibeCarTune") {
            it.putDouble("frequency", freq.toDouble())
            it.putString("mode", mode.ifEmpty { null })
            it.putBoolean("isBand", isBand)
        }
    }

    /** JS pushes the browse payload ({bookmarks:[{name,frequency,mode}],
     *  bands:[{name,frequency,mode,step}]}). Cached to prefs + Auto refreshed. */
    fun setBrowseItemsNative(json: String) {
        try {
            val obj = JSONObject(json)
            browseBookmarks = parseBrowseArr(obj.optJSONArray("bookmarks"), isBand = false)
            browseBands = parseBrowseArr(obj.optJSONArray("bands"), isBand = true)
            getSharedPreferences("vibesdr_browse", MODE_PRIVATE)
                .edit().putString("payload", json).apply()
            mainHandler.post {
                notifyChildrenChanged(BOOKMARKS_ID)
                notifyChildrenChanged(BANDS_ID)
            }
        } catch (e: Exception) {
            Log.w(TAG, "setBrowseItems parse failed: ${e.message}")
        }
    }

    private fun parseBrowseArr(arr: org.json.JSONArray?, isBand: Boolean): List<BrowseItem> {
        if (arr == null) return emptyList()
        val out = ArrayList<BrowseItem>(arr.length())
        for (i in 0 until arr.length()) {
            val o = arr.optJSONObject(i) ?: continue
            val name = o.optString("name")
            val freq = o.optDouble("frequency", 0.0).toLong()
            if (name.isEmpty() || freq <= 0) continue
            out.add(BrowseItem(name, freq, o.optString("mode", ""), o.optLong("step", 0), isBand))
        }
        return out
    }

    private fun loadCachedBrowse() {
        val json = getSharedPreferences("vibesdr_browse", MODE_PRIVATE)
            .getString("payload", null) ?: return
        try {
            val obj = JSONObject(json)
            browseBookmarks = parseBrowseArr(obj.optJSONArray("bookmarks"), isBand = false)
            browseBands = parseBrowseArr(obj.optJSONArray("bands"), isBand = true)
        } catch (_: Exception) {}
    }

    // ── Car-connected signal (Android Auto projection/native) ────────────────

    private fun startCarConnectionWatch() {
        try {
            val cc = CarConnection(this)
            val obs = Observer<Int> { type ->
                val connected = type == CarConnection.CONNECTION_TYPE_PROJECTION ||
                    type == CarConnection.CONNECTION_TYPE_NATIVE
                emitEvent("VibeCarConnected") { it.putBoolean("connected", connected) }
            }
            cc.type.observeForever(obs)
            carConnection = cc
            carObserver = obs
        } catch (e: Exception) {
            Log.w(TAG, "CarConnection watch failed: ${e.message}")
        }
    }

    private fun stopCarConnectionWatch() {
        carObserver?.let { carConnection?.type?.removeObserver(it) }
        carObserver = null
        carConnection = null
    }

    // ── Notification / MediaSession ──────────────────────────────────────────

    private fun nowPlayingTitle(): String {
        if (reconnectFailed) return "Failed to reconnect"
        if (dataSaverDisconnected) return "Disconnected"
        return npTitle ?: run {
            val mhz = String.format("%.3f MHz", currentFreq / 1_000_000.0)
            "$mhz ${currentMode.uppercase()}"
        }
    }

    private fun nowPlayingArtist(): String {
        if (reconnectFailed) return "Open VibeSDR to reconnect"
        if (dataSaverDisconnected) return "VibeSDR — press ▶ to reconnect"
        return npArtist ?: instanceName.ifEmpty { currentBase }
    }

    /** VTS-aware now-playing strings from JS (empty string clears). */
    fun setNowPlayingNative(title: String, artist: String) {
        npTitle = title.ifEmpty { null }
        npArtist = artist.ifEmpty { null }
        scheduleNowPlaying()
    }

    /** Album art: VibeSDR icon with the server-type logo inset bottom-right
     *  (multi-server prep — type picks the overlay, "ubersdr" for now). */
    fun setArtworkNative(serverType: String) {
        if (serverType == npArtworkType) return
        npArtworkType = serverType
        scheduleNowPlaying()
    }

    // State-aware album art: server logo inset while playing, a muted-speaker
    // glyph + minutes-to-disconnect while muted, a disconnected glyph once the
    // data saver drops the stream. Keyed so it only recomposites on change.
    private var lastArtworkKey = ""
    private fun refreshArtwork() {
        val colour = artColour
        val key = "$colour|" + when {
            reconnectFailed -> "fail"
            dataSaverDisconnected -> "disc"
            else -> "play-$npArtworkType"
        }
        if (key == lastArtworkKey) return
        lastArtworkKey = key
        try {
            // ★ ICON & ART: the base in the user's colour; green (or a colour with no drawable) is artwork_base.
            val colourId = if (colour == "green") 0 else resources.getIdentifier("artwork_$colour", "drawable", packageName)
            val base = android.graphics.BitmapFactory.decodeResource(
                resources, if (colourId != 0) colourId else R.drawable.artwork_base) ?: return
            val composed = base.copy(android.graphics.Bitmap.Config.ARGB_8888, true)
            val canvas = android.graphics.Canvas(composed)
            val inset = composed.width * 0.30f
            val pad = composed.width * 0.045f
            val dst = android.graphics.RectF(
                composed.width - inset - pad, composed.height - inset - pad,
                composed.width - pad, composed.height - pad)
            when {
                reconnectFailed -> { drawInsetGlyph(canvas, dst, "⛔", null); drawBadge(canvas, dst, "❗") }
                dataSaverDisconnected -> drawInsetGlyph(canvas, dst, "⛔", null)
                // Local hardware (RTL-SDR): the custom USB-SDR icon (same as the
                // LOCAL HARDWARE menu card) on a dark inset, so its card is distinct
                // from a network UberSDR session.
                npArtworkType == "local" -> drawInsetVector(canvas, dst, R.drawable.ic_local_sdr)
                // RTL-TCP: the supplied rtltcp icon (black line art) amber-tinted on
                // the same dark inset, matching its menu card.
                npArtworkType == "rtltcp" -> drawInsetTintedBitmap(canvas, dst, R.drawable.logo_rtltcp, 0xFFFFB833.toInt())
                else -> {
                    // ★★ OUR mark follows the ICON & ART colour, as on iOS (Stuart, 2026-10-04); every other server
                    //    type keeps its own logo. Until 2026-10-05 Android had no logo_vibeserver at all, so a
                    //    VibeServer session showed the bare art — no inlay in any colour.
                    val colouredId = if (npArtworkType == "vibeserver" && colour != "green")
                        resources.getIdentifier("logo_vibeserver_$colour", "drawable", packageName) else 0
                    val overlayId = if (colouredId != 0) colouredId
                        else resources.getIdentifier("logo_$npArtworkType", "drawable", packageName)
                    if (overlayId != 0) {
                        android.graphics.BitmapFactory.decodeResource(resources, overlayId)?.let {
                            canvas.drawBitmap(it, null, aspectFit(it.width, it.height, dst), null)
                        }
                    }
                }
            }
            npArtwork = composed
        } catch (e: Exception) {
            Log.w(TAG, "artwork composite failed: ${e.message}")
        }
    }

    /** Centre a source of [w]x[h] inside [dst], PRESERVING ITS ASPECT RATIO.
     *
     *  ★ drawBitmap(src, null, dst, null) STRETCHES to fill, and dst is square — so every
     *  non-square mark was distorted. The FM-DX logo is 163x84 (~1.94:1), so its ring became
     *  an ellipse, and that stretch was most of its blur too (84px scaled up to ~162px).
     *  OWRX (601x512) was subtly squashed the same way. Fitting fixes the shape and leaves
     *  the scale near 1:1, so there is no reason to draw any other way. */
    private fun aspectFit(w: Int, h: Int, dst: android.graphics.RectF): android.graphics.RectF {
        if (w <= 0 || h <= 0) return dst
        val s = minOf(dst.width() / w, dst.height() / h)
        val fw = w * s; val fh = h * s
        val cx = dst.centerX(); val cy = dst.centerY()
        return android.graphics.RectF(cx - fw / 2f, cy - fh / 2f, cx + fw / 2f, cy + fh / 2f)
    }

    /** Inset a (black line-art) bitmap on the dark rounded box, tinted so it reads
     *  over the app artwork — used for the supplied RTL-TCP icon. */
    private fun drawInsetTintedBitmap(canvas: android.graphics.Canvas, dst: android.graphics.RectF, drawableId: Int, tint: Int) {
        val bg = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { color = 0xCC101418.toInt() }
        val r = dst.width() * 0.18f
        canvas.drawRoundRect(dst, r, r, bg)
        val d = androidx.core.content.ContextCompat.getDrawable(this, drawableId) ?: return
        d.mutate(); d.setTint(tint)
        val padIn = dst.width() * 0.16f
        d.setBounds((dst.left + padIn).toInt(), (dst.top + padIn).toInt(),
                    (dst.right - padIn).toInt(), (dst.bottom - padIn).toInt())
        d.draw(canvas)
    }

    /** Inset a vector drawable (e.g. the local USB-SDR icon) on the same dark
     *  rounded box drawInsetGlyph uses, so it reads over the app artwork. */
    private fun drawInsetVector(canvas: android.graphics.Canvas, dst: android.graphics.RectF, drawableId: Int) {
        val bg = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { color = 0xCC101418.toInt() }
        val r = dst.width() * 0.18f
        canvas.drawRoundRect(dst, r, r, bg)
        val d = androidx.core.content.ContextCompat.getDrawable(this, drawableId) ?: return
        val padIn = dst.width() * 0.16f
        d.setBounds((dst.left + padIn).toInt(), (dst.top + padIn).toInt(),
                    (dst.right - padIn).toInt(), (dst.bottom - padIn).toInt())
        d.draw(canvas)
    }

    private fun drawInsetGlyph(canvas: android.graphics.Canvas, dst: android.graphics.RectF, glyph: String, sub: String?) {
        val bg = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { color = 0xCC101418.toInt() }
        val r = dst.width() * 0.18f
        canvas.drawRoundRect(dst, r, r, bg)
        val tp = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
            color = android.graphics.Color.WHITE
            textAlign = android.graphics.Paint.Align.CENTER
        }
        if (sub != null) {
            tp.textSize = dst.height() * 0.40f
            canvas.drawText(glyph, dst.centerX(), dst.top + dst.height() * 0.46f, tp)
            tp.textSize = dst.height() * 0.30f
            tp.isFakeBoldText = true
            canvas.drawText(sub, dst.centerX(), dst.bottom - dst.height() * 0.12f, tp)
        } else {
            tp.textSize = dst.height() * 0.52f
            canvas.drawText(glyph, dst.centerX(), dst.centerY() + dst.height() * 0.20f, tp)
        }
    }

    /** Small exclamation badge in the bottom-right of the inset (reconnect failed). */
    private fun drawBadge(canvas: android.graphics.Canvas, dst: android.graphics.RectF, glyph: String) {
        val tp = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
            textAlign = android.graphics.Paint.Align.CENTER
            textSize = dst.height() * 0.34f
        }
        canvas.drawText(glyph, dst.right - dst.width() * 0.16f, dst.bottom - dst.height() * 0.04f, tp)
    }

    /* ★★★ ONE NOW-PLAYING PUSH A SECOND AT MOST, AND ONLY WHEN IT CHANGED (the diagnostics build on the Moto G35,
     *  2026-10-11: ~11 media-session + notification rebuilds a SECOND while tuning — every tune step (noteServerFreq) and
     *  every RDS text change pushed metadata, the album-art bitmap and the notification across to Android, and SystemUI
     *  sat at 89 % with system_server at 71 %). Everything that is not a tap (play/pause stay instant) now comes here:
     *  coalesced to one push per second on the TRAILING edge — so the last frequency or station name always lands —
     *  and skipped altogether when the title, artist and artwork would be identical to what Android already shows. */
    private var npScheduled = false
    private var npLastPush = 0L
    private var npLastSig = ""
    private fun scheduleNowPlaying() {
        if (npScheduled) return
        npScheduled = true
        val wait = (1000L - (android.os.SystemClock.uptimeMillis() - npLastPush)).coerceAtLeast(0L)
        mainHandler.postDelayed({
            npScheduled = false
            npLastPush = android.os.SystemClock.uptimeMillis()
            refreshArtwork()
            val art = npArtwork
            val sig = nowPlayingTitle() + "\u0001" + nowPlayingArtist() + "\u0001" +
                (if (art == null) "-" else "${System.identityHashCode(art)}:${art.generationId}")
            if (sig == npLastSig) return@postDelayed
            npLastSig = sig
            updateMetadataSession()
            updateNotification()
        }, wait)
    }

    private fun updateMetadataSession() {
        refreshArtwork()  // keep the inset glyph/countdown in step with the state
        val b = MediaMetadataCompat.Builder()
            .putString(MediaMetadataCompat.METADATA_KEY_TITLE, nowPlayingTitle())
            .putString(MediaMetadataCompat.METADATA_KEY_ARTIST, nowPlayingArtist())
            .putString(MediaMetadataCompat.METADATA_KEY_ALBUM, "VibeSDR")
        npArtwork?.let { b.putBitmap(MediaMetadataCompat.METADATA_KEY_ALBUM_ART, it) }
        mediaSession?.setMetadata(b.build())
        VibeDiag.metaUpdates.incrementAndGet()
    }

    private fun updatePlaybackState(state: Int) {
        // Use a concrete position (0) + current update time, not -1/UNKNOWN: some
        // system media panels treat "PLAYING with unknown position" as not really
        // playing and render a play button (→ taps send ACTION_PLAY, the spring).
        // FM-DX is a SHARED tuner — one skip retunes it for everyone, so the skip
        // transport controls are omitted entirely (iOS parity).
        var actions = PlaybackStateCompat.ACTION_PLAY or
            PlaybackStateCompat.ACTION_PAUSE or
            PlaybackStateCompat.ACTION_PLAY_PAUSE or
            PlaybackStateCompat.ACTION_STOP
        lastPbState = state
        if (!fmdxAudio && skipAllowed) {
            actions = actions or
                PlaybackStateCompat.ACTION_SKIP_TO_NEXT or
                PlaybackStateCompat.ACTION_SKIP_TO_PREVIOUS
        }
        VibeDiag.stateUpdates.incrementAndGet()
        mediaSession?.setPlaybackState(
            PlaybackStateCompat.Builder()
                .setState(state, 0L, 1f, SystemClock.elapsedRealtime())
                .setActions(actions)
                .build()
        )
    }

    private fun updateNotification() {
        if (!running) return
        val manager = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        manager.notify(NOTIF_ID, buildNotification())
        VibeDiag.notifyUpdates.incrementAndGet()
    }

    private fun setupMediaSession() {
        mediaSession = MediaSessionCompat(this, "VibeSDR").apply {
            setCallback(object : MediaSessionCompat.Callback() {
                // Play/pause = unmute/mute, skips = tune ± step (iOS parity)
                override fun onPlay() { setMutedNative(false) }
                override fun onPause() { setMutedNative(true) }
                override fun onStop() { stopEngine(); stopSelf() }
                override fun onSkipToNext() { tuneByStep(+1) }
                override fun onSkipToPrevious() { tuneByStep(-1) }
                // Car browse-list pick → hand the tune to JS (owns region logic)
                override fun onPlayFromMediaId(mediaId: String?, extras: Bundle?) {
                    playFromBrowseId(mediaId)
                }
            })
        }
        updatePlaybackState(PlaybackStateCompat.STATE_NONE)
    }

    private fun pi(requestCode: Int, action: String) = PendingIntent.getService(
        this, requestCode,
        Intent(this, VibeStreamService::class.java).putExtra(VibeStreamService.EXTRA_CONTROL_TOKEN, VibeStreamService.CONTROL_TOKEN).apply { this.action = action },
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
    )

    private fun buildNotification(): Notification {
        val launchIntent = appEntryIntent(this)
        val contentPi = PendingIntent.getActivity(
            this, 0, launchIntent,
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )

        val playPauseIcon = if (!muted) android.R.drawable.ic_media_pause else android.R.drawable.ic_media_play
        val playPauseLabel = if (!muted) "Mute" else "Unmute"
        val playPauseAction = if (!muted) ACTION_PAUSE else ACTION_PLAY

        val b = NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setLargeIcon(npArtwork)
            .setContentTitle(nowPlayingTitle())
            .setContentText(nowPlayingArtist())
            .setContentIntent(contentPi)
        // FM-DX (shared tuner), or a shared dial with others listening: no prev/next — a skip
        // would retune it for everyone.
        val compact: IntArray
        if (fmdxAudio || !skipAllowed) {
            b.addAction(playPauseIcon, playPauseLabel, pi(2, playPauseAction))
            b.addAction(android.R.drawable.ic_delete, "Stop", pi(4, ACTION_STOP))
            compact = intArrayOf(0)
        } else {
            b.addAction(android.R.drawable.ic_media_previous, "Prev", pi(1, ACTION_PREV))
            b.addAction(playPauseIcon, playPauseLabel, pi(2, playPauseAction))
            b.addAction(android.R.drawable.ic_media_next, "Next", pi(3, ACTION_NEXT))
            b.addAction(android.R.drawable.ic_delete, "Stop", pi(4, ACTION_STOP))
            compact = intArrayOf(0, 1, 2)
        }
        return b
            .setStyle(
                androidx.media.app.NotificationCompat.MediaStyle()
                    .setMediaSession(mediaSession?.sessionToken)
                    .setShowActionsInCompactView(*compact)
            )
            .setOngoing(true)
            .setSilent(true)
            .build()
    }

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID, "VibeSDR Audio",
                NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = "SDR audio stream"
                setSound(null, null)
            }
            val manager = getSystemService(NotificationManager::class.java)
            manager.createNotificationChannel(channel)
        }
    }
}
