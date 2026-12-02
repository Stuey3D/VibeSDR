import SwiftUI
import Darwin

/// Whether this watch supports the Double Tap (double-pinch) gesture — Series 9 / Ultra 2 and later.
/// Used to omit the "double-pinch" tutorial line on watches that can't do it.
enum DoubleTap {
  static let isSupported: Bool = {
    var size = 0
    sysctlbyname("hw.machine", nil, &size, nil, 0)
    guard size > 0 else { return true }
    var machine = [CChar](repeating: 0, count: size)
    sysctlbyname("hw.machine", &machine, &size, nil, 0)
    let id = String(cString: machine)                       // e.g. "Watch7,5"
    let parts = id.replacingOccurrences(of: "Watch", with: "").split(separator: ",")
    guard parts.count == 2, let maj = Int(parts[0]), let min = Int(parts[1]) else { return true }
    return (maj == 6 && min >= 14) || maj >= 7               // S9/Ultra2 and later; default true for unknown/future
  }()
}

/// One tutorial line: an SF Symbol + a short explanation.
struct TutorialTip: Identifiable { let id = UUID(); let icon: String; let text: String }

/// A generic scroll-to-read first-use card: title, tip rows, and a dismiss button at the bottom so the
/// user scrolls past the tips to reach it. Themed for the wrist.
struct TutorialSheet: View {
  let title: String
  let tips: [TutorialTip]
  var dismissLabel: String = "Got it"
  let onDismiss: () -> Void
  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 12) {
        Text(title).font(.headline).foregroundStyle(.orange)
        ForEach(tips) { t in
          HStack(alignment: .top, spacing: 9) {
            Image(systemName: t.icon).font(.system(size: 15)).foregroundStyle(.cyan).frame(width: 20)
            Text(.init(t.text)).font(.system(size: 13)).foregroundStyle(.white.opacity(0.9))
              .fixedSize(horizontal: false, vertical: true)
          }
        }
        Button(action: onDismiss) {
          Text(dismissLabel).font(.system(size: 15, weight: .semibold)).frame(maxWidth: .infinity)
        }.tint(.orange).padding(.top, 6)
      }
      .padding(.horizontal, 4).padding(.bottom, 8)
    }
    .navigationTitle("Tutorial")
    // ★ GitHub #52: each screen's first-use tutorial is a SHEET that opens moments after the first connect —
    //   exactly when a server with its own certificate fails and asks. A sheet cannot be presented over
    //   another, so the question is hosted here too (the top-most host shows it; see TlsTrustCenter).
    .tlsTrustPrompt()
  }
}

