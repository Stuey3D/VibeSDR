package com.vibesdr.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import org.json.JSONObject

/**
 * Foreground service for the RTL-TCP SERVER (v6.1). Keeps the app alive + the
 * CPU awake while the phone serves its USB dongle over the network, and shows a
 * live notification (bandwidth + connected client). Uses the `connectedDevice`
 * FGS type (there's no audio — the mediaPlayback service is for on-device
 * listening), a PARTIAL_WAKE_LOCK so screen-off doze can't stall the USB/TCP
 * stream, and a WifiLock so the radio doesn't power-save mid-stream.
 *
 * The notification text is refreshed on a 2s timer from the native server
 * status, so it stays current even when the JS/UI is backgrounded.
 */
class RtlTcpServerService : Service() {

    companion object {
        const val EXTRA_NAME = "name"
        const val EXTRA_IP   = "ip"
        const val EXTRA_PORT = "port"
        const val EXTRA_MODE = "mode"          // "rtltcp" (default) | "vibeserver"
        /** ★ Started to REBUILD a server the app update took down — see VibeUpdateReceiver. The
         *  crash path signals the same thing with a null intent; this one cannot, because it is
         *  started deliberately and therefore always has one. */
        const val EXTRA_RESTORE = "restore"
        /** ★ The restore is a BOOT start (VibeBootReceiver): wait for network + clock first, and if Android still
         *  withholds the radio, say so in a tappable notification and stop — never sit there looking like a
         *  running server. See VibeBootStart. */
        const val EXTRA_BOOT = "bootStart"
        private const val BOOT_NOTIF_ID = 4712
        private const val CHANNEL_ID = "vibesdr_rtltcp_server"
        private const val NOTIF_ID = 4711
        private const val TAG = "RtlTcpServerService"

        fun start(ctx: Context, name: String, ip: String, port: Int, mode: String = "rtltcp") {
            val i = Intent(ctx, RtlTcpServerService::class.java)
                .putExtra(EXTRA_NAME, name).putExtra(EXTRA_IP, ip)
                .putExtra(EXTRA_PORT, port).putExtra(EXTRA_MODE, mode)
            ContextCompat_startForegroundService(ctx, i)
        }

        fun stop(ctx: Context) {
            ctx.stopService(Intent(ctx, RtlTcpServerService::class.java))
        }

        /* ★★★ AN ICOM'S AUDIO NEEDS THE `microphone` FOREGROUND TYPE (docs/ICOM-SUPPORT-PLAN.md Phase 4).
         *  Android 11+ lets an app record in the background only through a foreground service that carries it, and
         *  Android grants that type only while the app is IN FRONT (14+: startForeground throws otherwise). So the type
         *  is added when an Icom wants audio, the permission is held and the app is visible — at Start, on the
         *  permission's answer, or on the tick once the owner opens the app after a background restore.
         *  ★ Only for an Icom: no other radio's server ever asks for the microphone. */
        @Volatile private var instance: RtlTcpServerService? = null
        @Volatile internal var micTypeActive = false
            private set

        /** The APP is showing an activity — in ANY of its processes (beta88: the server has a process of its own, which
         *  never shows one; getMyMemoryState described only the calling process). See VibeProcess.appVisible. */
        fun appVisible(ctx: Context): Boolean = VibeProcess.appVisible(ctx)

        /** ★ A restore thread is running in this process right now — the watchdog does not start a second. */
        @Volatile var restoreRunning = false
            private set

        /** ★ The service is alive in this process: start its restore directly (no Intent, so no background-start rule to
         *  meet). False when there is no service here, and the caller must start one. */
        fun kickRestore(why: String): Boolean {
            val svc = instance ?: return false
            svc.handler.post { svc.startRestore(boot = false, why = why) }
            return true
        }

        /** ★ "VibeServer stopped — open the app and press Start", from anywhere (the watchdog when Android refuses it). */
        fun postStopped(ctx: Context) = postStoppedNotice(ctx)

        /** May the radio's audio be recorded right now and go on being recorded once the app is in the background?
         *  Below Android 11 any foreground service will do; from 11 the service must carry the microphone type, or the
         *  app must be in front (it then gets the type straight after — the server's start path starts the service). */
        fun mayRecordNow(ctx: Context): Boolean =
            Build.VERSION.SDK_INT < Build.VERSION_CODES.R || micTypeActive || appVisible(ctx)

        /** The microphone permission just arrived (or the app came to the front): add the type now if we can. */
        fun wantMicrophone(ctx: Context) {
            val svc = instance ?: return
            svc.handler.post { svc.promoteMicrophone() }
        }
        private fun ContextCompat_startForegroundService(ctx: Context, i: Intent) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) ctx.startForegroundService(i)
            else ctx.startService(i)
        }
    }

    private fun wantsMicType(): Boolean =
        Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && (VibeIcom.serving() || VibeTef.serving()) &&
            VibeIcom.hasMicPermission(this) && appVisible(this)

    /** ★ Re-issue startForeground with connectedDevice|microphone. Allowed for a running foreground service while the
     *  app is visible; a refusal is logged and the server goes on without the radio's audio, saying so. */
    private fun promoteMicrophone() {
        if (micTypeActive || !wantsMicType()) return
        try {
            ServiceCompat.startForeground(this, NOTIF_ID, buildNotification(statusText()),
                ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE or ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE)
            micTypeActive = true
            Log.i(TAG, "foreground service now carries the microphone type — the Icom's audio can be recorded in the background")
        } catch (t: Throwable) {
            Log.w(TAG, "Android would not add the microphone type: $t")
        }
    }

    /** ★ On the tick: an Icom that wants audio and has none starts it the moment Android allows. */
    private fun tickIcomAudio() {
        if (!VibeLocalSDR.icomAudioWanted() || IcomAudio.running) return
        if (wantsMicType()) promoteMicrophone()
        IcomAudio.startIfPossible(applicationContext)
    }

    /** ★★★ THE SERVICE NOTICES ITS OWN DEAD SERVER (beta88). Armed, not serving, no restore under way, and the last
     *  restore's reason was one that can change by itself: try the restore again, at most once a minute. Without this a
     *  restore that gave up ("no SDR attached" after its minute of tries, an engine that would not start) left a running
     *  service showing why — and nothing ever tried again until a person did. Never for an rtl_tcp server (not armed),
     *  never after "not armed", "no stored config" or a radio gone longer than the owner allows. */
    private fun tickSelfHeal() {
        if (mode != "vibeserver" || restoreRunning) return
        val now = android.os.SystemClock.elapsedRealtime()
        if (now - lastRestoreAt < 60_000L) return
        val err = lastRestoreErr
        if (err == "not armed" || err == "no stored config" || err == VibeServerRestore.RADIO_GONE_TOO_LONG) return
        if (!VibeServerRestore.isArmed(applicationContext) || VibeServerRestore.isShimServing()) return
        Log.w(TAG, "armed but not serving (last restore: ${err ?: "none"}) — trying the restore again")
        startRestore(boot = false, why = "self-heal: armed but not serving")
    }

    private var wakeLock: PowerManager.WakeLock? = null
    private val wifiLock by lazy { VibeWifiLock(this, "VibeSDR:RtlTcpServer") }
    private val handler = Handler(Looper.getMainLooper())
    private var name = "VibeSDR RTL-SDR"
    private var ip = ""
    private var port = 1234
    private var mode = "rtltcp"

    private val ticker = object : Runnable {
        override fun run() {
            updateNotification()
            pollUsbRecovery()
            applyCpuHold()
            try { tickIcomAudio() } catch (t: Throwable) { Log.w(TAG, "Icom audio tick: $t") }
            try { tickSelfHeal() } catch (t: Throwable) { Log.w(TAG, "self-heal tick: $t") }
            // ★★★ b101 the heartbeat a mid-blip process death is judged by (VibeServerRestore.noteServing)
            try { if (mode == "vibeserver" && VibeServerRestore.isShimServing()) VibeServerRestore.noteServing(applicationContext) } catch (_: Throwable) {}
            handler.postDelayed(this, 2000)
        }
    }

    /** ★★★ THE WAKE LOCK FOLLOWS THE RADIO (2026-10-06) — held while there is one to serve, let go once it has
     *  been gone a while (VibeServerRestore.holdCpuAwake; the evidence is in vibe_usb_recovery.h). On the Sony
     *  a held lock means Android never tries to suspend, and a suspend attempt is the only thing that re-powers
     *  the port a dropped dongle sits on. The attach watch takes it back the moment the radio returns.
     *  ★ Only a vibeserver: the rtl_tcp server keeps no departure stamp, so it always holds — as before. */
    private var cpuLetGo = false
    private fun applyCpuHold() {
        val hold = try { VibeServerRestore.holdCpuAwake(applicationContext) } catch (_: Throwable) { true }
        if (hold) {
            if (cpuLetGo) { cpuLetGo = false; Log.i(TAG, "radio back — holding the CPU awake again") }
            acquireWakeLock()
        } else {
            // ★ Released on EVERY tick that says so, not only on the transition: an attach takes the lock (the watch
            //   below) before anyone knows whether the radio will be adopted, and if it is not, this must let go again.
            releaseWakeLock()
            if (!cpuLetGo) {
                cpuLetGo = true
                Log.i(TAG, "the radio has been gone a while — letting the device sleep so it can power the USB port " +
                           "back up; the radio attaching wakes the server")
            }
        }
    }

    /** ★★★ TRY THE HAND-BACK NOW, AND KEEP TRYING FOR A FEW SECONDS — asked for by an attach
     *  (VibeServerRestore.onRadioAttached). The 2 s tick alone can miss a radio that is only on the bus for ~10 s,
     *  and the engine may not have noticed its old handle is dead the instant the new device appears — it needs
     *  3 s of silence. So: every half second for 15 s, until the engine has the radio or there is nothing to do.
     *  ★ On the watch thread, never the main one (openDevice is a binder call, and a USB attach launches the
     *    activity, whose React start-up holds the main thread for seconds). recoverUsbIfNeeded is @Synchronized,
     *    so this and the tick's poll never act at once. A second attach restarts the burst. */
    private var burstLeft = 0
    private val burst = object : Runnable {
        override fun run() {
            if (burstLeft-- <= 0) return
            val st = try { VibeServerRestore.recoverUsbIfNeeded(applicationContext) } catch (t: Throwable) {
                Log.w(TAG, "USB recovery failed: $t"); null
            }
            if (st != null && st != lastUsbState) Log.i(TAG, "USB recovery (attach): $st")
            lastUsbState = st
            if (st == VibeServerRestore.RADIO_GONE_TOO_LONG) { stopForRadioGone(); return }
            if (st == "handed back") { burstLeft = 0; return }
            watchHandler?.postDelayed(this, 500)
        }
    }
    private fun kickRecovery() {
        val h = watchHandler ?: return
        h.post {
            acquireWakeLock()   // ★ the radio is back: there is something to serve again
            h.removeCallbacks(burst)
            burstLeft = 30
            h.post(burst)
        }
    }

    /** ★ Gone longer than the owner allows — stop, as the owner's Stop button would. One place, both callers. */
    private fun stopForRadioGone() {
        VibeServerRestore.stopBecauseRadioGone(applicationContext)
        handler.post { stopSelf() }
    }

    /** ★★★ A RE-ENUMERATED DONGLE NEEDS A FRESH FD, AND ONLY JAVA CAN GET ONE — see
     *  VibeServerRestore.recoverUsbIfNeeded. Polled on the 2 s tick while the service runs; off the main
     *  thread (openDevice is a binder call) and never two at once. */
    @Volatile private var usbPollBusy = false
    @Volatile private var lastUsbState: String? = null
    private fun pollUsbRecovery() {
        if (usbPollBusy) return
        usbPollBusy = true
        Thread {
            try {
                val st = VibeServerRestore.recoverUsbIfNeeded(applicationContext)
                if (st != null && st != lastUsbState) Log.i(TAG, "USB recovery: $st")
                lastUsbState = st
                /* ★★★ GONE LONGER THAN A BLIP — STOP, as the owner's Stop button would (Stuart, 2026-09-29;
                 *  see VibeServerRestore.RADIO_BLIP_WINDOW_MS). The engine would otherwise wait for its
                 *  dongle for ever and serve again the moment it was replugged, however much later. */
                if (st == VibeServerRestore.RADIO_GONE_TOO_LONG) stopForRadioGone()
            } catch (t: Throwable) {
                Log.w(TAG, "USB recovery failed: $t")
            } finally { usbPollBusy = false }
        }.start()
    }

    /** ★★ THE MOMENT THE SERVED RADIO LEAVES, stamped for the blip rule — see
     *  VibeServerRestore.noteRadioGone. A runtime receiver, so it exists exactly while a server does;
     *  USB_DEVICE_DETACHED is a system broadcast, so no export flag is needed. The engine's own
     *  dead-handle report stamps it too (recoverUsbIfNeeded), for a departure this misses. */
    /* ★★★ AND THE MOMENT IT COMES BACK (2026-10-06) — USB_DEVICE_ATTACHED, on the same receiver. Until now the
     *  recovery heard of a returning radio only through its own 2 s poll; see VibeServerRestore.onRadioAttached.
     * ★ On a thread of its own (watchHandler): the attach also launches the activity, and React's start-up holds
     *   the main thread for seconds ("Skipped 113 frames" on the Sony at 21:17:34) — longer than the radio may stay. */
    private var detachReceiver: BroadcastReceiver? = null
    private var watchThread: android.os.HandlerThread? = null
    @Volatile private var watchHandler: Handler? = null
    private fun watchForDetach() {
        if (detachReceiver != null) return
        val t = android.os.HandlerThread("vibe-usb-watch").apply { start() }
        val h = Handler(t.looper)
        val r = object : BroadcastReceiver() {
            override fun onReceive(c: Context, i: Intent) {
                @Suppress("DEPRECATION")
                val dev = i.getParcelableExtra<UsbDevice>(UsbManager.EXTRA_DEVICE) ?: return
                if (!VibeServerRestore.isServable(applicationContext, dev)) return   // ★ incl. an Icom's CP210x, only for an Icom server
                when (i.action) {
                    UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                        if (!VibeServerRestore.isShimServing()) return
                        VibeServerRestore.noteRadioGone(applicationContext, "USB detach of ${dev.deviceName}")
                    }
                    UsbManager.ACTION_USB_DEVICE_ATTACHED -> {
                        acquireWakeLock()   // ★ first: the attach may be the only thing keeping the device up
                        VibeServerRestore.onRadioAttached(applicationContext, dev, "USB attach of ${dev.deviceName}")
                    }
                }
            }
        }
        try {
            registerReceiver(r, IntentFilter().apply {
                addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
                addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            }, null, h)
            detachReceiver = r
            watchThread = t
            watchHandler = h
            VibeServerRestore.attachKick = { kickRecovery() }
        } catch (e: Throwable) {
            Log.w(TAG, "cannot watch for the radio detaching or attaching: $e")
            t.quitSafely()
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    /* ★★★ SAY HOW FAR EVERY START GOT (beta88). The XCover, 2026-11-20 15:18:12: Android started a process for this
     *  service after a backup's kill — and there was no log line at all after am_proc_start, so nobody can say whether
     *  onCreate ran, onStartCommand ran, or the restore hung. onStartCommand logged nothing on entry, and a restore that
     *  blocked logged nothing ever. Every step now leaves a line in the log AND in a small file that survives the process
     *  (VibeServerRestore.breadcrumb), which Diagnostics and the next agent can read. */
    override fun onCreate() {
        super.onCreate()
        Log.i(TAG, "service created in process ${VibeProcess.name(this)} (pid ${android.os.Process.myPid()})")
        VibeServerRestore.breadcrumb(this, "service onCreate in ${VibeProcess.name(this)} pid ${android.os.Process.myPid()}")
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val kind = when {
            intent == null -> "sticky restart (null intent)"
            intent.getBooleanExtra(EXTRA_BOOT, false) -> "boot start"
            intent.getBooleanExtra(EXTRA_RESTORE, false) -> "restore"
            else -> "start (${intent.getStringExtra(EXTRA_MODE) ?: "rtltcp"})"
        }
        Log.i(TAG, "onStartCommand: $kind, flags=$flags, startId=$startId")
        VibeServerRestore.breadcrumb(this, "onStartCommand: $kind flags=$flags")
        /* ★★★ FOREGROUND FIRST, AND A REFUSAL IS A STOP, NEVER A CRASH (NickB G4IRX, Pixel 6, Android 17, 2026-10-16).
         *
         * Nick's phone crashed four times in an afternoon after an update: a Java CRASH at importance "service"
         * (never "foreground service") with no memory to speak of, at 15:10:55, 15:11:39, 15:41:39 and 16:41:39. The spacing is
         * ActivityManager's own arithmetic, not ours: a started service that crashes within 60 s of being
         * restarted gets crashCount+1 and its next restart is put off 30 min × (crashCount − 1) (ActiveServices
         * .scheduleServiceRestartLocked, BOUND_SERVICE_CRASH_RESTART_DURATION) — hence +30 min, then +60, and
         * the next would have been +90. Every restart of this START_STICKY service was dying the instant it
         * came up.
         * ★★ WHY IT DIES: a sticky restart is NOT a startForegroundService. Android 12+ (targetSdk 31+) lets a
         *    service go foreground from the background only with an exemption, and a system restart of an app
         *    that is not exempt from battery optimisation has none, so startForeground() throws
         *    ForegroundServiceStartNotAllowedException ("mAllowStartForeground false") — uncaught, here on the
         *    main thread, the whole process. Lite (targetSdk 28) is outside the rule, which is why the restart
         *    looked proven; the main app targets 31+ and is inside it.
         * ★ So the order is: go foreground BEFORE anything else (and before the restore thread opens a radio a
         *   background process would then be holding with nobody to tell), catch the refusal, say so in a
         *   notification the owner can tap, and stop for good — START_NOT_STICKY, so Android does not go on
         *   restarting a service that can only be refused. The armed flag is left alone: nothing here decides
         *   the owner no longer wants a server; the app's own Start (or an attach within the blip) still does.
         * ★ Read the extras first: the notification names the server. */
        intent?.let {
            name = it.getStringExtra(EXTRA_NAME) ?: name
            ip   = it.getStringExtra(EXTRA_IP) ?: ip
            port = it.getIntExtra(EXTRA_PORT, port)
            mode = it.getStringExtra(EXTRA_MODE) ?: mode
        }
        try {
            ensureChannel()
            startForegroundInternal()
        } catch (t: Throwable) {
            val how = if (intent == null) "Android restarted it in the background"
                      else if (intent.getBooleanExtra(EXTRA_RESTORE, false)) "a background restart"
                      else "a start"
            Log.e(TAG, "Android refused to let the server run in the foreground ($how): $t")
            if (instance === this) instance = null
            VibeServerRestore.breadcrumb(this, "foreground refused ($how): $t")
            postStoppedNotification()
            try { stopSelf(startId) } catch (_: Throwable) {}
            return START_NOT_STICKY
        }
        // A NULL intent means Android RECREATED us after the process died (START_STICKY),
        // rather than someone starting us. The service is back but the native shim went
        // down with the old process — so rebuild it, or we'd sit here showing a
        // "server running" notification with no radio behind it.
        //
        // Don't test `mode` here: this is a FRESH process, so the field is back to its
        // default and would never match. VibeServerRestore's armed flag is the only
        // thing that survived, and it is the actual source of truth.
        if (intent == null || intent.getBooleanExtra(EXTRA_RESTORE, false)) {
            startRestore(boot = intent?.getBooleanExtra(EXTRA_BOOT, false) == true, why = kind)
        }
        acquireWakeLock()
        wifiLock.acquire()
        watchForDetach()
        handler.removeCallbacks(ticker)
        handler.post(ticker)
        return START_STICKY
    }

    /** ★ The last restore's answer (null = it worked, or none yet) — the tick's self-heal retries only a reason that can
     *  change by itself (a radio not listed yet, a permission not landed yet), never "not armed" or "no stored config". */
    @Volatile private var lastRestoreErr: String? = null
    @Volatile private var lastRestoreAt = 0L

    /** The restore, on its own thread — the sticky restart, the update, the boot start, the attach resume and the
     *  watchdog all come here. One at a time. */
    internal fun startRestore(boot: Boolean, why: String) {
        if (restoreRunning) { Log.i(TAG, "restore already running — not starting another ($why)"); return }
        restoreRunning = true
        lastRestoreAt = android.os.SystemClock.elapsedRealtime()
        VibeServerRestore.breadcrumb(applicationContext, "restore thread starting ($why)")
        mode = "vibeserver"   // ★ a restore only ever rebuilds a VibeServer; the notification reads the right status
        Thread { try {
                if (boot) {
                    // ★ Say what it is waiting for, not "Sharing" — there is no server yet.
                    restoreFailure = "Starting when the network is up (power returned)…"
                    handler.post { updateNotification() }
                    VibeBootStart.waitForNetworkAndClock(applicationContext)
                }
                /* ★★ RETRY A MISSING DONGLE FOR A WHILE, don't give up on the first look. Straight after a
                 *  package update the USB service can list NO devices for the new package for a moment: on the
                 *  Sony TV the restore ran 0.2 s after MY_PACKAGE_REPLACED, said "no SDR attached" with the
                 *  V4 plugged in and its grant intact, and the server stayed down until somebody walked to the
                 *  TV (2026-09-19). The same path had worked at 14:51 — timing, not the dongle. Every other
                 *  reason is final and reported at once. */
                var err = VibeServerRestore.restore(applicationContext)
                var tries = 0
                /* ★ 30 tries x 2 s: after an update the USB service may not list the device yet, and on an
                 *   ATTACH (MainActivity.resumeServerIfWanted) the default-association grant lands a moment
                 *   after the activity is launched.
                 * ★★★ AT BOOT IT ONLY HELPS ON OLD ANDROID. On the Sony (2026-09-28) the boot restore waited the
                 *     full minute and ended "no USB permission": modern Android never grants a device present at
                 *     boot. Android 5–7 with no lock screen does (Kiko, 2026-10-02), so VibeBootStart offers the
                 *     boot start there only — and reports a refusal below instead of pretending. */
                while ((err == "no SDR attached" || err == "no USB permission") && tries < 30) {
                    Thread.sleep(2000); tries++
                    err = VibeServerRestore.restore(applicationContext)
                }
                lastRestoreErr = err
                if (err != null && boot) {
                    // ★★ CHECK, DON'T PRETEND (VibeBootStart). Android still withholds the radio, or there is none:
                    //    tell the owner where they will see it, and stop — the ongoing "Sharing" notification of a
                    //    server with no radio behind it is exactly the zombie the restore exists to avoid.
                    Log.w(TAG, "start when power returns: could not start — $err")
                    postBootTapNotification(when (err) {
                        "no USB permission" -> "Tap to start VibeServer — Android needs your OK for the radio"
                        "no SDR attached" -> "Tap to start VibeServer — no radio found, check it is plugged in"
                        else -> "Tap to start VibeServer — it could not start by itself ($err)"
                    })
                    handler.post { try { stopForeground(true) } catch (_: Throwable) {}; stopSelf() }
                } else if (err != null) {
                    Log.w(TAG, "could not rebuild VibeServer: $err")
                    /* ★★★ AND SAY IT WHERE SOMEBODY CAN SEE IT. On a TV box nobody reads logcat, and a server
                     *  that silently never came back after a power cut looks exactly like a broken app. The
                     *  notification is the only surface this thing has when it is running headless. */
                    restoreFailure = when (err) {
                        "no USB permission" ->
                            "Waiting for USB permission — open VibeServer Lite once and allow the radio"
                        "no SDR attached" -> "No radio found — check the radio is plugged in"   // ★ any radio now (K_VIDPID)
                        "no stored config" -> "Nothing saved to restore — start the server once from the app"
                        VibeServerRestore.RADIO_GONE_TOO_LONG ->
                            "The radio was unplugged for more than 5 minutes, so the server was not restarted — open the app and press Start"
                        else -> "Could not restart the server: $err"
                    }
                    handler.post { updateNotification() }
                } else {
                    restoreFailure = null
                    if (tries > 0) Log.i(TAG, "VibeServer rebuilt after waiting ${tries * 2} s")
                }
            } catch (t: Throwable) {
                /* ★★ AN UNCAUGHT THROW ON A PLAIN Thread IS A PROCESS CRASH. The restore runs headless — USB,
                 *    the engine, the tunnel, the map, NSD — and any one of them throwing took the whole app down
                 *    with a stackless CRASH, after which Android restarted it into the same throw. Say it in the
                 *    notification instead, like every other reason the restore can fail. */
                Log.e(TAG, "rebuilding VibeServer threw", t)
                lastRestoreErr = "${t.javaClass.simpleName}: ${t.message}"
                restoreFailure = "Could not restart the server (${t.javaClass.simpleName}) — open the app and press Start"
                handler.post { try { updateNotification() } catch (_: Throwable) {} }
            } finally {
                restoreRunning = false
                VibeServerRestore.breadcrumb(applicationContext, "restore thread ended: ${lastRestoreErr ?: "serving"}")
            } }.start()
    }

    private fun startForegroundInternal() {
        val notif = buildNotification("Starting…")
        instance = this
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            // ★ connectedDevice always; + microphone only for an Icom with the permission, while the app is in front.
            val mic = wantsMicType()
            ServiceCompat.startForeground(
                this, NOTIF_ID, notif, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE or
                    (if (mic) ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE else 0))
            micTypeActive = mic
        } else {
            startForeground(NOTIF_ID, notif)
        }
    }

    // ★ Synchronized: the tick (main thread) and the attach watch (its own thread) both move it now.
    @Synchronized private fun acquireWakeLock() {
        if (wakeLock != null) return
        val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "VibeSDR:RtlTcpServer").apply {
            setReferenceCounted(false)
            acquire()
        }
    }

    @Synchronized private fun releaseWakeLock() {
        try { wakeLock?.let { if (it.isHeld) it.release() } } catch (_: Throwable) {}
        wakeLock = null
    }

    private fun ensureChannel() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        if (nm.getNotificationChannel(CHANNEL_ID) == null) {
            val ch = NotificationChannel(
                CHANNEL_ID, "RTL-TCP server", NotificationManager.IMPORTANCE_LOW)
            ch.setShowBadge(false)
            nm.createNotificationChannel(ch)
        }
    }

    private fun bandwidthLabel(sampleRate: Long, overrideRate: Long): String {
        if (sampleRate <= 0) return "—"
        val mhz = sampleRate / 1_000_000.0
        val clean = String.format("%.3f", mhz).trimEnd('0').trimEnd('.') + " MHz"
        return if (overrideRate > 0) "$clean (capped)" else clean
    }

    private fun rate(bytesPerSec: Long): String {
        if (bytesPerSec <= 0) return "0"
        val kb = bytesPerSec / 1024.0
        return if (kb >= 1000) String.format("%.1f MB/s", kb / 1024.0)
               else String.format("%.0f KB/s", kb)
    }

    /** ★ Why an unattended restart did not happen, shown in the notification until it does. */
    @Volatile private var restoreFailure: String? = null

    private fun statusText(): String {
        restoreFailure?.let { return it }
        if (mode == "vibeserver") {
            return try {
                val j = JSONObject(VibeLocalSDR.getVibeServerStatus())
                // ★★ A RADIO THAT NEEDS A HAND ON THE CABLE SAYS SO HERE FIRST (2026-10-05). On a headless phone
                //    or TV box the notification is the only surface there is, and "waiting for client" over a
                //    wedged HF+ is the zombie this service exists to avoid. The engine's own sentence.
                val problem = j.optString("radioProblem", "")
                if (problem.isNotEmpty()) return problem
                val client = j.optBoolean("client", false)
                val addr = j.optString("clientAddr", "")
                val spec = j.optLong("specBytesPerSec", 0)
                val aud = j.optLong("audioBytesPerSec", 0)
                if (client) {
                    val who = if (addr.isNotEmpty()) addr else "client"
                    "$ip:$port · $who · spec ${rate(spec)} · audio ${rate(aud)}"
                } else "$ip:$port · waiting for client"
            } catch (_: Throwable) { "$ip:$port" }
        }
        return try {
            val j = JSONObject(VibeLocalSDR.getServerStatus())
            val sr = j.optLong("sampleRate", 0)
            val ov = j.optLong("overrideRate", 0)
            val client = j.optBoolean("client", false)
            val addr = j.optString("clientAddr", "")
            val bw = bandwidthLabel(sr, ov)
            val who = if (client) (if (addr.isNotEmpty()) "client $addr" else "client connected") else "waiting for client"
            "$ip:$port · $bw · $who"
        } catch (_: Throwable) {
            "$ip:$port"
        }
    }

    private fun buildNotification(text: String): Notification {
        val launch = appEntryIntent(this)
        val pi = PendingIntent.getActivity(
            this, 0, launch,
            (if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) PendingIntent.FLAG_IMMUTABLE else 0)
                or PendingIntent.FLAG_UPDATE_CURRENT)
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setContentTitle("VibeSDR — Sharing $name")
            .setContentText(text)
            .setStyle(NotificationCompat.BigTextStyle().bigText(text))
            .setSmallIcon(R.mipmap.ic_launcher)
            .setOngoing(true)
            .setContentIntent(pi)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .build()
    }

    /** ★ A standalone, dismissable notification for a boot start that could not get its radio. Tapping it opens
     *  the app, where Start asks Android for the radio as usual. */
    private fun postBootTapNotification(text: String) {
        try {
            ensureChannel()
            val launch = appEntryIntent(this)
            val pi = PendingIntent.getActivity(
                this, 1, launch,
                (if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) PendingIntent.FLAG_IMMUTABLE else 0)
                    or PendingIntent.FLAG_UPDATE_CURRENT)
            val n = NotificationCompat.Builder(this, CHANNEL_ID)
                .setContentTitle("VibeServer did not start")
                .setContentText(text)
                .setStyle(NotificationCompat.BigTextStyle().bigText(text))
                .setSmallIcon(R.mipmap.ic_launcher)
                .setAutoCancel(true)
                .setContentIntent(pi)
                .setPriority(NotificationCompat.PRIORITY_DEFAULT)
                .build()
            (getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager).notify(BOOT_NOTIF_ID, n)
        } catch (t: Throwable) { Log.w(TAG, "could not post the start-when-power-returns notice: $t") }
    }

    /** ★ Android would not let the server run (see onStartCommand). See postStoppedNotice. */
    private fun postStoppedNotification() = postStoppedNotice(this)

    private fun updateNotification() {
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        nm.notify(NOTIF_ID, buildNotification(statusText()))
    }

    /**
     * ★★★ CLOSING THE APP CLOSES THE SERVER (Stuart, 2026-11-20: "we need to be able to force quit the app to close it, cant
     * have server still running when app is closed down"). Since beta88 the server lives in its own :server process, so a
     * swipe out of recent apps — which ends only the UI process — would have left it serving. A swipe now does exactly what
     * the owner's Stop does: disarm (so neither the restore nor the watchdog brings it back), the watchdog alarm cancelled,
     * mDNS / tunnel / engine / LAN off, then this service stops. Settings → Force stop already kills both processes and
     * the alarm. What the split still protects against is what the owner did NOT ask for: a WebView update, a backup, a
     * low-memory kill of the UI.
     * ★ A server started at boot with no task (a TV box, Lite on the Sony) has no task to remove, so this never fires there.
     */
    override fun onTaskRemoved(rootIntent: Intent?) {
        Log.i(TAG, "the app was closed (swiped out of recent apps) — stopping the server as Stop would")
        val ctx = applicationContext
        try { VibeServerOps.stopVibeServer(ctx) } catch (t: Throwable) { Log.w(TAG, "stop on close: ${t.message}") }
        try { VibeServerOps.rtlStop(ctx) } catch (t: Throwable) { Log.w(TAG, "rtl_tcp stop on close: ${t.message}") }
        try { stopSelf() } catch (_: Throwable) {}
        super.onTaskRemoved(rootIntent)
    }

    override fun onDestroy() {
        handler.removeCallbacks(ticker)
        if (instance === this) { instance = null; micTypeActive = false }
        detachReceiver?.let { r ->
            try { unregisterReceiver(r) } catch (t: Throwable) { Log.w(TAG, "unregistering the detach watch: $t") }
        }
        detachReceiver = null
        VibeServerRestore.attachKick = null
        watchHandler?.removeCallbacksAndMessages(null)
        watchHandler = null
        watchThread?.quitSafely()
        watchThread = null
        releaseWakeLock()
        wifiLock.release()
        super.onDestroy()
    }
}

