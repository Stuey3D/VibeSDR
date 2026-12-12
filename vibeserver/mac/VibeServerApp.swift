// VibeServer for macOS — a menu-bar app around the shared C++ core.
//
// The GUI is a RENDERER, never a second source of truth: every decision (which port, whether a PIN
// is required, what the ceilings are) lives in the core, and this file only presents it and passes
// changes down. That is what keeps the Mac app, the CLI harness and the future Pi daemon behaving
// identically instead of drifting into three subtly different servers.
//
// ★ AppKit's NSStatusItem rather than SwiftUI's MenuBarExtra, deliberately. MenuBarExtra opens its
// panel on a left click and offers no way to separate the two buttons; the interaction we want is
// LEFT-CLICK = listen (open the web client), RIGHT-CLICK = manage. That is only reachable through
// NSStatusItem, so the menu bar is AppKit and the settings window is SwiftUI inside it.

import SwiftUI
import AppKit
import ServiceManagement
import CoreLocation

/* ── ★★★ THE ONLY PLATFORM WITH NO WAY TO LEARN IT IS OUT OF DATE ──────────────────────────────
 *
 *  Stuart, 2026-08-28: "we need a check for updates thing for MacOS as it is the only one without
 *  an update mechanism, Linux has APT Android will have the Play Store MacOS has nothing." He is
 *  right, and it matters more here than anywhere: a Mac running a public receiver is unattended for
 *  months, and the one thing a stale server cannot do is tell you it is stale. Every fix shipped
 *  this year reached a Pi within a day and a Mac only if its owner happened to look.
 *
 *  ★★ IT CHECKS AND SAYS. It does NOT download, install or restart anything. An auto-updater that
 *     replaces a running receiver mid-broadcast is a much larger promise — signing, staging, a
 *     restart that drops listeners — and every part of it can go wrong while nobody is watching.
 *     Telling the owner, with a button that opens the download, is the whole of what was missing.
 *  ★★ AGAINST THE RELEASE TAGS WE ALREADY PUBLISH — `vibeserver-mac-v<version>` — rather than a new
 *     endpoint to keep alive. Listed and filtered by that prefix, NOT /releases/latest: the same
 *     repository publishes Android APKs, and "latest" means the newest release of ANY kind, so one
 *     non-prerelease app build would have every Mac announcing an update to a version that does not
 *     exist for it.
 *  ★ Quietly on a timer, loudly only when there is something to say: a check that interrupts to
 *    report "you are up to date" trains people to dismiss it without reading. */
@MainActor
final class UpdateChecker: ObservableObject {
    @Published var status = ""
    @Published var newer: String? = nil          // the version available, when there is one
    @Published var busy = false
    /* ★★★ AND TELL SOMEBODY, or the badge is written and never read. render() paints the red arrow
     *  — but it runs on server state changes, and the whole point of this check is the machine
     *  nobody is touching: a receiver with no listeners and no clicks might not repaint for days,
     *  so the answer would arrive and simply not be drawn. The one thing this feature does is
     *  change something on screen; it has to say when it has. */
    var onChange: (() -> Void)?
    private var lastCheck = Date.distantPast
    /* ★★ ON BY DEFAULT, AND SWITCHABLE OFF. A receiver that never learns it is out of date is the
     *  fault this exists to fix, so the useful default is on — but it is an outbound request on
     *  somebody else's machine, made without them asking, and that must always be refusable. Off,
     *  the manual "Check for Updates…" still works: unticking means "do not check BY YOURSELF",
     *  not "never tell me". */
    @Published var autoCheck: Bool = UserDefaults.standard.object(forKey: "vsAutoUpdateCheck") == nil
        ? true : UserDefaults.standard.bool(forKey: "vsAutoUpdateCheck") {
        didSet { UserDefaults.standard.set(autoCheck, forKey: "vsAutoUpdateCheck") }
    }

    /* ★★★ 103-2 BETA UPDATES ON THE MAC TOO (Stuart 12-07: "make beta builds an option for MacOS too please"). A beta build
     *  carries its full release name in Info.plist (VibeReleaseTag "12.0.0-beta103.2", build-app.sh) and, with BETA UPDATES
     *  on, also reads the vibeserver-mac-beta-v<version> tags — before this a beta Mac read only the stable tags and called
     *  itself plain "12.0.0", so it could never be offered the next beta. Order: a release is newer than every beta of it
     *  (12.0.0 > 12.0.0-beta103.2 > 12.0.0-beta103 > 11.0.18). */
    nonisolated static let betaTagPrefix = "vibeserver-mac-beta-v"
    nonisolated static var runningRelease: String {
        (Bundle.main.infoDictionary?["VibeReleaseTag"] as? String)
            ?? (Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String) ?? "0"
    }
    nonisolated static var runningIsBeta: Bool { runningRelease.contains("-") }
    /// On by default on a beta build, off on a release; the owner's choice once made.
    nonisolated static var betaChannel: Bool {
        get { UserDefaults.standard.object(forKey: "vsBetaUpdates") as? Bool ?? runningIsBeta }
        set { UserDefaults.standard.set(newValue, forKey: "vsBetaUpdates") }
    }
    /// The version a Mac release tag offers, or nil when it is not ours (or a beta while BETA UPDATES is off).
    nonisolated static func releaseVersion(tag: String) -> String? {
        if tag.hasPrefix(betaTagPrefix) { return betaChannel ? String(tag.dropFirst(betaTagPrefix.count)) : nil }
        if tag.hasPrefix("vibeserver-mac-v") { return String(tag.dropFirst("vibeserver-mac-v".count)) }
        return nil
    }
    /// The ordering key: "12.0.0" → [12,0,0,1]; "12.0.0-beta103.2" → [12,0,0,0,103,2].
    nonisolated static func releaseKey(_ s: String) -> [Int] {
        let parts = s.split(separator: "-", maxSplits: 1).map(String.init)
        var k = version(parts[0])
        if parts.count < 2 { k.append(1); return k }
        k.append(0)
        k += parts[1].split(whereSeparator: { !$0.isNumber }).compactMap { Int($0) }
        return k
    }

    nonisolated static func version(_ s: String) -> [Int] {
        s.split(separator: ".").map { Int($0.filter(\.isNumber)) ?? 0 }
    }
    /// Numeric, component by component — "4.1.50" is newer than "4.1.9", which a string compare
    /// gets backwards and a release eventually trips over.
    nonisolated static func isNewer(_ a: [Int], than b: [Int]) -> Bool {
        for i in 0..<max(a.count, b.count) {
            let x = i < a.count ? a[i] : 0, y = i < b.count ? b[i] : 0
            if x != y { return x > y }
        }
        return false
    }

    var running: String {
        (Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String) ?? "0"
    }

    /// `quiet` is the launch/daily path: it stays silent unless there is genuinely a newer build.
    func check(quiet: Bool = false) {
        if busy { return }
        // ★ The opt-out binds the AUTOMATIC path only — an owner who presses the button has asked.
        if quiet && !autoCheck { return }
        // ★ Once a day is plenty for a server that is updated every few weeks, and it keeps a
        //   long-running Mac from making a request every time the Settings pane is opened.
        if quiet && Date().timeIntervalSince(lastCheck) < 24 * 3600 { return }
        busy = true; lastCheck = Date()
        if !quiet { status = "Checking…" }
        guard let url = URL(string: "https://api.github.com/repos/Stuey3D/VibeSDR/releases?per_page=30") else {
            busy = false; return
        }
        var req = URLRequest(url: url)
        req.setValue("VibeServer-mac", forHTTPHeaderField: "User-Agent")
        req.timeoutInterval = 15
        URLSession.shared.dataTask(with: req) { [weak self] data, _, err in
            DispatchQueue.main.async {
                guard let self else { return }
                self.busy = false
                guard let d = data, err == nil,
                      let arr = try? JSONSerialization.jsonObject(with: d) as? [[String: Any]] else {
                    // ★ Silent when it was not asked for: a receiver with no internet must not
                    //   accumulate warnings about a check nobody requested.
                    if !quiet { self.status = "Couldn't check just now — no answer from GitHub." }
                    self.onChange?()
                    return
                }
                let mine = Self.releaseKey(Self.runningRelease)
                var best: (v: [Int], tag: String, name: String)? = nil
                for r in arr {
                    guard let tag = r["tag_name"] as? String, (r["draft"] as? Bool) != true,
                          let name = Self.releaseVersion(tag: tag) else { continue }   // ★★★ 103-2 beta tags too
                    let v = Self.releaseKey(name)
                    if best == nil || Self.isNewer(v, than: best!.v) { best = (v, tag, name) }
                }
                guard let b = best else {
                    if !quiet { self.status = "Couldn't find a published Mac release to compare with." }
                    self.onChange?()
                    return
                }
                if Self.isNewer(b.v, than: mine) {
                    let s = b.name
                    self.newer = s
                    self.status = "VibeServer \(s) is available — you have \(Self.runningRelease)."
                } else {
                    self.newer = nil
                    if !quiet { self.status = "You have the latest version (\(Self.runningRelease))." }
                }
                self.onChange?()
            }
        }.resume()
    }

    /// The page the owner downloads from — the release we just found, not a generic list.
    func openDownload() {
        let tag = newer.map { "vibeserver-mac-v\($0)" } ?? ""
        let u = tag.isEmpty ? "https://github.com/Stuey3D/VibeSDR/releases"
                            : "https://github.com/Stuey3D/VibeSDR/releases/tag/\(tag)"
        if let url = URL(string: u) { NSWorkspace.shared.open(url) }
    }
}

// ── Coarse location from the Mac itself ──────────────────────────────────────
// ★★ DELIBERATELY COARSE, and it fills the LOCATOR rather than the coordinate fields.
// The operator is publishing where their ANTENNA is to anyone who connects, and a 6-character
// Maidenhead square (~4 x 2.5 km) gives every consumer — distances, bearings, map centring,
// ITU region, RDS country — exactly what it needs without announcing a home address. That is
// the same trade the manual "Or locator" field already offers; this just removes the typing.
// ★ macOS is asked for REDUCED accuracy for the same reason: requesting precision we then
// throw away would be a worse permission prompt for no benefit.
@MainActor
final class LocationFinder: NSObject, ObservableObject, CLLocationManagerDelegate {
    @Published var busy = false
    /// Human-readable outcome for the Settings pane — including refusals, which must be
    /// explained rather than left as a button that silently does nothing.
    @Published var status = ""
    /// ★ Orange is the colour of a problem. The same field now carries a SUCCESS message, and
    /// showing "it worked" in warning orange would undo the reassurance it exists to give.
    @Published var statusIsError = true
    private let mgr = CLLocationManager()
    private var onFix: ((Double, Double, String?, String?) -> Void)?
    private var timeout: Timer?

    override init() {
        super.init()
        mgr.delegate = self
        mgr.desiredAccuracy = kCLLocationAccuracyKilometer   // we only need the square
    }

    /// Ask for permission if needed, then a fix. `done` gets lat, lon, and the
    /// reverse-geocoded town and ISO country when those are available.
    /// ★★ THREE FAULTS FIXED after HansVanEijsden hit all of them (2026-07-27): the button
    /// stuck on "Locating…" forever with no prompt, permission had to be granted by hand, and
    /// the eventual result was "kCLErrorDomain error 0".
    func find(_ done: @escaping (Double, Double, String?, String?) -> Void) {
        onFix = done
        status = ""
        // ★ SYSTEM-WIDE LOCATION SERVICES CAN BE OFF, and then requestWhenInUseAuthorization()
        // shows NO PROMPT and reports nothing — which is exactly the "no privacy popup, button
        // just greys out" Hans saw. It is a different condition from our app being denied, and
        // it needs a different instruction, so it is checked separately and first.
        guard CLLocationManager.locationServicesEnabled() else {
            statusIsError = true; status = "Location Services is switched off for this Mac — System Settings ▸ "
                   + "Privacy & Security ▸ Location Services. You can type a locator instead."
            return
        }
        switch mgr.authorizationStatus {
        case .notDetermined:
            begin()
            mgr.requestWhenInUseAuthorization()   // the fix follows in the delegate
        case .denied, .restricted:
            // ★ Point at the fix. "Denied" with no route to undo it reads as a broken button.
            statusIsError = true; status = "Location is turned off for VibeServer — System Settings ▸ Privacy & "
                   + "Security ▸ Location Services. You can still type a locator instead."
        default:
            begin()
            requestFix()
        }
    }

    /// ★★ ALWAYS TIME OUT. Every failure mode here is silent — no prompt, no callback, no
    /// error — and without a deadline the button simply says "Locating…" until the app is
    /// restarted, which is what Hans reported. A control that cannot fail visibly is worse
    /// than one that fails.
    private func begin() {
        busy = true
        timeout?.invalidate()
        timeout = Timer.scheduledTimer(withTimeInterval: 20.0, repeats: false) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.busy else { return }
                self.finish()
                self.statusIsError = true; self.status = "Could not get a location in time. A Mac locates itself from "
                            + "nearby Wi-Fi networks, so this can fail indoors or on a wired "
                            + "connection — type a locator instead."
            }
        }
    }

    private func finish() {
        busy = false
        timeout?.invalidate(); timeout = nil
        mgr.stopUpdatingLocation()
    }

    /// ★ startUpdatingLocation, NOT requestLocation. requestLocation is ONE shot and gives up
    /// with kCLErrorLocationUnknown if the first attempt misses — which is what produced Hans's
    /// "kCLErrorDomain error 0" (that IS kCLErrorLocationUnknown, and it is usually transient).
    /// Continuous updates let a fix arrive late; our own timeout bounds the wait.
    private func requestFix() { mgr.startUpdatingLocation() }

    nonisolated func locationManagerDidChangeAuthorization(_ m: CLLocationManager) {
        Task { @MainActor in
            switch m.authorizationStatus {
            case .authorized, .authorizedAlways:
                self.begin()
                self.requestFix()
            case .denied, .restricted:
                self.finish()
                self.statusIsError = true; self.status = "Permission refused. Type a locator or coordinates instead."
            default: break   // still undetermined: the prompt is on screen
            }
        }
    }

    nonisolated func locationManager(_ m: CLLocationManager, didUpdateLocations locs: [CLLocation]) {
        guard let l = locs.last else { return }
        // Reverse-geocode for the town and country. ★ Best-effort: a fix with no name is still
        // a perfectly good fix, so the callback fires either way rather than failing the lot.
        CLGeocoder().reverseGeocodeLocation(l) { marks, _ in
            let pm = marks?.first
            Task { @MainActor in
                self.finish()
                self.status = ""
                self.onFix?(l.coordinate.latitude, l.coordinate.longitude,
                            pm?.locality ?? pm?.subAdministrativeArea, pm?.isoCountryCode)
            }
        }
    }

    nonisolated func locationManager(_ m: CLLocationManager, didFailWithError e: Error) {
        Task { @MainActor in
            // ★ kCLErrorLocationUnknown is TRANSIENT — Core Location is saying "not yet", not
            // "never". Reporting it as a failure is what turned a slow fix into an error
            // message for Hans. Keep waiting; the timeout is what ends this.
            if (e as? CLError)?.code == .locationUnknown { return }
            self.finish()
            self.statusIsError = true; self.status = "Could not get a location: \(e.localizedDescription)"
        }
    }
}

// ── Server: the one object that owns the core ────────────────────────────────
@MainActor
final class Server: ObservableObject {
    @Published var running = false

    /// ★ SIMPLE vs FULL. Simple is the plug-a-radio-in pane this app has always had. Full trims
    ///   it to the radio, the two secrets and Start, and moves the rest to the browser setup page
    ///   — the same page Linux uses, so a public receiver is configured one way everywhere.
    @AppStorage("fullMode") var fullMode = false