/// The SDR / waterfall control tutorial. Double-pinch line only on capable watches; the OWRX
/// Bluetooth-link warning only for OWRX servers (the runtime advisory pill still fires — this is a
/// one-time heads-up).
func sdrTutorialTips(isOwrx: Bool) -> [TutorialTip] {
  var t: [TutorialTip] = [
    .init(icon: "digitalcrown.horizontal.press", text: "**Turn the crown** to tune."),
  ]
  if DoubleTap.isSupported {
    t.append(.init(icon: "hand.pinch", text: "**Double-pinch** to switch the crown between Tune, Zoom and Volume."))
  }
  t += [
    .init(icon: "hand.tap", text: "**Press and hold** the waterfall for the menu — the demodulator and step rate live in there."),
    .init(icon: "keyboard", text: "**Tap the frequency** to type one in directly."),
    .init(icon: "lock", text: "**Tap the padlock** to lock the controls."),
    // ★★ SAY HOW TO STOP. Background audio now survives a crown press (the WKBackgroundModes
    //    plist fix, 2026-07-28) — which is what everyone wanted, but it means walking away no
    //    longer ends the session. Without this line the app appears to have no off switch, and
    //    the user's only recourse is force-quitting it.
    .init(icon: "stop.circle.fill", text: "Audio **keeps playing** when you lower your wrist or press the crown. To stop it and free the receiver, use **Stop** in the menu."),
    // ★★★ AND SAY THAT IT STOPS ITSELF. This tip sits directly under the one above because the two
    //     are halves of one fact: audio survives everything, so the app WILL run all day if you
    //     forget it — and on a muted internal speaker the first you would know is a flat battery.
    //     A user who does not know about this reads the disconnection as a fault. AGENTS.md: when
    //     a control exists, the copy that tells the user where it is must exist too.
    .init(icon: "moon.zzz.fill", text: "If you don't touch anything for a while, Jr **stops on its own** to save battery — **1 hour** by default. Change it under **Auto Stop** in the menu."),
    .init(icon: "antenna.radiowaves.left.and.right", text: "The **connection pill** shows how you're connected and the link quality to the server."),
    // ★ Explains a deliberate behaviour that would otherwise read as poor quality: with Automatic
    //   Link Management on we OPEN SLOWER on purpose, because connection setup is the moment a
    //   marginal link is most likely to drop. Without this line the first few seconds look like
    //   the app is bad rather than careful.
    .init(icon: "waveform.path.ecg", text: "With **Automatic Link Management** on, the waterfall starts slower while we work out how much the connection can carry. The link glyph cycles while it decides, then speeds up if the link is good."),
    // ★★ AN ICOM (V12, receive only). Always listed, not only on an Icom: this card is shown ONCE, and somebody whose
    //    first session was an ordinary SDR would otherwise never be told. AGENTS.md "where things are": the mode and
    //    filter are in the menu (MODE / FILTER tiles), the meter is the frequency pill, zoom is the radio's span.
    .init(icon: "dot.radiowaves.left.and.right", text: "On an **Icom** transceiver Jr **follows the radio**: the frequency pill shows the radio's own **S-meter**, the band label its own **mode** (USB-D, RTTY), and zoom steps through the radio's spans. It is receive only, and usually only its owner tunes it."),
  ]
  if isOwrx {
    t.append(.init(icon: "wifi.exclamationmark", text: "Some OWRX servers stream heavily and can overwhelm the phone's Bluetooth link. If it stutters, use the watch's **own Wi-Fi or cellular** — you'll also see a warning pill when it happens."))
    t.append(.init(icon: "arrow.uturn.backward", text: "OWRX profiles are shared by everyone on the server, so leaving the app (flick to the watch face) drops the session — you'll come back on the server's **default profile**, not the one you were on."))
  }
  return t
}

/// DAB is a service LIST, not a band — its own gestures.
func dabTutorialTips() -> [TutorialTip] {
  var t: [TutorialTip] = [
    .init(icon: "square.stack.3d.up", text: "A DAB multiplex carries many stations — they build up as they decode."),
    .init(icon: "digitalcrown.horizontal.press", text: "**Turn the crown** to move the cursor through the list."),
  ]
  if DoubleTap.isSupported {
    t.append(.init(icon: "hand.pinch", text: "**Double-pinch** to tune the highlighted station — works in Water Lock."))
  }
  t += [
    .init(icon: "hand.tap", text: "Or **tap** a station to tune it."),
    .init(icon: "speaker.wave.2", text: "The **volume** button switches the crown to volume."),
    /* ★ AGENTS.md: when a control appears, fix the copy that says where things are — in the same
     *  pass, not the next one. These two are the whole VibeServer half of this screen, and a tour
     *  that does not mention them sends people hunting for a way to change multiplex. */
    .init(icon: "square.stack.3d.up.fill", text: "On a VibeServer, **tap the block** (12B) for the multiplex list — it shows what this aerial has heard on each one, so you can see which are worth a try."),
    .init(icon: "arrow.uturn.left", text: "**Exit DAB** leaves DAB and returns to the waterfall."),
    .init(icon: "gauge.with.dots.needle.bottom.50percent", text: "**Speed Fix** corrects a station that plays too fast (the DAB 'chipmunk') — remembered per station."),
    .init(icon: "line.3.horizontal", text: "The **menu** button has profiles, servers and the rest."),
  ]
  return t
}

