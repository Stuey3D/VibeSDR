import SwiftUI
import Combine
import WatchKit

// ── Link-hint tuning ─────────────────────────────────────────────────────────
/// Rows quiet for longer than this and the local hop is suspect. A watch on the
/// end of Bluetooth drops the odd frame; that is not news.
private let hintRowGap   = 3.0   // ★ was 1.2 — one burst's worth at 15 fps, three at 5 fps (2026-09-17)
/// Hold a condition for this long before showing a pill. A single late frame must
/// not strobe it.
private let hintDebounce = 0.7
/// …and keep it up for at least this long once shown, so a marginal link doesn't
/// flicker the pill on and off.
private let hintHold     = 2.0
/// A state echo older than this means the WCSession hop itself is suspect, and we
/// can no longer trust anything the phone last told us about the FAR hop. The
/// phone answers a heartbeat every 4s, so a stale state message is itself a
/// finding.
private let hintStateFresh = 8.0

/// WHICH HOP is rough. There are two radio links in series — server↔iPhone and
/// iPhone↔watch — and they fail independently, so "LINK ROUGH" was never an
/// actionable thing to say.
///
/// Rendered as a miniature DIAGRAM of the chain with the troubled link marked,
/// not as text: it reads at a glance, fits the smallest watch, and needs no
/// localisation. Direction convention: the FURTHER device is always on the left,
/// the wrist end on the right, so the two two-device pills are visually parallel
/// and the user learns the grammar once.
///
/// TUNING SURVIVES ALL OF THESE except `.indeterminate`. Crown commands travel
/// watch → WCSession → phone → audio WS, and the audio WS has its own native
/// watchdog, so in the first three cases the crown (and the phone's audio) still
/// work while the spectrum is degraded. Half the app still working must not read
/// as the whole app broken — hence a small pill over a live waterfall, never an
/// overlay, and never whole-app wording like "connection lost".
enum LinkHint: Equatable {
  /// "Reconnecting to the server." The phone is rebuilding its spectrum socket
  /// right now (UberSDRClient's starvation watchdog doing its job). Shown even
  /// though rows have stopped — a recovery in progress is not a failure.
  case reconnecting
  /// First few seconds of a fresh session: the meter reads low while the link is still coming up — say
  /// "Initialising", not "Server link poor".
  case initialising
  /// "The server hop is rough." Shown EVEN WHILE ROWS STILL ARRIVE: this is the
  /// erratic-but-working case, and a gap-only trigger misses it entirely.
  case serverHop
  /// "The wrist hop is weak." The phone says its own link is fine, so the rows
  /// are being lost between here and the pocket.
  case wristHop
  /// The whole WCSession pipe is suspect, so we cannot honestly blame either hop.
  case indeterminate
}

/// Server-link health for the status glyph. Piggybacks on the hint machinery (below) so the
/// pill and the glyph can never disagree — one set of thresholds, one debounce.
enum LinkQuality {
  case good, degraded, poor, down
  /// Ordering for "take the worse of two signals" — see linkQuality.
  var severity: Int {
    switch self {
    case .good: return 0; case .degraded: return 1; case .poor: return 2; case .down: return 3
    }
  }
}

/// The phone app's "instance" icon — three connected dots in a triangle — reproduced 1:1 as a
/// Shape so the watch's link-quality glyph is pixel-identical to the phone's (no SF Symbol
/// matches it). Geometry from SectionIcon.tsx (viewBox 0 0 24 24), scaled to the frame.
struct InstanceNodes: Shape {
  func path(in r: CGRect) -> Path {
    let s = min(r.width, r.height) / 24
    func P(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x * s, y: y * s) }
    var p = Path()
    p.move(to: P(8, 7));     p.addLine(to: P(16, 7))       // top edge
    p.move(to: P(7.2, 8.7)); p.addLine(to: P(10.8, 16.3))  // left diagonal
    p.move(to: P(16.8, 8.7)); p.addLine(to: P(13.2, 16.3)) // right diagonal
    for c in [P(6, 7), P(18, 7), P(12, 18)] {              // nodes
      p.addEllipse(in: CGRect(x: c.x - 2 * s, y: c.y - 2 * s, width: 4 * s, height: 4 * s))
    }
    return p
  }
}

/// Owns the 20fps waterfall repaint clock in ITS OWN view, so bumping the frame counter
/// invalidates only this Canvas — not the whole ContentView body (ticker, status glyphs, band
/// row, hint logic), which previously rebuilt 20x/sec and was the CPU cost that grew with every
/// piece of chrome added. The drawing itself stays on ContentView (it reads only `link`, a
/// reference type) and is handed in as `draw`; this view just clocks the repaints.
private struct WaterfallCanvas: View {
  @Binding var crownMode: CrownMode
  let crownUsedAt: Date
  let idleTimeout: TimeInterval
  let draw: (GraphicsContext, CGSize) -> Void

  @State private var frame = 0
  private let driver = Timer.publish(every: 1.0 / 20.0, on: .main, in: .common).autoconnect()

  var body: some View {
    Canvas { ctx, size in
      _ = frame                     // read so SwiftUI repaints on each tick
      draw(ctx, size)
    }
    .ignoresSafeArea()
    .onReceive(driver) { _ in
      frame &+= 1
      // Lapse back to TUNE once the crown has been left alone — on the clock we already run.
      if crownMode != .tune, Date().timeIntervalSince(crownUsedAt) > idleTimeout {
        crownMode = .tune
      }
    }
  }
}

/// Spectrum screen: full-bleed waterfall with chrome FLOATING over it.
///
/// Solid bars would cut the waterfall in two and steal height at both ends, and
/// waterfall height is the scarcest thing on a watch. Legibility comes from a
/// dark scrim, not glass/frosting: frosting blurs but does not darken, so green
/// text over a sonar-green waterfall would still be green-on-green — and the
/// waterfall scrolls under the chrome at ~10fps, which would re-blur every frame
/// on the watch GPU.
///
/// ALL chrome lives at the BOTTOM. The system clock owns the top-right corner of
/// every standard watch app and cannot be moved or hidden, so a frequency ticker
/// up there would collide with it.
struct ContentView: View {
  @EnvironmentObject var link: SpikeLink
  @EnvironmentObject var bookmarks: BookmarkStore

  // Developer CPU comparison badge (companion vs standalone JR). Gated by
  // CpuMeter.enabled — turn OFF before any public release.
  @StateObject private var cpuMeter = CpuMeter()
  @Environment(\.scenePhase) private var scenePhase

  /// Digital Crown position, in step-detents. We only ever read the DELTA out of
  /// this and hand it to the phone — the phone owns the frequency, multiplies by
  /// its own step size, and echoes back what it actually landed on.
  ///
  /// The range is deliberately SMALL and wrapping. A huge from/through span with
  /// `by: 1` makes watchOS materialise a detent map that size and tick haptics
  /// across it — rotating then hangs the main thread and the watchdog SIGKILLs
  /// the app (which reads as "the app bounced back to the app list").
  @State private var crown = 0.0

  // ── Link hint (hop-diagnostic pill) ──────────────────────────────────────
  /// What is actually on screen, after debounce/hold. See syncHint().
  @State private var hint: LinkHint? = nil
  @State private var shownSince: Date? = nil
  /// Opacity of the marked-link glyph, animated to read as a live problem.
  @State private var pulse = 1.0

  /// First-run coach. Persisted, so it is shown ONCE — ever, not once per session.
  @AppStorage("coachSeenSDR") private var coachSeen = false
  /// True while the first-run coach is on screen. Gates crown focus (see .focusable below) so the
  /// crown scrolls the coach rather than tuning behind it.
  private var coachUp: Bool { link.everGotRow && !coachSeen }
  @State private var lastDetent = 0
  @FocusState private var crownFocused: Bool

  /// Explicit 20fps redraw clock — the same default the phone app runs at (30 is
  /// its high-performance toggle). The glide is interpolating between rows that
  /// arrive at ~10/sec, so 30fps bought very little for a third more redraws, each
  /// of which rebuilds a 256x89 image. On a watch that's battery for nothing.
  ///
  /// We do NOT use `TimelineView(.animation)`: on watchOS its `minimumInterval` is
  /// a floor on the GAP, not a promise of cadence, and it proved free to update
  /// lazily — in practice it fired sometimes and not others, so the waterfall
  /// scrolled smoothly for a few frames, stalled, then lurched. (It only looked
  /// right at all while a second TimelineView — a debug overlay — happened to be
  /// forcing repaints.) The scroll glide and the jitter buffer both advance on
  /// this clock, so a cadence we don't control is a cadence we can't render on.
  ///
  /// Splitting the trace onto its own faster clock was tried and REVERTED: both
  /// Canvases sat in the same view body observing the same @EnvironmentObject, so
  /// ANY published change repainted BOTH. The clocks simply summed (12 + 25 + rows
  /// ≈ 45 redraws/sec of everything) and CPU rose. The decoupling was imaginary;
  /// only the cost was real. Doing it properly means giving each Canvas its own
  /// View struct observing only what it needs — DONE: see `WaterfallCanvas`, which owns the
  /// frame counter so the render clock no longer invalidates this whole body.
  @State private var showNumpad = false
  @State private var showMenu = false
  /// ★★ When the user last left the menu to adjust a Display setting. Hold-menu then returns to
  /// the Display sheet instead of the root — but only for a WHILE. A display tweak made an hour
  /// ago silently changing what the menu button does is worse than the navigation it saves
  /// (briefs/BRIEF-jr-display-manual-range.md §4).
  @State private var displayTweakAt: Date?
  private var displayShortcutLive: Bool {
    guard let t = displayTweakAt else { return false }
    return Date().timeIntervalSince(t) < 60
  }
  /// What the crown does. Explicit and persistent — never a timed-out HUD, because
  /// on a wrist you must always know what a turn is about to do.
  @State private var crownMode: CrownMode = .tune
  @State private var bwDismissed = false   // heavy-server advisory dismissed for this occurrence
  @AppStorage("seenSdrTutorial") private var seenSdrTut = false
  @State private var showSdrTut = false
  @State private var showChat = false
  /// PIN prompt for a VibeServer that wants one. Driven by `link.needsPin`, so it
  /// appears however the user connected — discovered, favourite or typed IP.
  @State private var pinEntry = ""
  // ── Per-radio PIN (a door INSIDE the front door) ──────────────────────────
  /// The locked radio we are asking for a PIN for. nil = not asking.
  /// ★ A radio can have a PIN OF ITS OWN, separate from the server's. `r.pinLocked` says so; the
  ///   unrelated `r.locked` means a fixed tuning centre and is nothing to do with credentials.
  @State private var pinRadio: VibeRadio? = nil
  @State private var radioPinEntry = ""
  /// ★★ ONE FAILURE STRING FOR EVERY FAILURE. A wrong PIN and a radio that is not there say
  ///    exactly the same thing: anything finer is an oracle for which ids exist and how close a
  ///    guess was, and on a 41 mm screen a count of remaining attempts is nagging, not help.
  @State private var radioPinFailed = false
  /// True while a verify is in flight, so the button cannot be hammered into a lockout.
  @State private var radioPinChecking = false
  /// ★ Cleared the instant it is submitted — the same rule as the PIN and the phone's box.
  @State private var adminPass = ""
  @EnvironmentObject var favs: FavStore
  @State private var showHardware = false
  /// Pending wrist-down suspend. A quick glance away shouldn't force a spectrum reconnect on
  /// the way back, so dropping the socket is DELAYED and cancelled if the wrist comes back up.
  @State private var suspendWork: DispatchWorkItem?
  /// User-selectable wrist-down spectrum timeout (seconds; 0 = Off, keep it running). Set in
  /// the ControlMenu; the same @AppStorage key drives both.
  @AppStorage("jrWristTimeout") private var wristTimeout = 30.0

  // ── Control lock (Walkman-style hold) ─────────────────────────────────────────
  /// When locked, the app ignores its OWN inputs — crown (tune/zoom), the long-press menu,
  /// and the frequency tap — so an accidental wrist-nudge can't retune. The padlock stays
  /// tappable to unlock. OS gestures (side button, crown-press-home) are deliberately NOT
  /// blocked. Session-only (not persisted): a fresh launch is always unlocked.
  @State private var locked = false
  @State private var lockPill: String? = nil
  @State private var lockPillWork: DispatchWorkItem?

  private func toggleLock() {
    locked.toggle()
    WKInterfaceDevice.current().play(locked ? .stop : .click)
    lockPill = locked ? "Controls locked" : "Controls unlocked"
    lockPillWork?.cancel()
    let work = DispatchWorkItem { withAnimation(.easeOut(duration: 0.3)) { lockPill = nil } }
    lockPillWork = work
    DispatchQueue.main.asyncAfter(deadline: .now() + 1.4, execute: work)
  }

  /// How far you must turn for one step. watchOS's OWN sensitivity, not a divisor of
  /// our own: it changes how many detents a rotation produces, so the HAPTIC CLICKS
  /// STAY IN STEP WITH THE TUNING. (A divisor was tried — it kept 1 click = 1 detent
  /// while silently swallowing 2 of every 3, so the crown clicked without doing
  /// anything, which feels broken rather than fine.) `.low` = turn further per step,
  /// which is what a 9kHz step needs: a flick used to cross half a band.
  @AppStorage("crownSens") private var crownSens = CrownSens.medium.rawValue
  private var crownSensitivity: DigitalCrownRotationalSensitivity {
    CrownSens(rawValue: crownSens)?.sensitivity ?? .medium
  }

  /// WATCH-LOCAL waterfall brightness/contrast, persisted.
  ///
  /// The phone's render settings are MIRRORED and stay the base — the wrist should look
  /// like the phone. But the same numbers cannot serve both screens: a waterfall tuned
  /// for a big phone held in front of you is often near-black on a wrist, glanced at
  /// outdoors and at an angle. The alternative was blowing out the PHONE just to see the
  /// WATCH, which is the wrong trade — so the wrist gets its own offsets on top.
  ///
  /// -1…+1, 0 = exactly what the phone shows. Saved, so you set them once.
  @AppStorage("wfBright")   private var wfBright   = 0.0
  @AppStorage("wfContrast") private var wfContrast = 0.0
  /// Display settings, all WATCH-LOCAL (the wrist screen varies in readability far more than the
  /// phone, so these are deliberately NOT synced from it — unlike palette/VFO colour, which can be).
  /// `wfAutoContrast` is the DSP dynamic-range squeeze 0–20 (the primary visibility control, default
  /// 5); brightness/contrast are tweaks on top. Palette/VFO default to "sync" (match the phone).
  @AppStorage("wfAutoContrast") private var wfAutoContrast = 5.0
  @AppStorage("wfManualRange")  private var wfManualRange  = false
  @AppStorage("wfFloorDb")      private var wfFloorDb      = -110.0
  @AppStorage("visualGainDb")   private var visualGainDb   = 0.0
  @AppStorage("wfCeilDb")       private var wfCeilDb       = -30.0
  @AppStorage("wfPalette")      private var wfPalette      = "sync"
  @AppStorage("wfVfoColour")    private var wfVfoColour    = "sync"
  @AppStorage("wfPeakHold")     private var wfPeakHold     = true

  /// The ONE knob that matters. Smoothness vs battery, nothing else — the Canvas
  /// repaints everything (waterfall, trace, VFO) on every tick regardless.
  private let driver = Timer.publish(every: 1.0 / 20.0, on: .main, in: .common).autoconnect()

  /// The crown can be on either side (it flips when the watch is worn on the other
  /// wrist), so the meter goes BESIDE it and the X goes OPPOSITE it. Ask the
  /// device rather than assuming.
  private var crownOnRight: Bool {
    WKInterfaceDevice.current().crownOrientation == .right
  }

  private static let detents = 1000.0

  private func clamp(_ v: Double) -> Double { min(1, max(-1, v)) }

  /// Push the SAVED brightness/contrast at the buffer.
  ///
  /// @AppStorage remembers the VALUE across launches, but the WaterfallBuffer is built
  /// fresh and starts at neutral — so the setting was saved and simply never applied:
  /// it only appeared once you nudged the crown, because that's the one thing that
  /// wrote it through. Persisting a setting and applying it are two different jobs.
  private func applyTone() {
    link.waterfall.brightness = wfBright
    link.waterfall.contrast = wfContrast
    // The client seeds autoContrast=5 at start, so re-assert the saved value after (re)connect.
link.setAutoContrast(wfAutoContrast)
    // ★ Manual range must be re-asserted on (re)connect too — the processor is seeded fresh.
    link.setManualRange(wfManualRange, floor: wfFloorDb, ceil: wfCeilDb)
    link.applyPalette(wfPalette)
    link.applyVfo(wfVfoColour)
    link.peakHold = wfPeakHold
    link.waterfall.peakHold = wfPeakHold
  }

  /// When the crown was last actually turned. A non-tune mode ENDS when you leave —
  /// not while you're using it.
  @State private var crownUsedAt = Date()

  /// Idle timeout before the crown falls back to TUNE.
  ///
  /// The rule was "the mode is EXPLICIT and PERSISTENT, never a timed-out HUD" — and
  /// that rule still holds for the case it was written about: a mode must not vanish
  /// while you are USING it. But it also has to end when the SESSION does. Zoom, then
  /// drop your wrist, then come back minutes later, and the crown was still on zoom:
  /// the mode had outlived the interaction, and the next turn does something you
  /// didn't ask for — which is the very thing "explicit" was supposed to prevent.
  ///
  /// So: any turn resets the clock, and the mode only lapses once you have genuinely
  /// left it alone. Generous, because a short timeout WOULD be the HUD we rejected.
  private static let crownIdleTimeout: TimeInterval = 15