    /// ★★★ b101 THE MODE CHOICE, REMEMBERED (Stuart 12-01: "On the Mac VibeServer Simple is the quick plug in and a couple
    ///     of clicks the server is running on the network. VibeServer Full is the enter an admin password here then click
    ///     to open browser and continue setup in browser."). The same two titles as the Android app (src/utils/
    ///     serverChoice.ts CHOICE_WORDS). False = the window shows the choice; each mode's screen has "‹ Server type" back.
    ///  ★ An install from before b101 has already chosen — `fullMode` says which — so it is never asked again
    ///    (migrated in init: any setting it ever saved means it has been used).
    @AppStorage("serverChoiceMade") var modeChosen = false
    /// The two titles, exactly as Android's CHOICE_WORDS (one idea, met once).
    static let simpleTitle = "VibeServer Simple (Local Network Only)"
    static let fullTitle   = "VibeServer Full"
    /// ★★ b101 Simple's RAW IQ OUT: 0 off, 1 local network only — Android's simpleRawIq (SIMPLE_RAWIQ_CHOICES). No
    ///    "public": a Simple server has no public side, so that choice would be a dead control (AGENTS.md).
    @AppStorage("simpleRawIq") var simpleRawIq = 0
    /// ★★★ b101 AN RX888 IN SIMPLE (Stuart 12-05: "RX888 could be used in Simple mode as this is the Mac equivalent of
    ///    Android's local hardware mode"). Its span is the COMPLEX rate the server runs (32.4e6 = ADC 64.8 MS/s, 0–32.4 MHz,
    ///    the RX888 quick-setup preset); its USB link decides what actually runs (vs_rx888_offered) — a USB 2 port runs a
    ///    reduced 16.2 MS/s and the window says why. VibeAGC kept on, as the preset does, unless the owner unticks it.
    @AppStorage("rx888Rate")    var rx888Rate = 32_400_000.0
    @AppStorage("rx888AgcLock") var rx888AgcLock = true
    /// ★★★ b101 the owner's choice when the RX888 drops samples (Stuart 12-05 "Make it an owner toggle"): off (the default)
    ///    = warn (the health pill's USB icon + the orange words below), on = step down to a lower rate and restart.
    @AppStorage("rx888AutoStepDown") var rx888AutoStepDown = false
    /// What the last RX888 start said about its link ("" on USB 3), the ADC rates that link offers, the one running.
    @Published var rx888Note = ""
    @Published var rx888Offered: [Double] = []
    @Published var rx888Adc = 0.0
    /// The receiver chosen (or serving) is an RX888 — the window draws the RX888's own settings, not Capture width.
    var isRx888Selected: Bool {
        if running && !activeDevice.isEmpty { return activeDevice.localizedCaseInsensitiveContains("RX888") }
        return !devices.isEmpty && vs_device_is_rx888(Int32(deviceIndex)) != 0
    }

    /// ── Full mode's own state. None of it is read in Simple mode. ────────────
    /// The radios the owner has ticked to serve. Rebuilt by rescan, un-ticks preserved.
    @Published var fullRadios: [FullMode.Radio] = []
    /// Two attached radios reporting the same serial cannot be told apart, so each one's settings
    /// could follow the other. Surfaced in the pane, as the TUI surfaces it in the wizard.
    @Published var fullSerialsCollide = false
    /// Listeners across every radio, asked of the server itself — see startFullPolling().
    @Published var fullListeners = 0
    /// The front door we spawned. Non-nil only while Full mode is serving.
    /// ★ Held so we can stop it: an orphaned front door keeps the radios (and the port), and the
    ///   next Start would fail with "address already in use" for no visible reason.
    private var frontDoor: Process?

    @Published var port: Int = 0
    @Published var lastError: String?
    @Published var status = VsStatus()
    @Published var deviceName = ""
    @Published var deviceCount = 0
    /// ★ ALL attached receivers, not just the first. The app read vs_device_name(0) and
    /// started device 0 unconditionally — which was invisible while a dongle was the only
    /// thing anyone owned, and became "I can't see the SDRplay" the moment a second radio
    /// was plugged in beside it (Stuart, 2026-07-26).
    @Published var devices: [String] = []
    /// ★ The radio we are ACTUALLY serving from. Re-enumerating while running reports
    /// NOTHING on an SDRplay — the API hands a device to one process at a time, so once we
    /// have selected it, it stops appearing in the available list. The settings window then
    /// said "no radio found" over a perfectly working waterfall, which is precisely the kind
    /// of false alarm that destroys trust in every later warning (Stuart, 2026-07-26).
    @Published var activeDevice = ""
    /// ★ The SDRplay API is not answering. Shown, not waited on — see vs_sdrplay_api_stuck.
    @Published var sdrplayStuck = false
    /// Starting is asynchronous now, so the menu can say so instead of appearing frozen.
    @Published var starting = false
    /// Whether the radio in use is an RSP. Its capabilities differ enough from a dongle's
    /// that several menus would otherwise misrepresent it.
    var isSdrplayActive: Bool {
        let n = running && !activeDevice.isEmpty ? activeDevice : deviceName
        return n.localizedCaseInsensitiveContains("SDRplay")
    }
    /// Which one to serve. Persisted, and matched BY NAME on the next launch — indices
    /// renumber when something is unplugged, and silently serving a different radio than
    /// last time is worse than asking again.
    @AppStorage("deviceName") var wantedDevice = ""

    // Persisted so a restart keeps the operator's choices; the core still owns what they MEAN.
    @AppStorage("centreHz") var centreHz   = 96_600_000.0
    @AppStorage("mode")     var mode       = "wfm"
    /// ★★ The PIN and the admin password live in the KEYCHAIN (SecretStore, FullMode.swift), not
    ///    @AppStorage: UserDefaults is a plain-text plist any process of this user can read. The
    ///    first launch after the change migrates the old value across and deletes the plist copy.
    @Published var pin: String = SecretStore.load("pin", legacyKey: "pin") {
        didSet { if pin != oldValue { SecretStore.write("pin", pin) } }
    }
    /// ★ A SECOND secret, gating CONTROL not ACCESS — see VsConfig.adminPassword. A public
    /// receiver is usually open to every listener and must still refuse a stranger switching
    /// the bias-T on.
    @Published var adminPassword: String = SecretStore.load("adminPassword", legacyKey: "adminPassword") {
        didSet { if adminPassword != oldValue { SecretStore.write("adminPassword", adminPassword) } }
    }
    /// ★ Per-listener time limit, minutes. 0 = unlimited, and the right answer for a private
    /// receiver. See the help text beside the picker.
    @AppStorage("sessionLimitMin") var sessionLimitMin = 0
    @AppStorage("port")     var wantedPort = 0        // 0 = first free 48000-48049
    @AppStorage("serveWeb") var serveWeb   = true
    /// Owner policy — see the Settings picker for the reasoning. Off by default:
    /// uncompressed audio is ~187 KB/s per listener out of THIS machine's uplink.
    /// 0 = off, 1 = listener's choice, 2 = compatibility fallback only (VsUncompressedAudio).
    /// ★ This Mac's own browser is not governed by it and always gets uncompressed audio.
    @AppStorage("uncompressedAudio") var uncompressedAudio = 0
    // ★★ RECEIVER LOCATION. It is the SERVER's position, never the listener's: distances,
    // map centring and the ITU REGION all follow the ANTENNA (80m is 3.5-3.8 in R1 but
    // 3.5-4.0 in R2), and a VibeServer may well be left at a relative's house.
    // ★ It also decides the RDS COUNTRY and flag. The flag logic refuses to invent one —
    // it needs either an Extended Country Code off the air or the PI's country nibble
    // VALIDATED against the receiver's country — so with no location set, every station's
    // country stayed blank and it looked like a decoder fault (found on air 2026-07-26).
    /// ★ The receiver's PUBLISHED NAME — what listeners see over the spectrum, and the one
    /// piece of identity a shared receiver really needs ("Northampton RSP1B", "G0XYZ shack").
    /// Empty is fine: the overlay then shows the location alone rather than inventing a name.
    @AppStorage("rxName")  var rxName  = ""
    @AppStorage("rxPlace") var rxPlace = ""
    @AppStorage("rxLat")   var rxLat   = ""
    @AppStorage("rxLon")   var rxLon   = ""
    // Defaults to the Mac's own region, so the country works with no effort at all — and
    // an operator who has moved the machine can still override it.
    @AppStorage("rxIso")   var rxIso   = Locale.current.region?.identifier ?? ""
    // ★★ A MAIDENHEAD LOCATOR INSTEAD OF COORDINATES — the privacy fallback the Android app
    // already offers. A 6-character square is about 4 x 2.5 km, which is ample for distances
    // and bearings and does not publish where you live. Coordinates win when both are given;
    // otherwise the square's CENTRE is used, and everything downstream behaves identically
    // because it only ever sees a lat/lon (Stuart, 2026-07-26).
    @AppStorage("rxGrid")  var rxGrid  = ""
    /// Advertise on the LAN via Bonjour so clients auto-discover us. Off = reachable only by typing
    /// the address (a privacy choice — don't announce the radio to everyone on the network).
    @AppStorage("advertise") var advertise = true

    /* ── The public directory at vibesdr.net — NOT IN SIMPLE ANY MORE (b101) ──────────────────────────────────────
     * ★★★ Stuart 12-01: VibeServer Simple is LOCAL NETWORK ONLY — no listing on vibesdr.net, no tunnel. Simple's own
     *     "List on VibeSDR.net" switch (2026-08-27) is gone; in its place the running screen says "Currently in
     *     VibeServer Simple mode, which is for local network use only. To list publicly, switch to VibeServer Full."
     *     with SWITCH TO VIBESERVER FULL. Full lists from its browser setup page, as Linux does.
     * ★ `dirListed` is kept ONLY to withdraw a listing an earlier build made: the first Simple start after the update
     *   takes the entry down eagerly (rather than leaving a map pin that refuses every visitor until it expires) and
     *   clears the flag. Nothing sets it any more. */
    @AppStorage("dirListed")   var dirListed   = false
    var hasAdminPassword: Bool { !adminPassword.trimmingCharacters(in: .whitespaces).isEmpty }
    /// ★★★ b101 FULL'S PASSWORD BELONGS TO config.json ONCE IT IS THERE. The window's copy is written into it only when
    ///     it is NEW — typed for the first time, or changed in the window (`fullPwPending`) — never on every Start, which
    ///     silently undid a password changed on the setup page. Cleared once written.
    @AppStorage("fullPwPending") var fullPwPending = false
    /// Full has a password: the config holds one, or the window has one waiting to be written.
    var fullHasPassword: Bool { FullMode.configHasAdminPass || hasAdminPassword }
    /// The owner typed (twice) and saved a password in Full's window.
    func setFullPassword(_ pw: String) {
        adminPassword = pw
        fullPwPending = true
    }
    // ── Link management ceilings ─────────────────────────────────────────────
    // What the OPERATOR is willing to spend on each listener. The server enforces these, and —
    // crucially — publishes them so an adaptive client can see the ceiling instead of reading it
    // as a failing link and stepping down forever chasing a limit it can never reach.
    // 0 = no cap. Tiers match the Android server's (FPS_TIERS in src/services/vibeServer.ts) so a
    // setting means the same thing on every host.
    // ★★ 10 IS THE DEFAULT for a new server (Stuart, 2026-10-20); 20 is the owner's option. A value SAVED
    //   before that keeps its meaning: 0 was "Full · 20" (no ceiling, the old 20 default) and still is.
    @AppStorage("maxFps")   var maxFps     = 10.0     // 20 / 10 / 5; a saved 0 = the old Full (no cap, 20)
    @AppStorage("eibi")     var eibiStations = false  // download the EiBi schedule for /stations search
    @Published var eibiStatus = ""                    // "1234 stations" / "downloading…" / "offline"
    @AppStorage("maxBwHz")  var maxBwHz    = 0.0      // 0 = uncapped demod bandwidth
    @AppStorage("lockRate") var lockedRate = 0.0      // 0 = client may change the capture rate
    /// Listeners normally choose whether to let the waterfall idle down. A host on solar and
    /// cellular cannot afford that choice, so its owner can make the saving mandatory.
    @AppStorage("autoStart") var autoStart = true     // start serving as soon as the app launches
    /** Surfaced when macOS refuses to register the login item — silence would look like a toggle
     *  that does nothing. */
    @Published var loginItemError: String?