/// FM-DX is a SHARED single tuner — the crown is armed deliberately so a wrist-nudge can't retune it for
/// everyone. That shared nature is why the chat here is tuning etiquette.
func fmdxTutorialTips() -> [TutorialTip] {
  [
    .init(icon: "dial.medium", text: "This receiver is **shared** — everyone hears the same tuner. So the crown is **off** until you arm it: tap the **dial button**, then turn to tune."),
    .init(icon: "timer", text: "The crown **disarms itself** after a few seconds — deliberate tuning only."),
    .init(icon: "speaker.wave.2", text: "Tap the **speaker** to give the crown the volume, with the native HUD."),
    .init(icon: "person.2.fill", text: "The **listener count** (top-left) tells you if you're alone. Tap it to **chat** — ask before you tune if others are on."),
    /* ★ AGENTS.md: this tip named a SERVERS button the screen stopped having when it became a
     *  settings button (antenna, cEQ, iMS). Servers is at the bottom of that sheet now. */
    .init(icon: "slider.horizontal.3", text: "The **settings** button, beside the listener count, has the tuner's options (antenna, cEQ, iMS) and **Servers** at the bottom to pick a different receiver."),
  ]
}

/// ADS-B is a whole-block mode — a live aircraft list/map, nothing to tune.
func adsbTutorialTips() -> [TutorialTip] {
  [
    .init(icon: "airplane", text: "Live aircraft decoded from 1090 MHz — **nearest first**, with distance from the receiver."),
    .init(icon: "map", text: "Tap **Map** to see them on a map with the receiver's home marker."),
    .init(icon: "digitalcrown.horizontal.press", text: "**Turn the crown** to scroll the list."),
    .init(icon: "line.3.horizontal", text: "The **menu** button has profiles and servers — there's nothing to tune here."),
  ]
}

/// WristSDR — the VibeSDR JR standalone wrist receiver.
///
/// A DIRECT UberSDR client running entirely on the watch: its own sockets, its own DSP,
/// its own Opus decode, its own audio. No phone in the chain at any point.
///
/// The UI is a pixel-faithful clone of the shipping COMPANION watch app (waterfall, spectrum
/// trace, orange VFO, Jet palette by default, control menu, numpad), but wired to `SpikeLink` —
/// a `WatchLink`-shaped adapter over the spike's own `UberClient` — instead of a WCSession
/// pipe to a phone.
///
/// A separate Xcode project with its own bundle identifier, so it cannot collide with VibeSDR
/// or its watch app on the device.
@main
struct WristSDRApp: App {
  init() {
    // ★★★ FIRST THING, BEFORE ANYTHING CRUMBS. Preserves the tail of the run that just ended so
    //    a random silent quit leaves evidence — see Vitals.rollover().
    Vitals.rollover()
  }

  @StateObject private var link = SpikeLink()
  /// Admin password for the IN USE takeover. Cleared the moment it is used.
  @State private var adminPass = ""

  /// A server turning us away, said plainly. ★ Every one of these is TERMINAL —
  /// retrying automatically would hammer a receiver that is deliberately refusing
  /// us, which is the reconnect war the server's own comments warn about. So the
  /// only way on is a tap.
  @ViewBuilder private func refusalScreen(title: String, body: String, note: String) -> some View {
    ScrollView {
      VStack(spacing: 8) {
        Text(title).font(.system(size: 17, weight: .bold)).foregroundColor(.orange)
        Text(body).font(.system(size: 11)).foregroundColor(.white.opacity(0.75))
          .multilineTextAlignment(.center)
        Text(note).font(.system(size: 11)).foregroundColor(.white.opacity(0.75))
          .multilineTextAlignment(.center)
        Button("Try again") { link.retryConnect() }
          .font(.system(size: 13, weight: .semibold)).tint(.orange)
        Button("Back to servers") { link.leaveServer() }
          .font(.system(size: 12)).tint(.gray)
      }
      .padding(14)
    }
    .background(.black.opacity(0.92))
    .transition(.opacity)
  }
  @StateObject private var favs = FavStore()
  @StateObject private var bookmarks = BookmarkStore()
  /// One-time first-use tip: the "Return to App" watch setting is what makes wrist-down listening +
  /// spectrum-resume-on-raise work (the killer feature — half-hour drives on cellular). Shown once.
  @AppStorage("seenReturnToAppTip") private var seenReturnTip = false
  @State private var showReturnTip = false