  var body: some View {
    ZStack {
      Color.black.ignoresSafeArea()

      if link.everGotRow {
        // The Canvas + its 20fps repaint clock live in a DEDICATED child view now, so bumping
        // the frame counter invalidates only the waterfall — NOT the whole ContentView body
        // (ticker, status glyphs, band row, hint logic), which used to rebuild 20x/sec and was
        // the CPU that kept climbing as chrome was added. The drawing stays here (it only reads
        // `link`) and is passed in as a closure.
        WaterfallCanvas(crownMode: $crownMode, crownUsedAt: crownUsedAt,
                        idleTimeout: Self.crownIdleTimeout) { ctx, size in
          drawWaterfall(ctx, size)
        }
      } else { placeholder }

      // ★ The live "k/s · fps" counter that used to sit here is GONE — it was a
      // development read-out for the transport work (see SpikeLink.dbgKbps/dbgFps,
      // still published for anyone debugging), and a green telemetry capsule over
      // the waterfall is not something to ship to testers. Removed for release.

      // STATUS CLUSTER — bottom-right, a vertical pill (method above quality) on its own scrim.
      // Method = what the watch is connected THROUGH (iPhone relay / WiFi / cellular / none);
      // quality = how well the server link is holding. See BRIEF-watch-status-glyphs.
      // Vertical so it hugs the corner curve without clipping (same reason the readout centres).
      // Hit-testing off: status chrome must never eat a waterfall tap.
      VStack {
        Spacer()
        HStack {
          Spacer()
          VStack(spacing: 5) {
            methodGlyph      // top: what we're connected THROUGH
            qualityGlyph     // below: how WELL
          }
          .font(.system(size: 13, weight: .semibold))
          .foregroundStyle(.white)   // method glyph white; quality glyph carries its own tint
          .padding(.horizontal, 4).padding(.vertical, 5)
          .background(Color.black.opacity(0.55), in: Capsule())
          .padding(.trailing, 10).padding(.bottom, 20)   // clear the corner arc
        }
      }
      .ignoresSafeArea()
      .allowsHitTesting(false)

      // Developer CPU badge, top-left (clear of the clock/battery on the right).
      // Same measurement as the JR spike so companion vs standalone is directly
      // comparable. Gated by CpuMeter.enabled — a comparison overlay, not a feature.
      if CpuMeter.enabled {
        VStack {
          HStack {
            // Compact on purpose: this badge already sits partly behind OWRX's listener glyph,
            // so "45%·32/48M" (now/peak) rather than anything more readable.
            Text(String(format: "%.0f%%·%.0f/%.0fM", cpuMeter.cpu, cpuMeter.memMB, cpuMeter.peakMB))
              .font(.system(size: 11, weight: .semibold, design: .monospaced))
              .foregroundStyle(.white.opacity(0.75))
              .padding(.leading, 8)
              .padding(.top, 21)
            Spacer()
          }
          Spacer()
        }
        .ignoresSafeArea()
        .allowsHitTesting(false)
      }

      /* ★★★ ONE TOP-LEFT COLUMN, USERS ABOVE HARDWARE — they used to be two overlays at the SAME
       *   coordinates (both `.leading 6 .top 19`) and they drew on top of each other. The hardware
       *   button's own comment recorded the assumption that broke it: "(This corner is free on
       *   VibeServer — no chat glyph.)" That was true until VibeServer grew a shared dial, which
       *   brought the chat glyph to a screen that already had the antenna — and then the two sat
       *   in the same 30 points, reading as one smudged icon with a stray listener count beside it.
       * ★★ Users FIRST because it is the one that changes: a listener arriving, a message landing,
       *   the dial being armed. The hardware button is a door that is always in the same place.
       * ★ One VStack rather than two overlays, so a third thing added to this corner collides at
       *   COMPILE time (a new row) instead of at RUN time (another silent overlap). */
      VStack {
        HStack {
          VStack(alignment: .leading, spacing: 4) {
            if link.supportsChat {
              // ★ The glyph breathes for EITHER chat — a canned "Can I tune?" is exactly the kind of
              //   message it exists to announce, and it arrives on a different path from the
              //   free-text backends' `chatActivity`.
              // ★★ It also carries the DIAL'S ARM STATE and is the way in to changing it: the arm
              //   switch lives on the chat page on purpose, so reaching for the tuner walks you
              //   past the place you would ask for it.
              ChatGlyph(clients: link.sharedDialChat ? (link.vibe?.dialListeners ?? 0) : link.clients,
                        activity: link.chatActivity + (link.vibe?.chatUnread ?? 0),
                        dialArmed: link.vibe?.sharedDial == true ? (link.vibe?.dialArmed ?? false) : nil) {
                if !locked { showChat = true }
              }
            }
            if link.hasHardwareControls {
              Button { if !locked { showHardware = true } } label: {
                // Vertical antenna + radio waves — reads as "the radio", and stays right if we support
                // other SDRs beyond RTL later (not an RTL-specific glyph).
                Image(systemName: "antenna.radiowaves.left.and.right")
                  .font(.system(size: 14, weight: .semibold)).foregroundStyle(.cyan)
                  .padding(.horizontal, 6).padding(.vertical, 3)
                  .background(Capsule().fill(.black.opacity(0.35)))
                  .contentShape(Capsule())
              }.buttonStyle(.plain)
            }
          }
          .padding(.leading, 6).padding(.top, 19)
          Spacer()
        }
        Spacer()
      }
      .ignoresSafeArea()

      // DEGRADE, DON'T BLOCK.
      //
      // A frozen picture with a black box over it is the worst of both worlds: you
      // lose the data AND you learn nothing. The phone<->watch link is a RADIO link —
      // it hops between Bluetooth and Wi-Fi, it drops out when you walk away from the
      // router — so an interruption is a NORMAL condition, not a fault, and the app
      // should behave like a radio: keep showing what it has and TELL YOU the signal
      // is rough.
      //
      // So: a brief gap gets a small WARNING PILL and the waterfall keeps rendering
      // whatever it's got. Only a genuinely dead link (or a phone that has told us
      // it's doing something else) gets the full overlay.
      // (The hint pill has moved DOWN into the bottom stack, above the band row — see below —
      // so it no longer covers the newest waterfall rows at the top.)

      if link.everGotRow, let msg = stalledMessage {
        VStack(spacing: 4) {
          Image(systemName: msg.icon).font(.title3)
          Text(msg.text)
            .font(.caption2)
            .multilineTextAlignment(.center)
        }
        .foregroundStyle(.white)
        .padding(10)
        .background(.black.opacity(0.78))
        .clipShape(RoundedRectangle(cornerRadius: 10))
      }

      VStack(spacing: 2) {
        Spacer()
        // THE BAND, with the ticker — not at the top of the screen.
        //
        // The top row of the waterfall is the line that arrived a moment ago: it is the
        // NEWEST data and the only part you are actually tuning by. Putting a label there
        // covers the very thing you are looking at. Down here the waterfall is already
        // seconds old and nobody is reading it, so the label costs nothing — and it now
        // sits directly above the band-boundary marks it explains, which is where it
        // belonged all along.
        // ALL transient pills stack HERE, just above the band-label pill — the one place chrome
        // lives, over seconds-old waterfall rather than the newest rows you tune by. Lock/unlock
        // confirmation on top, then the link-hint pill (was top-anchored), then the band row.
        if let lockPill {
          Text(lockPill)
            .font(.system(size: 13, weight: .semibold, design: .rounded))
            .foregroundStyle(.white)
            .padding(.horizontal, 13).padding(.vertical, 7)
            .background(.black.opacity(0.78), in: Capsule())
            .overlay(Capsule().stroke(.white.opacity(0.15), lineWidth: 1))
            .padding(.bottom, 2)
            .transition(.opacity)
        }
        // ★ SESSION COUNTDOWN. The owner's limit is enforced by the SERVER; being cut
        // off without warning reads as our bug, so this says it out loud. Shown on a
        // schedule rather than permanently (see SpikeLink.updateSessionPill): a clock
        // ticking all session is nagging, one that appears only at the end is a shock.
        // Turns red for the last two minutes, when it also stops going away.
        // ★ ADMIN takes this slot outright: an admin session is not on the clock, so a countdown
        //   here would be measuring a deadline that no longer exists.
        if link.adminOk {
          HStack(spacing: 4) {
            Image(systemName: "key.fill").font(.system(size: 10, weight: .bold))
            Text("Admin Mode").font(.system(size: 12, weight: .semibold, design: .rounded))
          }
          .foregroundStyle(.white)
          .padding(.horizontal, 9).padding(.vertical, 4)
          .background(Color.black.opacity(0.75), in: Capsule())
          .overlay(Capsule().stroke(.white.opacity(0.2), lineWidth: 1))
          .padding(.bottom, 2)
          .transition(.opacity)
        } else if link.showSessionPill && !(link.sessionLimitSoft && link.sessionSecsLeft == 0) {
          /* ★ Once a soft guarantee has run out the pill goes AWAY rather than reading "YOURS":
           *  on the wrist it sat over the waterfall for the rest of the session saying nothing
           *  that needed saying (Stuart, 2026-09-17: "dont need the yours"). The shield counts
           *  down while the guarantee lasts, then leaves the screen to the signal. */
          HStack(spacing: 4) {
            // ★ A soft limit is a SHIELD, not an hourglass draining away — and once it has expired
            //   the number is meaningless, so the pill stops counting and says what is true.
            Image(systemName: link.sessionLimitSoft
                  ? (link.sessionSecsLeft == 0 ? "checkmark.shield" : "shield.lefthalf.filled")
                  : "hourglass")
              .font(.system(size: 10, weight: .bold))
            // ★ "YOURS", not "OPEN": the guaranteed time has passed and the radio stays with you.
            //   "OPEN" beside a shield read as a button that did nothing (Stuart, 2026-09-15).
            Text(link.sessionLimitSoft && link.sessionSecsLeft == 0 ? "YOURS" : link.sessionLeftText)
              .font(.system(size: 12, weight: .semibold, design: .rounded))
          }
          .foregroundStyle(.white)
          .padding(.horizontal, 9).padding(.vertical, 4)
          // ★★ RED IS FOR "YOU ARE ABOUT TO BE CUT OFF", which on a soft receiver is never true at
          //    zero — nobody is cut off until another listener wants the slot. Alarming someone
          //    about a deadline that does not exist is how a promise gets read as a threat.
          .background(((link.sessionSecsLeft <= 120 && !link.sessionLimitSoft) ? Color.red : Color.black).opacity(0.75), in: Capsule())
          .overlay(Capsule().stroke(.white.opacity(0.2), lineWidth: 1))
          .padding(.bottom, 2)
          .transition(.opacity)
        }
        // The one-off "the owner limits each listener to XX minutes" notice, so the
        // countdown that follows has a reason rather than appearing from nowhere.
        if let note = link.sessionNotice {
          Button { link.sessionNotice = nil } label: {
            HStack(alignment: .top, spacing: 5) {
              Image(systemName: "clock.badge.exclamationmark").font(.system(size: 11, weight: .bold))
              Text(note).font(.system(size: 11, weight: .medium)).multilineTextAlignment(.leading)
            }
            .foregroundStyle(.white)
            .padding(.horizontal, 10).padding(.vertical, 6)
            .background(.blue.opacity(0.9), in: RoundedRectangle(cornerRadius: 10))
          }
          .buttonStyle(.plain)
          .padding(.bottom, 2)
          .transition(.opacity)
        }
        /* ★★★ AN ICOM TRANSMITTING, OR NOT ANSWERING — state, not an advisory, so not dismissible: it goes when the
         *  radio says so. The server has already muted the audio and frozen the waterfall during TX; without this
         *  the silence reads as a fault. The app's and the browser's words (IcomRadio.banner). */
        if let ic = link.icom, !ic.banner.isEmpty {
          HStack(alignment: .top, spacing: 5) {
            Image(systemName: ic.tx ? "dot.radiowaves.left.and.right" : "cable.connector.slash")
              .font(.system(size: 11, weight: .bold))
            Text(ic.banner).font(.system(size: 11, weight: .medium)).multilineTextAlignment(.leading)
          }
          .foregroundStyle(.white)
          .padding(.horizontal, 10).padding(.vertical, 6)
          .background((ic.tx ? Color.red : Color.orange).opacity(0.9), in: RoundedRectangle(cornerRadius: 10))
          .padding(.bottom, 2)
          .accessibilityElement(children: .combine)
          .transition(.opacity)
        }
        // Heavy-server advisory — non-fatal, dismissible. Only appears on the phone relay with a
        // cranked server (see SpikeLink.bandwidthWarning). Tap to dismiss; re-arms if it clears.
        if let warn = link.bandwidthWarning, !bwDismissed {
          Button { bwDismissed = true } label: {
            HStack(alignment: .top, spacing: 5) {
              Image(systemName: link.warningIcon).font(.system(size: 11, weight: .bold))
              Text(warn).font(.system(size: 11, weight: .medium)).multilineTextAlignment(.leading)
            }
            .foregroundStyle(.white)
            .padding(.horizontal, 10).padding(.vertical, 6)
            .background(.orange.opacity(0.9), in: RoundedRectangle(cornerRadius: 10))
          }
          .buttonStyle(.plain)
          .padding(.bottom, 2)
          .transition(.opacity)
        }
        // CONNECTION STATUS — same bottom pill stack as everything else. It used to live in an
        // .overlay(alignment: .top), which runs straight through the SYSTEM CLOCK: watchOS owns
        // that strip and there is no dodging it. Down here it sits above the band label with the
        // other pills, and cannot foul anything the OS draws.
        if let st = connectionStatus {
          HStack(spacing: 4) {
            if st.working {
              ProgressView().progressViewStyle(.circular).scaleEffect(0.35).frame(width: 9, height: 9)
            }
            Text(st.text)
              .font(.system(size: 10, weight: .semibold))
              .lineLimit(2).multilineTextAlignment(.center)
          }
          .foregroundStyle(.white)
          .padding(.horizontal, 8).padding(.vertical, 3)
          .background((st.working ? Color.black.opacity(0.65) : Color.orange.opacity(0.9)),
                      in: RoundedRectangle(cornerRadius: 9))
          .padding(.horizontal, 6)
          .padding(.bottom, 2)
          .accessibilityElement(children: .ignore)
          .accessibilityLabel(st.text)
        }
        if let h = hint { hintPill(h).padding(.bottom, 2) }
        // Crown-mode pill — shows what the crown is doing when it's NOT plain tune (set by the
        // Double-Tap cycle or the menu). Sits just above the band label.
        if crownMode != .tune {
          HStack(spacing: 4) {
            Image(systemName: crownMode.glyph).font(.system(size: 10, weight: .semibold))
            Text("Crown: \(crownMode.label)").font(.system(size: 11, weight: .semibold))
          }
          .foregroundStyle(.orange)
          .padding(.horizontal, 8).padding(.vertical, 2)
          .background(.black.opacity(0.55), in: Capsule())
          .padding(.bottom, 2)
        }
        // Band label sits just above the frequency readout now — like the VTS label under the
        // main app's waterfall. The ticker has moved UP into the axis strip between the
        // spectrum and the waterfall (see `drawAxisStrip`), where the frequency scale belongs.
        // The battery rides the SAME ROW, horizontal with its number inside — there's room even
        // beside a long label like "AM Broadcast Band", and it keeps the corners clear.
        HStack(spacing: 6) {
          BatteryPill(level: link.battery)   // horizontal, number inside, own dark scrim
          Spacer(minLength: 0)
          bandLabel
          Spacer(minLength: 0)
          // Invisible battery-width balance on the right so the band LABEL sits dead-centre
          // (aligned with the frequency readout below). The Spacers + full-width frame PIN the
          // battery to the leading edge — without them the whole group hugged its content and
          // centred, so a SHORT band label let the battery drift inward from the left.
          BatteryPill(level: link.battery).hidden()
        }
        .frame(maxWidth: .infinity)
        /* ★★★ ON A SHARED DIAL THE PAD ONLY OPENS WHEN TUNING IS ARMED. Stuart typed a frequency
         *  in on a shared VFO, forgot the dial was locked, and wondered why nothing happened
         *  (2026-09-17): the pad took the digits and the tune was refused silently. Now a locked
         *  dial refuses to open the pad and says where the arm switch is instead. */
        Button {
          guard !locked else { return }
          // ★ An Icom under the owner lock: the pad would take the digits and the tune would be refused — say who
          //   tunes it instead, in the same words as a crown turn.
          if link.vibe?.icomFollowLocked == true {
            link.notify(IcomRadio.followNote, for: 3)
          } else if let v = link.vibe, v.sharedDial, !v.canTune {
            link.notify("Tuning locked \u{2014} arm it on the chat page first", for: 3)
          } else {
            showNumpad = true
          }
        } label: { readout }
          .buttonStyle(.plain)
      }
      .padding(.horizontal, 6)
      .padding(.bottom, 4)
      // Re-arm the advisory dismiss once the warning clears (moved to wifi / server calmed down), so a
      // fresh heavy-relay situation later can show it again.
      .onChange(of: link.bandwidthWarning) { _, n in if n == nil { bwDismissed = false } }

      if crownMode != .tune && !locked { crownOverlay }

      // DOUBLE TAP (pinch) → cycle the crown mode Tune → Zoom → Volume. watchOS routes the
      // double-pinch to the view's primary action; without one you get the "not applicable"
      // wobble. Disabled while locked, so the gesture is ignored like every other control.
      Button(action: cycleCrownMode) { Color.clear.frame(width: 1, height: 1) }
        .buttonStyle(.plain)
        .handGestureShortcut(.primaryAction)
        .disabled(locked)
        .allowsHitTesting(false)

      // Control lock (Walkman hold): a floating padlock, bottom-left above the ticker. Always
      // tappable — it's the one control that still works while locked.
      VStack {
        Spacer()
        HStack {
          Button(action: toggleLock) {
            Image(systemName: locked ? "lock.fill" : "lock.open")
              .font(.system(size: 14, weight: .semibold))
              .foregroundStyle(locked ? .orange : .white.opacity(0.85))
              .frame(width: 30, height: 30)
              .background(Circle().fill(.black.opacity(0.55)))
          }
          .buttonStyle(.plain)
          Spacer()
        }
        .padding(.leading, 8)
        .padding(.bottom, 78)   // clear of the ticker/readout
      }


      // THE COACH, once. Gated on everGotRow so it lands on a WORKING waterfall — a
      // tutorial over a black boot screen teaches you the app is broken. It also sits
      // ABOVE the crown overlay in the stack, so nothing can draw over it.
      if coachUp {
        CoachOverlay(
          title: "VibeSDR",
          items: [
            .init(glyph: "digitalcrown.horizontal.arrow.clockwise",
                  text: "Turn the Crown to tune"),
            .init(glyph: "hand.tap",
                  text: "Tap the frequency to type one"),
            .init(glyph: "hand.point.up.left.fill",
                  text: "Press and hold the waterfall for the menu"),
            // Called out on its OWN line, deliberately. These are the two controls a
            // listener reaches for first and the two they will never find by accident —
            // "there's a menu" does not tell you that the DEMOD is in it.
            .init(glyph: "slider.horizontal.3",
                  text: "Demodulator and tuning step live in that menu"),
          ],
          onDismiss: {
            WKInterfaceDevice.current().play(.click)
            coachSeen = true
          }
        )
      }
    }
    // Refusal / timeout card — a connection that will never happen (Kiwi full / password /
    // blocked / unreachable). Covers the screen so nobody sits waiting; one tap back to servers.
    .overlay { if let err = link.connectError { refusalCard(err) } }
    // Transient notice pill (e.g. a bookmark that can't be tuned on the current OWRX profile).
    // Auto-clears; see SpikeLink.notify. Centred so it reads over any waterfall colour.
    .overlay(alignment: .center) {
      if let notice = link.notice {
        Text(notice)
          .font(.system(size: 13, weight: .semibold))
          .foregroundColor(.white)
          .multilineTextAlignment(.center)
          .padding(.horizontal, 14).padding(.vertical, 9)
          .background(.black.opacity(0.82), in: Capsule())
          .overlay(Capsule().stroke(.orange.opacity(0.7), lineWidth: 1))
          .transition(.opacity)
      }
    }
    .animation(.easeInOut(duration: 0.2), value: link.notice)
    // PUSHED, not presented as a sheet. A watchOS sheet comes with a big header —
    // the X, the clock and a grab handle — which ate ~100pt off the top before the
    // pad's own content began, pushing the bottom row clean off the screen (and
    // hiding the readout behind the X). A navigation push gets a compact back
    // chevron instead, which leaves the pad the room it needs.
    .navigationDestination(isPresented: $showNumpad) {
      NumpadView().environmentObject(link)
    }
    .navigationDestination(isPresented: $showMenu) {
      ControlMenu(onPickCrown: { mode in
        crownMode = mode; crownUsedAt = Date()
        // ★ Remember that we left the menu FOR A DISPLAY ADJUSTMENT, so the next hold-menu
        //   can put the user back where they were rather than at the root.
        displayTweakAt = DisplaySheet.isDisplayMode(mode) ? Date() : nil
      }, openDisplay: displayShortcutLive)
        .environmentObject(link)
        .environmentObject(bookmarks)
    }
    // First-use waterfall tutorial (once) — includes the OWRX Bluetooth-link warning on OWRX servers.
    .onAppear { if !seenSdrTut { DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { showSdrTut = true } } }
    .sheet(isPresented: $showSdrTut) {
      TutorialSheet(title: "Using VibeSDR", tips: sdrTutorialTips(isOwrx: link.isOwrx), dismissLabel: "Start listening") {
        seenSdrTut = true; showSdrTut = false
      }
    }
    .sheet(isPresented: $showHardware) {
      if let radio = link.vibe { NavigationStack { HardwareSheet(radio: radio) } }
    }
    .sheet(isPresented: $showChat) {
      // ★ One door, two rooms — see SpikeLink.supportsChat. A shared VibeServer's chat is canned
      //   ids and an arm switch; every other backend's is free text.
      NavigationStack {
        if link.sharedDialChat, let radio = link.vibe {
          DialChatView(radio: radio)
        } else {
          ChatSheet().environmentObject(link)
        }
      }
    }
    // ★ THE PIN PROMPT, ON EVERY ROUTE. It used to live only on the mDNS row in the
    // picker, so a favourite or a typed IP — the only ways in over Bluetooth — sat
    // on "authenticating" forever with nothing to type into. Driven by the CLIENT
    // saying it needs one, so the route no longer matters.
    // ── WHICH RADIO? A multi-radio VibeServer's landing page, on a watch ──────────────────
    //
    // ★★★ A LIST, so the DIGITAL CROWN scrolls it. This is not a nicety: a 41 mm screen shows
    //     about two rows, so anything below the fold is unreachable without it and the owner
    //     concludes the server has two receivers rather than that the list is clipped. The phone
    //     layout does not shrink to here — the same rule, a different control.
    // ★★ Interactive dismiss is OFF: dismissing would leave the watch connected to nothing, with
    //    no way back to the question. Choosing is the only exit.
    .sheet(isPresented: Binding(get: { !link.radioChoices.isEmpty },
                                set: { if !$0 { } })) {
      NavigationStack {
        List {
          Section(link.radioChoiceName.isEmpty ? "Choose a receiver" : link.radioChoiceName) {
            ForEach(link.radioChoices) { r in
              // ★★★ IN USE IS NOT A CHOICE UNLESS YOU HOLD THE PASSWORD — the same rule as the
              //     phone's picker and the browser's landing page. Jr showed the badge from this
              //     afternoon but still let you tap through to be refused, which is the very
              //     journey the phone was just changed to stop offering. The unlock box lives at
              //     the bottom of this sheet; hold the credential and every radio opens.
              // ★ Unknown stays tappable. A radio that has not answered is not a radio in use.
              let busy = link.radioBusy[r.id] == true
              // ★ A radio Jr has no controls for is shown greyed and says why (BRIEF-v11 §7).
              // ★★★ A PIN-LOCKED RADIO STAYS LISTED. Hiding it would be the worse lie: somebody
              //     who knows the PIN would conclude the radio had been removed, and the owner
              //     would be debugging a server that is working perfectly. It is shown, it says
              //     what it wants, and the tap asks for it instead of connecting.
              // ★★★ …EXCEPT TO THE ADMIN (Stuart, 2026-10-09: "admin mode is King — when in admin mode everything
              //     unlocks"). The server lets the admin into every radio, PIN or not (vsAuthOk), and the admin
              //     ticket rides on every URL this connection makes (UberClient.adminSuffix).
              let needsRadioPin = r.pinLocked && !link.unlockedRadios.contains(r.id) && !link.adminArmed
              let blocked = (busy && !link.adminArmed) || r.unsupported
              Button {
                // ★★ TRY THE CREDENTIAL WE ALREADY HOLD FIRST, silently. A MASTER PIN — the front
                //    door's own, already typed to reach this list — opens every radio behind it,
                //    and making its holder re-type it per radio would be a prompt that exists only
                //    because we did not ask. Verified, never assumed: only the server knows
                //    whether the door's PIN carries this far.
                if needsRadioPin {
                  beginRadioUnlock(r)
                } else {
                  link.chooseRadio(r, pin: link.pinForRadio(r.id))
                }
              } label: {
                VStack(alignment: .leading, spacing: 2) {
                  HStack(spacing: 4) {
                    if needsRadioPin {
                      Image(systemName: "lock.fill")
                        .font(.system(size: 11)).foregroundStyle(.orange)
                    }
                    Text(r.label).font(.system(size: 15, weight: .medium))
                  }
                  // ★ The summary is what lets someone choose WITHOUT opening a radio and taking
                  //   a seat on it to find out what it is.
                  Text(r.summary)
                    .font(.system(size: 11))
                    .foregroundStyle(.secondary)
                  if needsRadioPin {
                    Text("PIN required")
                      .font(.system(size: 10, weight: .semibold))
                      .foregroundStyle(.orange)
                  }
                  if r.unsupported {
                    Text("Unsupported SDR \u{2014} update VibeSDR Jr")
                      .font(.system(size: 10, weight: .semibold))
                      .foregroundStyle(.orange)
                  }
                  // ★★ IN USE OR NOT, WITHOUT OPENING IT. On a single-user radio that is the whole
                  //    question — arriving means displacing somebody or being refused — and the
                  //    only way to learn it used to be to try. Silent while unknown: a radio whose
                  //    process is slow or down must not be drawn as free.
                  if let known = link.radioBusy[r.id] {
                    Text(known ? (blocked ? "in use \u{00b7} unlock below"
                                          : (r.users > 1 ? "in use \u{00b7} shared"
                                                         : "in use \u{00b7} you can take it"))
                               : "free")
                      .font(.system(size: 10, weight: .semibold))
                      .foregroundStyle(known ? .orange : .green)
                  }
                }
              }
              .disabled(blocked)
              .opacity(blocked ? 0.45 : 1)
            }
          }
          // ★ Its own View: inlined, this sheet grew past what the SwiftUI type-checker will
          //   solve ("unable to type-check this expression in reasonable time"), which is a
          //   compile failure rather than a slow build.
          RadioPickerAdminSection(link: link)
        }
      }
      // ★ Attached to the CHOOSER's own content, not beside it: a second sheet on the same view
      //   as the one already up does not present on watchOS, and the radio list is modal with no
      //   way out but choosing — so the PIN box has to arrive from inside it.
      .sheet(item: $pinRadio) { r in
        RadioPinSheet(radio: r, failed: $radioPinFailed, checking: $radioPinChecking,
                      entry: $radioPinEntry,
                      onSubmit: { submitRadioPin(r, $0) },
                      onCancel: { pinRadio = nil })
      }
      .interactiveDismissDisabled(true)
    }
    .sheet(isPresented: Binding(get: { link.needsPin }, set: { if !$0 { link.needsPin = false } })) {
      NavigationStack {
        List {
          Section("PIN — \(link.serverName)") {
            TextField("PIN", text: $pinEntry)      // ★ digits only — see the radio PIN sheet
              .font(.system(size: 18, design: .rounded))
              .multilineTextAlignment(.center)
              .onChange(of: pinEntry) { _, v in
                let digits = v.filter(\.isNumber)
                if digits != v { pinEntry = digits }
              }
            Button {
              let p = pinEntry.trimmingCharacters(in: .whitespaces)
              pinEntry = ""
              link.retryWithPin(p)
            } label: {
              Text("Connect").font(.system(size: 15, weight: .semibold)).frame(maxWidth: .infinity)
            }
            .disabled(pinEntry.trimmingCharacters(in: .whitespaces).isEmpty)
            // ★ SAVE & CONNECT MATTERS MORE ON A WATCH THAN ANYWHERE ELSE. Typing a PIN
            // on a 41 mm screen is miserable once; doing it on every connection is a
            // reason to stop using the app. Saved against the favourite for this host,
            // so the next connect is a tap. (The picker's mDNS sheet always had this;
            // the sheet you actually reach over Bluetooth did not.)
            if let c = link.lastConnect {
              Button {
                let p = pinEntry.trimmingCharacters(in: .whitespaces)
                pinEntry = ""
                favs.saveVibe(name: c.name, host: c.host, pin: p)
                link.retryWithPin(p)
              } label: {
                Text("Save & Connect").font(.system(size: 15, weight: .semibold)).frame(maxWidth: .infinity)
              }
              .tint(.green)
              .disabled(pinEntry.trimmingCharacters(in: .whitespaces).isEmpty)
            }
            Text("This server is password protected. The owner sets the PIN.")
              .font(.system(size: 11)).foregroundColor(.secondary)
          }
        }
      }
    }
    .ignoresSafeArea()
    // Non-focusable in volume mode so SwiftUI RELINQUISHES the crown entirely — otherwise this
    // view keeps crown focus (even with crownFocused=false) and the hosted WKInterfaceVolumeControl
    // can never receive it (the volume UI shows but the crown does nothing). Out of volume mode it
    // owns the crown for tune/zoom/brightness/contrast as before.
    // …and RELINQUISH IT FOR THE COACH TOO, for exactly the same reason. The overlay renders
    // INSIDE this view, so while it is up the crown still belonged to tuning: turning it moved
    // the VFO instead of scrolling the coach, and the detent haptics made it feel like it was
    // doing something. Invisible on a 49mm Ultra where the coach fits — but on a 41mm the
    // content is taller than the screen and the crown is the obvious way to reach "Got it".
    // (Found on a 41mm simulator, 2026-07-19. Same shape as the v9.0.2 CONTINUE bug: a control
    // you cannot reach on a small screen, on hardware nobody here owns.)
    .focusable(crownMode != .volume && !coachUp)
    .focused($crownFocused)
    .digitalCrownRotation(
      $crown,
      from: 0, through: Self.detents, by: 1,
      sensitivity: crownSensitivity,
      isContinuous: true,               // wraps at the ends
      isHapticFeedbackEnabled: true     // detents: the "fidget-spinner" feel
    )
    .onChange(of: crown) { _, new in
      let detent = Int(new.rounded())
      guard detent != lastDetent else { return }

      // Unwrap: the crown is continuous, so crossing 0 <-> 999 is a step of one,
      // not a leap of 999. Without this a single detent at the wrap point would
      // fling the VFO across the band.
      var delta = detent - lastDetent
      let range = Int(Self.detents)
      if delta >  range / 2 { delta -= range }
      if delta < -range / 2 { delta += range }

      lastDetent = detent
      crownUsedAt = Date()          // in use — the idle timeout must not fire
      // ★ …and the AUTO-STOP clock too. Same signal, a much longer fuse: this one is not asking
      //   "is the crown still in play", it is asking "is anybody still there at all".
      link.noteActivity()
      // ★ TOUCHING THE CROWN MEANS YOU HAVE SEEN IT. The time-limit notice expires on
      // its own, but a listener who is already reaching for the crown has read it and
      // wants the screen back — waiting out a timer they did not know about is the
      // annoyance (Stuart: "I didn't know you could tap to get rid of it").
      if link.sessionNotice != nil { link.sessionNotice = nil }

      // THE CROWN KEEPS TUNING UNDERNEATH A PRESENTED SCREEN. Swallow it.
      //
      // This view holds the crown focus, and pushing the numpad or the control menu
      // does NOT take it away — so scrolling one of those lists with the crown was
      // ALSO turning the VFO, invisibly, behind the screen you were looking at. It
      // reads as the radio tuning itself: you pick a demod and the frequency has
      // moved, or you turn the crown in the menu and come back somewhere else
      // entirely. (It also made zoom and tune look like they were crossing over.)
      //
      // Swallow the delta but KEEP tracking lastDetent, or the accumulated rotation
      // would be applied in one lump the moment the screen closes.
      guard !showMenu && !showNumpad && !locked else { return }

      switch crownMode {
      case .tune: link.tune(delta: delta)
      case .zoom: link.zoom(delta: delta)
      case .volume: break   // the native WKInterfaceVolumeControl owns the crown in volume mode
      case .brightness:
        wfBright = clamp(wfBright + Double(delta) * 0.04)
        link.waterfall.brightness = wfBright
      case .contrast:
        wfContrast = clamp(wfContrast + Double(delta) * 0.04)
        link.waterfall.contrast = wfContrast
      case .autoContrast:
        // ★★ ONE DETENT BELOW 0 IS MANUAL. Auto strength reads 0…20; turning down past 0 hands
        // you MAN, and turning back up leaves it. Same gesture, no new menu to find
        // (briefs/BRIEF-jr-display-manual-range.md §3).
        if wfManualRange {
          if delta > 0 {                       // back up out of manual
            wfManualRange = false
            wfAutoContrast = 0
            link.setManualRange(false, floor: wfFloorDb, ceil: wfCeilDb)
            link.setAutoContrast(0)
          }
        } else {
          let next = wfAutoContrast + Double(delta) * 0.5
          if next < 0 {
            wfManualRange = true
            link.setManualRange(true, floor: wfFloorDb, ceil: wfCeilDb)
          } else {
            wfAutoContrast = min(20, next)
            link.setAutoContrast(wfAutoContrast)
          }
        }
      // ★ Floor and ceiling in dBFS — the same units as the phone's dbMin/dbMax, so a reading
      //   means the same thing on both when they are compared side by side.
      //   ★ They cannot cross: a floor above the ceiling is not a range, it is a bug that
      //     renders as a white slab and looks like the waterfall broke.
      case .wfFloor:
        wfFloorDb = min(wfCeilDb - 10, max(-140, wfFloorDb + Double(delta)))
        link.setManualRange(true, floor: wfFloorDb, ceil: wfCeilDb)
      case .wfCeil:
        wfCeilDb = max(wfFloorDb + 10, min(0, wfCeilDb + Double(delta)))
        link.setManualRange(true, floor: wfFloorDb, ceil: wfCeilDb)
      case .visualGain:
        visualGainDb = min(20, max(-20, visualGainDb + Double(delta)))
        link.visualGainDb = visualGainDb
      }
    }
    // Volume mode hands the crown to the native WKInterfaceVolumeControl; releasing the
    // SwiftUI focus lets that control become the sole crown consumer. Every other mode keeps
    // the crown here for tuning/zoom/brightness/contrast.
    .onChange(of: crownMode) { _, m in crownFocused = (m != .volume) }
    // Long-press anywhere on the waterfall for the control grid. Suppressed while locked.
    .onLongPressGesture(minimumDuration: 0.45) {
      guard !locked else { return }
      WKInterfaceDevice.current().play(.click)
      showMenu = true
    }
    .onAppear {
      crownFocused = true
      link.ping()          // tell the phone we're here — see below
      applyTone()
      cpuMeter.start()
    }
    // The pill's clock. Rows tick this ~16/sec while all is well; when the rows are
    // the very thing that stopped, the 4/sec state echo keeps it running — which is
    // exactly the moment it has to work. No timer of its own.
    .onChange(of: link.lastRowAt)   { _, _ in syncHint() }
    .onChange(of: link.lastStateAt) { _, _ in syncHint() }
    .onChange(of: scenePhase) { _, phase in
      // ★ Record the REAL scene state up front — this is the honest "is the wrist up" signal the
      // warning/glyph logic needs, independent of the lagging status string (see deliberatelyPaused).
      link.sceneActive = (phase == .active)
      // ★ RAISING YOUR WRIST IS BEING THERE. Without this the auto-stop clock would keep running
      //   through a listener who is watching the waterfall and touching nothing — which on a quiet
      //   band is most of the session.
      if phase == .active { link.noteActivity() }
      // ★ SUSPENDED OR KILLED? A log that ends on one of these lines was put to sleep; one that
      //   stops mid-tick was terminated. That distinction is the whole point of the last-breath
      //   file, and it costs one crumb per scene change.
      // ★★★ THE FOOTPRINT AT THE MOMENT OF SUSPENSION, because that is the number watchOS judges.
      //    A backgrounded watch app gets a far SMALLER allowance than a foreground one, so a
      //    process that is comfortable at 29MB while you are looking at it can be over the line
      //    the instant it is not. Series 6, 2026-07-29: died FIVE SECONDS after phase=inactive
      //    with audio confirmed playing — and the high-water crumb alone could not say what we
      //    were holding when it went. Now every scene change records it.
      // ★★★ AND WHAT THE AUDIO WAS DOING. The final line of a last-breath log is this one, and it
      //    could not say the single thing the suspension turns on: whether sound was still being
      //    produced when the wrist fell. "It was playing and watchOS reaped us anyway" (no
      //    background grant) and "it had already gone silent, so watchOS reaped a silent app"
      //    are different bugs that leave an IDENTICAL last line. See WatchAudio.stateLine.
      Vitals.crumb(String(format: "SCENE phase=%@ mem=%.1fMB %@", "\(phase)", CpuMeter.footprintMB(),
                          WatchAudio.current?.stateLine ?? "audio=none"))
      // ★ Coming back to the wrist is a FRESH INTENT — drop the Display shortcut rather than
      //   have the menu button behave oddly for a tweak made before the screen slept.
      if phase != .active { displayTweakAt = nil }
      // YOU LEFT — the mode ends, and the spike drops its spectrum socket (audio keeps
      // playing in the background, which is the whole point of WKBackgroundModes=[audio]).
      guard phase == .active else {
        crownMode = .tune
        // GRACE PERIOD, user-selectable (ControlMenu → WRIST DOWN). Don't drop the spectrum the
        // instant the wrist falls — a quick glance away shouldn't cost a full reconnect on the
        // way back. Off (0) keeps the waterfall running with the wrist down (costs battery);
        // otherwise suspend after the chosen number of seconds. Audio plays throughout either
        // way (WKBackgroundModes=[audio]); this only defers dropping the waterfall socket.
        guard wristTimeout > 0 else { return }   // Off — never drop
        let work = DispatchWorkItem { link.suspend() }
        suspendWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + wristTimeout, execute: work)
        return
      }
      // Back up. If the suspend was still pending we never actually dropped the socket — just
      // cancel it and carry on, no reconnect, no re-sync flash.
      suspendWork?.cancel()
      suspendWork = nil
      crownUsedAt = Date()
      applyTone()          // re-assert our settings (harmless if nothing was torn down)
      // ONE recovery entry for every "came back" case — wake() resets the retry backoff and
      // brings back only what actually died (nothing on a surviving glance, the spectrum socket
      // alone when audio stayed warm, or a full reconnect if the whole pipe went). This replaced
      // the old isBackground/else split, which after a LONGER background (into Settings, a suspend)
      // left the status in limbo so neither resume() nor reconnectIfNeeded() fired promptly and the
      // spectrum took an eternity to restore. waterfall.reset() keeps the pixels on screen through
      // the reopen so it still reads as instant.
      link.waterfall.reset()
      link.wake()
      link.ping()
    }
    // Row draining runs on the ALWAYS-MOUNTED root, NOT the waterfall Canvas. The Canvas
    // only mounts once everGotRow is true — but everGotRow only flips when a row drains, so
    // draining from inside the Canvas deadlocks on the placeholder ("Waiting for signal"
    // forever). The companion never hit this: its data path (WCSession) set everGotRow
    // independently of the render loop; ours drains on the render clock, so the tick has to
    // live somewhere that runs before the first row.
    .onReceive(driver) { _ in
      link.driverTick(now: ProcessInfo.processInfo.systemUptime)
    }
  }

  // ── Waterfall ──────────────────────────────────────────────────────────────

  /// WCSession delivers rows in BURSTS, not on a clock. So the renderer owns the
  /// scroll clock: it ticks the jitter buffer on a steady timeline, which drains
  /// queued rows at an even cadence and hands back a sub-row offset to glide by.
  /// Drawing on arrival — however you interpolate it — always lurches, because
  /// during a gap there is nothing to interpolate towards.
  /// ONE Canvas, ONE clock.
  ///
  /// Splitting the trace onto its own faster clock was tried and REVERTED. It could
  /// not work: both Canvases sat in the same view body observing the same
  /// @EnvironmentObject, so ANY published change — a row landing, either clock —
  /// invalidated the whole body and repainted BOTH. The clocks simply summed: a
  /// 12fps waterfall clock plus a 25fps trace clock plus 10 rows/sec measured as 45
  /// redraws/sec of everything, and CPU went 30% -> 42%. The decoupling was
  /// imaginary; only the cost was real.
  ///
  /// (Doing it properly would mean giving each Canvas its own View struct with only
  /// the state it needs, so SwiftUI can invalidate them independently. Worth it
  /// only if the trace's smoothness at 20fps proves inadequate — and it doesn't.)
  /// The waterfall Canvas's drawing, factored OUT of a `some View` computed property into a
  /// plain method so the 20fps repaint clock can live in its own child view (`WaterfallCanvas`)
  /// — see the note above. It reads only `link` (a reference type), so a captured closure over
  /// it always paints live data. No `frame` here: the child's own @State drives the repaint.
  private func drawWaterfall(_ ctx: GraphicsContext, _ size: CGSize) {
    let wf = link.waterfall
    let now = ProcessInfo.processInfo.systemUptime
    wf.tickTrace(at: now)
    wf.tickScroll(at: now)   // both every frame — smooth scroll

    // The spectrum gets a BAND of its own — the top third — and the waterfall takes the rest.
    let specH = (size.height / 3).rounded()
    // The frequency axis lives BETWEEN the spectrum and the waterfall (OWRX/SDR++ style): a thin
    // dead-black strip carrying ticks, labels and a band-plan colour wash.
    let tickerH: CGFloat = 18
    let wfTop = specH + tickerH

    if let img = wf.makeImage() {
      let rowPx = (size.height - wfTop) / Double(WaterfallBuffer.visible)
      let p = wf.progress
      var wctx = ctx
      wctx.clip(to: Path(CGRect(x: 0, y: wfTop,
                                width: size.width, height: size.height - wfTop)))
      wctx.draw(
        Image(decorative: img, scale: 1),
        in: CGRect(x: 0, y: wfTop - (1 - p) * rowPx,
                   width: size.width,
                   height: rowPx * Double(WaterfallBuffer.height))
      )
    }

    drawSpectrum(ctx, size, wf.specRow, peaks: wf.peakRow, height: specH)
    drawAxisStrip(ctx, size, top: specH, h: tickerH)
    drawVFO(ctx, size)   // through ALL: the trace, the axis and its history stay aligned
  }

  /// A thin spectrum trace across the top.
  ///
  /// The waterfall is a TIME view: judging how strong a signal is *right now* means
  /// eyeballing brightness, which is hard work on a small screen. A trace turns
  /// that into a height you can read at a glance.
  ///
  /// It renders the row the waterfall's top edge is currently showing, so the two
  /// are the same instant — spectrum on top, its own history flowing down beneath
  /// it. That only works because we scroll top-down.
  ///
  /// Occupies the top third. The clock lives up here too and reads as a label.
  private func drawSpectrum(_ ctx: GraphicsContext, _ size: CGSize, _ row: [Double],
                            peaks: [Double], height h: CGFloat) {
    let n = row.count

    // Solid black ground — the trace's own baseline, and what makes a thin line
    // read at a glance.
    ctx.fill(Path(CGRect(x: 0, y: 0, width: size.width, height: h)),
             with: .color(.black))

    guard n > 1 else { return }

    // Peak-preserving downsample to pixels: a narrow carrier must not fall
    // between two samples and vanish — the whole point is to SEE it spike.
    let cols = max(2, Int(size.width))
    var pts: [CGPoint] = []
    pts.reserveCapacity(cols)
    for c in 0..<cols {
      let a = n * c / cols
      let b = max(a + 1, n * (c + 1) / cols)
      var peak: Double = 0
      for i in a..<min(b, n) where row[i] > peak { peak = row[i] }
      let y = h - (CGFloat(peak) / 255) * (h - 2) - 1
      pts.append(CGPoint(x: CGFloat(c) * size.width / CGFloat(cols), y: y))
    }

    // ONE hue, taken from the palette, so the trace belongs to the same instrument
    // as the waterfall. Not white: white fights the system clock, which sits in
    // this band. The fill fades DOWNWARD, so it is at its most transparent where
    // the clock is — the clock stays legible over it and the trace stays readable
    // underneath.
    // The APP's spectrum colouring, ported: a 9-stop gradient sampled from the LUT
    // at index 90->235, hot at the top. It starts at 90, not 0, because black-based
    // palettes (Sonar) are near-invisible below that — so the fill's baseline
    // begins where the palette has actually picked up colour, and weak signals stay
    // visible while the trace still inherits the waterfall's hue.
    //
    // Uncapped brightness: the clock has its own scrim now, so even a near-white
    // palette can't be mistaken for it, and no palette has to be dimmed.
    let wf = link.waterfall
    let stops = (0...8).map { gi -> Gradient.Stop in
      let idx = Int((90 + (Double(gi) / 8) * 145).rounded())
      return .init(color: wf.lutColor(idx), location: 1 - Double(gi) / 8)
    }.reversed()

    var fill = Path()
    fill.move(to: CGPoint(x: 0, y: h))
    pts.forEach { fill.addLine(to: $0) }
    fill.addLine(to: CGPoint(x: size.width, y: h))
    fill.closeSubpath()
    ctx.fill(fill, with: .linearGradient(
      Gradient(stops: Array(stops)),
      startPoint: CGPoint(x: 0, y: 0), endPoint: CGPoint(x: 0, y: h)))

    // The outline is what you actually read a peak off — the palette's hot end.
    var line = Path()
    line.addLines(pts)
    ctx.stroke(line, with: .color(wf.lutColor(235)), lineWidth: 1.2)

    // PEAK HOLD — mirrored from the phone, in the VFO's colour (same as the phone).
    //
    // Drawn ON TOP of the trace, and in a DIFFERENT hue to it: the trace takes its
    // colour from the palette, so a peak line in the same family would read as part
    // of the same curve. The VFO colour is already the app's "this is a marker, not
    // the signal" colour, and the user picked it — so the peaks belong to the same
    // language as the needle rather than inventing another one.
    //
    // Peak-preserving downsample, same as the trace: a peak that falls between two
    // sample columns and vanishes is precisely the thing peak-hold exists to stop.
    if link.peakHold, peaks.count == n {
      var pk: [CGPoint] = []
      pk.reserveCapacity(cols)
      for c in 0..<cols {
        let a = n * c / cols
        let b = max(a + 1, n * (c + 1) / cols)
        var hi: Double = 0
        for i in a..<min(b, n) where peaks[i] > hi { hi = peaks[i] }
        let y = h - (CGFloat(hi) / 255) * (h - 2) - 1
        pk.append(CGPoint(x: CGFloat(c) * size.width / CGFloat(cols), y: y))
      }
      var peakLine = Path()
      peakLine.addLines(pk)
      // Thinner than the trace: it's a reference mark, not the signal itself.
      ctx.stroke(peakLine, with: .color(link.needle.opacity(0.9)), lineWidth: 0.9)
    }

    // Scrim behind the system CLOCK, same as the ticker and the frequency pill.
    //
    // watchOS draws the time itself and gives us no way to recolour or hide it — so
    // rather than dimming the trace to avoid clashing with white text (which would
    // punish every palette for the sake of Greyscale and Black Hot), give the clock
    // a dark backing of its own. It then stays legible over ANY trace colour, and
    // the trace keeps the palette's full brightness. Same scrim-not-glass logic as
    // the rest of the chrome.
    // Sits BELOW the top edge: the clock is not flush to the bezel, and a scrim
    // starting at y=2 cut through the digits about halfway down.
    //
    // IT CARRIES THE BATTERY TOO. This scrim already existed for the clock; when the
    // battery badge arrived it got a background of its own, and the two stacked — one
    // scrim visibly overlaid on another, which is the "two pills" you could see. There is
    // only ever ONE scrim up here, and this is it. Measured off the device: the clock's
    // digits start 58.8pt in from the right edge, so 0.47 of the width reaches past the
    // battery sitting to their left, and nothing wider is spectrum worth spending.
    //
    // 0.55 → 0.75. It was 0.55 when it only had to carry WHITE clock digits. It now also
    // carries the battery's LOW-BATTERY RED, which is a dark colour on a bright green
    // waterfall and needs a darker ground under it than white ever did. (It read fine back
    // when two scrims were accidentally stacked — 0.55 over 0.62 is an effective 0.83 —
    // which is the clue that told us the number, not the shape, was what was carrying it.)
    // A PILL AROUND THE CLOCK ONLY. The battery moved to the bottom-left, so the old half-width
    // (0.47) scrim was mostly darkening empty space — the "massive shading" WFM signals exposed.
    // Now it just hugs the clock digits (18→58.8pt from the right edge). The watchOS status glyphs
    // (car mode, location, recording) live top-LEFT and are colourful enough to read on the
    // waterfall unaided — and we can't know when one is shown, so we don't darken there.
    // ★★ SCALED, NOT MOVED. The four numbers below were hand-tuned on the Ultra 3 over many
    //    on-device round-trips and are LOCKED (see memory: watch_clock_pill_settled — "THIS
    //    DOES NOT MOVE AGAIN"). They were absolute points, which is right on a 410x502 Ultra
    //    and drifts off the clock on anything smaller: watchOS scales the status bar and the
    //    clock's own type with the watch, so a fixed 12pt inset is a different fraction of a
    //    368pt-wide Series 6. Reported there as "the pill is completely off the clock".
    //    ★ Scaling against the Ultra's geometry leaves THAT WATCH BYTE-IDENTICAL (ratio 1.0)
    //      and only adapts smaller ones. The tuned relationship is preserved, not re-guessed.
    //    ★ The 44mm/40mm values still want a screenshot check — that is how the originals were
    //      converged, and 1–2pt is perceptible here.
    // ★★★ REMOVED, 2026-07-30, DELIBERATELY — do not add it back without reading this.
    //
    //    The pill was hand-tuned on the Ultra 3 over many on-device round-trips and then scaled by
    //    screen width for smaller watches. That scaling is wrong in principle: the pill exists to
    //    sit behind the SYSTEM CLOCK, and watchOS keeps the status bar's type broadly constant
    //    while the screen changes — so on a 44mm (k≈0.9) the pill shrank while the clock did not,
    //    and it read as too small. Fixing that properly meant another screenshot-converged tuning
    //    pass per watch size, which is what made this the most expensive 54x26 rectangle in the app.
    //
    //    ★★ And it was darkening nothing. This is the SPECTRUM pane's top-right corner, which is
    //    background — the trace fills from the bottom. It only ever looked necessary in a
    //    screenshot taken with brightness cranked to maximum to force the trace up there, which is
    //    not a usable display. At any real setting the clock is already on black.
    //
    //    ★ If a bright palette ever does reach the top-right corner, the answer is a gradient the
    //    spectrum draws for itself — not a fixed rectangle that has to be re-tuned per watch.

    // Hairline under the band, so the trace's baseline and the waterfall's top
    // edge don't bleed into one another.
    ctx.stroke(
      Path { $0.move(to: CGPoint(x: 0, y: h)); $0.addLine(to: CGPoint(x: size.width, y: h)) },
      with: .color(.white.opacity(0.18)),
      lineWidth: 1
    )
  }

  /// The VFO. Always dead-centre — the phone crops the bin window around it — so
  /// this is a fixed mark and the signal slides under it as you tune.
  ///
  /// Deliberately NOT a port of the phone's acrylic pane. At ~184px wide a diffuse
  /// tinted panel just reads as a smudge and buries the signal underneath it. On a
  /// watch, crisp geometry beats soft geometry: a bright solid carrier, and the
  /// passband edges as 1px DASHED lines, so you can see the filter width without
  /// it competing with the waterfall for the same pixels.
  ///
  /// Colour and intensity come from the phone's own VFO settings, so the two
  /// screens agree — but intensity drives BRIGHTNESS here, not glow spread.
  /// Nothing is blurred: it would only smear the signal under the line, and it
  /// would re-blur 30x/sec on the watch GPU for the privilege.
  private func drawVFO(_ ctx: GraphicsContext, _ size: CGSize) {
    var x = size.width / 2
    let h = size.height
    let c = link.needle
    let k = max(0.2, link.needleI / 5)   // 1-10, 5 = the phone's stock look
    /* ★★★ EXCEPT ON AN ICOM WHOSE SCOPE IS FIXED. The radio's window is then pinned between edges its owner set and
     *  the VFO moves ACROSS it (or off it), so dead-centre would put the line on a frequency nobody is tuned to.
     *  Placed from the sweep's real edges (config centre ± span/2 — IcomRadio.vfoFraction); outside them, no
     *  carrier line at all, just a chevron at the edge the radio is tuned beyond. */
    if let ic = link.icom, ic.scopeFixed {
      guard let f = IcomRadio.vfoFraction(vfo: link.frequency, centre: link.scopeCentre, span: link.scopeSpan) else {
        guard link.scopeSpan > 0, link.scopeCentre > 0 else { return }
        let right = link.frequency > link.scopeCentre
        let ex: CGFloat = right ? size.width - 2 : 2
        let d: CGFloat = right ? -7 : 7
        let tri = Path { p in
          p.move(to: CGPoint(x: ex, y: h / 2))
          p.addLine(to: CGPoint(x: ex + d, y: h / 2 - 6))
          p.addLine(to: CGPoint(x: ex + d, y: h / 2 + 6))
          p.closeSubpath()
        }
        ctx.fill(tri, with: .color(c.opacity(0.9)))
        return
      }
      x = size.width * f
    }

    // ── Passband edges: 1px dashed, drawn at their TRUE offsets from the carrier.
    //    Not mirrored: on LSB both edges fall to the LEFT of the carrier, on USB
    //    both to the right, and CW is offset — mirroring a single width would draw
    //    every mode as AM.
    let pbSpan = (link.icom?.scopeFixed == true && link.scopeSpan > 0) ? link.scopeSpan : link.span
    if pbSpan > 0, link.filtHi != link.filtLo {
      let hzToPx = size.width / pbSpan
      let dash = StrokeStyle(lineWidth: 1, dash: [3, 3])
      for edge in [link.filtLo, link.filtHi] {
        let ex = x + edge * hzToPx
        guard ex > 1, ex < size.width - 1 else { continue }   // off-span: skip
        ctx.stroke(
          Path { $0.move(to: CGPoint(x: ex, y: 0)); $0.addLine(to: CGPoint(x: ex, y: h)) },
          with: .color(c.opacity(min(1, 0.75 * k))),
          style: dash
        )
      }
    }

    // ── The carrier: bright, solid, crisp. NO glow, NO blur — on a watch those
    //    only smear the signal sitting underneath the line. Intensity drives
    //    brightness, not spread.
    ctx.stroke(
      Path { $0.move(to: CGPoint(x: x, y: 0)); $0.addLine(to: CGPoint(x: x, y: h)) },
      with: .color(c.opacity(min(1, 0.55 + 0.09 * link.needleI))),
      lineWidth: 2.5
    )
  }

  /// Crown is in Volume or Zoom: a meter up the edge BESIDE the crown, its glyph
  /// beside it, and an X on the OPPOSITE edge to return to tuning.
  ///
  /// The meter sits next to the crown because that's the thing you're turning —
  /// your eye shouldn't have to cross the screen to see the effect of your finger.
  /// And the X goes opposite it so your hand isn't covering the way out.
  /// Double-Tap handler: rotate the crown through Tune → Zoom → Volume. Same idle timeout as the
  /// menu (crownUsedAt reset → the 30s lapse in the driver reverts to Tune). Ignored when locked.
  // ── Per-radio PIN helpers ───────────────────────────────────────────────────
  /// Whether this server is reached over TLS, for the verify call.
  private var radioTls: Bool {
    let u = link.lastConnect?.url ?? ""
    return u.hasPrefix("https") || u.hasPrefix("wss")
  }

  /// Tapped a locked radio: try the credential we already hold, and only ask if it does not open it.
  private func beginRadioUnlock(_ r: VibeRadio) {
    radioPinFailed = false
    let master = link.currentPin
    guard !master.isEmpty else { radioPinEntry = ""; pinRadio = r; return }
    radioPinChecking = true
    Task {
      let ok = await FrontDoor.verifyPin(host: link.lastConnect?.host ?? "", tls: radioTls,
                                         radioId: r.id, pin: master)
      radioPinChecking = false
      if ok {
        link.markRadioUnlocked(r.id, pin: master)
        link.chooseRadio(r, pin: master)
      } else {
        radioPinEntry = ""
        pinRadio = r
      }
    }
  }

  /// A typed PIN. ★★★ VERIFIED WITHOUT OPENING A STREAM — `/vibeserver/auth/verify` claims no
  /// listener slot, so a wrong guess costs the owner nothing and a shared dial is not dragged
  /// about on the way past. See FrontDoor.verifyPin.
  private func submitRadioPin(_ r: VibeRadio, _ pin: String) {
    guard !pin.isEmpty, !radioPinChecking else { return }
    radioPinFailed = false
    radioPinChecking = true
    Task {
      let ok = await FrontDoor.verifyPin(host: link.lastConnect?.host ?? "", tls: radioTls,
                                         radioId: r.id, pin: pin)
      radioPinChecking = false
      if ok {
        radioPinEntry = ""
        pinRadio = nil
        link.markRadioUnlocked(r.id, pin: pin)
        link.chooseRadio(r, pin: pin)
      } else {
        radioPinFailed = true
      }
    }
  }

  private func cycleCrownMode() {
    guard !locked else { return }
    crownMode = crownMode.nextPrimary
    crownUsedAt = Date()
    link.noteActivity()
    WKInterfaceDevice.current().play(.click)
  }

  private var crownOverlay: some View {
    // Self-clocking at 12fps ONLY while this overlay is on screen (crownMode != .tune), so the
    // exit-ring's 30s drain stays smooth now that the global frame clock no longer re-evaluates
    // the whole body. Bounded to crown-use windows — nothing ticks when it's dismissed.
    TimelineView(.periodic(from: .now, by: 1.0 / 12.0)) { _ in
    ZStack {
      // X on the edge OPPOSITE the crown, so your hand isn't over the way out.
      VStack {
        HStack {
          if crownOnRight { exitButton; Spacer() } else { Spacer(); exitButton }
        }
        Spacer()
      }

      // The meter hugs the crown's edge, vertically CENTRED and SHORT — the shape
      // Apple uses for its own volume indicator. A full-height bar with the glyph
      // stacked in a circle above it reads as furniture; this reads as an
      // indicator. The glyph sits inline to its left, unadorned.
      if crownMode == .volume {
        // NATIVE volume: hand the crown to WKInterfaceVolumeControl and show Apple's own
        // volume UI hugging the crown edge. (Frame is a first pass — dial in on device.)
        HStack {
          if crownOnRight { Spacer() }
          VolumeControl(focused: true)
            .frame(width: 36, height: 130)
          if !crownOnRight { Spacer() }
        }
      } else {
        // A FILLING RING with the mode glyph in the centre — matches the native volume
        // control's round, clearly-visible fill (the old thin edge-bar was hard to see).
        HStack {
          if crownOnRight { Spacer() }
          ring
          if !crownOnRight { Spacer() }
        }
      }
    }
    .padding(.horizontal, 8)
    .padding(.vertical, 10)
    }
  }

  /// The way out — wrapped in a COUNTDOWN RING showing the mode's remaining life.
  ///
  /// The timeout has to be visible, or it's just the crown changing its mind behind
  /// your back — which is exactly the "you must always know what a turn will do"
  /// problem the explicit mode was introduced to solve. A ring that drains says
  /// "this is about to end" without a word, and any turn of the crown refills it, so
  /// the thing that keeps the mode alive is the thing you can see keeping it alive.
  private var exitButton: some View {
    Button { crownMode = .tune } label: {
      ZStack {
        Circle()
          .stroke(.white.opacity(0.18), lineWidth: 2)
        Circle()
          .trim(from: 0, to: crownRemaining)
          .stroke(meterTint, style: StrokeStyle(lineWidth: 2, lineCap: .round))
          .rotationEffect(.degrees(-90))          // drain from 12 o'clock
        Image(systemName: "xmark")
          .font(.system(size: 13, weight: .bold))
          .foregroundStyle(.white)
      }
      .frame(width: 30, height: 30)
      .contentShape(Circle())
    }
    .buttonStyle(.plain)
  }

  /// 1 → full life, 0 → about to lapse. Recomputed on the render clock we already run
  /// (`frame` ticks at 20fps), so the ring drains smoothly without its own timer.
  private var crownRemaining: CGFloat {
    let left = Self.crownIdleTimeout - Date().timeIntervalSince(crownUsedAt)
    return CGFloat(min(1, max(0, left / Self.crownIdleTimeout)))
  }

  /// Turned very recently → the ring "pops": it rests SMALL and springs up the instant you
  /// operate it, exactly like the native volume indicator, then settles back.
  private var ringActive: Bool { Date().timeIntervalSince(crownUsedAt) < 0.5 }

  /// A FILLING RING with the mode glyph centred inside — the shape the native volume control
  /// uses, and far more visible than the old hairline bar. Fills clockwise from the top by
  /// meterValue (0…1); sits on the crown's edge, the thing you're turning. Sized to match the
  /// native volume control (small at rest, pops on use).
  private var ring: some View {
    ZStack {
      Circle().stroke(.white.opacity(0.20), lineWidth: 3.5)
      Circle()
        .trim(from: 0, to: max(0.001, min(1, meterValue)))
        .stroke(meterTint, style: StrokeStyle(lineWidth: 3.5, lineCap: .round))
        .rotationEffect(.degrees(-90))
      Image(systemName: crownMode.glyph)
        .font(.system(size: 14, weight: .semibold))
        .foregroundStyle(meterTint)
    }
    .frame(width: 40, height: 40)
    .scaleEffect(ringActive ? 1.0 : 0.78)
    .animation(.spring(response: 0.28, dampingFraction: 0.55), value: ringActive)
  }

  private var meterTint: Color {
    switch crownMode {
    case .brightness:   return .yellow
    case .contrast:     return .white
    case .autoContrast: return .orange
    case .wfFloor, .wfCeil: return .orange
    case .visualGain: return .mint
    // Muted must be unmistakable at a glance: the bar still shows the level the phone
    // will return to, but nothing is coming out of it.
    case .volume:     return link.muted ? .red : .green
    default:          return .cyan
    }
  }

  /// Zoom has no natural 0..1, so we place the current span on a LOG scale between
  /// "as tight as it gets" and "wide" — which is how zoom actually feels, and it's
  /// what the phone's own zoom drum does in octaves.
  private var meterValue: Double {
    switch crownMode {
    // -1…+1 mapped onto the bar, so centre = "no change from the phone".
    case .brightness:   return (wfBright + 1) / 2
    case .contrast:     return (wfContrast + 1) / 2
    case .autoContrast: return wfManualRange ? 0.001 : wfAutoContrast / 20
    // Floor spans -140…0, ceiling the same — so the ring reads as "where in the usable
    // range am I", which is the only thing a ring can usefully say about a dB figure.
    case .wfFloor:      return (wfFloorDb + 140) / 140
    case .wfCeil:       return (wfCeilDb + 140) / 140
    case .visualGain:   return (visualGainDb + 20) / 40
    // The iPhone's REAL system volume — so a phone sitting at 50% reads half a bar, not
    // a full one. That lie is the entire reason this feature was rebuilt.
    case .volume:     return link.volume
    case .zoom:
      guard link.span > 0 else { return 0 }
      let lo = log2(2_000.0), hi = log2(4_000_000.0)
      let t = (log2(link.span) - lo) / (hi - lo)
      return min(1, max(0, 1 - t))     // full bar = zoomed right in
    case .tune:
      return 0
    }
  }


  /// nil = healthy. Otherwise, WHICH HOP is rough.
  ///
  /// Driven by the frame clock, so it appears without needing its own timer — and
  /// when the ROWS stop, the 4/sec state echo keeps the redraws coming, which is
  /// exactly when this matters most.
  ///
  /// A ROUGH LINK, not a dead one — say so and KEEP DRAWING. Rows going quiet is a
  /// normal thing for a watch on the end of Bluetooth; throwing a black box over
  /// perfectly good data because of it is not.
  ///
  /// This is the raw reading. `hint` is the debounced one that reaches the screen.
  /// Server-link health for the status glyph — DERIVED from the same hint/gap signals as the
  /// pill so the two can never disagree. NOT from `link.level`: that's the tuned station's RF
  /// strength (the readout gradient), a different meter — a strong station on a dying link must
  /// still show red.
  private var linkQuality: LinkQuality {
    if link.transport == .none { return .down }
    if stalledMessage != nil { return .down }            // no server connection at all
    let gapQ: LinkQuality
    if hint == nil {
      gapQ = .good                                        // healthy, rows fresh
    } else {
      let gap = link.lastRowAt.map { Date().timeIntervalSince($0) } ?? 0
      gapQ = gap > hintRowGap ? .poor : .degraded         // stopped vs jerky-but-flowing
    }
    // Take the WORSE of "are rows arriving on time" and "how much did we have to throttle to
    // keep them arriving on time". Without this, Link Management doing its job would turn the
    // glyph green on a link bad enough to need the emergency rung.
    let throttleQ: LinkQuality = link.throttleRung >= 3 ? .poor
                               : link.throttleRung == 2 ? .degraded
                               : .good
    return [gapQ, throttleQ].max(by: { $0.severity < $1.severity }) ?? gapQ
  }

  private func qualityTint(_ q: LinkQuality) -> Color {
    switch q {
    case .good:     return .green
    case .degraded: return .yellow
    case .poor:     return .red
    case .down:     return .red
    }
  }

  /// What the watch is connected THROUGH. `.other` (the iPhone relay) → iphone; see transportFor.
  ///
  /// ★ ONLY THE iPHONE GLYPH CHANGES COLOUR. The watch's own Wi-Fi and cellular
  /// have ample headroom for anything a server can send, and we have no way of
  /// knowing what they are capable of anyway — the server glyph already reports
  /// quality there. The Bluetooth relay is the one link that runs out.
  /// `link.relayLoad` is 0 on every other transport, which enforces that here.
  ///
  /// ★★ WHAT GREEN ACTUALLY PROMISES: "this much data is comfortable for a
  /// Bluetooth link IN GOOD CONDITIONS — phone near the watch." It is a
  /// throughput reading against a fixed ceiling, and the real ceiling collapses
  /// as you walk away from the phone. So a struggling link at the edge of range
  /// can sit under 20 KB/s and stay green on demand alone; that case is caught
  /// by folding reconnects into relayLoad instead (see SpikeLink), because a
  /// dropped socket is evidence no byte counter can produce.
  @ViewBuilder private var methodGlyph: some View {
    switch link.transport {
    case .iphone:
      Image(systemName: "iphone")
        .foregroundStyle(relayTint)
        // Past the limit it BREATHES — a colour alone is easy to miss on a
        // wrist, and this is the moment the user needs to act (switch to the
        // watch's own Wi-Fi). Reuses the shared `pulse`, so there is still only
        // one breathing rhythm on screen.
        .opacity(link.relayLoad >= 1 ? pulse : 1)
        // The EWMA behind relayLoad already smooths the meter; this just keeps
        // the colour itself from stepping between published values.
        .animation(.easeInOut(duration: 0.4), value: link.relayLoad)
    case .wifi:     Image(systemName: "wifi")
    case .cellular: Image(systemName: "antenna.radiowaves.left.and.right")
    case .none:     Image(systemName: "xmark").foregroundStyle(.red)
    }
  }

  /// A CONTINUOUS green→red fade as the relay approaches its ceiling.
  ///
  /// ★ Green at rest, not the usual white. An untinted glyph that snapped to
  /// green the instant it crossed 20 KB/s would read as a state CHANGE at the
  /// very moment we want to say "still fine, but climbing" — the scale has to
  /// start somewhere and be continuous, or the first step of the fade is the
  /// loudest thing on it.
  ///
  /// Linear hue 0.33→0.0 over 20→30 KB/s gives the intended progression:
  /// 21 yellow-green · 25-26 amber · 28-29 nearly red · 30 red and breathing.
  /// Only ever seen on the iPhone relay — relayLoad is 0 on wifi/cellular.
  private var relayTint: some ShapeStyle {
    let l = max(0, min(1, link.relayLoad))
    return AnyShapeStyle(Color(hue: 0.33 * (1 - l), saturation: 0.95, brightness: 1.0))
  }

  /// How WELL the server link is holding — the phone app's instance triangle, tinted, X when down.
  /// ★ SETTLING: an INDETERMINATE indicator while Link Management works out what this connection
  ///   will carry (Stuart). For the first few seconds we genuinely do not know the sustainable
  ///   rate — drawing a settled bar count then would be a guess dressed as a measurement, and the
  ///   waterfall is deliberately slower meanwhile, so a green three-bar would also read as a lie.
  ///
  ///   It cycles through the quality tints while breathing, then SETTLES on the truth: green if the
  ///   link earned full rate, red if it starved. Same idea as a Wi-Fi glyph cycling while it
  ///   associates — the animation says "asking", not "bad".
  private var settleTints: [Color] { [.green, .yellow, .orange, .red, .orange, .yellow] }

  @ViewBuilder private var qualityGlyph: some View {
    let q = linkQuality
    Group {
      if link.linkSettling {
        // Cycle: index advances off the same 12Hz clock the rest of the chrome breathes on.
        // ★★★ Int64, and reduce BEFORE converting. On arm64_32 — every watch below
        // watchOS 27, which today is every watch not on the beta — Swift's `Int` is
        // 32 bits, and `timeIntervalSinceReferenceDate * 3` is ~2.42e9, past Int32.max
        // (2.147e9). Converting an out-of-range Double to Int TRAPS, so this line was a
        // guaranteed crash the instant the link began settling.
        // ★ It has been overflowing since 2023-09-08 — before that the product still fitted
        // in 32 bits, which is why it ever worked. Invisible on the Ultra 3 (watchOS 27,
        // arm64, 64-bit Int), and that is the only watch we had.
        // ★★ Symptom trail, 2026-07-29 Series 6: Kiwi died at connect, VibeServer and FM-DX
        // on or just after connect, and OWRX ran beautifully until one stutter set
        // linkSettling — then it crashed. Same line every time.
        let i = Int(Int64(Date().timeIntervalSinceReferenceDate * 3) % Int64(settleTints.count))
        InstanceNodes()
          .stroke(settleTints[i],
                  style: StrokeStyle(lineWidth: 1.6, lineCap: .round, lineJoin: .round))
          .frame(width: 15, height: 15)
      } else if q == .down {
        Image(systemName: "xmark").foregroundStyle(.red)
      } else {
        InstanceNodes()
          .stroke(qualityTint(q),
                  style: StrokeStyle(lineWidth: 1.6, lineCap: .round, lineJoin: .round))
          .frame(width: 15, height: 15)
      }
    }
    // Breathe while settling OR while a warning pill is up — reuses the pill's own `pulse`, so
    // glyph and pill stay in lockstep and there is only ever one breathing rhythm on screen.
    .opacity((hint != nil || link.linkSettling) ? pulse : 1)
    .animation(.easeInOut(duration: 0.35), value: link.linkSettling)
  }

  private var rawHint: LinkHint? {
    guard stalledMessage == nil else { return nil }   // the hard overlay owns it
    guard link.everGotRow else { return nil }         // a cold boot is not a fault
    if link.icom?.quiet == true { return nil }    // ★ an Icom keyed / off CI-V — its banner owns it

    let now = Date()
    let stateFresh = link.lastStateAt.map { now.timeIntervalSince($0) < hintStateFresh } ?? false
    let gap = link.lastRowAt.map { now.timeIntervalSince($0) } ?? 0

    // 1. The phone TOLD us it is rebuilding the link. Outranks everything below:
    //    of course the rows have stopped — that is what a reconnect IS.
    if stateFresh, link.why == "reconnecting" { return .reconnecting }

    // ★ SETTLE WINDOW (Stuart): while the Link Manager is still working out the rate on a fresh
    //    connect, the meter reads low — that is initialising, not a poor link.
    if link.linkSettling { return .initialising }

    // 2. The phone's own link to the server is poor. Shown even while rows are
    //    STILL ARRIVING — jerky-but-working is precisely the case a row-gap
    //    trigger cannot see, and the case the user most wants explained.
    if stateFresh, link.serverLink <= 1 { return .serverHop }

    // Below here, something must actually have stopped.
    guard gap > hintRowGap else { return nil }

    // 3. The phone says its own hop is fine, and it is still answering us — so the
    //    rows are dying between the pocket and the wrist.
    if stateFresh { return .wristHop }

    // 4. The phone has gone quiet on the state channel too, so the whole WCSession
    //    pipe is suspect and we know nothing about the far hop. Say only that.
    return .indeterminate
  }

  /// The pill: a miniature diagram of the two-hop chain with the troubled link
  /// marked. The previous text strings are kept beside each case as the canonical
  /// meaning — the diagram asserts exactly that sentence and nothing more.
  @ViewBuilder
  private func hintPill(_ h: LinkHint) -> some View {
    let glyphs: [String] = {
      switch h {
      // "Reconnecting to server" — the circular-arrows glyph IS the universal
      // reconnecting sign, so it needs no marked link.
      // ("@instance" = the triangle-node server mark, not an SF Symbol — see the ForEach below.)
      case .reconnecting:   return ["arrow.triangle.2.circlepath", "@instance"]
      case .initialising:   return ["arrow.triangle.2.circlepath", "@instance"]
      // "Server link rough — spectrum erratic"
      case .serverHop:      return ["@instance", "wifi.exclamationmark", "iphone"]
      // "Watch link weak — spectrum erratic"
      case .wristHop:       return ["iphone", "wifi.exclamationmark", "applewatch"]
      // "Link poor" — nothing more is honestly known.
      case .indeterminate:  return ["wifi.exclamationmark"]
      }
    }()
    // The glyph row says WHICH HOP is bad; the caption says WHAT IS HAPPENING. The diagram alone
    // asked the user to decode it mid-glance — on a wrist, with the thing already going wrong.
    let caption: String = {
      switch h {
      case .reconnecting:  return "Reconnecting…"
      case .initialising:  return "Initialising…"
      case .serverHop:     return "Server link poor"
      case .wristHop:      return "Watch link weak"
      case .indeterminate: return "Link poor"
      }
    }()
    VStack(spacing: 1) {
    HStack(spacing: 3) {
      ForEach(Array(glyphs.enumerated()), id: \.offset) { _, g in
        Group {
          // The server is the triangle-node mark everywhere else in the app (status glyph,
          // phone app instance icon) — no SF Symbol matches it, so draw the Shape instead of
          // reaching for `server.rack` and having two different pictures of the same thing.
          if g == "@instance" {
            InstanceNodes()
              .stroke(.white, style: StrokeStyle(lineWidth: 1.6, lineCap: .round, lineJoin: .round))
              .frame(width: 12, height: 12)
          } else {
            Image(systemName: g)
              .font(.system(size: 11, weight: .semibold))
              .foregroundStyle(.white)
          }
        }
        // The marked link pulses gently so it reads as a LIVE problem rather
        // than a static badge. Opacity only — nothing per-frame or laid out.
        .opacity(g == "wifi.exclamationmark" ? pulse : 1)
      }
    }
      Text(caption)
        .font(.system(size: 9, weight: .semibold))
        .foregroundStyle(.white)
        .lineLimit(1).minimumScaleFactor(0.8)
    }
    .padding(.horizontal, 8)
    .padding(.vertical, 3)
    // A capsule is for one line; two rows need corners that don't bow the text off the edges.
    .background(.orange.opacity(0.85), in: RoundedRectangle(cornerRadius: 9))
    // VoiceOver gets the words the sighted user no longer needs.
    .accessibilityElement(children: .ignore)
    .accessibilityLabel({
      switch h {
      case .reconnecting:  return "Reconnecting to server. Tuning still works."
      case .initialising:  return "Getting the spectrum going. Tuning still works."
      case .serverHop:     return "iPhone's link to the server is poor. Spectrum erratic. Tuning still works."
      case .wristHop:      return "Watch link to iPhone is weak. Spectrum erratic. Tuning still works."
      case .indeterminate: return "Link poor. Spectrum erratic."
      }
    }())
    .onAppear  { withAnimation(.easeInOut(duration: 1).repeatForever(autoreverses: true)) { pulse = 0.5 } }
    .onDisappear { pulse = 1 }
  }

  /// Promote a raw reading to the screen only once it has HELD, and retire it only
  /// after it has been up long enough to read. Without this, a marginal link strobes
  /// the pill on every late frame.
  ///
  /// Driven by the row and state clocks, so it needs no timer of its own.
  private func syncHint() {
    let now = Date()
    // Same reason as stalledMessage: a deliberate power-save suspend is not a rough link. But ONLY
    // when actually wrist-down — a wrist-up spectrum that can't recover on a weak link must still
    // raise the hint (deliberatelyPaused, not isBackground).
    if link.deliberatelyPaused { hint = nil; shownSince = nil; return }
    guard let c = rawHint else {
      // Healthy again — but a pill that flashed up for 200ms is worse than none, so
      // hold it for its minimum read time before retiring it.
      if let shown = shownSince, now.timeIntervalSince(shown) < hintHold { return }
      hint = nil
      shownSince = nil
      return
    }
    guard heldLongEnough(c, now: now) else { return }
    if hint != c { hint = c; shownSince = now }
  }

  /// Facts the PHONE ASSERTS — it is reconnecting; its own link to the server is
  /// poor — are shown at once. They arrive already debounced (the phone's link meter
  /// only emits on a CHANGE, off jitter/RTT moving averages) and the phone pushes a
  /// state echo the moment either flips. There is nothing to wait for and nothing
  /// that can strobe.
  ///
  /// Facts the WATCH INFERS FROM SILENCE must wait, because one late frame is not a
  /// fault. Measure from the moment the condition BECAME true (lastRowAt + the gap
  /// threshold), not from the moment we noticed it: when the rows are the very thing
  /// that died, this view is only redrawing on the phone's 4s heartbeat, and dating
  /// the debounce from the observation would cost a whole heartbeat — the pill would
  /// arrive eight seconds into the problem it exists to explain.
  private func heldLongEnough(_ h: LinkHint, now: Date) -> Bool {
    switch h {
    case .reconnecting, .initialising, .serverHop:
      return true
    case .wristHop, .indeterminate:
      guard let t = link.lastRowAt else { return false }
      return now.timeIntervalSince(t) >= hintRowGap + hintDebounce
    }
  }

  /// nil = healthy. Otherwise, WHY there's nothing moving — and the phone TELLS us
  /// which, rather than leaving us to guess from silence.
  ///
  /// "No spectrum from iPhone" was a symptom, not a diagnosis: a paused socket, a
  /// stalled renderer, a wedged link and a stale build all produce exactly the same
  /// blank screen, and that ambiguity cost hours of chasing. The state channel keeps
  /// working in every one of those cases except the last (it's why the frequency kept
  /// updating), so it carries the reason with it.
  /// THE CONNECTION, IN PLAIN ENGLISH.
  ///
  /// Connecting to an SDR server is a multi-step negotiation — authenticate, register the session,
  /// open audio, then open the spectrum — and on a watch over Bluetooth it is not instant. With
  /// nothing on screen but a still waterfall, a user cannot tell "working on it" from "broken", and
  /// assumes broken. These are the same lines we used as developer diagnostics; they turned out to
  /// be exactly what a user wants too, just not phrased for one. Like a page-load bar: the point is
  /// not the detail, it is that something is visibly happening.
  ///
  /// `working` drives the styling — a step in progress is informational (white, with a spinner), a
  /// refusal is a problem (orange). Everything reads as a warning if it is all one colour.
  private var connectionStatus: (text: String, working: Bool)? {
    guard var r = connectionStatusBase else { return nil }
    // ★ The sticky VibeServer auth reason (code @ host). Appended rather than substituted so the
    //   ladder's own wording is untouched — see SpikeLink.vibeDiag for why it cannot live in
    //   `status`. Empty for everyone who is not chasing a LAN failure.
    if !link.vibeDiag.isEmpty { r.text += " · \(link.vibeDiag)" }
    return r
  }

  private var connectionStatusBase: (text: String, working: Bool)? {
    let s = link.backendStatus
    guard !s.isEmpty, s != "live", s != "idle" else { return nil }

    // Live developer read-outs (OWRX's KB/s + fft + cpu line, secondary-decoder debug). Never
    // user-facing — they are numbers for us, noise for everyone else.
    if s.contains("KB/s") || s.contains("cpu:") || s.hasPrefix("sec=") { return nil }

    // ★★ COMING BACK FROM WRIST-DOWN. Ahead of every other reading, because the status string
    //    still says "background"/"reconnecting" while our own socket reopens and both of those
    //    read as a fault the user did not cause. SpikeLink drops the latch the moment a row
    //    lands, or after 10s if it never does — so a genuine failure still surfaces.
    if link.resumingFromPause { return ("Resuming from power saving…", true) }

    switch s {
    case "starting":              return ("Starting up…", true)
    case "authenticating":        return ("Checking your PIN…", true)
    case "registering":           return ("Registering with the server…", true)
    case "connecting":            return ("Connecting to the server…", true)
    // On the FIRST connect nothing has "dropped" — the client is just still coming up. Only call it a
    // drop once a session has actually existed (everGotRow).
    case "reconnecting":          return link.everGotRow ? ("Connection dropped — reconnecting…", true)
                                                         : ("Connecting to the server…", true)
    case "retrying (ws)…":        return ("Reconnecting…", true)
    case "switching profile…":    return ("Switching profile…", true)
    // Wrist DOWN = a genuine power-save pause (benign). Wrist UP but the status still says
    // background = the spectrum is trying to come back on a weak link and can't — say THAT instead
    // of blaming power-saving for a black screen the user is looking at.
    case "background · audio only":
      return link.deliberatelyPaused ? ("Paused to save power · audio playing", true)
                                      : ("Spectrum reconnecting — signal weak…", true)
    case "no wifi — using phone": return ("No Wi‑Fi — going through your iPhone", true)
    case "refused":               return ("The server refused the connection", false)
    case "can't reach server":    return ("Can't reach that server", false)
    case "bad server URL":        return ("That server address doesn't look right", false)
    case "not a VibeServer?":     return ("That doesn't look like a VibeServer", false)
    case "no HTTP response":      return ("No answer from the server", false)
    default: break
    }
    // SOCKET-LEVEL FAILURES. AudioSocket reports raw state ("kiwi-snd ws waiting: POSIXErrorCode
    // (rawValue: 53): Software caused connection abort") — a stack trace in a status line. The
    // errno IS the useful part, so translate it rather than dropping it.
    // ★★★ ANY raw socket state, not just the two we happened to have seen. AudioSocket emits
    //   "<name> ws ready [wifi]", "ws cancelled", "ws failed: …", "ws recv: …" and assigns them
    //   straight to `status` before the first frame — and the fallback at the end of this function
    //   passes an unrecognised status through VERBATIM. So "kiwi-snd ws cancelled" was appearing
    //   on screen, which is the single clearest way to make a shipping app look like a debug
    //   build. Catching only "ws waiting" left every other lifecycle word to leak.
    if s.contains(" ws ") || s.contains("POSIXErrorCode") {
      let posix: [Int: String] = [
        51: "The network is unreachable",
        53: "The server dropped the connection",   // ECONNABORTED
        54: "The server closed the connection",    // ECONNRESET
        60: "The server stopped responding",       // ETIMEDOUT
        61: "The server refused the connection",   // ECONNREFUSED
        64: "The server is down",
        65: "Can't reach the server",
      ]
      if let m = s.range(of: #"rawValue: (\d+)"#, options: .regularExpression),
         let code = Int(s[m].replacingOccurrences(of: "rawValue: ", with: "")),
         let msg = posix[code] {
        return ("\(msg) — retrying…", true)
      }
      // ★ Before the first frame a socket that is merely OPENING is not "reconnecting" — saying so
      //   on a first connect invents a failure that hasn't happened.
      if s.contains("ready") || s.contains("setup") || s.contains("preparing") {
        return ("Connecting…", true)
      }
      return ("Reconnecting to the server…", true)
    }
    if s.hasPrefix("retrying (fresh session)") { return ("Retrying with a fresh session…", true) }
    // ★ "retrying (ws)…" — the transport's name is ours, not the user's. Any other retry reads the
    //   same way to them, so say the one thing that is true of all of them.
    if s.hasPrefix("retrying")                 { return ("Retrying…", true) }
    if s.hasPrefix("reconnect ")               { return ("Reconnecting…", true) }
    if s.hasPrefix("connection failed:")       { return ("Couldn't connect", false) }
    // An HTTP refusal carries THE SERVER'S OWN WORDS after the colon. Keep them: that sentence is
    // the only thing that tells a user whether they're banned, full, or simply mistyped something.
    if s.hasPrefix("HTTP "), let r = s.split(separator: ":", maxSplits: 1).last {
      return (r.trimmingCharacters(in: .whitespaces), false)
    }
    return (s, false)
  }

  private var stalledMessage: (icon: String, text: String)? {
    // ★ WE DID THAT ON PURPOSE. Wrist-down power saving drops the spectrum socket by design, so
    // rows stop — and every stall path then reports a FAULT: a "link rough" pill, then a
    // full-screen "Lost the server". Alarming the user about the app's own deliberate action is
    // worse than saying nothing. Audio is still playing; the calm `connectionStatus` pill
    // ("Paused to save power") carries it instead. (Found on-wrist 2026-07-19.)
    // ★ deliberatelyPaused, not isBackground: only suppress when the wrist is ACTUALLY down. On
    // wrist-up over a weak link the status still says "background" but the black screen is a real
    // problem the user is staring at — let the stall message through. (Shower repro 2026-07-23.)
    if link.deliberatelyPaused || link.resumingFromPause { return nil }
    // ★ An ICOM transmitting or off CI-V: the server froze the scope on purpose and the TX / not-answering banner
    //   says so. No "lost the server" over a radio that is simply keyed.
    if link.icom?.quiet == true { return nil }
    // A reconnect is NOT a hard fault on the standalone watch — the audio keeps playing and the
    // spectrum socket is coming back. Let the soft "Reconnecting" pill (rawHint) own it instead
    // of throwing up the black "spectrum stopped" box. (The companion's hard overlay is for a
    // lost watch↔phone link, which doesn't exist here.)
    if link.why == "reconnecting" { return nil }

    if !link.reachable {
      return ("iphone.slash", "Reconnecting to iPhone")
    }

    // ROWS BEAT ANY CLAIM. A waterfall that is drawing is PROOF the phone is on a
    // server, and no status message may contradict a fact we can see.
    //
    // This guard is the fix for a real bug: phoneStatus is only ever pushed when it
    // CHANGES, and the phone only announced 'ready' on the WATCH-DRIVEN launch path. So
    // a watch cold-boot that landed on 'pick' (favourites, but no default), followed by
    // the user simply connecting ON THE PHONE, left the status stuck at 'pick' forever —
    // and the wrist sat there telling the user to "Choose a server" over a live, tuning,
    // perfectly healthy waterfall. The phone now reports 'ready' on every connect, but a
    // stale claim must never be able to do this again, whatever the phone forgets to say.
    let rowsFlowing = link.lastRowAt.map { Date().timeIntervalSince($0) < 2.0 } ?? false

    // WHAT THE PHONE IS DOING. A cold launch is a BOOT, not a fault — reporting it as
    // a missing waterfall was both wrong and useless. The watch WAKES the phone (iOS
    // launches it straight into the background), so this state is normal, not an error.
    if !rowsFlowing {
      switch link.phoneStatus {
      case "starting":
        return ("hourglass", "Starting VibeSDR…")
      case "pick":
        // No default instance — but there ARE favourites. The wrist can choose.
        return ("@instance", "Choose a server\nLong-press → Servers")
      case "setup":
        // Nothing to connect to. Say so plainly rather than showing a dead screen.
        // ♥ is FAVOURITE. ★ is DEFAULT. Getting that backwards in the one message a
        // stranded user reads would send them to press the wrong button.
        return ("iphone", "Open VibeSDR on iPhone\nand ♥ a server")
      default:
        break
      }
    }
    // Rows may never have arrived at all (a cold start) — the phone's own status
    // above still applies, and is checked BEFORE this.
    guard let t = link.lastRowAt, Date().timeIntervalSince(t) > 2.0 else { return nil }

    // SPLIT THE FALLBACK. "No spectrum from iPhone" covered two completely different
    // faults and told us nothing:
    //   - the phone isn't answering AT ALL (state messages aren't arriving either), or
    //   - the phone says it IS sending rows, and they aren't reaching us.
    // The phone answers every ping (we heartbeat at 4s), so a stale state message is
    // itself a finding.
    let stateFresh = link.lastStateAt.map { Date().timeIntervalSince($0) < 8 } ?? false

    // The phone TOLD us it isn't sending — that's a fact, not a guess, so say it now.
    //
    // These `why`-driven overlays all imply a FRESH state message, i.e. the
    // WCSession command path is alive — so the "tuning still works" line is safe
    // here, and it matters: a user staring at a black overlay has no reason to try
    // the crown unless told. The "Watch link lost" / "iPhone not responding"
    // overlays below must NOT gain that line — there, the command path is itself
    // the casualty.
    if stateFresh {
      switch link.why {
      case "paused":
        return ("pause.circle", "iPhone paused the spectrum")
      case "reconnecting":
        // A recovery IN PROGRESS is not a failure, and must not be drawn as one.
        // The phone's watchdog budget is ~15s, so hold the pill (which leaves the
        // last frames on screen) and only escalate to a hard overlay past that.
        // Beyond ~45s, stop making excuses and fall through to the "idle" message.
        let recovering = Date().timeIntervalSince(t)
        if recovering < 20 { return nil }
        if recovering < 45 {
          return ("arrow.triangle.2.circlepath", "Reconnecting to server…\nTuning still works")
        }
        return ("dot.radiowaves.left.and.right", "iPhone lost the server\nTuning may still work")
      case "idle":
        // "iPhone isn't receiving" read as a WATCH-side fault, which is exactly
        // backwards: the wrist is fine, the phone's link to the server is the
        // casualty. Name the hop, and preserve the half of the app that still works.
        return ("dot.radiowaves.left.and.right", "iPhone lost the server\nTuning may still work")
      default:
        break
      }
    }

    // Otherwise it's the LINK. Be slow to call it dead: a bumpy Bluetooth link is
    // normal, and until it has been quiet for a good while the warning pill (which
    // leaves the waterfall on screen) is the better answer.
    guard Date().timeIntervalSince(t) > 10 else { return nil }
    // NAME THE RIGHT HOP. "Watch link lost" / "iPhone not responding" is COMPANION vocabulary —
    // it describes the watch↔phone leg, which in the standalone spike DOES NOT EXIST: we hold our
    // own sockets straight to the server (see SpikeLink.client). Blaming the watch for a server
    // that dropped us sends the user to fix the one thing that was working.
    if link.client != nil {
      return ("exclamationmark.triangle", "Lost the server\nSpectrum stopped")
    }
    return stateFresh
      ? ("exclamationmark.triangle", "Watch link lost\nSpectrum stopped")
      : ("iphone.slash", "iPhone not responding")
  }

  /// Nothing has ever arrived — which, on a COLD start, is the normal state for the
  /// first few seconds while the phone boots. So it says what the phone is DOING
  /// (`stalledMessage` carries the phone's own status) rather than reporting a fault:
  /// "Starting VibeSDR…", "Choose a server", "Open VibeSDR on iPhone and save a
  /// favourite". A boot is not an error, and a wrist that cries wolf on every launch
  /// teaches you to ignore it.
  /// Full-screen refusal/timeout card — a connection that will never complete. One button back
  /// to the picker so the user isn't stuck watching a dead "waiting for signal".
  private func refusalCard(_ msg: String) -> some View {
    ZStack {
      Color.black.opacity(0.92).ignoresSafeArea()
      VStack(spacing: 10) {
        Image(systemName: "antenna.radiowaves.left.and.right.slash")
          .font(.title3).foregroundStyle(.orange)
        Text("Couldn’t connect").font(.headline).foregroundStyle(.white)
        Text(msg).font(.caption2).foregroundStyle(.secondary)
          .multilineTextAlignment(.center).fixedSize(horizontal: false, vertical: true)
        Button { link.backToPicker() } label: {
          Text("← Back to servers").font(.footnote.weight(.semibold))
        }.tint(.orange).padding(.top, 2)
      }
      .padding(.horizontal, 14)
    }
  }

  private var placeholder: some View {
    // Prefer the LIVE step over "Waiting for signal": while a connection is still being negotiated,
    // naming what's happening is the difference between "it's working on it" and "it's broken".
    // ★ LIVE PROGRESS BEATS THE STALL MESSAGE. While we are actively reconnecting, "Lost the
    // server" is both less accurate and less reassuring than naming the step we are on — and it
    // is what the user stares at, so it must not be the pessimistic reading. `stalledMessage`
    // still wins when nothing is in flight (no server chosen, phone not running, genuinely dead).
    let working = connectionStatus.flatMap { $0.working ? $0.text : nil }
    let msg = working.map { ("dot.radiowaves.left.and.right", $0) }
      ?? stalledMessage
      ?? (link.reachable ? ("dot.radiowaves.left.and.right", "Waiting for signal")
                         : ("iphone.slash", "Open VibeSDR on iPhone"))
    // Sits clear of the floating padlock (bottom-left, 78pt up). The message is CENTRED and
    // wraps to more lines on a narrow screen, so on a 41mm it grew down into the lock. Lifting
    // the message is right rather than moving the lock: the lock is the one control that still
    // works while locked, so its position is load-bearing. (41mm simulator, 2026-07-19.)
    return VStack(spacing: 6) {
      // "@instance" = the triangle-node server mark (see hintPill) — the server is that
      // shape everywhere in the app, so it must not be a rack here.
      if msg.0 == "@instance" {
        InstanceNodes()
          .stroke(.secondary, style: StrokeStyle(lineWidth: 1.6, lineCap: .round, lineJoin: .round))
          .frame(width: 20, height: 20)
      } else {
        Image(systemName: msg.0)
          .font(.title3)
          .foregroundStyle(.secondary)
      }
      Text(msg.1)
        .font(.caption2)
        .foregroundStyle(.secondary)
        .multilineTextAlignment(.center)
    }
    .padding(.horizontal, 12)
    .padding(.bottom, 44)
  }

  // ── Frequency ticker ───────────────────────────────────────────────────────

  /// THE FREQUENCY AXIS, drawn as a strip BETWEEN the spectrum and the waterfall.
  ///
  /// This is where "where exactly is the signal" gets answered — OWRX and SDR++ both put the
  /// axis here for that reason. It is its OWN reserved dead-black band (nothing of the spectrum
  /// or waterfall renders behind it), full-bleed edge to edge, carrying:
  ///  - a band-plan colour WASH filling the strip (OWRX's coloured segments). The old code
  ///    forbade a wash — but only because the ticker used to float OVER the waterfall, where a
  ///    tint fought the trace. On dead black it reads cleanly and tells you the band at a glance.
  ///  - ticks + frequency labels at their TRUE x, with NO edge clamp: a label at the edge clips
  ///    at the bezel, exactly as the signal it sits over is already clipped off-screen.
  ///  - band-boundary bars at true x, sliding off/in as you tune.
  private func drawAxisStrip(_ ctx: GraphicsContext, _ size: CGSize, top: CGFloat, h: CGFloat) {
    let y0 = top, y1 = top + h

    // Dead-black base — the strip is carved space, not a window onto the waterfall.
    ctx.fill(Path(CGRect(x: 0, y: y0, width: size.width, height: h)), with: .color(.black))

    guard link.span > 0 else {
      // No span yet — still draw the hairline so the axis reads as a line.
      ctx.stroke(
        Path { $0.move(to: CGPoint(x: 0, y: y1)); $0.addLine(to: CGPoint(x: size.width, y: y1)) },
        with: .color(.white.opacity(0.18)), lineWidth: 1)
      return
    }
    // ★ An Icom in FIXED scope mode: the axis is the radio's fixed window, not one around the VFO (see drawVFO).
    let fixed = link.icom?.scopeFixed == true && link.scopeSpan > 0
    let (lo, hi) = IcomRadio.edges(vfo: link.frequency, centre: link.scopeCentre,
                                   span: fixed ? link.scopeSpan : link.span, fixed: fixed)
    let x = { (hz: Double) in (hz - lo) / (hi - lo) * size.width }

    // BAND-PLAN COLOUR WASH, PER SEGMENT. Each band paints only ITS OWN slice of the visible
    // span, so a boundary shows as two colours meeting (40m red | 41m broadcast blue at
    // 7.2 MHz) instead of the whole bar being one colour that flips as you cross. Drawn in plan
    // order so a ham band (listed after the broadcast band it sits inside) paints on top and
    // wins on overlap — the same "ham preferred" rule as the label. Gaps stay dead black.
    for b in BandPlan.bands where b.hi > lo && b.lo < hi {
      let x0 = max(0, x(max(b.lo, lo)))
      let x1 = min(size.width, x(min(b.hi, hi)))
      guard x1 > x0 else { continue }
      // Vibrancy: 0.30 read far too subtle on the actual display (a screenshot flatters it).
      // 0.62 makes the band segments clearly legible on the watch without drowning the ticks.
      ctx.fill(Path(CGRect(x: x0, y: y0, width: x1 - x0, height: h)),
               with: .color(b.color.opacity(0.62)))
    }

    // Hairline under the strip, so the axis and the waterfall's top edge don't bleed together.
    // (The spectrum already draws one at y0, the strip's top.)
    ctx.stroke(
      Path { $0.move(to: CGPoint(x: 0, y: y1)); $0.addLine(to: CGPoint(x: size.width, y: y1)) },
      with: .color(.white.opacity(0.18)), lineWidth: 1)

    let stepHz = tickStep(span: link.span)
    var hz = (lo / stepHz).rounded(.up) * stepHz
    while hz <= hi {
      let px = x(hz)
      // Tick at the BOTTOM of the strip, against the waterfall row it labels.
      ctx.stroke(
        Path { $0.move(to: CGPoint(x: px, y: y1 - 4)); $0.addLine(to: CGPoint(x: px, y: y1)) },
        with: .color(.white.opacity(0.6)), lineWidth: 1)
      var label = ctx.resolve(
        Text(tickLabel(hz, span: link.span))
          .font(.system(size: 8, weight: .medium, design: .rounded)))
      label.shading = .color(.white.opacity(0.85))
      // True x — labels clip at the bezel, they are not pulled back inboard.
      ctx.draw(label, at: CGPoint(x: px, y: y0 + (h - 4) / 2), anchor: .center)
      hz += stepHz
    }
    // (Band-boundary bars removed: the colour WASH now tells you the band, so the old
    // per-edge marker bars are redundant. bandLo/bandHi stay populated for later use.)
  }

  /// THE BAND, in words, in the strip beside the clock.
  ///
  /// A frequency alone tells you nothing unless you already know the band plan by heart —
  /// the phone says "20m Ham Band" under its waterfall, and the wrist had nowhere to say
  /// it at all. watchOS reserves this band whether we use it or not and the clock only
  /// occupies its right end, so this is the one piece of genuinely free space on a watch.
  ///
  /// Coloured by the band, so the label and the ticker underneath agree at a glance.
  private var bandLabel: some View {
    // Prefer a LIVE station name (RDS ps on FM broadcast) over the static band name — "BBC R2"
    // beats "FM Broadcast Band" when we know it. Falls back to the band name off-station.
    let station = link.stationName.trimmingCharacters(in: .whitespaces)
    /* ★★★ AND "GAIN AT MINIMUM" HERE, RATHER THAN AS A SECOND WARNING. Stuart's call: the watch
     *   already has the session-timeout notice, and "2 warnings may be too much" on a 41 mm
     *   screen — so this goes in a pill that is on screen anyway instead of competing for the
     *   same space or making anyone tap through a queue.
     * ★★★ AND A LIVE STATION NAME OUTRANKS IT, which is what keeps it honest. Minimum gain is
     *   sometimes CORRECT — 104.2 with a transmitter two miles away wants 0 dB — and on such a
     *   receiver RDS is decoding, so there IS a station name and this never appears. It shows up
     *   only when the radio is at minimum AND has nothing to show for it, which is exactly the
     *   case worth explaining. No timer needed: it goes when the gain comes up, or when a signal
     *   turns up to prove it was never deaf.
     * ★ Band name is what it displaces, and that is the right trade — knowing WHY the waterfall
     *   is empty beats being told which band it is empty on. */
    let deaf = (link.vibe?.gainIsAtMinimum ?? false) && station.isEmpty
    // ★★ AN ICOM: the RADIO's mode, by its own name ("USB-D", "RTTY-R"), leads the label — it is what the owner set
    //    at the radio and the one thing on this screen that says which mode you are hearing. No gain to be deaf at.
    let icomMode = link.icom.map { IcomRadio.modeLabel($0.modeNow) } ?? ""
    let label = !icomMode.isEmpty ? (link.bandName.isEmpty ? icomMode : "\(icomMode) · \(link.bandName)")
              : deaf ? "GAIN AT MINIMUM" : (station.isEmpty ? link.bandName : station)
    return Group {
      if !label.isEmpty {
        Text(label)
          // WHITE. It was drawn in the BAND'S colour, and that is a mistake this app has
          // a rule against: legibility comes from darkening, never from the accent. A
          // band-blue label 11pt tall on a dark strip is simply not readable — the colour
          // belongs on the boundary MARK, which is a shape and can carry it, not on the
          // text, which cannot.
          .font(.system(size: 10, weight: .semibold, design: .rounded))
          // ★ Amber only for the deaf case. The house rule is that legibility comes from
          //   darkening and never from the accent — but this one IS the message rather than a
          //   decoration on it, and it has the whole pill to itself.
          .foregroundStyle(deaf ? Color.orange : Color.white)
          .lineLimit(1)
          .minimumScaleFactor(0.7)
          .padding(.horizontal, 7)
          .padding(.vertical, 2)
          // Its own scrim now that it lives over the waterfall rather than inside the top
          // strip's gradient. Darkening, never frosting — the usual rule.
          .background(.black.opacity(0.62), in: Capsule())
      }
    }
  }

  /// A slim dark strip behind the clock's row, carrying the battery.
  ///
  /// The band NAME used to live up here too, and it was wrong twice over: the top of the
  /// screen is the NEWEST spectrum — the line that just arrived — and a label there covers
  /// exactly the data you are tuning by. It also stacked ABOVE the battery, so the battery
  /// shifted whenever the label appeared or vanished. The label has moved to the ticker,
  /// where the waterfall is already seconds old and nobody is reading it. The battery is
  /// pinned again, and cannot move.
  /// JUST THE BATTERY, in its own small dark pill, to the left of the clock.
  ///
  /// It carried a full-width dark strip for a while, and that was a mistake made for a
  /// reason that no longer exists: the strip was there to carry the BAND LABEL as well —
  /// and the label has since moved down to the ticker, where it belongs. What was left was
  /// a band of black across the newest rows of the spectrum, the ones you are actually
  /// tuning by, in order to darken one corner.
  ///
  /// A strip that also tried to wrap the clock was worse still: the clock is drawn by
  /// watchOS, outside our coordinate space and inside its own safe-area inset, and chasing
  /// it produced a badge that shifted about and grew a lump of black off its edge.
  ///
  /// So: one badge, one scrim, nothing else. It does not touch the spectrum it doesn't
  /// need to.
  /// THE CLOCK AND THE BATTERY, ON ONE SOFT DARK CORNER.
  ///
  /// It went through a full-width strip (which blacked out the newest rows of the spectrum
  /// — the ones you actually tune by — to darken one corner), and a hard pill that tried to
  /// WRAP the clock (which chased a badge watchOS draws in its own coordinate space, and so
  /// wandered and grew a lump of black off its edge). Both had EDGES, and every edge was a
  /// thing to get wrong.
  ///
  /// A radial fade has none. It is dark where the chrome is — the clock and the battery,
  /// side by side in the top-right — and simply gone before it reaches the spectrum. The
  /// two badges sit on one background, which is what makes them read as one thing rather
  /// than as a badge and a floating number.
  ///
  /// The dark is HELD at full strength out past the battery (~80pt from the corner) and
  /// only then allowed to fall away. A fade that starts falling immediately is either too
  /// weak at the badge or too deep into the waterfall — hold, then drop, and it can be both
  /// solid where it matters and gone where it doesn't.
  /// ONE CAPSULE, holding the battery AND the clock.
  ///
  /// Drawn at an EXPLICIT size rather than wrapped around its contents. The clock is drawn
  /// by watchOS, in its own coordinate space and inside its own safe-area inset — there is
  /// nothing here to lay out around it, so laying out around it was the mistake. A capsule
  /// of known width, pinned to the corner, simply passes underneath it.
  ///
  /// (A radial fade was tried instead and it reads as a smudge, not a badge: soft enough
  /// not to cost the spectrum anything is soft enough not to look deliberate.)
  private var topStrip: some View {
    ZStack(alignment: .topTrailing) {
      // MEASURED, not guessed. Off a device screenshot (Ultra 3, 205x251pt) the clock's
      // digits run 18.0 → 58.8 pt in from the right edge, centred on y = 27.3, and are
      // 10.7pt tall. Everything below is derived from those three numbers — which is why
      // there is no round number anywhere in it.
      //
      // Real estate is the whole problem here: every point this covers is a point of
      // spectrum, and every point it DOESN'T cover is chrome you can't read against a
      // bright waterfall. There is no slack to be sloppy with, so it is sized to the two
      // badges and nothing more: 7pt of air around them, and it stops.
      // NO BACKGROUND HERE. The waterfall Canvas has drawn a clock scrim since long before
      // the battery existed (see `waterfall`), and it now covers the battery as well. A
      // badge that brings its own is a second scrim stacked on the first — which is exactly
      // what you could see, and no amount of reshaping it would have helped.
      BatteryPill(level: link.battery, scrim: false)   // the canvas scrim darkens for us
        // The clock's leftmost pixel is 58.8pt in. 66 puts the battery's right edge 7pt
        // clear of it — enough to read as separate, not enough to waste.
        .padding(.trailing, 66)
        // Centred on the clock: 27.3 less half the pill's 13pt height.
        .padding(.top, 21)
    }
    // FILL THE SCREEN. Without this the ZStack shrinks to fit its own contents, and
    // `.topTrailing` then aligns them against nothing — the badge lands in the middle of
    // the waterfall, which is exactly what it did.
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
    .ignoresSafeArea()      // measure from the REAL edges, not from inside the inset
    .allowsHitTesting(false)
  }

  /// A 1/2/5 x 10^n step giving ~4 ticks across the span. Tick density therefore
  /// reacts to zoom instead of crowding as you narrow the span.
  private func tickStep(span: Double) -> Double {
    let raw = span / 4
    let mag = pow(10, floor(log10(raw)))
    let n = raw / mag
    let mult: Double = n < 1.5 ? 1 : n < 3.5 ? 2 : n < 7.5 ? 5 : 10
    return mult * mag
  }

  /// Labels must switch UNITS with the span — decimal places alone overflow a
  /// ~150px bar (CW at ~5kHz wants Hz; FM broadcast at ~2MHz wants 100s of kHz).
  private func tickLabel(_ hz: Double, span: Double) -> String {
    if span >= 1_000_000 { return String(format: "%.1fM", hz / 1_000_000) }
    if span >= 10_000    { return String(format: "%.0fk", hz / 1_000) }
    if span >= 1_000     { return String(format: "%.1fk", hz / 1_000) }
    return String(format: "%.0f", hz)
  }

  // ── Frequency + signal ─────────────────────────────────────────────────────
  //
  // The pill's BACKGROUND *is* the signal meter — same trick as the phone's
  // ControlsBar, so there's no separate bar stealing height. The fill is the
  // phone's own smoothed 0..1 level, drawn with the phone's own red->green ramp.

  private var readout: some View {
    // Hugs its content and centres, rather than stretching edge-to-edge with the
    // two figures pushed into opposite corners — the watch's rounded corners were
    // clipping them there.
    HStack(spacing: 8) {
      Text(formatFreq(link.frequency, step: link.step, unit: link.displayUnit))
        .font(.system(size: 15, weight: .semibold, design: .rounded))
        .monospacedDigit()
        // Shrink to fit rather than scroll. A marquee would be an animation
        // running behind the waterfall forever, for text that is only long in the
        // CW case; scaling costs nothing and is always readable at a glance.
        .lineLimit(1)
        .minimumScaleFactor(0.55)
        .outlined()          // legible over the bright SNR bar when the screen dims
      // Whatever the phone's meter says — S-meter, dBFS, SNR or FM-DX's dBf. We
      // do not choose the metric here; see WatchLink.meter.
      // ★ RESERVED WIDTH, or the SIGNAL BAR BREATHES. The pill's background IS the meter, and the
      //   HStack hugs its content — so a reading that gains characters ("S7" -> "S9+20") widens the
      //   pill and therefore the bar, which reads as the bar jumping on every peak. Very visible on
      //   a strong signal, and nothing to do with the level itself.
      //
      //   `monospacedDigit()` cannot fix it: it equalises DIGIT widths, but the character COUNT is
      //   what changes here. So reserve the widest reading with a hidden template and let the live
      //   text sit inside it — the pill then keeps one width while the value moves.
      ZStack(alignment: .trailing) {
        Text("S9+60")
          .font(.system(size: 11, weight: .semibold, design: .rounded))
          .monospacedDigit()
          .hidden()
        // Squelch closing (signal below the needle): the readout flips to a breathing red "SQL"; above
        // it → the meter figure returns. Uses the needle-scale signal (sqlSignal) so it matches the gate.
        if link.sql >= 0 && link.sqlSignal < link.sql {
          BreathingSQL()
        } else {
          Text(link.meter.isEmpty ? "—" : link.meter)
            .font(.system(size: 11, weight: .semibold, design: .rounded))
            .monospacedDigit()
            .foregroundStyle(.white.opacity(0.9))
            .outlined()
        }
      }
      .fixedSize()
      .layoutPriority(-1)   // the frequency wins the space
    }
    .padding(.horizontal, 12)
    .padding(.vertical, 4)
    .background(alignment: .leading) {
      GeometryReader { geo in
        let closed = link.sql >= 0 && link.sqlSignal < link.sql
        ZStack(alignment: .leading) {
          Color.black.opacity(0.55)                       // track + scrim in one
          // ★★ 12-02 (Stuart) the gradient spans the WHOLE bar at fixed zones; the level only reveals it (a mask)
          LinearGradient(
            stops: SignalGradient.stops,
            startPoint: .leading, endPoint: .trailing
          )
          .frame(width: geo.size.width)
          .mask(alignment: .leading) {
            Rectangle()
              .frame(width: geo.size.width * min(1, max(0, link.level)))
              .animation(.easeOut(duration: 0.12), value: link.level)
          }
          .opacity(closed ? 0.55 : 1)                     // dim while squelch is muting
          if link.sql >= 0 {
            let x = geo.size.width * min(1, max(0, link.sql))
            Rectangle().fill(.white.opacity(0.9)).frame(width: 4, height: geo.size.height).offset(x: x - 2)
            Rectangle().fill(Color(red: 1, green: 0.2, blue: 0.2)).frame(width: 2, height: geo.size.height).offset(x: x - 1)
          }
        }
      }
    }
    .clipShape(Capsule())
  }

  /// Two rules, and they're independent.
  ///
  /// UNIT IS INPUT-AWARE: whatever you last entered on the numpad is what it reads
  /// back in. Type 4582 kHz and you get "4582.000 kHz", not "4.582 MHz" —
  /// rendering everything ≥1MHz as MHz was technically right and practically
  /// wrong, because it threw away the frame of reference you were working in.
  /// (.auto keeps the old size-based behaviour until you've told us otherwise.)
  ///
  /// PRECISION FOLLOWS THE STEP: 3 decimals of MHz is 1kHz resolution, so on CW
  /// (1-10Hz steps) you literally could not see what you were tuning. The digits
  /// you get are the ones that can actually move.
  private func formatFreq(_ hz: Double, step: Double, unit: SpikeLink.DisplayUnit) -> String {
    if hz <= 0 { return "—" }

    let resolved: SpikeLink.DisplayUnit = {
      guard unit == .auto else { return unit }
      if hz >= 1_000_000 { return .mhz }
      if hz >= 1_000     { return .khz }
      return .hz
    }()

    switch resolved {
    case .mhz:
      let dp: Int
      switch step {
      case ..<10:    dp = 6      // 1Hz  — CW
      case ..<100:   dp = 5      // 10Hz
      case ..<1_000: dp = 4      // 100Hz
      default:       dp = 3      // 1kHz+
      }
      return String(format: "%.\(dp)f MHz", hz / 1_000_000)

    case .khz:
      let dp = step < 10 ? 3 : (step < 100 ? 2 : (step < 1_000 ? 1 : 0))
      return String(format: "%.\(dp)f kHz", hz / 1_000)

    case .hz, .auto:
      return String(format: "%.0f Hz", hz)
    }
  }
}