    /**
     * Open at login.
     *
     * ★ NOT stored in our own preferences. macOS owns this — the user can remove the login item in
     * System Settings ▸ General ▸ Login Items at any time, and a mirrored bool would then be a lie.
     * Read the real status; write through to the real registration.
     *
     * With "start serving when VibeServer opens" (above), the pair means a rebooted Mac is back on
     * the air before anyone touches it — which is the whole point for a machine left serving.
     */
    /* ★★★ 12-12 RUN AS A SERVICE (Stuart 12-08: "all I am is one macOS update Welcome Screen away from a stuck server and
     *  crawling under a desk"). A LaunchDaemon (com.stuey3d.vibeserver.service.plist → service-launcher.c) starts the engine
     *  at BOOT, before anyone logs in, as the user who switched it on, with this same config, and restarts it if it stops.
     *  SEPARATE from "Open VibeServer at login", which is unchanged; both may be on. While it is on the app never starts an
     *  engine of its own — it ATTACHES (attachToService: advertising, the listener count) and refuses Stop.
     *  The marker file (run-as-service) tells the launcher whose engine to run; written before registering, removed after. */
    static let serviceDaemon = SMAppService.daemon(plistName: "com.stuey3d.vibeserver.service.plist")
    static var serviceMarker: URL { FullMode.configDirectory.appendingPathComponent("run-as-service") }
    @Published var serviceError: String?
    /** On as far as the switch goes: registered (enabled, or waiting for the owner to allow it in System Settings). */
    var runAsService: Bool {
        let st = Self.serviceDaemon.status
        return st == .enabled || st == .requiresApproval
    }
    /** The service owns the engine right now: registered, allowed and ours (the marker is in this user's folder). */
    var serviceActive: Bool {
        Self.serviceDaemon.status == .enabled && FileManager.default.fileExists(atPath: Self.serviceMarker.path)
    }
    func setRunAsService(_ on: Bool) {
        serviceError = nil
        if on {
            guard fullMode else {
                serviceError = "Run as a service is for VibeServer Full \u{2014} choose Full first."
                objectWillChange.send(); return
            }
            guard FullMode.configHasAdminPass else {
                serviceError = "Start VibeServer Full once with an admin password first \u{2014} the service serves that setup."
                objectWillChange.send(); return
            }
            let wasRunning = running
            if running { stop() }   // ★ the app's own engine lets go of the radio and the port first
            do {
                try FileManager.default.createDirectory(at: FullMode.configDirectory, withIntermediateDirectories: true)
                try ("updateDir=" + AppUpdater.shared.dir.path + "\n").write(to: Self.serviceMarker, atomically: true, encoding: .utf8)
                do { try Self.serviceDaemon.register() } catch {
                    // ★★ 12-12 on the Air: a daemon that needs the owner's approval comes back as an ERROR ("Operation not
                    //    permitted") with the status already .requiresApproval — that is registered and waiting, not refused.
                    if Self.serviceDaemon.status != .requiresApproval { throw error }
                }
            } catch {
                try? FileManager.default.removeItem(at: Self.serviceMarker)
                serviceError = "macOS refused: \(error.localizedDescription). Move VibeServer to your Applications folder and try again."
                if wasRunning { start() }
                objectWillChange.send(); return
            }
            if Self.serviceDaemon.status == .requiresApproval {
                serviceError = "One step left: in System Settings \u{25B8} General \u{25B8} Login Items, turn VibeServer ON under "
                             + "\u{201C}Allow in the Background\u{201D}. The service starts as soon as it is allowed."
                SMAppService.openSystemSettingsLoginItems()
            }
            // ★ attach once the service's front door is listening
            DispatchQueue.main.asyncAfter(deadline: .now() + 4) { [weak self] in
                guard let self, self.serviceActive, !self.running else { return }
                self.start()
            }
        } else {
            if running { detachFromService() }
            do { try Self.serviceDaemon.unregister() } catch {
                serviceError = "macOS refused: \(error.localizedDescription)"
            }
            try? FileManager.default.removeItem(at: Self.serviceMarker)
            // ★ the app serves again itself (as before the switch) once the service's engine has let go of the radio
            if autoStart && modeChosen {
                DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in
                    guard let self, !self.running else { return }
                    self.start()
                }
            }
        }
        objectWillChange.send()
        onChange?()
    }
    /** The service's engine is serving: show it as ours (advertise it, count its listeners) without starting another. */
    private func attachToService() {
        lastError = nil
        running = true
        port = wantedPort > 0 ? wantedPort : 48000
        fullListeners = 0
        startAdvertising()
        startFullPolling()
        onChange?()
    }
    private func detachFromService() {
        stopAdvertising()
        timer?.invalidate(); timer = nil
        running = false
        port = 0
        fullListeners = 0
        onChange?()
    }

    var openAtLogin: Bool {
        get { SMAppService.mainApp.status == .enabled }
        set {
            do {
                if newValue { try SMAppService.mainApp.register() }
                else        { try SMAppService.mainApp.unregister() }
                loginItemError = nil
            } catch {
                // Commonly: the app is not where macOS expects it. Say so usefully rather than
                // leaving a switch that silently springs back.
                loginItemError = "macOS refused: \(error.localizedDescription). "
                    + "Move VibeServer to your Applications folder and try again."
            }
            objectWillChange.send()
        }
    }

    /// Called whenever anything the menu bar draws has changed.
    var onChange: (() -> Void)?

    private var timer: Timer?

    init() {
        /* ★★ b101 MIGRATION: a Mac that has run VibeServer before has made its choice already (fullMode says which). Any
         *  key an earlier build wrote means it has been used; a fresh install has none of them and is shown the choice. */
        let d = UserDefaults.standard
        if d.object(forKey: "serverChoiceMade") == nil {
            let used = ["fullMode", "deviceName", "centreHz", "mode", "rxName", "rxIso", "autoStart", "port", "maxFps",
                        "lockRate", "advertise", "dirListed"].contains { d.object(forKey: $0) != nil }
            d.set(used, forKey: "serverChoiceMade")
        }
        refreshDevices()
        startPlugWatch()      // notice a radio attached after launch — see startPlugWatch()
        // ★ Resolve the .local hostname ONCE, OFF THE MAIN THREAD. BOTH Host.current().name AND
        // ProcessInfo.hostName can do a BLOCKING reverse-DNS lookup that stalls for up to ~30s on a
        // slow/flaky network — and doing it synchronously on the menu path HUNG the whole app (the
        // menu bar showed a connection but right-click drew nothing). Resolve it in the background;
        // accessAddresses simply omits the .local line until it lands.
        DispatchQueue.global(qos: .utility).async { [weak self] in
            let h = ProcessInfo.processInfo.hostName
            DispatchQueue.main.async { self?.localName = h }
        }
    }

    /// How many listeners are connected right now.
    ///
    /// ★ HONEST LIMIT: the core currently reports a single `clientConnected` flag, not a count —
    /// multi-client is the protocol-foundations work and is not built yet. So this reads 0 or 1
    /// today and becomes a real count for free once the core exposes one. It is wired now so the
    /// menu bar does not need revisiting later.
    var listeners: Int { status.clientConnected ? 1 : 0 }

    func refreshDevices() {
        deviceCount = Int(vs_device_count())
        sdrplayStuck = vs_sdrplay_api_stuck() != 0
        var found = (0..<max(0, deviceCount)).map { String(cString: vs_device_name(Int32($0))) }
        // A radio we are already serving will not enumerate — keep it in the list, because it
        // is the most present radio there is.
        if running, !activeDevice.isEmpty, !found.contains(activeDevice) {
            found.insert(activeDevice, at: 0)
        }
        devices = found
        deviceName = running && !activeDevice.isEmpty
            ? activeDevice
            : (devices.indices.contains(deviceIndex) ? devices[deviceIndex] : (devices.first ?? ""))
        onChange?()
    }

    /// The chosen receiver's index, resolved by NAME so an unplug elsewhere cannot silently
    /// hand a listener a different radio. Falls back to the first attached device.
    var deviceIndex: Int {
        if let i = devices.firstIndex(of: wantedDevice) { return i }
        return devices.isEmpty ? 0 : 0
    }

    /// Rescan for radios, and start serving if a radio has appeared and we were idle.
    ///
    /// ★ Deliberately NOT `reconnectRadio()`, which stops and restarts. If a radio is already
    /// serving happily, pressing Refresh must not drop the listener — the button means "look
    /// again", not "start over".
    /// ★★ WATCH FOR A RADIO BEING PLUGGED IN, so the app can genuinely "live in the
    /// menu bar waiting for a radio" — plug one in, click once, you are serving.
    /// Until now a radio attached after launch stayed INVISIBLE until you pressed
    /// Refresh, which is a step nobody should have to know about.
    ///
    /// ★ IT DOES NOT AUTO-START. `rescan()` starts serving when it finds a device, and
    /// that is right for an explicit "Refresh" (the user is saying "try again") but
    /// wrong here: plugging a dongle in must never put a receiver ON AIR by itself.
    /// This only makes the radio APPEAR; going live stays a deliberate click.
    ///
    /// ★ It polls ONLY while idle with nothing attached — precisely the window where
    /// you are waiting for a plug-in — and stops the moment a radio shows up or the
    /// server starts. That keeps the ~0% idle CPU that makes this app forgettable in
    /// the best way, which is the property worth protecting.
    private var plugWatch: Timer?
    func startPlugWatch() {
        plugWatch?.invalidate()
        plugWatch = Timer.scheduledTimer(withTimeInterval: 3.0, repeats: true) { [weak self] t in
            guard let self else { t.invalidate(); return }
            Task { @MainActor in
                guard !self.running, self.devices.isEmpty else { return }   // idle and empty only
                let before = self.deviceCount
                self.refreshDevices()
                if self.deviceCount != before, self.deviceCount > 0 {
                    NSSound(named: "Tink")?.play()   // a radio appeared; the click is yours
                }
            }
        }
    }

    func rescan() {
        // ★ An explicit Refresh is the user saying "I have fixed it" — the one moment it is
        // right to re-probe an API we had written off.
        vs_sdrplay_retry()
        refreshDevices()
        if !running && deviceCount > 0 { start() }
    }

    /// Download the EiBi schedule and hand it to the core for /stations, or clear it when off.
    /// Runs off the main actor; only the small status string comes back to the UI.
    func refreshEibi() {
        guard eibiStations else { EibiStations.clear(); eibiStatus = ""; return }
        eibiStatus = "downloading…"
        Task { @MainActor in
            switch await EibiStations.refresh() {
            // ★ `note`: "EiBi hasn't published the B26 (winter) schedule yet — using A26 until it
            //   appears." — an unpublished season said in words, not reported as a failure.
            case .loaded(let n, let note):
                self.eibiStatus = "\(n) stations on air now — in search" + (note.isEmpty ? "" : ". \(note)")
            case .failed(let e): self.eibiStatus = e   // already a sentence ("couldn't reach eibispace.de — …")
            }
        }
    }

    /// The JSON served at GET /location. Empty when nothing useful is known — every consumer
    /// degrades honestly rather than guessing, so an empty string is a valid answer.
    /// ★ The COUNTRY alone is worth publishing even with no coordinates: it is all the RDS
    /// flag needs, and it costs the operator nothing because it defaults from the Mac itself.
    func locationJson() -> String {
        var lat = Double(rxLat.trimmingCharacters(in: .whitespaces))
        var lon = Double(rxLon.trimmingCharacters(in: .whitespaces))
        let grid = rxGrid.trimmingCharacters(in: .whitespaces)
        // Exact coordinates win; a locator is the deliberately coarse alternative.
        if lat == nil || lon == nil, let c = gridCentre(grid) { lat = c.lat; lon = c.lon }
        let place = rxPlace.trimmingCharacters(in: .whitespaces)
        let iso = rxIso.trimmingCharacters(in: .whitespaces).uppercased()
        let name = rxName.trimmingCharacters(in: .whitespaces)
        if lat == nil && lon == nil && place.isEmpty && iso.isEmpty && grid.isEmpty
            && name.isEmpty { return "" }
        var parts: [String] = []
        if !name.isEmpty  { parts.append("\"name\":\"\(jsonEscaped(name))\"") }
        if !iso.isEmpty   { parts.append("\"iso\":\"\(jsonEscaped(iso))\"") }
        if !place.isEmpty { parts.append("\"label\":\"\(jsonEscaped(place))\"") }
        if let la = lat, let lo = lon, la >= -90, la <= 90, lo >= -180, lo <= 180 {
            parts.append("\"lat\":\(la)")
            parts.append("\"lon\":\(lo)")
            // Echo the operator's OWN locator when they gave one — recomputing it from the
            // square's centre would return the same square, but showing back exactly what
            // was typed is less confusing than showing a value they did not enter.
            parts.append("\"grid\":\"\(jsonEscaped(grid.isEmpty ? maidenhead(la, lo) : grid))\"")
        }
        return "{" + parts.joined(separator: ",") + "}"
    }

    private func jsonEscaped(_ s: String) -> String {
        s.replacingOccurrences(of: "\\", with: "\\\\")
         .replacingOccurrences(of: "\"", with: "\\\"")
    }

    /// Centre of a Maidenhead square, or nil if it does not parse. 4 or 6 characters.
    /// ★ The CENTRE, not the corner: a corner biases every distance by half a square in a
    /// fixed direction, which is a systematic error rather than the honest rounding the
    /// operator asked for by giving a locator in the first place.
    private func gridCentre(_ g: String) -> (lat: Double, lon: Double)? {
        let u = g.uppercased()
        let c = Array(u)
        guard c.count == 4 || c.count == 6 else { return nil }
        let A = Int(UnicodeScalar("A").value)
        guard c[0].isLetter, c[1].isLetter, c[2].isNumber, c[3].isNumber else { return nil }
        let f1 = Int(c[0].asciiValue.map { Int($0) - A } ?? -1)
        let f2 = Int(c[1].asciiValue.map { Int($0) - A } ?? -1)
        guard f1 >= 0, f1 < 18, f2 >= 0, f2 < 18 else { return nil }
        let s1 = Int(String(c[2])) ?? 0, s2 = Int(String(c[3])) ?? 0
        var lon = Double(f1) * 20.0 + Double(s1) * 2.0 - 180.0
        var lat = Double(f2) * 10.0 + Double(s2) * 1.0 - 90.0
        if c.count == 6 {
            guard c[4].isLetter, c[5].isLetter else { return nil }
            let t1 = Int(c[4].asciiValue.map { Int($0) - A } ?? -1)
            let t2 = Int(c[5].asciiValue.map { Int($0) - A } ?? -1)
            guard t1 >= 0, t1 < 24, t2 >= 0, t2 < 24 else { return nil }
            lon += Double(t1) * (2.0 / 24.0) + (1.0 / 24.0)      // + half a sub-square
            lat += Double(t2) * (1.0 / 24.0) + (0.5 / 24.0)
        } else {
            lon += 1.0; lat += 0.5                                // + half a square
        }
        return (lat, lon)
    }

    /// Maidenhead locator — what every other operator will ask for, and it is pure arithmetic
    /// on the coordinates, so asking the user for it as well would be asking twice.
    func maidenhead(_ lat: Double, _ lon: Double) -> String {
        let a = Int(UnicodeScalar("A").value)
        let lo = lon + 180.0, la = lat + 90.0
        let f1 = Int(lo / 20.0), f2 = Int(la / 10.0)
        let s1 = Int((lo - Double(f1) * 20.0) / 2.0), s2 = Int(la - Double(f2) * 10.0)
        let t1 = Int((lo - Double(f1) * 20.0 - Double(s1) * 2.0) * 12.0)
        let t2 = Int((la - Double(f2) * 10.0 - Double(s2)) * 24.0)
        func ch(_ i: Int) -> String { String(UnicodeScalar(UInt8(a + i))) }
        return ch(f1) + ch(f2) + "\(s1)\(s2)" + ch(t1).lowercased() + ch(t2).lowercased()
    }

    /// Opens the shared setup page. ★ The LAN address, not loopback — an owner reading this pane
    /// may well be screen-sharing or on the machine's own display, and either works from here.
    func openSetupInBrowser() {
        // ★★ b101 http://localhost:<port>/setup — THIS Mac's browser, which is where the owner who just typed the password
        //    is sitting (the Linux TUI prints the same address). The LAN address still works from another machine.
        guard running, port > 0, let url = URL(string: "http://localhost:\(port)/setup") else { return }
        NSWorkspace.shared.open(url)
    }

    // ── b101 THE MODE CHOICE ──────────────────────────────────────────────────

    /// The owner picked one of the two. ★ Never starts anything: Simple starts on its own START, Full on its own.
    func choose(full: Bool) {
        if running { stop() }
        fullMode = full
        modeChosen = true
        if full { rescanFullRadios() } else { refreshDevices() }
        lastError = nil
        onChange?()
    }

    /// "‹ Server type": back to the choice. ★ Stops the server first — the choice decides WHICH server runs, so leaving
    ///   one running behind it would be serving a mode the window no longer shows. Each mode's settings are untouched.
    func backToChoice() {
        if running { stop() }
        modeChosen = false
        lastError = nil
        onChange?()
    }

    /// ★★★ SWITCH TO VIBESERVER FULL (Simple's running screen, where Full would have "List publicly"): stops Simple and
    ///     opens Full's screen. It NEVER auto-starts Full — Full wants its admin password typed first (Stuart 12-01).
    func switchToFull() { choose(full: true) }

    /// ★★★ TWO SERVERS BEHIND ONE BUTTON. Simple runs the core in-process; Full writes a config and
    ///     spawns the front door. Dispatching here — rather than threading `if fullMode` through
    ///     the body below — is the same lesson the Settings pane learned the hard way: a single
    ///     path carrying that many conditionals silently does the opposite of what it reads.
    /// - Parameter showSetup: open the browser setup page once we are serving.
    ///   ★★★ FALSE BY DEFAULT, AND THAT IS THE WHOLE FIX. Full mode opened the setup page on
    ///       EVERY start, and the app auto-starts at launch — so a configured receiver threw a
    ///       browser tab at its owner every single time it opened, insisting they set up something
    ///       they had already set up (Stuart, 2026-08-12). Opening it belongs to the button that
    ///       SAYS it will ("Save, start and set up in the browser"), not to starting as such.
    func start(showSetup: Bool = false) {
        if fullMode { startFull(showSetup: showSetup) } else { startSimple() }
        holdServingActivity(true)
    }

    func stop() {
        if fullMode { stopFull() } else { stopSimple() }
        holdServingActivity(false)
    }

    /* ★★★ 103-2 A RECEIVER IS NOT IDLE (Stuart 12-07, the M1 Air serving an RX888: "the clocks are low" — 2.0 GHz, the
     *  efficiency cores' ceiling). This is a menu-bar app with no window (LSUIElement), so macOS took it for idle: App Nap
     *  and background QoS for it and the engine it launches. While serving we declare latency-critical, user-initiated
     *  work — no App Nap, performance cores, timers kept exact. System sleep is left to the owner (Amphetamine/Energy). */
    private var servingActivity: NSObjectProtocol?
    private func holdServingActivity(_ on: Bool) {
        if on, servingActivity == nil {
            servingActivity = ProcessInfo.processInfo.beginActivity(
                options: [.userInitiated, .latencyCritical, .suddenTerminationDisabled, .automaticTerminationDisabled],
                reason: "VibeServer is serving a receiver")
        } else if !on, let a = servingActivity {
            ProcessInfo.processInfo.endActivity(a); servingActivity = nil
        }
    }

    // ── FULL MODE ────────────────────────────────────────────────────────────

    /// ★★★ THE TWO MODES ANSWER THE PASSWORD QUESTION DIFFERENTLY, ON PURPOSE.
    ///
    ///     This app used to GENERATE an admin password whenever the field was empty, in either
    ///     mode, and show it in the settings pane. The reasoning was sound — a blank secret cannot
    ///     tell the owner from a stranger, so the hardware gate refuses everyone, and a receiver
    ///     starts at MINIMUM GAIN, leaving a flat waterfall nobody can lift. But it was generated
    ///     SILENTLY, so the first an owner knew of it was a client demanding a password they had
    ///     never set: "Its for the first time that a password is asked. I don't remember having it
    ///     ever set… Fully uninstalling didn't help" (Tournesol, issue #19). It did not help
    ///     because on macOS the value lives in UserDefaults, which survives deleting the app.
    ///
    /// ★★ Stuart's rule, 2026-08-12, and it follows the two modes' actual purposes:
    ///      SIMPLE — plug in and serve. NOT forced, and nothing is generated. The owner is at the
    ///               machine and LOOPBACK IS ALREADY ADMIN-EXEMPT, so the receiver they are sitting
    ///               at is fully controllable with no password at all. They are WARNED when they
    ///               start serving, because a public receiver without one is a different matter.
    ///      FULL   — built for public sharing, with IP monitoring and banning. It will not start
    ///               without a password THE OWNER TYPED. Nothing is auto-set, so nothing can be a
    ///               surprise later, and it matches the TUI, which has always forced it.
    ///
    /// ★ Deleting the generator outright rather than leaving it unused: a password-minting
    ///   function that nothing calls is one call away from coming back.

    /// Rescan, keeping whatever the owner has already un-ticked.
    func rescanFullRadios() {
        fullRadios = FullMode.detect(preserving: fullRadios)
        fullSerialsCollide = FullMode.serialsCollide
    }

    /// ★★★ THE LISTENER COUNT IN FULL MODE — ASKED FOR, NOT INFERRED.
    ///
    /// vs_status() reports on the core running INSIDE this app, and in Full mode the server is a
    /// separate process, so that struct stays empty however busy the receiver is. My first pass
    /// simply said nothing rather than print a confident zero — right, but not good enough: Simple
    /// mode shows the count and Full mode looked broken beside it (Stuart, 2026-08-11).
    ///
    /// ★★ So ASK THE SERVER. The front door publishes the radio list, and each radio's own
    ///    /vibeserver.json carries its live listener count — which is the same route the web
    ///    client takes, and the only honest one: the directory knows what EXISTS, and only each
    ///    radio's own process knows who is listening to it.
    /// ★ Every 5 s, not every second: it is two HTTP round trips per radio and a menu-bar number
    ///   that is five seconds stale has never misled anyone.
    private func startFullPolling() {
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 5.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.running, self.fullMode else { return }
                let base = "http://127.0.0.1:\(self.port)"
                guard let dirURL = URL(string: base + "/vibeserver/radios") else { return }
                do {
                    let (data, _) = try await URLSession.shared.data(from: dirURL)
                    let dir = try JSONSerialization.jsonObject(with: data) as? [String: Any]
                    let radios = (dir?["radios"] as? [[String: Any]]) ?? []
                    var total = 0
                    for r in radios {
                        guard let id = r["id"] as? String,
                              let u = URL(string: base + "/r/\(id)/vibeserver.json") else { continue }
                        // ★ A radio that does not answer contributes NOTHING rather than failing the
                        //   whole count — one down radio must not blank the number for the others.
                        if let (d2, _) = try? await URLSession.shared.data(from: u),
                           let j = try? JSONSerialization.jsonObject(with: d2) as? [String: Any] {
                            total += (j["listeners"] as? Int) ?? 0
                        }
                    }
                    self.fullListeners = total
                    self.onChange?()
                } catch {
                    // The server is up (we started it) but not answering yet — leave the last
                    // count rather than flashing a zero at the user.
                }
            }
        }
    }

    private func startFull(showSetup: Bool = false) {
        lastError = nil
        // ★★★ 12-12 the service runs the engine: attach, never start a second one (it would fight for the radio and port)
        if serviceActive { attachToService(); return }
        // ★★ b101 THE FIRST FULL START GOES STRAIGHT ON TO THE BROWSER: no config file yet = nothing set up yet, and the
        //    rest of the setup is on that page ("enter an admin password here then click to open browser and continue
        //    setup in browser"). Every later start (the app opening at login) stays quiet.
        let firstSetup = !FileManager.default.fileExists(atPath: FullMode.configURL.path)
        guard let bin = FullMode.binaryURL,
              FileManager.default.isExecutableFile(atPath: bin.path) else {
            lastError = "The VibeServer engine is missing from this app bundle."
            return
        }
        // ★★★ FULL MODE DOES NOT START WITHOUT AN ADMIN PASSWORD. This mode exists to be shared
        //     publicly — it is the one with the front door, the ban list and the connection log —
        //     and every one of those protections is decoration if a stranger can raise the gain,
        //     switch on the bias-T or rewrite the calibration. Refused HERE rather than warned
        //     about, because a warning at this point is dismissed by exactly the person who most
        //     needs to read it.
        guard fullHasPassword else {
            lastError = "VibeServer Full needs an admin password — it is what stops a listener changing "
                      + "your radio's gain, bias-T or calibration. Type one (twice) in the VibeServer window, then Start."
            return
        }
        if fullRadios.isEmpty { rescanFullRadios() }
        guard fullRadios.contains(where: { $0.serve }) else {
            lastError = "Tick at least one radio — a server with none cannot receive anything."
            return
        }
        do {
            // ★ b101 the window's password only if it is new, or the config has none yet (FullMode.writeForStart).
            if try FullMode.writeForStart(radios: fullRadios, appPassword: adminPassword, pending: fullPwPending) {
                fullPwPending = false
            }
        } catch {
            lastError = "Could not save the settings: \(error.localizedDescription)"
            return
        }

        let p = Process()
        p.executableURL = bin
        var env = ProcessInfo.processInfo.environment
        // ★ The core already honours this, so the app points it at the per-user location rather
        //   than the core growing a second idea of where its config lives. The front door passes
        //   it on to every radio it forks, so all of them read the same file.
        env["VIBESERVER_CONFIG"] = FullMode.configURL.path
        // ★★★ SO THE SERVER DIES WITH US. A front door started with no arguments arms no parent
        //     watch of its own (that path is for radios forked BY the front door), so this pid is
        //     what it watches with kqueue NOTE_EXIT — see the VIBESERVER_PARENT_PID block in
        //     main.cpp. Without it a crashed or force-quit app left a public server running.
        env["VIBESERVER_PARENT_PID"] = String(ProcessInfo.processInfo.processIdentifier)
        // ★★ b101 the admin page's CHECK FOR UPDATES / UPDATE VIBESERVER come back to THIS app (MacUpdate.swift,
        //    vibeserver/mac_app_update.h); every radio the front door forks inherits it.
        env["VIBESERVER_APP_UPDATE_DIR"] = AppUpdater.shared.dir.path
        p.environment = env
        // ★★ NO ARGUMENTS. `vibeserver` with none IS the front door — the same invocation systemd
        //    uses on the Pi. Passing --device or --port here would take the front-door branch out
        //    of play and quietly start a single-radio server wearing Full mode's clothes.
        p.arguments = []
        // ★★★ IF THE APP DIES, THE SERVER MUST NOT LIVE ON. A front door outliving the app keeps
        //     the radios and the port, and nothing in the UI can then stop it. The front door
        //     watches for our exit itself because we pass VIBESERVER_PARENT_PID above (it arms
        //     vibe::watchPidForExit on it); this handler is only the tidy half — it notices the
        //     server stopping on ITS side and updates the menu.
        p.terminationHandler = { [weak self] _ in
            Task { @MainActor in
                guard let self else { return }
                if self.running && self.fullMode {
                    self.running = false
                    self.lastError = "The server stopped unexpectedly."
                    self.onChange?()
                }
            }
        }
        do { try p.run() } catch {
            lastError = "Could not start the server: \(error.localizedDescription)"
            return
        }
        frontDoor = p
        running = true
        port = wantedPort > 0 ? wantedPort : 48000
        fullListeners = 0
        // ★ Full mode was never discoverable: startFull() never advertised, and startAdvertising()
        //   refused to anyway. Both halves are fixed — see startAdvertising.
        startAdvertising()
        startFullPolling()
        onChange?()

        // ★★ OPEN THE SETUP PAGE ONLY WHEN THE OWNER ASKED TO SET UP. In Full mode everything
        //    except the radio, the password and the PIN is set in the browser, so the button that
        //    offers to take you there must finish that job — but starting is not the same act.
        //    ★ Briefly delayed: the front door has to be listening before the page can load, and a
        //      failed first load reads as a broken server rather than an early click.
        if showSetup || firstSetup {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) { [weak self] in
                self?.openSetupInBrowser()
            }
        }
    }

    private func stopFull() {
        // ★★★ 12-12 a service keeps serving whatever the app does — stopping is the switch's job
        if frontDoor == nil && serviceActive {
            lastError = "VibeServer is running as a service, so it keeps serving. Turn off \u{201C}Run as a service\u{201D} "
                      + "in Settings \u{25B8} Startup to stop it."
            onChange?()
            return
        }
        stopAdvertising()
        if let p = frontDoor, p.isRunning {
            p.terminate()                       // SIGTERM: the front door reaps its radios on exit
            // ★ Give it a moment to take the radios down with it, then insist. A radio process
            //   left holding an SDR is the failure that makes hardware look broken.
            let deadline = Date().addingTimeInterval(3)
            while p.isRunning && Date() < deadline { usleep(50_000) }
            if p.isRunning { kill(p.processIdentifier, SIGKILL) }
        }
        frontDoor = nil
        running = false
        port = 0
        fullListeners = 0
        timer?.invalidate(); timer = nil
        onChange?()
    }

    private func startSimple() {
        lastError = nil
        var cfg = VsConfig()
        vs_default_config(&cfg)
        cfg.centreHz = centreHz
        cfg.deviceIndex = Int32(deviceIndex)
        activeDevice = devices.indices.contains(deviceIndex) ? devices[deviceIndex] : ""
        cfg.port     = Int32(wantedPort)
        cfg.serveWebClient = serveWeb
        cfg.uncompressedAudio = Int32(uncompressedAudio)
        cfg.maxFftRate     = maxFps
        cfg.maxBandwidthHz = maxBwHz
        cfg.lockedRate     = lockedRate
        // ★★★ b101 an RX888: its span (the complex rate) and VibeAGC; the server makes it a locked range of that span
        //     (vs_start), so Simple's Capture width does not apply to it.
        if vs_device_is_rx888(Int32(deviceIndex)) != 0 {
            cfg.sampleRate   = rx888Rate
            cfg.rx888AgcLock = rx888AgcLock
            cfg.autoStepDown = rx888AutoStepDown
            cfg.lockedRate   = 0
        }
        // ★★★ b101 VIBESERVER SIMPLE (LOCAL NETWORK ONLY) — Android's VibeServerBoot.effective() on the Mac: lanOnly (anyone
        //     not on the home network is refused, tunnel included), ONE listener, RAW IQ OUT off or local only. No listing,
        //     no tunnel (withdrawLegacyListing), and the core starts no community map / PSK Reporter / feeds / background
        //     decoding in-process. ★ The LAN listener getting every control with no password, and the admin panel as a
        //     resource monitor, is the shim's side (simpleLanPeer, branch b101-simple-sat) and keys off lanOnly alone.
        cfg.lanOnly  = true
        cfg.maxUsers = 1
        cfg.rawIq    = Int32(simpleRawIq == 1 ? 1 : 0)
        let locJson = locationJson()

        // The C strings must outlive the call, so hold them across it.
        // ★★ OFF THE MAIN THREAD. Starting a radio can legitimately take seconds — and on an
        // SDRplay it can take FOREVER: sdrplay_api_SelectDevice waits on a SYSTEM-WIDE lock,
        // so a process that crashed inside the API leaves every later caller blocked. Doing
        // that on the main thread froze the whole app the moment "Start serving" was pressed,
        // with no icon, no crash report and nothing to act on (Stuart, 2026-07-26).
        // ★ A hang is worse than a failure: a failure can be SHOWN.
        starting = true
        lastError = nil
        // ★★★ NO PASSWORD MUST NOT MEAN NO CONTROL.
        //
        // The hardware gate refuses gain, bias-T, direct sampling and calibration to everyone
        // when no admin password is set — the only safe reading, since a blank secret cannot
        // tell the owner from a stranger. But that leaves a receiver NOBODY can control: a new
        // one starts at MINIMUM GAIN by design, so the waterfall is flat until the gain is
        // raised, and an owner browsing from another room has nothing that raises it. They
        // conclude the RADIO is broken. Android is worse — no browser on the machine at all.
        //
        // ★★ So GENERATE one rather than DEMAND one. Forcing the owner to invent a password
        //    taxes the plug-and-play flow this app exists to protect; a generated one costs
        //    them nothing, is shown with a Copy button, and unlocks the controls from ANY
        //    browser. This is the EXISTING admin credential, not a new mechanism.
        //
        // ★ Written through and synchronised rather than left to @AppStorage's timing: measured
        //   the server coming up with a generated password while the preference stayed EMPTY,
        //   so the next launch generated a DIFFERENT one and the password the owner had copied
        //   off the screen stopped working. Of everything here, this must not drift.
        // ★ Simple mode serves WITHOUT a password if that is what the owner wants — see the note
        //   above. `adminMissing` drives the warning in the menu; it does not block anything.
        var admS = adminPassword
        #if VIBE_TEST_UPDATE
        // ★ TEST BUILDS ONLY (scripts/test-mac-selfupdate.sh): the admin password for the admin API, without the Keychain.
        if let t = ProcessInfo.processInfo.environment["VIBE_TEST_ADMIN_PASSWORD"], !t.isEmpty { admS = t }
        #endif
        let modeS = mode, pinS = pin
        let updS = AppUpdater.shared.dir.path   // ★ b101 the admin page's CHECK FOR UPDATES / UPDATE (MacUpdate.swift)
        // ★ b101 no time limit in Simple: one listener on the owner's own network, and the control is no longer shown —
        //   a saved limit from the old pane must not keep working where nobody can see or change it.
        let limitS = 0
        DispatchQueue.global(qos: .userInitiated).async {
            var cfg2 = cfg
            var port2 = -1
            var errStr = ""
            modeS.withCString { modePtr in
              pinS.withCString { pinPtr in
                admS.withCString { admPtr in
                updS.withCString { updPtr in
                locJson.withCString { locPtr in
                    cfg2.mode = modePtr
                    cfg2.pin  = pinPtr
                    cfg2.adminPassword = admPtr
                    cfg2.appUpdateDir = updPtr
                    cfg2.sessionLimitMin = Int32(limitS)
                    cfg2.locationJson = locJson.isEmpty ? nil : locPtr
                    var err = [CChar](repeating: 0, count: 256)
                    port2 = Int(vs_start(&cfg2, &err, 256))
                    if port2 <= 0 { errStr = String(cString: err) }
                }
                }
                }
              }
            }
            DispatchQueue.main.async {
                self.starting = false
                if port2 > 0 {
                    self.port = port2; self.running = true; self.refreshEibi()
                    self.readRx888()
                    self.startPolling(); self.startAdvertising()
                    /* ★ AFTER the port is real. vs_directory_apply reads the port vs_start
                     *   actually bound — publishing before this point would advertise a door
                     *   that is not open yet, which is the failure main.cpp warns about. */
                    self.withdrawLegacyListing()
                } else {
                    self.lastError = errStr.isEmpty ? "could not start" : errStr
                    self.running = false
                }
                self.refreshDevices()
            }
        }
    }

    /* ★★ b101 SIMPLE NEVER LISTS — but an earlier build's Simple could, and a directory entry outlives the process that
     *   made it. So the first Simple start after the update withdraws it eagerly (a pin that refuses every visitor is
     *   worse than none) and forgets the switch. Called only after a successful start: vibedir needs the state dir. */
    func withdrawLegacyListing() {
        guard dirListed else { return }
        vsStateDir()
        vs_directory_apply(false, "", "", "", -1)
        dirListed = false
    }

    /** ★ Where vibedir keeps the listing's id and key. Without a writable directory a Mac would
     *   be issued a NEW identity on every launch — a fresh address each time, and the one anybody
     *   had saved would go dead. Application Support is the Mac's answer to /var/lib. */
    func vsStateDir() {
        let fm = FileManager.default
        guard let base = fm.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
        else { return }
        let dir = base.appendingPathComponent("VibeServer", isDirectory: true)
        try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
        vs_directory_state_dir(dir.path)
    }

    func applyAdvertise() {
        if advertise, running, listeners == 0 { startAdvertising() } else { stopAdvertising() }
        onChange?()
    }

    private func stopSimple() {
        stopAdvertising()
        /* ★★★ WITHDRAW THE LISTING BEFORE THE PORT GOES. A public entry outlives the process that
         *   made it — that is the point of a directory — so stopping the server without saying so
         *   leaves an advertised receiver that refuses every visitor. It is worse than never
         *   listing: the map pin, the name and the address all look right, and only connecting
         *   tells you otherwise. Withdrawn EAGERLY rather than left to the share window expiring.
         * ★ The owner's switch is untouched, so pressing Start again re-lists exactly as before. */
        vs_stop()
        running = false
        port = 0
        timer?.invalidate(); timer = nil
        onChange?()
    }

    /// ★★ b101 what the core planned for an RX888 at this start (the link's words, its rates, the one running).
    func readRx888() {
        var buf = [CChar](repeating: 0, count: 1024)
        _ = vs_rx888_note(&buf, 1024)
        rx888Note = String(cString: buf)
        var rates = [Double](repeating: 0, count: 8)
        let n = Int(vs_rx888_offered(&rates, 8))
        rx888Offered = Array(rates.prefix(max(0, n)))
        rx888Adc = vs_rx888_adc()
    }

    private func startPolling() {
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self else { return }
                // ★★ b101 the RX888 lost samples and the owner ticked the automatic step-down: the core remembered the next rate down — a stop +
                //     start applies it (the window says why: rx888Note after the restart).
                if vs_restart_wanted() != 0 && self.running && !self.fullMode {
                    self.stop(); self.start()
                    return
                }
                // ★★★ b101 a live "losing samples" warning (the owner's step-down is off) reaches the window's orange words
                if self.running && !self.fullMode && self.isRx888Selected { self.readRx888() }
                var s = VsStatus()
                vs_status(&s)
                let before = self.listeners
                self.status = s
                // The core is the authority on whether it is still alive — if the capture died,
                // say so rather than showing a cheerful menu bar over a dead radio.
                if !vs_is_running() && self.running {
                    self.running = false
                    self.lastError = "The receiver stopped — was the dongle unplugged?"
                    self.timer?.invalidate(); self.timer = nil
                }
                if before != self.listeners {
                    // ★ WITHDRAW the Bonjour advert while the one slot is taken, re-publish when it
                    // frees. A server that cannot accept anyone should not appear in Discovered
                    // lists inviting a connection that will only be refused. (When multi-radio
                    // lands this becomes "withdraw when ALL slots are full".) A manually-added
                    // server still answers /connection with "in-use", so nothing is hidden that a
                    // determined client cannot still ask about.
                    if self.running {
                        if self.listeners > 0 { self.stopAdvertising() }
                        else                  { self.startAdvertising() }
                    }
                }
                if before != self.listeners || !self.running { self.onChange?() }
            }
        }
    }

    // ── Bonjour ──────────────────────────────────────────────────────────────
    //
    // ★ The Mac MUST advertise this itself. The C++ core's mDNS responder answers HOSTNAME queries
    // only (`vibesdr.local` A records) and deliberately serves no PTR/SRV/TXT — on Android the
    // SERVICE registration comes from NsdManager, which has no macOS equivalent. Without this the
    // phone, watch and every other client simply never see the Mac in their Discovered list.
    //
    // The contract is fixed by the existing clients (VibeMdnsModule.kt / src/services/mdns.ts) and
    // must match exactly, or discovery silently finds nothing:
    //   type `_vibesdr._tcp.`, TXT `proto=vibeserver`, TXT `pin` = "1" when a PIN is required.
    private var bonjour: NetService?

    private func startAdvertising() {
        stopAdvertising()
        guard running, port > 0, advertise else { return }   // advertise=false → discoverable only by address
        // ★★★ THIS ONCE BAILED OUT IN FULL MODE, believing "the engine advertises, not us" — and
        //     the paragraph ELEVEN LINES ABOVE already said why that cannot be true: the C++
        //     responder answers HOSTNAME queries only and deliberately serves no PTR/SRV/TXT
        //     (mdns_responder.cpp says so in its own header). So in Full mode NOBODY published the
        //     service and the Mac was invisible to every client — confirmed with `dns-sd -B
        //     _vibesdr._tcp`, which returned nothing at all while the server was running
        //     (Stuart, 2026-08-12). ★ The two halves of one function disagreed, and the wrong half
        //     was the one with the guard in it.
        // ★★ ONE advert either way, and in Full mode it names the FRONT DOOR — the single port an
        //    owner forwards. A client that lands there asks /vibeserver/radios and offers the
        //    picker, which is exactly the intended way in. Advertising each radio separately would
        //    publish ports nobody forwards and defeat the point of the door.
        let svc = NetService(domain: "local.", type: "_vibesdr._tcp.",
                             name: serviceName, port: Int32(port))
        svc.setTXTRecord(NetService.data(fromTXTRecord: [
            "proto": Data("vibeserver".utf8),
            // ★ b101 Full's PIN is the config's (set in the browser); the app's PIN is Simple's own.
            "pin":   Data(((fullMode ? FullMode.configHasPin : !pin.isEmpty) ? "1" : "0").utf8),
        ]))
        svc.publish()
        bonjour = svc
    }

    private func stopAdvertising() {
        bonjour?.stop()
        bonjour = nil
    }

    /// What clients see in their list. The Mac's own name is the least surprising label — it is
    /// what the owner already calls this machine everywhere else on the network.
    private var serviceName: String {
        let host = Host.current().localizedName ?? "Mac"
        return "VibeServer on \(host)"
    }

    /** The radio has gone (unplugged or failed) while the server is still up. */
    var radioLost: Bool { running && status.deviceLost }

    /**
     * Take the radio back after a replug.
     *
     * ★ A FULL STOP AND START, deliberately — not a clever in-place reopen. Reopening the device
     * underneath the running threads is exactly what crashed the server earlier: the HTTP and
     * control threads were still calling into librtlsdr on a handle being closed. stop() joins
     * everything first, so this is the same path as quitting and reopening the app, which is known
     * to work. Listeners reconnect on their own.
     */
    func reconnectRadio() {
        stop()
        refreshDevices()
        guard deviceCount > 0 else {
            lastError = "No radio found. Plug the receiver in and try again."
            onChange?()
            return
        }
        start()
    }

    var address: String { "http://localhost:\(port)/" }

    /// The LAN IPv4 of the first real interface, or nil when there is no network.
    ///
    /// ★ "localhost" is useless to the person the server is FOR. An owner needs the string to hand
    /// to someone else, and Android already shows it — a Mac that only offers localhost looks like
    /// it cannot be reached from anywhere, which is precisely backwards.
    private func lanIPv4() -> String? {
        var head: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&head) == 0, let first = head else { return nil }
        defer { freeifaddrs(head) }
        var best: String?
        for ptr in sequence(first: first, next: { $0.pointee.ifa_next }) {
            let f = ptr.pointee
            guard f.ifa_addr?.pointee.sa_family == sa_family_t(AF_INET) else { continue }
            let name = String(cString: f.ifa_name)
            // Skip loopback and the software bridges/tunnels a Mac is full of; en* is the real one.
            guard name != "lo0", name.hasPrefix("en") else { continue }
            var buf = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            guard getnameinfo(f.ifa_addr, socklen_t(f.ifa_addr.pointee.sa_len),
                              &buf, socklen_t(buf.count), nil, 0, NI_NUMERICHOST) == 0 else { continue }
            let ip = String(cString: buf)
            if best == nil { best = ip }
            if name == "en0" { return ip }   // prefer the primary interface
        }
        return best
    }

    /// The Bonjour .local name, resolved ONCE in the background at init (see init) and cached here.
    /// ★ Resolving it is a BLOCKING call — reading it must never be. Empty until it lands; the menu
    /// then just gains the .local line, it never stalls waiting for it. Stable once set, so the menu
    /// doesn't reshuffle (the flicker this replaced was Host.current().name re-resolving each open).
    @Published var localName: String = ""

    /// Every way in, best first — for the menu and for copying to a listener. STABLE (no live
    /// lookups), so the menu doesn't reshuffle.
    var accessAddresses: [String] {
        guard running, port > 0 else { return [] }
        var out: [String] = []
        if let ip = lanIPv4() { out.append("\(ip):\(port)") }
        if !localName.isEmpty { out.append("\(localName):\(port)") }
        return out
    }

    /// Live throughput, as the listener is actually being served right now.
    var liveRateLine: String? {
        guard running, status.clientConnected else { return nil }
        let kbs = (status.specBytesPerSec + status.audioBytesPerSec) / 1024.0
        return String(format: "%.0f KB/s · %.1f fps", kbs, status.fftRate)
    }

    /// Who is listening, for the takeover warning. Empty when nobody is.
    var listenerAddr: String {
        withUnsafeBytes(of: status.clientAddr) {
            String(cString: $0.baseAddress!.assumingMemoryBound(to: CChar.self))
        }
    }
    /// Is the current listener this very Mac? Then re-opening the page interrupts nobody but the
    /// person clicking, and asking would be noise.
    var listenerIsLocal: Bool {
        let a = listenerAddr
        return a.isEmpty || a.hasPrefix("127.") || a == "::1" || a == "::ffff:127.0.0.1"
    }

    // ── ★★★ OPEN IT WHERE THE OWNER PREFERS ──────────────────────────────────────────────────
    //
    // ★★ THE CHOICE IS ONLY OFFERED WHEN IT EXISTS. If VibeSDR is not installed there is no
    //    decision to make, and a preference whose every setting does the same thing is exactly the
    //    dead control AGENTS.md has a rule about. `vibeSDRInstalled` gates the setting.
    // ★ Looked up rather than assumed: the Mac App Store "Designed for iPad" build carries the
    //   same bundle id as the phone, so one lookup answers for both.
    static let vibeSDRBundleID = "com.vibesdr.app"

    var vibeSDRAppURL: URL? {
        NSWorkspace.shared.urlForApplication(withBundleIdentifier: Self.vibeSDRBundleID)
    }

    /// ★★★ THE APP MUST BE NEW ENOUGH TO UNDERSTAND THE LINK, and older ones are NOT. Before 10.2
    ///     the link grammar accepted only https/wss and had no `vibeserver` backend — so a
    ///     VibeServer on a LAN (plain http, no certificate possible for 192.168.x.x) was refused
    ///     BY ITS OWN APP: the app opened, sat on the servers screen, and a second click said
    ///     "Invalid VibeSDR link" (Stuart, 2026-08-12, on 3.0.2). Shipping a default that depends
    ///     on an app update nobody has yet is how a feature becomes a bug report.
    ///  ★★ Too old, or unreadable, means BROWSER — never a dead click. The browser always works.
    static let minVibeSDRForLinks = [10, 2]

    /// ★★★ TWO BUNDLE LAYOUTS, AND THE OBVIOUS ONE IS WRONG HERE. VibeSDR on a Mac is the iOS app
    ///     ("Designed for iPad"), so its payload lives at Wrapper/VibeSDR.app/Info.plist and there
    ///     is NO Contents/Info.plist at all. Reading only the Mac layout returned nil, which this
    ///     code treats as "too old" — so the feature would have switched itself off permanently on
    ///     exactly the machines it was written for, and looked like a deliberate fallback.
    ///  ★ Both are tried, and Spotlight's kMDItemVersion is not used: it is an index, and an index
    ///    can be stale or absent on a fresh copy.
    var vibeSDRVersion: [Int]? {
        guard let url = vibeSDRAppURL else { return nil }
        let candidates = [url.appendingPathComponent("Wrapper/VibeSDR.app/Info.plist"),
                          url.appendingPathComponent("Contents/Info.plist"),
                          url.appendingPathComponent("Info.plist")]
        for c in candidates {
            if let info = NSDictionary(contentsOf: c),
               let v = info["CFBundleShortVersionString"] as? String, !v.isEmpty {
                return v.split(separator: ".").map { Int($0) ?? 0 }
            }
        }
        return nil
    }

    /// Installed AND able to act on what we would send it.
    var vibeSDRCanOpenLinks: Bool {
        guard let v = vibeSDRVersion else { return false }
        let want = Self.minVibeSDRForLinks
        for i in 0..<max(v.count, want.count) {
            let a = i < v.count ? v[i] : 0, b = i < want.count ? want[i] : 0
            if a != b { return a > b }
        }
        return true
    }

    var vibeSDRInstalled: Bool { vibeSDRAppURL != nil }

    /// Prefer the app over the browser. ★ Defaults to TRUE and is simply ignored when the app is
    /// absent, so someone who installs VibeSDR later gets the better behaviour without hunting
    /// for a setting they never knew existed.
    @AppStorage("openInVibeSDR") var openInVibeSDR = true

    /// The deep link the app understands — `vibesdr://connect?url=…&backend=vibeserver`.
    /// ★★ The URL and the backend name are the app's OWN vocabulary (DeepLinkHandler.buildShareLink).
    ///    A link that names the backend wrongly opens the right address with the wrong protocol
    ///    reader, which fails in a way that looks like a broken server rather than a bad link.
    var appLink: URL? {
        guard let enc = address.addingPercentEncoding(withAllowedCharacters: .alphanumerics)
        else { return nil }
        return URL(string: "vibesdr://connect?url=\(enc)&backend=vibeserver")
    }

    func openInBrowser() {
        // ★ The owner asked for the app, it is here, and it is new enough to act on the link.
        if openInVibeSDR, vibeSDRCanOpenLinks, running, let link = appLink {
            NSWorkspace.shared.open(link)
            return
        }
        guard running, let url = URL(string: address) else { return }
        // ★ ALREADY LISTENING FROM THIS MAC? Then a second tab is not what was wanted — the user
        // is looking for the window they already have.
        //
        // We do NOT go hunting through the browser for it. Asking a browser what tabs it has open
        // means AppleScript, which means an Automation consent prompt, and a permission dialog is
        // far too high a price for a convenience. Instead we use the connection we ALREADY have:
        // tell the listening client it is being summoned, and let it flash and try to focus itself.
        // Then just bring the browser forward, which needs no permission at all.
        if listeners > 0 && listenerIsLocal {
            vs_summon()
            activateDefaultBrowser()
            return
        }
        NSWorkspace.shared.open(url)
    }

    /// Bring the default browser to the front. No Automation consent needed — this is the same
    /// thing clicking its Dock icon does. We cannot pick the TAB this way, but the page itself
    /// answers the summons, so the user is never left wondering which window we meant.
    ///
    /// ★ ACTIVATE a running browser; do not LAUNCH it. `openApplication` asks the app to open, and
    /// a browser asked to open with nothing to show makes a new blank tab — which is what Edge did
    /// (Safari happened not to). If it is already running, and it must be since it is listening to
    /// us, activating is both correct and side-effect free.
    private func activateDefaultBrowser() {
        guard let probe = URL(string: "http://localhost"),
              let app = NSWorkspace.shared.urlForApplication(toOpen: probe) else { return }
        if let id = Bundle(url: app)?.bundleIdentifier,
           let running = NSRunningApplication.runningApplications(withBundleIdentifier: id).first {
            running.activate(options: [.activateAllWindows])
            return
        }
        // Not running at all — then launching it IS what the user wants, so open the page properly.
        if let url = URL(string: address) { NSWorkspace.shared.open(url) }
    }

}