  var body: some Scene {
    WindowGroup {
      // NavigationStack so the numpad and control menu can be PUSHED, exactly as the
      // companion does — a sheet's mandatory header steals ~100pt on a watch.
      NavigationStack {
        if link.serverName.isEmpty {
          // Instance picker first — pick a server, THEN the receiver connects to it.
          InstancePickerView { server in
            link.start(url: server.url, host: server.host, type: server.serverType, name: server.name, pin: server.pin)
          }
          .environmentObject(favs)
        } else {
          // Route by screen, like the companion: DAB is a service LIST, not a waterfall band.
          switch link.screen {
          case .sdr:
            ContentView()
              .environmentObject(link)
              .environmentObject(bookmarks)
              .environmentObject(favs)      // the PIN sheet saves to a favourite
              .navigationBarHidden(true)
          // ★★★ EVERY SCREEN GETS `bookmarks`, NOT JUST THE WATERFALL. All four can open
          // ControlMenu, and ControlMenu declares @EnvironmentObject var bookmarks — a MISSING
          // environment object is a FATAL SwiftUI trap the instant the body evaluates, not a
          // blank view. So pressing the menu button on DAB or ADS-B killed the app back to the
          // watch face, while the hold-gesture on the waterfall worked fine: ContentView passed
          // bookmarks and these three did not (Stuart, 2026-07-28 — crash report
          // WristSDR-2026-07-28-234339: EXC_BREAKPOINT in libswiftCore via SwiftUICore, main
          // thread, during body evaluation).
          // ★ Injected HERE rather than at each ControlMenu call site: there are four of those
          //   and this is the one place that cannot be forgotten by the next screen added.
          case .dab:
            DabView()
              .environmentObject(link)
              .environmentObject(bookmarks)
              .environmentObject(favs)
              .navigationBarHidden(true)
          case .adsb:
            AircraftView()
              .environmentObject(link)
              .environmentObject(bookmarks)
              .environmentObject(favs)
              .navigationBarHidden(true)
          case .fmdx:
            FmdxView()
              .environmentObject(link)
              .environmentObject(bookmarks)
              .environmentObject(favs)
              .navigationBarHidden(true)
          }
        }
      }
      // ★★ GitHub #52 — "Trust this server?" for a receiver with its own certificate. At the ROOT, so a
      //    socket failing on any screen (waterfall, DAB, ADS-B, FM-DX) or the picker asks the same way. A
      //    sheet, not an overlay: it takes the Digital Crown for scrolling, so the crown cannot tune the
      //    radio behind it while the fingerprint is being read.
      .tlsTrustPrompt()
      // ★★ TIME LIMIT REACHED — at the ROOT, so it covers the waterfall, DAB, ADS-B and
      // FM-DX alike. A per-screen overlay would miss whichever one the listener happens
      // to be on when their slot runs out, which is precisely when they need telling.
      .overlay {
        // ★ IN USE — the same shape as the web client's screen, because it is the same
        // situation: a one-at-a-time receiver already has a listener. Retrying in a
        // loop would hammer a server somebody else is using while showing our own user
        // nothing but "reconnecting", so this stops and explains, and offers the
        // owner's way in where one exists.
        if link.serverBusy {
          ScrollView {
            VStack(spacing: 8) {
              Text("IN USE").font(.system(size: 17, weight: .bold)).foregroundColor(.orange)
              Text("This server is serving another listener. It handles one at a time.")
                .font(.system(size: 11)).foregroundColor(.white.opacity(0.75))
                .multilineTextAlignment(.center)
              Button("Try again") { link.retryConnect() }
                .font(.system(size: 13, weight: .semibold)).tint(.orange)
              if link.takeoverPossible {
                Divider().padding(.vertical, 2)
                Text("OWNER OF THIS RECEIVER?")
                  .font(.system(size: 9, weight: .bold)).foregroundColor(.white.opacity(0.5))
                // ★★ THE SAME ONE TAP AS THE PICKER. This is the single-radio route in, reached at
                //    the worst possible moment — you have just been told the receiver is busy — so
                //    it is the least welcome place to ask someone to scribble a password.
                if AdminSecret.has(host: link.lastConnect?.host ?? "") {
                  Button("Take over as owner") {
                    link.takeOver(AdminSecret.load(host: link.lastConnect?.host ?? ""))
                  }
                  .font(.system(size: 13, weight: .semibold)).tint(.red)
                  Button("Forget password") {
                    AdminSecret.forget(host: link.lastConnect?.host ?? "")
                  }
                  .font(.system(size: 10)).tint(.gray)
                } else {
                  SecureField("Admin password", text: $adminPass)
                    .font(.system(size: 14, design: .rounded))
                  Button("Take over") {
                    let p = adminPass.trimmingCharacters(in: .whitespaces)
                    adminPass = ""
                    // ★ Remembered here too — the owner of a busy receiver is exactly the person
                    //   who will need this again.
                    AdminSecret.save(p, host: link.lastConnect?.host ?? "")
                    link.takeOver(p)
                  }
                  .font(.system(size: 13, weight: .semibold)).tint(.red)
                  .disabled(adminPass.trimmingCharacters(in: .whitespaces).isEmpty)
                }
                Text("The current listener is disconnected and told why.")
                  .font(.system(size: 9)).foregroundColor(.white.opacity(0.45))
                  .multilineTextAlignment(.center)
              }
              Button("Back to servers") { link.leaveServer() }
                .font(.system(size: 12)).tint(.gray)
            }
            .padding(14)
          }
          .background(.black.opacity(0.92))
          .transition(.opacity)
        }
        // ★ TAKEN OVER BY THE OWNER. Same treatment as the time limit and for the same
        // reason: the disconnection is legitimate, so EXPLAIN it. Without this the
        // watch simply went quiet and started reconnecting against a server that will
        // refuse it — indistinguishable from the app breaking.
        else if link.evicted {
          VStack(spacing: 8) {
            Image(systemName: "person.badge.key.fill").font(.system(size: 24)).foregroundColor(.orange)
            Text("Receiver taken over").font(.system(size: 15, weight: .semibold))
            Text("The owner has taken control of this receiver. Returning to the servers list.")
              .font(.system(size: 11)).foregroundColor(.white.opacity(0.7))
              .multilineTextAlignment(.center)
          }
          .padding(16)
          .frame(maxWidth: .infinity, maxHeight: .infinity)
          .background(.black.opacity(0.88))
          .transition(.opacity)
          .task {
            try? await Task.sleep(nanoseconds: 6_000_000_000)
            link.leaveServer()
          }
        } else if link.sessionEnded {
          // ★ SAME WORDS AS THE WEB CLIENT. A listener who uses both should meet the
          // same explanation, and "when may I come back" is the part that turns a
          // disconnection into a shared receiver working as intended rather than a
          // crash. No auto-return: they choose when to leave the message.
          refusalScreen(title: "TIME UP",
                        body: "Your guaranteed time on this shared receiver has ended and your session was closed so the receiver is free for others.",
                        note: "You can try again in \(link.cooldownText), though the receiver may be in use by then.")
        } else if link.cooldownRefused {
          refusalScreen(title: "PLEASE WAIT",
                        body: "You have just had a turn on this shared receiver.",
                        note: "Try again in \(link.cooldownText).")
        }
        // ★★ DISCONNECTED BY THE OWNER — the same words as the phone and the web page, shortened
        //    for a wrist. Terminal: Try again after the time is up, or Back to servers.
        else if link.kicked {
          refusalScreen(title: "DISCONNECTED",
                        body: "Disconnected by the server owner.",
                        note: "You can rejoin in \(link.kickedText).")
        } else if link.banned {
          refusalScreen(title: "NO ACCESS",
                        body: "No access to this server.",
                        note: "The owner has blocked this address.")
        }
        // ★★★ AUTO-STOPPED — LAST in this chain, so a SERVER's ending always wins the screen. The
        //     server's refusals carry a cooldown and a "try again"; ours carries only an apology,
        //     and showing it over the top of TIME UP would replace the useful explanation with the
        //     useless one.
        // ★★ At the ROOT for the same reason as the others: it happened while the wrist was down,
        //    so there is no telling which screen is behind it — waterfall, DAB, ADS-B or FM-DX.
        // ★ Its own card rather than refusalScreen's, because the two buttons there are wrong
        //   here: nothing refused us, so "Try again" has nothing to retry — the way on is the
        //   servers list, which is already what dismissing lands on.
        else if link.autoStopped {
          ScrollView {
            VStack(spacing: 8) {
              Image(systemName: "moon.zzz.fill").font(.system(size: 22)).foregroundColor(.orange)
              Text("STOPPED").font(.system(size: 17, weight: .bold)).foregroundColor(.orange)
              Text("Jr stopped listening because nothing was touched for a while, to save your battery.")
                .font(.system(size: 11)).foregroundColor(.white.opacity(0.75))
                .multilineTextAlignment(.center)
              Text("Change or switch this off under AUTO STOP in the menu.")
                .font(.system(size: 11)).foregroundColor(.white.opacity(0.55))
                .multilineTextAlignment(.center)
              Button("OK") { link.clearAutoStopNotice() }
                .font(.system(size: 13, weight: .semibold)).tint(.orange)
            }
            .padding(14)
          }
          .background(.black.opacity(0.92))
          .transition(.opacity)
        }
      }
      // First card on APP OPEN — the Return-to-App setting behind wrist-down listening. Then each screen
      // shows its own one-time tutorial on first connect (see ContentView/DabView/AircraftView).
      .onAppear {
        if !seenReturnTip { DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { showReturnTip = true } }
        // ★ Attached at APP level, not inside a screen: Jr must merge its
        // favourites and bookmarks with iCloud even when the user never gets
        // past the instance picker — which is exactly the launch where a synced
        // favourite is the thing they came for.
        CloudSyncEngine.shared.attach(fav: favs, bookmarks: bookmarks)
      }
      .sheet(isPresented: $showReturnTip) {
        ReturnToAppTip { seenReturnTip = true; showReturnTip = false }
      }
    }
  }
}