/// ★★★ THE BAR'S COLOUR ZONES ARE FIXED TO ITS SCALE (Stuart, 2026-12-02: "red amber green red … the colours should
/// blend but only at FIXED POINTS on the bar"): red, red → amber, amber → green, green, then a HARD edge to overload red.
/// The Swift twin of src/constants/sigBar.ts. The wrist gets the phone's bar level without its map, so the zones are
/// those of the app's DEFAULT bar — the SNR readout (appBarStops('snr'): 10 · 15 · 20 · 50 dB SNR → 0.133 · 0.267 ·
/// 0.40 · 0.95). On a phone set to the S-meter / dBFS readout they sit a little early; the colours never collapse.
/// ★★★ b101 NO OVERLOAD STOP ON THE WRIST: a VibeServer's meter now sends its DISPLAY SNR (sig.snrPk — peak over floor in
/// 100 Hz), where a strong local reads 50–65 dB as a matter of course, so the 0.95 edge painted healthy stations as
/// overloaded. An SNR cannot see a converter overloading; green runs to the top. (The phone's own 'snrpk' bar zones —
/// 18 · 26 · 35 dB → 0.347 · 0.56 · 0.80 — sit later than these; the wrist cannot tell which map the phone is on.)
enum SignalGradient {
  static let stops: [Gradient.Stop] = {
    let deep     = Color(red: 0xbb / 255, green: 0x11 / 255, blue: 0x00 / 255)
    let red      = Color(red: 0xff / 255, green: 0x44 / 255, blue: 0x00 / 255)
    let amber    = Color(red: 0xff / 255, green: 0xaa / 255, blue: 0x00 / 255)
    let green    = Color(red: 0x00 / 255, green: 0xdd / 255, blue: 0x44 / 255)
    return [.init(color: deep, location: 0),
            .init(color: red, location: 0.1333),
            .init(color: amber, location: 0.2667),
            .init(color: green, location: 0.40),
            .init(color: green, location: 1)]
  }()
}