/** ★★ THE APP'S OWN ENTRY, NEVER A LAUNCHER ALIAS (2026-10-05, ICON & ART on Android). getLaunchIntentForPackage
 *  names whichever colour alias is enabled NOW; a notification built with it keeps that name, and when the icon
 *  colour switches (on leaving the app — exactly while the media notification is up) the alias is disabled and a
 *  tap does nothing. VibeActivity is the real activity and is never disabled.
 *  ★ HERE, in a file Lite shares (lite/android/app/build.gradle SHARED), not in VibeActivity.kt: Lite has no colour
 *    aliases and no VibeActivity, so it falls back to its ordinary launch intent (RC14 Lite build, 2026-10-05). */
internal fun appEntryIntent(ctx: android.content.Context): android.content.Intent {
    val cls = try { Class.forName("com.vibesdr.app.VibeActivity") } catch (_: Throwable) { null }
    val i = if (cls != null) android.content.Intent(ctx, cls)
            else (ctx.packageManager.getLaunchIntentForPackage(ctx.packageName) ?: android.content.Intent())
    return i.setAction(android.content.Intent.ACTION_MAIN)
        .addCategory(android.content.Intent.CATEGORY_LAUNCHER)
        .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK or android.content.Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED)
}

/** ★ Android would not let the server run (onStartCommand, or the watchdog — VibeServerWatchdog). Dismissable, tappable,
 *  and worded for the person who finds it later — the server is OFF, and how to put it back. The app's own name, because
 *  this file is shared with Lite. Same id as the boot notice: both say "it did not start", and one is enough. */