/// One-time onboarding card: how to get uninterrupted wrist-down listening (audio keeps playing, the
/// spectrum resumes the instant you raise your wrist). It hinges on the watch NOT jumping back to the
/// clock face — the "Return to App" / "Return to Last App" setting.
struct ReturnToAppTip: View {
  let onDismiss: () -> Void
  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 8) {
        HStack(spacing: 6) {
          Image(systemName: "applewatch.radiowaves.left.and.right").foregroundStyle(.orange)
          Text("Wrist-down listening").font(.headline)
        }
        Text("Great for out and about — audio keeps playing with your wrist down, and the waterfall is ready to go the instant you raise it.")
          .font(.system(size: 13)).foregroundStyle(.white.opacity(0.85))
        Text("For it to work, stop the watch jumping to the clock face:")
          .font(.system(size: 12)).foregroundStyle(.white.opacity(0.6))
        Text("Settings › General › Return to Clock → set VibeSDR to **Return to App** (or a long delay).")
          .font(.system(size: 12, weight: .medium)).foregroundStyle(.cyan)
        Button(action: onDismiss) {
          Text("Got it").font(.system(size: 15, weight: .semibold)).frame(maxWidth: .infinity)
        }.tint(.orange).padding(.top, 4)
      }
      .padding(.horizontal, 4)
    }
    .navigationTitle("Tip")
  }
}