extension View {
  /// A crisp black outline (4-way offset shadows) so light digits stay legible over the bright
  /// SNR bar — especially when the screen dims. Cheap: no blur, radius 0.
  func outlined(_ color: Color = .black, _ w: CGFloat = 0.9) -> some View {
    self
      .shadow(color: color, radius: 0, x:  w, y: 0)
      .shadow(color: color, radius: 0, x: -w, y: 0)
      .shadow(color: color, radius: 0, x: 0, y:  w)
      .shadow(color: color, radius: 0, x: 0, y: -w)
  }
}

/// The breathing red "SQL" that replaces the signal figure while squelch is muting (gate closed).
struct BreathingSQL: View {
  @State private var dim = false
  var body: some View {
    Text("SQL")
      .font(.system(size: 11, weight: .bold, design: .rounded))
      .monospacedDigit()
      .foregroundStyle(Color(red: 1, green: 0.3, blue: 0.3))
      .outlined()
      .opacity(dim ? 0.35 : 1)
      .onAppear { withAnimation(.easeInOut(duration: 0.65).repeatForever(autoreverses: true)) { dim = true } }
  }
}


/**
 * The owner's password on the radio picker — armed BEFORE the handshake.
 *
 * ★★★ A password entered after connecting is too late for the two things it most needs to beat: a
 *     FULL receiver and a COOLDOWN both refuse during the handshake, before any socket message can
 *     be sent. Armed here, the credential rides the connect URL — so the owner walks past the user
 *     limit and is exempt from the time limit (Stuart, 2026-08-13).
 * ★★ LAST in the sheet and folded shut. Every listener sees this picker and almost none own the
 *    radio; a password box above the receivers would read as though one were needed to listen.
 * ★ A single-radio server never shows this picker at all — there it stays as it was, the IN USE
 *   box with its own override, which is the right shape when there is nothing to choose between.
 */