// ── Entry point ──────────────────────────────────────────────────────────────
@main
enum Main {
    static func main() {
        let app = NSApplication.shared
        let delegate = AppDelegate()
        app.delegate = delegate
        app.setActivationPolicy(.accessory)   // menu-bar resident: no Dock icon
        app.run()
    }
}

// @MainActor throughout: it touches AppKit and the Server, both main-actor bound. Marking the
// class avoids scattering hops through every @objc action.
@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    private let server = Server()
    /// ★ Shared with the Settings pane so both read one answer — see UpdateChecker.
    let updates = UpdateChecker()
    private var item: NSStatusItem!
    private var settingsWindow: NSWindow?
    private var updateTimer: Timer?

    func applicationDidFinishLaunching(_ note: Notification) {
        item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        /* ★★ QUIETLY, ON LAUNCH AND ONCE A DAY. A receiver left running for months is the case this
         *  exists for, so a check that only happens at launch would never fire on the machine that
         *  needs it most. Quiet: it says nothing at all unless there is a newer build, and the
         *  checker's own daily floor keeps the timer from turning into traffic. */
        // ★ See UpdateChecker.onChange — the badge is painted in render(), which nothing else
        //   would call on an idle server.
        updates.onChange = { [weak self] in self?.render() }
        updates.check(quiet: true)
        updateTimer = Timer.scheduledTimer(withTimeInterval: 6 * 3600, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.updates.check(quiet: true) }
        }

        if let button = item.button {
            button.image = Self.templateIcon()
            button.imagePosition = .imageLeading
            button.target = self
            button.action = #selector(clicked(_:))
            // Ask for BOTH buttons, or a right click never reaches us.
            button.sendAction(on: [.leftMouseUp, .rightMouseUp])
        }

        server.onChange = { [weak self] in self?.render() }
        // ★★ b101 self-update from the admin page. `resume` first: a restart by an update serves again even with
        //    "Start serving when VibeServer opens" off — the owner had it serving a minute ago.
        let resume = AppUpdater.shared.resumeServing
        AppUpdater.shared.start(server: server)
        let autoStart = server.autoStart || resume
        // ★★★ THE RSP DRIVER FIRST (RspDriver.swift): the auto-start below counts the radios, and an RSP is
        //     only countable once its service is up. Started only when no SDRplay API is installed; when it is,
        //     a short wait lets the service create its objects before that first look.
        if RspDriver.shared.startIfWanted() {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) { [weak self] in
                guard let self else { return }
                self.server.refreshDevices()   // ★ Server() first counted in init, before the driver was up
                if self.server.modeChosen && (self.server.serviceActive || (autoStart && self.server.deviceCount > 0)) { self.server.start() }
                self.render()
            }
        } else if server.modeChosen && (server.serviceActive || (autoStart && server.deviceCount > 0)) { server.start() }   // ★ 12-12 a service: attach
        // ★★ b101 A FRESH INSTALL OPENS ON THE CHOICE — a menu-bar icon alone gives a new owner nothing to read, and the
        //    first question (Simple or Full) is asked in the window. Nothing starts until they have answered it.
        if !server.modeChosen { openSettings() }
        render()
    }

    /// ★ b101 Opening VibeServer again (Finder, Spotlight, the Dock) while it is already running shows its window — the
    ///   one place the mode is chosen and Start lives. A menu-bar app that answered a second open with nothing at all
    ///   reads as one that did not launch.
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        openSettings()
        return false
    }

    // ★ The server's radios go first (they are the driver's clients), then the driver.
    func applicationWillTerminate(_ note: Notification) { server.stop(); RspDriver.shared.stop() }

    // ── The menu-bar face ────────────────────────────────────────────────────
    /// Icon plus a listener COUNT, so a glance answers "is anyone using my radio?" — which matters
    /// most when several receivers are being run at once. Dimmed when not serving, so "available
    /// for use here" is equally readable without opening anything.
    private func render() {
        guard let button = item.button else { return }
        button.appearsDisabled = !server.running
        /* ★★★ A RED ARROW BESIDE THE ICON, AND NOTHING ELSE. Stuart, 2026-08-28: "no popup box on
         *  boot just a red update arrow next to the menubar icon to show an update is available."
         *  A dialog at launch is the wrong shape for this: it arrives while somebody is doing
         *  something else, it has to be dismissed before the app can be used, and being dismissed
         *  is exactly what it teaches. A mark on the icon waits for the glance instead — and this
         *  app is ALREADY read by glancing, which is what the listener count beside it is for.
         * ★★ Drawn in render() rather than at the moment the check returns, because every other
         *  thing that changes this button is drawn here; a badge painted from its own callback
         *  would be wiped by the next state change and reappear only after the following one. */
        let updateMark = updates.newer != nil ? "\u{2191}" : ""   // ↑
        if server.radioLost {
            // Serving, but with nothing to serve. Say so in the menu bar rather than showing a
            // healthy icon over a dead radio.
            button.appearsDisabled = true
            button.title = " !" + updateMark
            button.toolTip = "VibeServer — radio disconnected"
        } else if server.running {
            // ★★★ THE COUNT HAS TWO SOURCES AND THE BADGE ONLY KNEW ONE. `listeners` reads the core
            //     running INSIDE this app, which in Full mode is not the server at all — the radios
            //     are separate processes, so the badge silently vanished the moment you switched to
            //     Full and reappeared in Simple. It read as a Simple-mode-only decoration
            //     (Stuart, 2026-08-11: "in simple mode there is a listener number next to the icon
            //     too"). The MENU already picked the right source per mode; the badge did not.
            //     ★ Same rule as statusLine() below, and deliberately written the same way so the
            //       two cannot drift: whoever adds a third mode has to answer this question twice
            //       in one file, not once here and once somewhere they never looked.
            let n = server.fullMode ? server.fullListeners : server.listeners
            button.title = (n > 0 ? " \(n)" : "") + updateMark
            button.toolTip = n > 0
                ? "VibeServer — \(n) listening · \(server.address)"
                : "VibeServer — serving, nobody listening · \(server.address)"
        } else {
            button.title = updateMark
            button.toolTip = server.deviceCount == 0
                ? "VibeServer — no SDR connected"
                : "VibeServer — stopped"
        }
        /* ★ RED, or it is not a signal — the title is otherwise the listener count in the menu
         *  bar's own colour, and an arrow in that colour reads as part of the count. Attributed
         *  because a status item's title takes no tint of its own.
         * ★★ The tooltip carries the version: the arrow says "something", the hover says what. */
        if updates.newer != nil {
            button.attributedTitle = NSAttributedString(
                string: button.title,
                attributes: [.foregroundColor: NSColor.systemRed])
            button.toolTip = (button.toolTip ?? "") + " · update available"
        }
    }

    @objc private func clicked(_ sender: NSStatusBarButton) {
        let rightClick = NSApp.currentEvent?.type == .rightMouseUp
            || NSApp.currentEvent?.modifierFlags.contains(.control) == true
        if rightClick { showMenu() } else { primaryAction() }
    }

    /// LEFT CLICK = listen. The common case by far is "I want to hear my radio", so it costs one
    /// click and no reading. If the server is not up yet, start it and then open — the user's
    /// intent is the same either way.
    ///
    /// EXCEPT when someone else is already listening. The server currently serves ONE client, so
    /// opening a second session takes the radio from whoever has it. That must never happen from a
    /// stray click — Stuart lost his own iPhone session to exactly this. Ask first, and name who is
    /// about to be interrupted. When multi-client lands this prompt simply stops appearing.
    private func primaryAction() {
        if !server.modeChosen { openSettings(); return }   // ★ b101: the choice first
        if !server.running {
            guard server.deviceCount > 0 else { showMenu(); return }
            server.start()
            guard server.running else { showMenu(); return }   // failed: show why
        }
        if server.listeners > 0 && !server.listenerIsLocal {
            let a = NSAlert()
            a.messageText = "Someone is already listening"
            a.informativeText = server.listenerAddr
                + " is using this radio. VibeServer can only serve one listener at a time, so"
                + " opening it here will disconnect them."
            a.addButton(withTitle: "Listen Here Anyway")
            a.addButton(withTitle: "Cancel")
            a.alertStyle = .warning
            NSApp.activate(ignoringOtherApps: true)
            guard a.runModal() == .alertFirstButtonReturn else { return }
        }
        server.openInBrowser()
    }

    /// RIGHT CLICK = manage.
    private func showMenu() {
        let menu = NSMenu()

        let header = NSMenuItem(title: statusLine(), action: nil, keyEquivalent: "")
        header.isEnabled = false
        menu.addItem(header)
        if let err = server.lastError {
            let e = NSMenuItem(title: err, action: nil, keyEquivalent: "")
            e.isEnabled = false
            menu.addItem(e)
        }
        // ★★ b101 NO "No admin password" LINE ANY MORE. It warned Simple owners about public networks and port
        //    forwarding; VibeServer Simple is now LOCAL NETWORK ONLY (lanOnly refuses everyone else, a forwarded port
        //    included), so the case it warned about cannot happen there, and Full will not start without a password.
        menu.addItem(.separator())

        if server.radioLost {
            let r = NSMenuItem(title: "Reconnect Radio", action: #selector(reconnectRadio), keyEquivalent: "r")
            menu.addItem(r)
            menu.addItem(.separator())
        }
        if server.running {
            menu.addItem(withTitle: "Open in Browser", action: #selector(openBrowser), keyEquivalent: "o")
            // ★ Full mode is administered in the browser, so the menu bar must offer the way in.
            //   Without this the only route to setup was the Settings pane's button, which is two
            //   clicks further away and not where anyone looks for "manage this server".
            if server.fullMode {
                menu.addItem(withTitle: "Set Up in Browser…", action: #selector(openSetup), keyEquivalent: "")
            }
            menu.addItem(withTitle: "Stop Serving", action: #selector(toggleServing), keyEquivalent: "")
        } else {
            let start = NSMenuItem(title: "Start Serving", action: #selector(toggleServing), keyEquivalent: "")
            // ★ Full mode serves the radios the owner TICKED, which is not the same as "a radio is
            //   plugged in": with everything un-ticked there is nothing to serve, and the Settings
            //   pane disables its button for exactly this reason. The menu must agree with it.
            start.isEnabled = server.modeChosen && (server.fullMode
                ? server.fullRadios.contains { $0.serve } && server.fullHasPassword
                : server.deviceCount > 0)
            menu.addItem(start)
        }

        menu.addItem(.separator())
        menu.addItem(withTitle: "Settings…", action: #selector(openSettings), keyEquivalent: ",")
        /* ★★ IN THE MENU, NOT ONLY IN SETTINGS. This app is a menu-bar icon: an owner who has it
         *  running and working may not open Settings for months, which is exactly the person the
         *  check exists for. The title carries the answer when there is one, so the news arrives
         *  without anything being opened at all. */
        do {
            let t = updates.newer.map { "Update to VibeServer \($0)…" } ?? "Check for Updates…"
            let mi = menu.addItem(withTitle: t, action: #selector(checkForUpdates), keyEquivalent: "")
            mi.target = self
        }
        menu.addItem(.separator())
        menu.addItem(withTitle: "Quit VibeServer", action: #selector(quit), keyEquivalent: "q")

        for i in menu.items where i.action != nil { i.target = self }

        // Attaching the menu to the item makes the NEXT click open it; popping it up here keeps
        // left-click free for the primary action.
        item.menu = menu
        item.button?.performClick(nil)
        item.menu = nil
    }

    private func statusLine() -> String {
        if !server.modeChosen { return "Choose VibeServer Simple or VibeServer Full in Settings…" }
        if !server.running {
            // ★ NOT "RTL-SDR": the Mac build drives an SDRplay RSP and an Airspy HF+ as well, so
//   naming the dongle told an Airspy owner their working radio was absent. Same fix as
//   the Android module and the shim (2026-07-30).
            return server.deviceCount == 0 ? "No SDR connected" : "Stopped"
        }
        if server.radioLost { return "Radio disconnected — plug it back in, then Reconnect Radio" }
        // ★★★ IN FULL MODE WE DO NOT KNOW WHO IS LISTENING, SO WE MUST NOT SAY. The listener count
        //     comes from vs_status(), which reports on the core running INSIDE this app — and in
        //     Full mode the server is a separate process, so that struct stays empty and every
        //     menu would have read "nobody listening" however busy the receiver was. Saying
        //     nothing is the honest answer; a confident wrong number is the one that gets
        //     believed. (Same rule as "no inferred hardware readouts".)
        if server.fullMode {
            let r = server.fullRadios.filter { $0.serve }.count
            let n = server.fullListeners
            let who = n == 0 ? "nobody listening" : (n == 1 ? "1 listener" : "\(n) listeners")
            return "Serving \(r) radio\(r == 1 ? "" : "s") on \(server.address) — \(who)"
        }
        let n = server.listeners
        let who = n == 0 ? "nobody listening" : (n == 1 ? "1 listener" : "\(n) listeners")
        // ★ b101 says which server it is: Simple is the one that answers this network only.
        return "Simple · local network only · \(server.address) — \(who)"
    }

    // ── Actions ──────────────────────────────────────────────────────────────
    @objc private func openBrowser() { server.openInBrowser() }
    @objc private func openSetup() { server.openSetupInBrowser() }
    @objc private func copyAddress(_ sender: NSMenuItem) {
        guard let a = sender.representedObject as? String else { return }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString("http://\(a)/", forType: .string)
    }
    @objc private func reconnectRadio() { server.reconnectRadio(); render() }
    @objc private func toggleServing() { server.running ? server.stop() : server.start(); render() }
    @objc private func quit() { server.stop(); NSApp.terminate(nil) }

    /// ★ If we already know about a newer build, go straight to it — the second press of a button
    ///   that has already answered should act on the answer, not repeat the question.
    @objc private func checkForUpdates() {
        if updates.newer != nil { updates.openDownload(); return }
        updates.check()
        openSettings()          // where the result appears
    }

    @objc private func openSettings() {
        if settingsWindow == nil {
            let host = NSHostingController(rootView: SettingsView(server: server, updates: updates))
            // Don't let the hosting controller drive the window size back to the Form's full ideal
            // height — that is exactly what pushed the lower sections off-screen. We size the
            // window ourselves below and let the Form scroll inside it.
            host.sizingOptions = []
            let w = NSWindow(contentViewController: host)
            w.title = "VibeServer"
            // ★ RESIZABLE, and BOUNDED. Without an explicit content size the window grows to the
            // Form's full ideal height — taller than the screen — and, top-anchored with no resize
            // handle, the lower sections (Startup) fall off the bottom with no way to scroll to
            // them. Pinning a sensible height shorter than the smallest screen lets the Form's own
            // scrolling engage, and .resizable lets a user who wants to see more just drag it open.
            w.styleMask = [.titled, .closable, .resizable]
            // ★ b101 as tall as the screen allows, up to 860 — Simple's whole first screen (Start to the waterfall rate)
            //   then fits without scrolling on a laptop; a small screen still gets a window that fits it.
            let room = (NSScreen.main?.visibleFrame.height ?? 700) - 60
            w.setContentSize(NSSize(width: 440, height: max(360, min(860, room))))
            w.contentMinSize = NSSize(width: 380, height: 360)
            w.isReleasedWhenClosed = false
            settingsWindow = w
        }
        NSApp.activate(ignoringOtherApps: true)
        settingsWindow?.center()
        settingsWindow?.makeKeyAndOrderFront(nil)
    }

    /// The menu-bar glyph: our own mark (radio + triangle node), not an SF Symbol.
    ///
    /// ★ A macOS TEMPLATE image — pure black with alpha, no colour of its own — so the system tints
    /// it: black on a light menu bar, white on a dark one, and highlighted correctly when a menu is
    /// open. Shipping the green artwork here would look wrong in one appearance or the other and
    /// would ignore the user's accent and contrast settings.
    private static func templateIcon() -> NSImage? {
        guard let url = Bundle.main.url(forResource: "MenuBar", withExtension: "png"),
              let img = NSImage(contentsOf: url) else {
            return NSImage(systemSymbolName: "antenna.radiowaves.left.and.right", accessibilityDescription: "VibeServer")
        }
        img.isTemplate = true
        img.size = NSSize(width: 18, height: 18)
        return img
    }
}

// ── Settings (SwiftUI inside the AppKit shell) ───────────────────────────────
struct SettingsView: View {
    @ObservedObject var server: Server
    @StateObject private var finder = LocationFinder()
    /// ★ "Work it out for me" is in flight — see the button. Its own flag rather than finder.busy:
    ///   they are two different lookups and either one may be running while the other is not.
    @State private var geoBusy = false
    /// ★ The delegate's checker, not a second one — two would disagree about what is available.
    @ObservedObject var updates: UpdateChecker

    // ★★★ b101 THREE SCREENS, NOT ONE FORM FULL OF `if`s (the 2026-08 lesson below still holds).
    //   • The CHOICE — "VibeServer Simple (Local Network Only)" or "VibeServer Full", Android's titles (src/utils/
    //     serverChoice.ts CHOICE_WORDS). Shown on a fresh install and after "‹ Server type"; remembered (modeChosen).
    //   • SIMPLE — Stuart 12-01: "the quick plug in and a couple of clicks the server is running on the network". The
    //     radio, START, a name, a PIN, a location, the width, the waterfall rate and RAW IQ OUT; everything rarer under
    //     "More settings". Local network only, one listener, no listing, no admin password asked.
    //   • FULL — "enter an admin password here then click to open browser and continue setup in browser": the radios,
    //     the admin password typed twice, START and OPEN SETUP IN BROWSER. Everything else is the setup page's.
    // ★ The 2026-08 lesson: a Form threading `if fullMode` through one body rendered the OPPOSITE of what it said, and
    //   silently. Separate views cannot lose a section the other owns.
    var body: some View {
        if !server.modeChosen { chooser } else if server.fullMode { fullForm } else { simpleForm }
    }

    // ── The choice ──────────────────────────────────────────────────────────

    private var chooser: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                Text("Serve this Mac's radio").font(.title2.bold())
                Text("Choose how. You can change it later with ‹ Server type, and each keeps its own settings.")
                    .font(.callout).foregroundStyle(.secondary)
                choiceCard(title: Server.simpleTitle,
                           text: "Plug a radio in, give it a name, press Start — a couple of clicks and it is serving on "
                               + "your network. Everyone on your home network can listen and gets every control; anyone "
                               + "else is refused. One listener at a time, an optional PIN, no admin password. No internet "
                               + "listing, no sharing, no feeds.") { server.choose(full: false) }
                choiceCard(title: Server.fullTitle,
                           text: "Type an admin password here, press Start, and carry on in your browser — the same setup "
                               + "page as a Linux VibeServer: PIN, public listing on vibesdr.net, several radios at once, "
                               + "shared and locked ranges, decoders, background decoding, the community map and feeds.") {
                    server.choose(full: true)
                }
            }
            .padding(20)
        }
        .frame(minWidth: 380)
    }

    private func choiceCard(title: String, text: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text(title).font(.headline)
                    Spacer()
                    Image(systemName: "chevron.right").foregroundStyle(.secondary)
                }
                Text(text).font(.callout).foregroundStyle(.secondary)
                    .multilineTextAlignment(.leading)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 10).fill(Color.secondary.opacity(0.10)))
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(Color.secondary.opacity(0.25)))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    /// The top of each mode's screen: which server this is, and the way back to the choice.
    @ViewBuilder private func modeHeader(_ title: String, _ sub: String) -> some View {
        Section {
            HStack(alignment: .firstTextBaseline) {
                Text(title).font(.title3.bold())
                Spacer()
                Button("‹ Server type") { server.backToChoice() }
                    .help(server.running ? "Stops the server and goes back to the choice" : "Back to the choice")
            }
            Text(sub).font(.caption).foregroundStyle(.secondary)
        }
    }

    // ── Shared rows ─────────────────────────────────────────────────────────

    @ViewBuilder private var radioLostSection: some View {
        if server.radioLost {
            Section {
                Label("Radio disconnected", systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.orange)
                Text("Plug the receiver back in, then press Reconnect.")
                    .font(.caption).foregroundStyle(.secondary)
                Button("Reconnect Radio") { server.reconnectRadio() }
            }
        }
    }

    // ★★ ONLY WHEN VibeSDR IS ACTUALLY INSTALLED. With no app to open, every setting of this toggle does the same
    //    thing — the dead control AGENTS.md forbids. Someone who installs VibeSDR later finds it here, already on.
    @ViewBuilder private var openingSection: some View {
        if server.vibeSDRInstalled {
            Section("Opening the radio") {
                Toggle("Open in VibeSDR rather than a browser", isOn: $server.openInVibeSDR)
                    .disabled(!server.vibeSDRCanOpenLinks)
                Text(server.vibeSDRCanOpenLinks
                     ? "Clicking the menu-bar icon opens the radio in VibeSDR, which is on this "
                       + "Mac \u{2014} straight to the receiver, or to the radio picker if you "
                       + "are serving more than one. Turn it off to use your browser instead."
                     : "VibeSDR 10.2 or newer is needed to open a receiver from here \u{2014} "
                       + "earlier versions cannot read the link. The menu-bar icon opens your "
                       + "browser until then.")
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
    }

    @ViewBuilder private var startupSection: some View {
        Section("Startup") {
            Toggle("Open VibeServer at login", isOn: Binding(
                get: { server.openAtLogin },
                set: { server.openAtLogin = $0 }))
            Toggle("Start serving when VibeServer opens", isOn: $server.autoStart)
            Text("Both on = a rebooted Mac is serving again before anyone touches it.")
                .font(.caption).foregroundStyle(.secondary)
            if let err = server.loginItemError {
                Text(err).font(.caption).foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }
            // ★★★ 12-12 RUN AS A SERVICE — see Server.setRunAsService
            Toggle("Run as a service", isOn: Binding(
                get: { server.runAsService },
                set: { server.setRunAsService($0) }))
                .disabled(!server.fullMode && !server.runAsService)
            Text("For a Mac given over to VibeServer: the server starts when the Mac starts, before anyone logs in \u{2014} "
                 + "so a macOS update\u{2019}s welcome screen cannot keep it off the air \u{2014} and restarts by itself if "
                 + "it ever stops. While it serves the Mac does not sleep, lid closed included (no Amphetamine needed); turning it off lets "
                 + "the Mac sleep again. Closing this app no longer stops serving. Only helps with FileVault OFF: with FileVault on, "
                 + "the disk stays locked until someone logs in. VibeServer Full only; SDRplay radios need the app open.")
                .font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            if let err = server.serviceError {
                Text(err).font(.caption).foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    /* ★★★ THE ONLY PLATFORM THAT COULD NOT TELL YOU IT WAS OLD — see UpdateChecker. The pane is where the ANSWER
     *   lives; the menu bar is where the NEWS arrives (a red arrow beside the icon, never a dialog at launch). */
    @ViewBuilder private var updatesSection: some View {
        Section("Updates") {
            Toggle("Check for updates automatically", isOn: $updates.autoCheck)
            // ★★★ 103-2 the beta channel (UpdateChecker.betaChannel): test builds as well as releases
            Toggle("Include beta builds", isOn: Binding(get: { UpdateChecker.betaChannel },
                                                        set: { UpdateChecker.betaChannel = $0; updates.objectWillChange.send() }))
            Text("Beta builds get new features and fixes first and are tested on Stuart's own servers, but may have rough "
                 + "edges. Off: releases only.")
                .font(.caption).foregroundStyle(.secondary)
            Text("Once a day, quietly. A red arrow appears beside the menu-bar icon when there "
                 + "is a newer version — nothing interrupts you, and nothing installs itself.")
                .font(.caption).foregroundStyle(.secondary)
            HStack {
                Button(updates.busy ? "Checking…" : "Check now") { updates.check() }
                    .disabled(updates.busy)
                if updates.newer != nil {
                    Button("Download \(updates.newer ?? "")…") { updates.openDownload() }
                }
                Spacer()
                Text("You have \(updates.running)").font(.caption).foregroundStyle(.secondary)
            }
            if !updates.status.isEmpty {
                Text(updates.status).font(.caption)
                    .foregroundStyle(updates.newer != nil ? Color.orange : .secondary)
            }
        }
    }

    // ── VibeServer Full ─────────────────────────────────────────────────────

    /// ★★★ b101 THE ADMIN PASSWORD, TYPED TWICE BY THE OWNER — never generated (Tournesol, issue #19: a password made
    ///     silently is one the owner meets for the first time as a lock-out). Drafts live here until both boxes agree.
    @State private var pw1 = ""
    @State private var pw2 = ""
    @State private var changingPw = false
    private var pwDraftOK: Bool { !pw1.trimmingCharacters(in: .whitespaces).isEmpty && pw1 == pw2 }
    private var pwEditing: Bool { changingPw || !server.fullHasPassword }
    /// Full may start: a ticked radio and a password (stored, or both boxes agreeing — Start saves it).
    private var fullCanStart: Bool {
        server.fullRadios.contains { $0.serve } && (pwEditing ? pwDraftOK : server.fullHasPassword)
    }
    private func savePasswordDraft() {
        guard pwDraftOK else { return }
        server.setFullPassword(pw1)
        pw1 = ""; pw2 = ""; changingPw = false
    }

    private var fullForm: some View {
        Form {
            modeHeader(Server.fullTitle,
                       "Type an admin password, press Start, then carry on in your browser — the same setup page as "
                     + "a Linux VibeServer.")
            radioLostSection
            // ★★★ A LIST, NOT A PICKER. Full mode's whole point is that a machine can serve SEVERAL radios at once,
            //     each as its own receiver. ★★ ALL TICKED BY DEFAULT, as the Linux TUI does.
            Section("Radios") {
                if server.fullRadios.isEmpty {
                    HStack {
                        Text("No radio detected").foregroundStyle(.secondary)
                        Spacer()
                        Button("Look again") { server.rescanFullRadios() }
                    }
                    Text("Plug an SDR in — RTL-SDR, Airspy HF+, Airspy R2/Mini, SDRplay RSP, HackRF, or (experimental) an Ettus USRP B2xx or an RX888 MkII (USB 3 for all of HF; USB 2 runs a reduced 0\u{2013}8.1 MHz).")
                        .font(.caption).foregroundStyle(.secondary)
                } else {
                    ForEach($server.fullRadios) { $r in
                        Toggle(isOn: $r.serve) {
                            VStack(alignment: .leading, spacing: 1) {
                                Text(r.name)
                                // ★ The serial only when it adds something: the Airspy's own name already ends with it.
                                if !r.serial.isEmpty, !r.name.contains(r.serial) {
                                    Text(r.serial).font(.caption).foregroundStyle(.secondary)
                                }
                            }
                        }
                        .disabled(server.running)
                    }
                    HStack {
                        Spacer()
                        Button("Look again") { server.rescanFullRadios() }
                            .disabled(server.running)
                    }
                    Text("Each ticked radio becomes its own receiver, with its own settings. "
                       + "You set each one up in the browser afterwards.")
                        .font(.caption).foregroundStyle(.secondary)
                    // ★★ RTL dongles ship with the SAME serial — say so HERE, where the owner can still act.
                    if server.fullSerialsCollide {
                        Text("Two radios report the same serial number, so they cannot be told "
                           + "apart. Give one a new one:  vibeserver --set-rtl-serial <number> "
                           + "<serial>")
                            .font(.caption).foregroundStyle(.orange)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
            }
            Section("Admin password") {
                if pwEditing {
                    SecureField("Admin password", text: $pw1, prompt: Text("Type a password"))
                    SecureField("Type it again", text: $pw2, prompt: Text("The same again"))
                    if !pw2.isEmpty && pw1 != pw2 {
                        Text("The two do not match yet.").font(.caption).foregroundStyle(.orange)
                    }
                    HStack {
                        Button("Save password") { savePasswordDraft() }.disabled(!pwDraftOK)
                        if changingPw {
                            Button("Cancel") { pw1 = ""; pw2 = ""; changingPw = false }
                        }
                    }
                    Text("REQUIRED. Chosen and typed by you — nothing is made up for you. It opens the setup page and "
                       + "unlocks the radio's gain, bias-T and calibration from any browser. VibeServer Full will not "
                       + "start without one.")
                        .font(.caption).foregroundStyle(server.fullHasPassword ? Color.secondary : Color.orange)
                } else {
                    HStack {
                        LabeledContent("Admin password", value: "Set \u{2713}")
                        Spacer()
                        Button("Change…") { changingPw = true }
                    }
                    Text(server.running
                         ? "A change here applies the next time you start the server. You can also change it on the "
                           + "setup page."
                         : "Change it here or on the setup page — either one is kept.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            // ★★★ START, THEN THE BROWSER. The first start opens the setup page by itself (nothing is set up yet); the
            //     button is there for every visit after that.
            Section {
                if server.running {
                    Button("■ Stop server") { server.stop() }
                } else {
                    Button(server.starting ? "Starting…" : "▶ Start server") {
                        if pwEditing { savePasswordDraft() }
                        server.start()
                    }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!fullCanStart || server.starting)
                }
                Button("Open setup in browser") { server.openSetupInBrowser() }
                    .disabled(!server.running)
                if server.running {
                    Text("Setup: http://localhost:\(String(server.port))/setup")
                        .font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                }
                Text("Everything else — the PIN, the name, the location, the public listing on vibesdr.net, sharing, "
                   + "limits, decoders and each radio's own settings — is on that page.")
                    .font(.caption).foregroundStyle(.secondary)
                if let err = server.lastError {
                    Text(err).font(.caption).foregroundStyle(.orange)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            openingSection
            startupSection
            updatesSection
        }
        .formStyle(.grouped)
        .frame(minWidth: 380)
    }

    // ── VibeServer Simple (Local Network Only) ──────────────────────────────

    @State private var showMore = false

    /// Android's wording (serverChoice.ts SIMPLE_LIST_HEAD / SIMPLE_LIST_TEXT / SIMPLE_TO_FULL_KEY), word for word.
    static let simpleListHead = "List publicly on VibeSDR.net"
    static let simpleListText = "Currently in VibeServer Simple mode, which is for local network use only. "
                              + "To list publicly, switch to VibeServer Full."
    static let simpleToFullKey = "SWITCH TO VIBESERVER FULL"
    static let simpleLocationLabel = "Server location (optional)"
    static let simpleLocationCaption = "Fills in this receiver\u{2019}s location for everyone who connects \u{2014} used "
        + "for satellite passes and for range estimates on the maps. Leave it empty and each listener is asked for their "
        + "own location when they open those features."

    /// ★ An Icom gives no raw IQ (Android's simpleRawIqOffered): the RAW IQ OUT row is not drawn for one.
    private var radioIsIcom: Bool {
        let n = server.running && !server.activeDevice.isEmpty ? server.activeDevice : server.deviceName
        return n.localizedCaseInsensitiveContains("icom")
    }

    /// ★★★ b101 THE RX888's OWN SETTINGS IN SIMPLE — the minimum the RX888 quick-setup preset sets: the span (from what
    ///    its USB link carries), VibeAGC, and the link's words. No centre: it samples 0 … span at once and the listener
    ///    tunes anywhere inside (a locked range). Changes apply at the next Start.
    private func rx888Label(_ hz: Double) -> String {
        switch hz {
        case 64_800_000: return "0\u{2013}64.8 MHz \u{00B7} ADC 129.6 MS/s (runs very hot)"
        case 8_100_000:  return "0\u{2013}8.1 MHz \u{00B7} ADC 16.2 MS/s (CPU saver; needs an 8 MHz low-pass filter)"
        case 4_050_000:  return "0\u{2013}4.05 MHz \u{00B7} ADC 8.1 MS/s (CPU saver; needs a 4 MHz low-pass filter)"
        default:         return "0\u{2013}32.4 MHz \u{00B7} ADC 64.8 MS/s (recommended)"
        }
    }
    private var rx888Choices: [Double] {
        // ★ the link's own list once it has started (a USB 2 port offers only the reduced rates); else USB 3's four
        //   (★ b101 Stuart 12-05 "yes offer all rates for the rx888": 16.2 / 8.1 MS/s are CPU savers there)
        let offered = server.running ? server.rx888Offered.map { $0 / 2 } : []
        return offered.isEmpty ? [32_400_000, 64_800_000, 8_100_000, 4_050_000] : offered
    }
    private var rx888Section: some View {
        Section("RX888 MkII") {
            Picker("Span", selection: Binding(
                get: { rx888Choices.contains(server.rx888Rate) ? server.rx888Rate : (rx888Choices.first ?? 32_400_000) },
                set: { server.rx888Rate = $0 })) {
                ForEach(rx888Choices, id: \.self) { hz in Text(rx888Label(hz)).tag(hz) }
            }
            Text("The RX888 samples all of HF at once \u{2014} there is no centre to choose; listeners tune anywhere "
               + "inside the span. 129.6 MS/s reaches 6 m but doubles the USB traffic, the CPU and the radio\u{2019}s heat. "
               + "Use a USB 3 port: on USB 2 it runs at a reduced 16.2 MS/s (0\u{2013}8.1 MHz) \u{2014} 64.8 and 129.6 "
               + "MS/s are not offered there, USB 2 cannot carry them. On USB 3 the reduced rates are CPU savers for a "
               + "slower Mac. A reduced rate needs a low-pass filter at the span in front of the radio. Changes apply at "
               + "the next Start.")
                .font(.caption).foregroundStyle(.secondary)
            Toggle("If this radio drops samples at the set rate, drop to a lower rate automatically", isOn: $server.rx888AutoStepDown)
            Text("Lost samples are gaps in the signal \u{2014} clicks in the audio, streaks in the waterfall, failed decodes. "
               + "A lower rate gives up span for a clean stream. Stepping down restarts the radio for a few seconds. Off "
               + "(the default), it never restarts: the USB icon in the listener\u{2019}s health card lights and this window "
               + "says what it saw.")
                .font(.caption).foregroundStyle(.secondary)
            Toggle("Keep VibeAGC on", isOn: $server.rx888AgcLock)
            Text("VibeSDR\u{2019}s own gain control: it holds the band\u{2019}s average level, climbs slowly, steps down gently while "
               + "over-ranges keep coming, and backs off at once if the ADC is driven into its limits. Off, the listener sets the gain.")
                .font(.caption).foregroundStyle(.secondary)
            if server.running && !server.rx888Note.isEmpty {
                Text(server.rx888Note).font(.caption).foregroundStyle(.orange)
            }
        }
    }

    private var simpleForm: some View {
        Form {
            modeHeader(Server.simpleTitle,
                       "Share " + (server.deviceName.isEmpty ? "the radio" : "the " + server.deviceName)
                     + " with everyone on this network. Local network only.")
            radioLostSection
            // ★★ START FIRST (Stuart, 2026-11-26, Android: "nobody scrolls to the bottom for it"), and once serving,
            //    the connect lines in its place — "how do I reach this" is the first question.
            Section {
                if server.running {
                    Text("\u{25CF} Serving on this network").foregroundStyle(.green)
                    if server.accessAddresses.isEmpty {
                        Text("Starting…").font(.caption).foregroundStyle(.secondary)
                    } else {
                        Text("Use " + server.accessAddresses.map { "http://\($0)" }.joined(separator: " or "))
                            .font(.system(.body, design: .monospaced)).textSelection(.enabled)
                            .fixedSize(horizontal: false, vertical: true)
                        HStack {
                            ForEach(server.accessAddresses, id: \.self) { a in
                                Button {
                                    NSPasteboard.general.clearContents()
                                    NSPasteboard.general.setString("http://\(a)", forType: .string)
                                } label: { Label("Copy " + (a.first?.isNumber == true ? "address" : ".local"),
                                                 systemImage: "doc.on.doc") }
                            }
                        }
                    }
                    Text("\(server.listeners)/1 listening \u{00B7} "
                       + (server.pin.isEmpty ? "No PIN" : "PIN set") + " \u{00B7} home network only"
                       + (server.simpleRawIq == 1 && !radioIsIcom ? " \u{00B7} RAW IQ OUT on" : ""))
                        .font(.caption).foregroundStyle(.secondary)
                    HStack {
                        Button("Open in browser") { server.openInBrowser() }
                        Button("■ Stop server") { server.stop() }
                    }
                } else {
                    Button(server.starting ? "Starting…" : "▶ Start server") { server.start() }
                        .keyboardShortcut(.defaultAction)
                        .disabled(server.deviceCount == 0 || server.starting)
                    if server.deviceCount == 0 {
                        Text("Plug a radio in first.").font(.caption).foregroundStyle(.secondary)
                    }
                }
                if let err = server.lastError {
                    Text(err).font(.caption).foregroundStyle(.orange)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            // ★★★ b101 WHERE FULL HAS "LIST PUBLICLY" — Android's words, and the button that goes to Full. It stops this
            //     server and opens Full's screen; it never starts Full (Full wants its password first).
            if server.running {
                Section(Self.simpleListHead) {
                    Text(Self.simpleListText).font(.callout)
                    Button(Self.simpleToFullKey) { server.switchToFull() }
                    Text("Stops this server and opens VibeServer Full's setup — set it up there and press Start.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            Section("Radio") {
                // ★ Always visible, with Refresh: a radio plugged in after launch is otherwise invisible.
                HStack {
                    LabeledContent("Receiver",
                                   value: server.devices.isEmpty ? "none connected" : server.deviceName)
                    Spacer()
                    Button("Refresh") { server.rescan() }
                }
                if server.devices.count > 1 {
                    Picker("Use", selection: $server.wantedDevice) {
                        ForEach(server.devices, id: \.self) { d in Text(d).tag(d) }
                    }
                }
            }
            Section("Server") {
                TextField("Server name", text: $server.rxName, prompt: Text("VibeSDR"))
                Text("Shown to listeners over the spectrum.")
                    .font(.caption).foregroundStyle(.secondary)
                // ★ READ-ONLY, and said so: on a Mac the address on the network IS the Mac's own name (macOS answers
                //   for it), so a box here would be a control that changes nothing (AGENTS.md).
                LabeledContent("Address on this network",
                               value: server.localName.isEmpty ? "this Mac's name.local" : server.localName)
                Text("This Mac's own name. Change it in System Settings \u{25B8} General \u{25B8} Sharing \u{25B8} "
                   + "Local hostname.")
                    .font(.caption).foregroundStyle(.secondary)
                // ★ Digits only, up to 12 — the server PIN's own rule (Android pinProblem / pinTyped).
                SecureField("PIN (optional)", text: Binding(
                    get: { server.pin },
                    set: { server.pin = String($0.filter { $0.isASCII && $0.isNumber }.prefix(12)) }),
                    prompt: Text("No PIN"))
                Text("Digits only, up to 12. Listeners on your network enter it once; empty = anyone on your network "
                   + "may listen. This Mac never has to.")
                    .font(.caption).foregroundStyle(.secondary)
            }
            Section(Self.simpleLocationLabel) {
                TextField("Place", text: $server.rxPlace, prompt: Text("Northampton"))
                TextField("Locator", text: $server.rxGrid, prompt: Text("IO92nh"))
                // ★ Exact coordinates an earlier build saved still win over the locator — so they are shown while
                //   they exist, where they can be cleared. A new owner never sees these two boxes.
                if !server.rxLat.isEmpty || !server.rxLon.isEmpty {
                    HStack {
                        TextField("Latitude",  text: $server.rxLat, prompt: Text("52.24"))
                        TextField("Longitude", text: $server.rxLon, prompt: Text("-0.90"))
                    }
                }
                TextField("Country", text: $server.rxIso, prompt: Text("GB"))
                HStack {
                    // ★★ THE LABEL SETS THE EXPECTATION. "Use this Mac's location" promises a location and
                    // delivers a SQUARE — Hans pressed it expecting coordinates, got "JO32bl", and had
                    // to search the web to learn it was his own town (2026-07-27). Naming the output
                    // costs nothing and removes the surprise before it happens.
                    /* ★★★ THE ROUTE FOR SOMEBODY WHO WILL NOT GIVE LOCATION PERMISSION — and for
                     *   every Linux owner, who has no such button at all. Until now the answer to a
                     *   refusal was "type a locator instead", which asks the one question a newcomer
                     *   cannot answer: Stuart, 2026-08-28, "there are going to be a lot of people who
                     *   may not know what a maidenhead locator is, I didnt until recently."
                     * ★★ SAME WORDS AS THE SETUP PAGE. An owner who runs a Mac and a Pi meets this
                     *   idea twice, and it should be the same idea both times — "Work it out for me",
                     *   from the Place field, resolved to a square and named back to them.
                     * ★ Geocoded here rather than in the server: the SERVER never calls out for this
                     *   on any platform, and a receiver with no internet is no worse off than it was. */
                    Button(geoBusy ? "Looking up…" : "Work it out for me") {
                        let town = server.rxPlace.trimmingCharacters(in: .whitespaces)
                        guard !town.isEmpty else {
                            finder.statusIsError = true
                            finder.status = "Type your town in Place first, then press this."
                            return
                        }
                        geoBusy = true
                        let iso = server.rxIso.trimmingCharacters(in: .whitespaces)
                        let q = (town + (iso.isEmpty ? "" : ", " + iso))
                            .addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) ?? town
                        guard let url = URL(string:
                            "https://nominatim.openstreetmap.org/search?format=json&limit=1&q=\(q)") else {
                            geoBusy = false; return
                        }
                        var req = URLRequest(url: url)
                        // ★ Nominatim's usage policy asks for an identifying UA — the same one the
                        //   phone app sends, so one service sees one application.
                        req.setValue("VibeSDR/8 (https://github.com/stuey3d/VibeSDR)",
                                     forHTTPHeaderField: "User-Agent")
                        URLSession.shared.dataTask(with: req) { data, _, _ in
                            DispatchQueue.main.async {
                                geoBusy = false
                                guard let d = data,
                                      let arr = try? JSONSerialization.jsonObject(with: d) as? [[String: Any]],
                                      let first = arr.first,
                                      let latS = first["lat"] as? String, let lonS = first["lon"] as? String,
                                      let la = Double(latS), let lo = Double(lonS) else {
                                    finder.statusIsError = true
                                    finder.status = "Couldn't look that up. Check the town, or type "
                                                  + "latitude and longitude — those need no internet."
                                    return
                                }
                                let sq = server.maidenhead(la, lo)
                                server.rxGrid = sq
                                // ★ Named back, with the size of the square: six letters the owner
                                //   cannot check are worse than a field they had to look up.
                                finder.statusIsError = false
                                finder.status = "Filled in locator \(sq) — a square a few km across "
                                              + "near \(town). Your exact position is not published."
                            }
                        }.resume()
                    }
                    .disabled(geoBusy)
                    Button(finder.busy ? "Locating…" : "Fill in locator from this Mac") {
                        finder.find { lat, lon, town, iso in
                            // ★ Fill the LOCATOR, not the coordinates. See LocationFinder:
                            // publishing a square is the whole point of doing this coarsely,
                            // and the operator can still type exact coordinates if they want
                            // them. Anything already typed is left alone.
                            let sq = server.maidenhead(lat, lon)
                            server.rxGrid = sq
                            if server.rxPlace.trimmingCharacters(in: .whitespaces).isEmpty,
                               let t = town { server.rxPlace = t }
                            if let c = iso { server.rxIso = c.uppercased() }
                            // ★★ SAY WHAT IT DID. It succeeded silently before: a locator
                            // appeared in a field the user was not looking at, no coordinates
                            // arrived because we deliberately do not publish them, and there
                            // was no way to tell success from the failure they had just been
                            // having. HansVanEijsden had to search the web for "JO32bl" to
                            // find out whether it was his own town (2026-07-27).
                            // ★ The reassurance matters as much as the fact: this is the ONE
                            // control that touches their location, so "your exact position is
                            // not published" belongs in the confirmation, not only in the help
                            // text underneath that nobody reads before pressing a button.
                            finder.statusIsError = false
                            finder.status = town.map {
                                "Filled in locator \(sq) — a square a few km across near \($0). "
                                + "Your exact coordinates are not published."
                            } ?? "Filled in locator \(sq) — a square a few km across. "
                                + "Your exact coordinates are not published."
                        }
                    }
                    .disabled(finder.busy)
                    Spacer()
                }
                if !finder.status.isEmpty {
                    Text(finder.status).font(.caption)
                        .foregroundStyle(finder.statusIsError ? .orange : .green)
                }
                Text(Self.simpleLocationCaption + " Published as a square a few km across, never an address.")
                    .font(.caption).foregroundStyle(.secondary)
            }
            if server.isRx888Selected {
                rx888Section
            } else {
            Section("Capture width") {
                // ★★ THE RATES THIS RADIO CAN ACTUALLY DO — an RSP runs to 8 MHz, a dongle near 2.4.
                Picker("Capture width", selection: $server.lockedRate) {
                    Text("Listener chooses").tag(0.0)
                    if server.isSdrplayActive {
                        Text("Up to · 8 MHz").tag(8_000_000.0)
                        Text("Up to · 6 MHz").tag(6_000_000.0)
                        Text("Up to · 5 MHz").tag(5_000_000.0)
                        Text("Up to · 4 MHz").tag(4_000_000.0)
                        Text("Up to · 3 MHz").tag(3_000_000.0)
                        Text("Up to · 2 MHz").tag(2_000_000.0)
                        Text("Up to · 1 MHz").tag(1_000_000.0)
                    } else {
                        Text("Up to · 2.4 MHz").tag(2_400_000.0)
                        Text("Up to · 1.8 MHz").tag(1_800_000.0)
                        Text("Up to · 1.2 MHz").tag(1_200_000.0)
                        Text("Up to · 960 kHz").tag(960_000.0)
                    }
                }
                Text("The widest the listener may open the waterfall. Narrower uses less of this Mac.")
                    .font(.caption).foregroundStyle(.secondary)
            }
            }
            Section("Waterfall") {
                // ★ A saved 0 (the old Full) shows as Smoother · 20, which is what it serves.
                Picker("Waterfall rate", selection: Binding(
                    get: { server.maxFps == 0 ? 20.0 : server.maxFps },
                    set: { server.maxFps = $0 })) {
                    Text("Smoother · 20 fps").tag(20.0)
                    Text("Default · 10 fps").tag(10.0)
                    Text("Half · 5 fps").tag(5.0)
                }
            }
            if !radioIsIcom {
                Section("RAW IQ OUT") {
                    Picker("RAW IQ OUT", selection: $server.simpleRawIq) {
                        Text("Off").tag(0)
                        Text("Local only").tag(1)
                    }
                    .pickerStyle(.segmented)
                    Text("Lets the listener take this radio's raw IQ for SDR#, SDR++ or SDR Console (through VibeSDR or "
                       + "VibeIQ). Local only: nobody outside your network can.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            Section {
                DisclosureGroup("More settings", isExpanded: $showMore) {
                    TextField("Listener's starting frequency (Hz)", value: $server.centreHz, format: .number)
                    Picker("Listener's starting mode", selection: $server.mode) {
                        Text("WFM").tag("wfm"); Text("AM").tag("am")
                        Text("USB").tag("usb"); Text("LSB").tag("lsb"); Text("NFM").tag("nfm")
                    }
                    Toggle("Serve the browser client", isOn: $server.serveWeb)
                    Picker("Uncompressed audio", selection: $server.uncompressedAudio) {
                        Text("Off").tag(0)
                        Text("Listener's choice").tag(1)
                        Text("Compatibility only").tag(2)
                    }
                    Toggle("Advertise on local network", isOn: Binding(
                        get: { server.advertise },
                        set: { server.advertise = $0; server.applyAdvertise() }))
                    Text("Bonjour: VibeSDR on your phone and other Macs finds this server by itself. Off, it is "
                       + "reachable only by typing its address.")
                        .font(.caption).foregroundStyle(.secondary)
                    Toggle("Shortwave station list (EiBi)", isOn: Binding(
                        get: { server.eibiStations },
                        set: { server.eibiStations = $0; server.refreshEibi() }))
                    if !server.eibiStatus.isEmpty {
                        Text(server.eibiStatus).font(.caption).foregroundStyle(.secondary)
                    }
                    TextField("Port", value: $server.wantedPort, format: .number, prompt: Text("48000"))
                    Text("0 keeps the default 48000, and moves to the next free port if it is taken.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            openingSection
            startupSection
            updatesSection
            Section {
                Text(server.running
                     ? "Changes apply next time you start the server."
                     : "Changes apply when you start the server.")
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
        .frame(minWidth: 380)
    }
}