internal fun postStoppedNotice(ctx: Context) {
    try {
        val nm = ctx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && nm.getNotificationChannel("vibesdr_rtltcp_server") == null) {
            nm.createNotificationChannel(NotificationChannel("vibesdr_rtltcp_server", "RTL-TCP server",
                NotificationManager.IMPORTANCE_LOW).apply { setShowBadge(false) })
        }
        val app = try { ctx.applicationInfo.loadLabel(ctx.packageManager).toString() } catch (_: Throwable) { "the app" }
        val text = "Android stopped it running in the background. Open $app and press Start to share the radio again."
        val pi = PendingIntent.getActivity(
            ctx, 2, appEntryIntent(ctx),
            (if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) PendingIntent.FLAG_IMMUTABLE else 0)
                or PendingIntent.FLAG_UPDATE_CURRENT)
        val n = NotificationCompat.Builder(ctx, "vibesdr_rtltcp_server")
            .setContentTitle("VibeServer stopped")
            .setContentText(text)
            .setStyle(NotificationCompat.BigTextStyle().bigText(text))
            .setSmallIcon(R.mipmap.ic_launcher)
            .setAutoCancel(true)
            .setContentIntent(pi)
            .setPriority(NotificationCompat.PRIORITY_DEFAULT)
            .build()
        nm.notify(4712, n)
    } catch (t: Throwable) { Log.w("RtlTcpServerService", "could not post the server-stopped notice: $t") }
}