private struct RadioPickerAdminSection: View {
  @ObservedObject var link: SpikeLink
  @State private var pass = ""
  /// ★ Folded by default, and opened deliberately. DisclosureGroup does not exist on watchOS, so
  ///   this is the same idea built from a Button — one tap to reveal, nothing hidden behind a
  ///   gesture a wrist cannot discover.
  @State private var open = false
  /// ★ Remember it on this watch? Defaults ON: an owner who has just typed a password on a 40 mm
  ///   screen has demonstrated the need, and forgetting is one tap away.
  @State private var remember = true

  /// The host this picker belongs to — the key the password is filed under.
  private var host: String { link.lastConnect?.host ?? "" }

  var body: some View {
    Section {
      if link.adminArmed {
        Label("Admin armed \u{2014} limits lifted", systemImage: "key.fill")
          .font(.system(size: 11)).foregroundStyle(.green)
      } else if !open {
        // ★★★ ONE TAP WHEN IT IS REMEMBERED. Typing a password by scribble, exactly, on a wrist is
        //     the kind of friction that stops people using the thing behind it at all — so a saved
        //     password becomes a single button and the keyboard never appears.
        if AdminSecret.has(host: host) {
          Button("Unlock as owner") { link.armAdmin(AdminSecret.load(host: host)) }
            .font(.system(size: 12, weight: .semibold))
            .tint(.orange)
          Button("Forget password") { AdminSecret.forget(host: host) }
            .font(.system(size: 10))
            .tint(.gray)
        } else {
          Button("Owner of this receiver?") { open = true }
            .font(.system(size: 11))
            .tint(.orange)
        }
      } else {
        Group {
          SecureField("Admin password", text: $pass)
            .font(.system(size: 14, design: .rounded))
          Toggle("Remember on this watch", isOn: $remember)
            .font(.system(size: 11))
          Button("Unlock") {
            let p = pass.trimmingCharacters(in: .whitespaces)
            pass = ""
            // ★ Saved BEFORE arming: arming is asynchronous and can only be judged by the server
            //   at the handshake, so waiting for a verdict that never arrives would mean never
            //   saving it. A wrong password saved is corrected by typing the right one — the same
            //   as every other remembered credential here.
            if remember { AdminSecret.save(p, host: host) }
            link.armAdmin(p)
          }
          .font(.system(size: 13, weight: .semibold))
          .tint(.orange)
          .disabled(pass.trimmingCharacters(in: .whitespaces).isEmpty)
          if link.adminArmFailed {
            Text("Could not reach the server to check that.")
              .font(.system(size: 10)).foregroundStyle(.red)
          }
          // ★ "Armed", NOT "correct": only the server can judge the password, at the handshake. A
          //   wrong one simply connects you as an ordinary listener.
          Text("Applied when you pick a receiver. A wrong password just connects you normally.")
            .font(.system(size: 9)).foregroundStyle(.secondary)
        }
      }
    }
  }
}

