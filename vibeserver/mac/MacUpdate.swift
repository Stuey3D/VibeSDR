import AppKit
import Foundation
import Security

// ── b101 THE APP UPDATES ITSELF, ASKED FROM THE ADMIN PAGE ───────────────────────────────────────────────────────────
//
// Stuart 12-01: "allow the mac app to be updated via the admin menu remotely". The server side is
// vibeserver/mac_app_update.h: the admin page's CHECK FOR UPDATES / UPDATE VIBESERVER (behind the admin proof, like every
// maintenance action) write one word into this app's own 0700 directory, in both modes. Everything that matters happens
// HERE, and nothing the page sends reaches it but that word:
//
//   1 FIND   the newest `vibeserver-mac-v<version>` release (prefix-filtered, never /releases/latest — UpdateChecker's
//            rule) and its VibeServer-<version>.zip, the asset notarise-and-release.sh publishes.
//   2 FETCH  over https from github.com (and GitHub's own download hosts, which it redirects to) only, every redirect
//            checked; at most 400 MB, and exactly the size the release says.
//   3 VERIFY before anything is touched: the bundle id is ours and the version is the newer one; `codesign --verify
//            --deep --strict`; signed by THE SAME TEAM as the running app (read from the running bundle, never typed in
//            here), through an Apple-anchored requirement; and `spctl --assess --type execute` (notarised). Any failure:
//            nothing changes, and the admin page shows why.
//   4 SWAP   in the folder the app actually lives in (Bundle.main.bundleURL, not an assumed /Applications) with one
//            atomic exchange (renamex_np RENAME_SWAP); a folder we cannot write to → "update at the Mac", and stop.
//   5 RESTART through a tiny detached helper: it waits for this process to go, opens the new copy, and waits for it to
//            say it is up (serving again if it was serving). No word in 90 s → it puts the old copy back and opens that.
//   The new copy comes back in the SAME MODE (the settings are the same app's) with serving resumed.
//
// ★ Progress goes to <dir>/log, one line per step, ending "__VIBESERVER_DONE__<code>" — the Linux helper's convention,
//   so the page's existing follower shows it: checking / downloading / verifying / installing / restarting / failed.

@MainActor
final class AppUpdater {
    static let shared = AppUpdater()

    /// The 0700 directory the server writes requests into — beside Full's config (FullMode.configDirectory), so a test
    /// copy pointed at a scratch config (VIBESERVER_CONFIG) keeps its own.
    let dir: URL = FullMode.configDirectory.appendingPathComponent("app-update", isDirectory: true)
    private var timer: Timer?
    private var busy = false
    private weak var server: Server?

    static let tagPrefix = "vibeserver-mac-v"
    static let maxBytes: Int64 = 400 * 1024 * 1024

    // ── Test builds only (build-app.sh with VIBE_TEST_UPDATE=1 → -D VIBE_TEST_UPDATE) ──────────────────────────────
    // A release build has no way to read another feed or skip the notarisation check: the code is not compiled in.
    #if VIBE_TEST_UPDATE
    private var feedURL: URL {
        if let s = ProcessInfo.processInfo.environment["VIBE_TEST_UPDATE_FEED"], let u = URL(string: s) { return u }
        return URL(string: "https://api.github.com/repos/Stuey3D/VibeSDR/releases?per_page=30")!
    }
    nonisolated private static let testBuild = true
    #else
    private let feedURL = URL(string: "https://api.github.com/repos/Stuey3D/VibeSDR/releases?per_page=30")!
    nonisolated private static let testBuild = false
    #endif

    var running: String { UpdateChecker.runningRelease }   // ★★★ 103-2 the full release name, beta included

    // ── Watching for the admin page's request ───────────────────────────────────────────────────────────────────