/// PIN entry for a radio that has one of its own.
///
/// ★★★ THE SAME IDIOM AS EVERY OTHER PIN BOX JR HAS — the server PIN sheet a few hundred lines up
///     and InstancePickerView.vibePinSheet. A second style of credential entry on a 41 mm screen
///     would read as a different KIND of secret, and the whole point is that it is the same kind:
///     a PIN, typed, checked by the server.
/// ★★ ONE FAILURE STRING. Wrong PIN and no-such-radio say exactly this, with no count of tries and
///    no hint of which radios exist — the refusal is deliberately uninformative, and the server's
///    own lockout (see resolveVibeAuth) is what actually stops guessing.
/// ★ Its own View rather than inlined, for the reason the sibling admin section already carries:
///   the chooser sheet is at the limit of what the SwiftUI type-checker will solve, and going over
///   it is a COMPILE FAILURE, not a slow build.
private struct RadioPinSheet: View {
  let radio: VibeRadio
  @Binding var failed: Bool
  @Binding var checking: Bool
  @Binding var entry: String
  let onSubmit: (String) -> Void
  let onCancel: () -> Void

  private var typed: String { entry.trimmingCharacters(in: .whitespaces) }

  var body: some View {
    NavigationStack {
      List {
        Section("PIN — \(radio.label)") {
          /* ★★ DIGITS ONLY. A PIN is numbers everywhere else in VibeSDR — the setup page and the
           *  terminal wizard both store digits only — so anything else typed here could never be
           *  right, and dropping it as it arrives is kinder than a refusal after a round trip. */
          TextField("PIN", text: $entry)
            .font(.system(size: 18, design: .rounded))
            .multilineTextAlignment(.center)
            .onChange(of: entry) { _, v in
              let digits = v.filter(\.isNumber)
              if digits != v { entry = digits }
            }
          if failed {
            Text("That PIN was not accepted.")
              .font(.system(size: 11)).foregroundStyle(.orange)
          }
          Button {
            onSubmit(typed)
          } label: {
            Text(checking ? "Checking…" : "Unlock")
              .font(.system(size: 15, weight: .semibold))
              .frame(maxWidth: .infinity)
          }
          // ★ Disabled WHILE CHECKING as well as while empty: each rejected attempt walks the
          //   server closer to locking this watch out, so a double tap must not spend two.
          .disabled(typed.isEmpty || checking)
          Button("Cancel") { onCancel() }
            .font(.system(size: 12)).tint(.gray)
        }
      }
    }
  }
}