    func start(server: Server) {
        self.server = server
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true,
                                                 attributes: [.posixPermissions: 0o700])
        chmod(dir.path, 0o700)
        writeOffer(offer: "", version: "")
        afterLaunch()
        timer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.poll() }
        }
    }

    private func poll() {
        let req = dir.appendingPathComponent("request").path
        var st = stat()
        guard lstat(req, &st) == 0 else { return }
        // ★ Ours or nothing: a regular file, owned by this user, one short word. Anything else is removed unread.
        defer { unlink(req) }
        guard (st.st_mode & S_IFMT) == S_IFREG, st.st_uid == getuid(), st.st_size > 0, st.st_size < 32,
              let word = try? String(contentsOfFile: req, encoding: .utf8)
                .trimmingCharacters(in: .whitespacesAndNewlines) else { return }
        guard !busy else { return }
        switch word {
        case "update-check": busy = true; Task { await self.runCheck(); self.busy = false }
        case "update":       busy = true; Task { await self.runUpdate(); self.busy = false }
        // ★★ 12-12 RECEIVE BETA UPDATES from the admin page (Stuart 12-12: "no option for beta updates for the mac server") —
        //    the same setting as Settings ▸ Updates ▸ "Include beta builds"; the next CHECK FOR UPDATES uses it.
        case "beta-on", "beta-off":
            UpdateChecker.betaChannel = (word == "beta-on")
            say(word == "beta-on" ? "Beta updates on — betas for macOS are offered from the next check."
                                  : "Beta updates off — only stable releases are offered from the next check.", fresh: true)
            writeOffer(offer: "", version: "", stale: true)
            done(0)
        default: return
        }
    }

    // ── The log the page follows, and the offer line ─────────────────────────────────────────────────────────────

    private func say(_ line: String, fresh: Bool = false) {
        let p = dir.appendingPathComponent("log").path
        NSLog("VibeServer update: %@", line)
        let fd = open(p, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | (fresh ? O_TRUNC : O_APPEND), 0o600)
        guard fd >= 0 else { return }
        let d = Data((line + "\n").utf8)
        _ = d.withUnsafeBytes { write(fd, $0.baseAddress, d.count) }
        close(fd)
    }
    private func done(_ code: Int) { say("__VIBESERVER_DONE__\(code)") }
    private func fail(_ why: String) { say("Not updated: \(why)"); done(1) }

    private func writeOffer(offer: String, version: String, stale: Bool = false) {
        // ★ 12-12 "beta": the admin page's RECEIVE BETA UPDATES tick reads it (UpdateChecker.betaChannel)
        var j: [String: Any] = ["app": "mac", "installed": running, "offer": offer, "version": version,
                                "checked": offer.isEmpty ? 0 : Int(Date().timeIntervalSince1970),
                                "beta": UpdateChecker.betaChannel]
        if stale { j["stale"] = true }
        guard let d = try? JSONSerialization.data(withJSONObject: j, options: [.sortedKeys]) else { return }
        try? FullMode.writePrivate(d, to: dir.appendingPathComponent("offer.json"))
    }

    // ── 1 FIND ───────────────────────────────────────────────────────────────────────────────────────────────────

    struct Release { let version: String; let tag: String; let asset: URL; let size: Int64 }

    private func newest() async throws -> Release? {
        var req = URLRequest(url: feedURL)
        req.setValue("VibeServer-mac", forHTTPHeaderField: "User-Agent")
        req.timeoutInterval = 20
        let (data, _) = try await URLSession.shared.data(for: req)
        guard let arr = try JSONSerialization.jsonObject(with: data) as? [[String: Any]] else {
            throw Err("the release list could not be read")
        }
        var best: (v: [Int], r: Release)?
        for r in arr {
            guard let tag = r["tag_name"] as? String, (r["draft"] as? Bool) != true,
                  let vs = UpdateChecker.releaseVersion(tag: tag) else { continue }   // ★★★ 103-2 beta tags too
            let v = UpdateChecker.releaseKey(vs)
            // ★ The zip notarise-and-release.sh publishes: VibeServer-<version>.zip.
            let assets = (r["assets"] as? [[String: Any]]) ?? []
            guard let a = assets.first(where: { (($0["name"] as? String) ?? "").hasPrefix("VibeServer")
                                                && (($0["name"] as? String) ?? "").hasSuffix(".zip") }),
                  let us = a["browser_download_url"] as? String, let u = URL(string: us) else { continue }
            let size = (a["size"] as? NSNumber)?.int64Value ?? 0
            if best == nil || UpdateChecker.isNewer(v, than: best!.v) {
                best = (v, Release(version: vs, tag: tag, asset: u, size: size))
            }
        }
        guard let b = best, UpdateChecker.isNewer(b.v, than: UpdateChecker.releaseKey(running)) else { return nil }
        return b.r
    }

    private func runCheck() async {
        say("Checking for a newer VibeServer for macOS…", fresh: true)
        do {
            if let r = try await newest() {
                writeOffer(offer: "stable", version: r.version)
                say("VibeServer \(r.version) is available — this Mac runs \(running). Press UPDATE VIBESERVER to install it.")
            } else {
                writeOffer(offer: "none", version: running)
                say("Up to date — this Mac runs VibeServer \(running).")
            }
            done(0)
        } catch {
            writeOffer(offer: "unknown", version: "")
            fail("could not reach the release list (\(error.localizedDescription)).")
        }
    }

    // ── 2 FETCH ──────────────────────────────────────────────────────────────────────────────────────────────────

    /// ★ Only https, only GitHub's own hosts — checked on the first URL and on EVERY redirect.
    nonisolated static func allowed(_ u: URL?) -> Bool {
        guard let u, let host = u.host?.lowercased() else { return false }
        #if VIBE_TEST_UPDATE
        if let feed = ProcessInfo.processInfo.environment["VIBE_TEST_UPDATE_FEED"], !feed.isEmpty,
           u.scheme == "http", host == "127.0.0.1" { return true }   // the local test feed only
        #endif
        guard u.scheme == "https" else { return false }
        return host == "github.com" || host.hasSuffix(".githubusercontent.com")
    }

    private final class Guard: NSObject, URLSessionTaskDelegate {
        func urlSession(_ s: URLSession, task: URLSessionTask, willPerformHTTPRedirection r: HTTPURLResponse,
                        newRequest req: URLRequest) async -> URLRequest? {
            AppUpdater.allowed(req.url) ? req : nil
        }
    }

    private func fetch(_ r: Release, into folder: URL) async throws -> URL {
        guard Self.allowed(r.asset) else { throw Err("the download is not on GitHub (\(r.asset.host ?? "?"))") }
        guard r.size > 0, r.size <= Self.maxBytes else { throw Err("the release's size is missing or too large") }
        var req = URLRequest(url: r.asset)
        req.setValue("VibeServer-mac", forHTTPHeaderField: "User-Agent")
        req.timeoutInterval = 60
        let (tmp, resp) = try await URLSession.shared.download(for: req, delegate: Guard())
        defer { try? FileManager.default.removeItem(at: tmp) }
        guard let h = resp as? HTTPURLResponse, h.statusCode == 200, Self.allowed(h.url) else {
            throw Err("the download did not come from GitHub, or failed")
        }
        let got = ((try? FileManager.default.attributesOfItem(atPath: tmp.path)[.size]) as? NSNumber)?.int64Value ?? -1
        guard got == r.size else { throw Err("the download is \(got) bytes, the release says \(r.size)") }
        let zip = folder.appendingPathComponent("update.zip")
        try FileManager.default.moveItem(at: tmp, to: zip)
        return zip
    }

    // ── 3 VERIFY ─────────────────────────────────────────────────────────────────────────────────────────────────

    @discardableResult
    nonisolated static func run(_ exe: String, _ args: [String]) -> (Int32, String) {
        let p = Process(); p.executableURL = URL(fileURLWithPath: exe); p.arguments = args
        let pipe = Pipe(); p.standardOutput = pipe; p.standardError = pipe
        do { try p.run() } catch { return (-1, "\(error)") }
        let out = pipe.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        return (p.terminationStatus, String(decoding: out, as: UTF8.self))
    }

    /// The Team ID a bundle is signed with, from its signature (nil = ad-hoc / unsigned).
    nonisolated static func teamID(_ url: URL) -> String? {
        var code: SecStaticCode?
        guard SecStaticCodeCreateWithPath(url as CFURL, [], &code) == errSecSuccess, let c = code else { return nil }
        var info: CFDictionary?
        guard SecCodeCopySigningInformation(c, SecCSFlags(rawValue: kSecCSSigningInformation), &info) == errSecSuccess,
              let d = info as? [String: Any] else { return nil }
        return d[kSecCodeInfoTeamIdentifier as String] as? String
    }

    /// Everything a download must be before it may replace this app. Throws the reason it is not.
    nonisolated static func verify(_ app: URL, expectVersion: String, mine: String, bundleID: String,
                                   myTeam: String?) throws {
        guard let info = NSDictionary(contentsOf: app.appendingPathComponent("Contents/Info.plist")) else {
            throw Err("the download holds no app")
        }
        guard (info["CFBundleIdentifier"] as? String) == bundleID else { throw Err("the download is a different app") }
        // ★★★ 103-2 a beta says which beta in VibeReleaseTag (its short version is plain 12.0.0)
        let v = (info["VibeReleaseTag"] as? String) ?? (info["CFBundleShortVersionString"] as? String) ?? ""
        guard v == expectVersion, UpdateChecker.isNewer(UpdateChecker.releaseKey(v), than: UpdateChecker.releaseKey(mine)) else {
            throw Err("the download says it is version \(v), not \(expectVersion)")
        }
        let (rc, out) = run("/usr/bin/codesign", ["--verify", "--deep", "--strict", app.path])
        guard rc == 0 else { throw Err("its signature does not verify (\(out.split(separator: "\n").first ?? ""))") }
        guard let team = myTeam else {
            throw Err("this copy of VibeServer is not signed by a developer, so a download cannot be checked against it — update at the Mac")
        }
        guard teamID(app) == team else { throw Err("it is not signed by the same developer as this VibeServer") }
        // ★ And through Apple's own requirement language: anchored at Apple, leaf certificate of that team.
        var code: SecStaticCode?, reqm: SecRequirement?
        guard SecStaticCodeCreateWithPath(app as CFURL, [], &code) == errSecSuccess, let c = code,
              SecRequirementCreateWithString("anchor apple generic and certificate leaf[subject.OU] = \"\(team)\"" as CFString,
                                             [], &reqm) == errSecSuccess, let r = reqm else {
            throw Err("its signature could not be read")
        }
        let flags = SecCSFlags(rawValue: kSecCSCheckAllArchitectures | kSecCSStrictValidate | kSecCSCheckNestedCode)
        guard SecStaticCodeCheckValidity(c, flags, r) == errSecSuccess else {
            throw Err("its signature does not meet this developer's requirement")
        }
        if !testBuild {
            let (src, sout) = run("/usr/sbin/spctl", ["--assess", "--type", "execute", app.path])
            guard src == 0 else { throw Err("Apple has not notarised it (\(sout.split(separator: "\n").first ?? ""))") }
        }
    }

    // ── 4 SWAP and 5 RESTART ─────────────────────────────────────────────────────────────────────────────────────

    private func runUpdate() async {
        say("Checking for a newer VibeServer for macOS…", fresh: true)
        let fm = FileManager.default
        let dest = Bundle.main.bundleURL.standardizedFileURL
        let parent = dest.deletingLastPathComponent()
        // ★ Before anything is downloaded: can this copy be replaced where it is at all?
        guard access(parent.path, W_OK) == 0, access(dest.path, W_OK) == 0 else {
            return fail("VibeServer is in a folder it cannot change (\(parent.path)) — update at the Mac.")
        }
        let r: Release
        do {
            guard let found = try await newest() else {
                writeOffer(offer: "none", version: running)
                say("Up to date — this Mac runs VibeServer \(running). Nothing to install."); return done(0)
            }
            r = found
        } catch { return fail("could not reach the release list (\(error.localizedDescription)).") }
        writeOffer(offer: "stable", version: r.version)

        let work = fm.temporaryDirectory.appendingPathComponent("vibeserver-update-\(getpid())", isDirectory: true)
        try? fm.removeItem(at: work)
        defer { try? fm.removeItem(at: work) }
        let newApp: URL
        do {
            try fm.createDirectory(at: work, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
            say("Downloading VibeServer \(r.version) (\(r.size / 1_048_576) MB) from GitHub…")
            let zip = try await fetch(r, into: work)
            let unz = work.appendingPathComponent("unzipped", isDirectory: true)
            let (zrc, zout) = Self.run("/usr/bin/ditto", ["-x", "-k", zip.path, unz.path])
            guard zrc == 0 else { throw Err("the download could not be unpacked (\(zout.prefix(120)))") }
            let apps = (try? fm.contentsOfDirectory(at: unz, includingPropertiesForKeys: nil))?
                .filter { $0.pathExtension == "app" } ?? []
            guard apps.count == 1 else { throw Err("the download holds \(apps.count) apps, not one") }
            newApp = apps[0]
            say("Checking the download is genuine — its signature, its developer and Apple's notarisation…")
            let mine = running, bid = Bundle.main.bundleIdentifier ?? "", team = Self.teamID(dest)
            try await Task.detached { try Self.verify(newApp, expectVersion: r.version, mine: mine,
                                                      bundleID: bid, myTeam: team) }.value
            if Self.testBuild { say("(test build: Apple's notarisation check is not run)") }
        } catch { return fail((error as? Err)?.why ?? error.localizedDescription) }

        // ── SWAP: stage beside the app (same volume), then ONE atomic exchange.
        say("Installing VibeServer \(r.version) in \(parent.path)…")
        let name = dest.lastPathComponent
        let staged = parent.appendingPathComponent(".\(name).update-new")
        let old = parent.appendingPathComponent(".\(name).update-old")
        try? fm.removeItem(at: staged); try? fm.removeItem(at: old)
        do { try fm.moveItem(at: newApp, to: staged) } catch {
            return fail("could not place the new copy beside the old (\(error.localizedDescription)) — update at the Mac.")
        }
        guard renamex_np(staged.path, dest.path, UInt32(RENAME_SWAP)) == 0 else {
            let e = String(cString: strerror(errno)); try? fm.removeItem(at: staged)
            return fail("could not swap the new copy in (\(e)) — nothing was changed.")
        }
        // `staged` now holds the OLD copy: keep it as the way back until the new one says it is up.
        guard rename(staged.path, old.path) == 0 else {
            _ = renamex_np(staged.path, dest.path, UInt32(RENAME_SWAP))   // put it back exactly as it was
            return fail("could not keep the old copy aside — nothing was changed.")
        }

        // ── RESTART: the new copy reads these on launch (afterLaunch), the helper waits for `healthy`.
        let wasServing = server?.running ?? false
        let d = UserDefaults.standard
        d.set(wasServing, forKey: "updResume"); d.set(running, forKey: "updFrom"); d.set(r.version, forKey: "updTo")
        d.set(true, forKey: "updPending"); d.synchronize()
        unlink(dir.appendingPathComponent("healthy").path); unlink(dir.appendingPathComponent("rolledback").path)
        say("Restarting into VibeServer \(r.version)" + (wasServing ? " — it starts serving again by itself." : "."))
        guard spawnHelper(dest: dest, old: old) else {
            // No helper, no restart: undo the swap rather than leave an un-relaunched update.
            _ = rename(old.path, staged.path); _ = renamex_np(staged.path, dest.path, UInt32(RENAME_SWAP))
            try? fm.removeItem(at: staged)
            d.removeObject(forKey: "updPending")
            return fail("could not start the restart helper — nothing was changed.")
        }
        server?.stop()
        NSApp.terminate(nil)
    }

    /// The detached helper (setsid, so it outlives us): wait for this process to exit, open the new copy, wait up to
    /// 90 s for it to write `healthy`; otherwise stop it, put the old copy back and open that.
    private func spawnHelper(dest: URL, old: URL) -> Bool {
        let script = dir.appendingPathComponent("relaunch.sh")
        // ★ Test builds hand their environment on (open --env), so a scratch-folder copy comes back pointed at the same
        //   scratch settings and test radio. A release build opens the app as Finder would.
        var envArgs = ""
        #if VIBE_TEST_UPDATE
        for (k, v) in ProcessInfo.processInfo.environment
            where k.hasPrefix("VIBE_TEST_") || k == "VIBESERVER_CONFIG" || k == "HOME" {
            envArgs += " --env " + Self.shq("\(k)=\(v)")
        }
        #endif
        let s = """
        #!/bin/sh
        # VibeServer's relaunch helper (written by the app for one update; see MacUpdate.swift).
        PID=\(getpid()); DEST=\(Self.shq(dest.path)); OLD=\(Self.shq(old.path)); DIR=\(Self.shq(dir.path))
        say() { printf '%s\\n' "$1" >> "$DIR/log"; }
        i=0; while kill -0 "$PID" 2>/dev/null && [ $i -lt 300 ]; do sleep 0.1; i=$((i+1)); done
        rm -f "$DIR/healthy" "$DIR/launched"
        /usr/bin/open -g -n\(envArgs) "$DEST"
        i=0; while [ ! -f "$DIR/healthy" ] && [ $i -lt 90 ]; do sleep 1; i=$((i+1)); done
        if [ -f "$DIR/healthy" ]; then rm -rf "$OLD"; exit 0; fi
        say "The new copy did not come up within 90 seconds — putting the previous VibeServer back."
        NEWPID=$(cat "$DIR/launched" 2>/dev/null)
        if [ -n "$NEWPID" ]; then kill "$NEWPID" 2>/dev/null; sleep 2; kill -9 "$NEWPID" 2>/dev/null; fi
        rm -rf "$DEST.failed-update"; mv "$DEST" "$DEST.failed-update" && mv "$OLD" "$DEST" && rm -rf "$DEST.failed-update"
        : > "$DIR/rolledback"
        /usr/bin/open -g -n\(envArgs) "$DEST"
        """
        guard (try? s.write(to: script, atomically: true, encoding: .utf8)) != nil else { return false }
        chmod(script.path, 0o700)
        var attr: posix_spawnattr_t?
        posix_spawnattr_init(&attr); defer { posix_spawnattr_destroy(&attr) }
        posix_spawnattr_setflags(&attr, Int16(POSIX_SPAWN_SETSID))
        var pid: pid_t = 0
        let argv: [UnsafeMutablePointer<CChar>?] = [strdup("/bin/sh"), strdup(script.path), nil]
        defer { for a in argv { free(a) } }
        return posix_spawn(&pid, "/bin/sh", nil, &attr, argv, environ) == 0
    }

    nonisolated static func shq(_ s: String) -> String { "'" + s.replacingOccurrences(of: "'", with: "'\\''") + "'" }

    // ── After a restart: say how it went, resume serving, tell the helper we are up ─────────────────────────────

    /// Whether this launch should start serving although autoStart is off (the update restarted a serving app).
    var resumeServing: Bool { UserDefaults.standard.bool(forKey: "updPending") && UserDefaults.standard.bool(forKey: "updResume") }

    private func afterLaunch() {
        let d = UserDefaults.standard
        guard d.bool(forKey: "updPending") else { return }
        try? "\(getpid())".write(to: dir.appendingPathComponent("launched"), atomically: true, encoding: .utf8)
        let from = d.string(forKey: "updFrom") ?? "?", to = d.string(forKey: "updTo") ?? "?"
        let rolled = FileManager.default.fileExists(atPath: dir.appendingPathComponent("rolledback").path)
        /* ★★★ 12-12 RUN AS A SERVICE: the engine is the LaunchDaemon's, not this app's, so relaunching the app did not
         *  restart it — it kept running the OLD binary from memory. Stop it (the front door, our own user, by exact name;
         *  it reaps its radios) and launchd starts it again from the new bundle (KeepAlive) — after a rollback too, so the
         *  engine always matches the app on disk. The service's launcher stays up, so the Mac's no-sleep holds throughout. */
        if server?.serviceActive == true {
            let k = Process()
            k.executableURL = URL(fileURLWithPath: "/usr/bin/pkill")
            k.arguments = ["-TERM", "-x", "-U", String(getuid()), "vibeserver-engine"]
            try? k.run(); k.waitUntilExit()
        }
        let finish = { [weak self] in
            guard let self else { return }
            d.removeObject(forKey: "updPending"); d.removeObject(forKey: "updResume")
            if rolled {
                unlink(self.dir.appendingPathComponent("rolledback").path)
                self.say("VibeServer \(from) is running again — \(to) was not installed.")
                self.done(1)
            } else {
                FileManager.default.createFile(atPath: self.dir.appendingPathComponent("healthy").path, contents: nil)
                self.say("Updated: VibeServer \(self.running) is running" + ((self.server?.running ?? false) ? " and serving." : "."))
                self.done(0)
            }
            self.writeOffer(offer: "none", version: self.running)
        }
        // ★ HEALTHY means what the owner had before: serving again if it was serving. Up to 60 s for the radio.
        guard d.bool(forKey: "updResume"), !rolled else { finish(); return }
        var waited = 0
        Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] t in
            Task { @MainActor in
                waited += 1
                if self?.server?.running == true { t.invalidate(); finish() }
                else if waited >= 60 { t.invalidate() }   // never healthy: the helper rolls back
            }
        }
    }
}

struct Err: Error { let why: String; init(_ w: String) { why = w } }
