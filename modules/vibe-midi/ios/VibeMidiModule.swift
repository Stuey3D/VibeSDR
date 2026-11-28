import CoreMIDI
import ExpoModulesCore

/// ★★ beta98 MIDI CONTROLLERS IN THE APP — iPhone, iPad, and the Mac ("Designed for iPad"). CoreMIDI.
///
/// This file only REPORTS and SENDS. Every MIDI 1.0 channel message any source sends is handed to JS as
/// `onMidi { device, data }` (the device is the source's display name — the same name the web page's Web MIDI shows, so a
/// preset that matches "Teensy MIDI" there matches here); `send(device, bytes)` writes to the destination with that name
/// (a controller's lights, its screen's SysEx). The mapping — learn, rules, acceleration, the shared-dial gate — is the
/// shared engine's (src/utils/controllers/), exactly as on the web page.
///
/// ★ Nothing runs until start(): no client, no port, no notification — zero cost without a controller.
/// ★ Input is MIDI 1.0 as Universal MIDI Packets (MIDIInputPortCreateWithProtocol, ._1_0): type-2 words are the channel
///   voice messages a control sends; system / SysEx input is not needed and skipped.
/// ★ Output uses the classic packet list (MIDISend) — it carries a whole SysEx up to the list's size in one call.
public class VibeMidiModule: Module {
  private var client = MIDIClientRef()
  private var inPort = MIDIPortRef()
  private var outPort = MIDIPortRef()
  private var started = false
  /// Each connected source's name, by the slot number passed as its refCon (CoreMIDI hands it back with every packet).
  private var slotNames: [Int: String] = [:]
  private var connected: [MIDIEndpointRef: Int] = [:]
  private var nextSlot = 1
  private let lock = NSLock()

  public func definition() -> ModuleDefinition {
    Name("VibeMidi")
    Events("onMidi", "onDevices")

    Function("start") { self.start() }
    Function("stop") { self.stop() }
    Function("send") { (device: String, bytes: [Int]) -> Bool in
      return self.send(device, bytes)
    }
    Function("devices") { () -> [[String: Any]] in
      return self.deviceList()
    }
    // ★ Bluetooth MIDI on iPhone / iPad / Mac: a device connected in a Bluetooth MIDI pairing is a CoreMIDI source like
    //   any other — nothing to open here (the same names as Android's, so JS needs no platform check).
    Function("bluetoothState") { () -> String in "native" }
    Function("openBluetooth") { () -> Int in 0 }
    OnDestroy { self.stop() }
  }

  // MARK: - Ports

  private func start() {
    lock.lock(); defer { lock.unlock() }
    if started { return }
    var c = MIDIClientRef()
    let st = MIDIClientCreateWithBlock("VibeSDR" as CFString, &c) { [weak self] note in
      // ★ a controller plugged in or out (USB, Bluetooth, a network session): connect the new, tell JS
      if note.pointee.messageID == .msgSetupChanged { self?.refresh() }
    }
    guard st == noErr else { return }
    client = c
    var ip = MIDIPortRef()
    let st2 = MIDIInputPortCreateWithProtocol(client, "VibeSDR in" as CFString, ._1_0, &ip) { [weak self] list, refCon in
      self?.receive(list, refCon)
    }
    guard st2 == noErr else { MIDIClientDispose(client); return }
    inPort = ip
    var op = MIDIPortRef()
    if MIDIOutputPortCreate(client, "VibeSDR out" as CFString, &op) == noErr { outPort = op }
    started = true
    connectAll()
    DispatchQueue.main.async { self.announce() }
  }

  private func stop() {
    lock.lock(); defer { lock.unlock() }
    guard started else { return }
    started = false
    for (src, _) in connected { MIDIPortDisconnectSource(inPort, src) }
    connected.removeAll(); slotNames.removeAll()
    if inPort != 0 { MIDIPortDispose(inPort); inPort = 0 }
    if outPort != 0 { MIDIPortDispose(outPort); outPort = 0 }
    if client != 0 { MIDIClientDispose(client); client = 0 }
  }

  private func refresh() {
    lock.lock()
    if started { connectAll() }
    lock.unlock()
    DispatchQueue.main.async { self.announce() }
  }

  /// Connect every source not yet connected; forget the ones that have gone. Called with the lock held.
  private func connectAll() {
    var present = Set<MIDIEndpointRef>()
    for i in 0..<MIDIGetNumberOfSources() {
      let src = MIDIGetSource(i)
      if src == 0 { continue }
      present.insert(src)
      if connected[src] != nil { continue }
      let slot = nextSlot; nextSlot += 1
      slotNames[slot] = Self.name(of: src)
      if MIDIPortConnectSource(inPort, src, UnsafeMutableRawPointer(bitPattern: slot)) == noErr { connected[src] = slot }
    }
    for (src, slot) in connected where !present.contains(src) {
      connected.removeValue(forKey: src); slotNames.removeValue(forKey: slot)
    }
  }

  private static func name(of obj: MIDIObjectRef) -> String {
    var s: Unmanaged<CFString>?
    if MIDIObjectGetStringProperty(obj, kMIDIPropertyDisplayName, &s) == noErr, let v = s?.takeRetainedValue() { return v as String }
    if MIDIObjectGetStringProperty(obj, kMIDIPropertyName, &s) == noErr, let v = s?.takeRetainedValue() { return v as String }
    return "MIDI \(obj)"
  }

  private func deviceList() -> [[String: Any]] {
    var map: [String: (Bool, Bool)] = [:]
    for i in 0..<MIDIGetNumberOfSources() { let n = Self.name(of: MIDIGetSource(i)); map[n] = (true, map[n]?.1 ?? false) }
    for i in 0..<MIDIGetNumberOfDestinations() { let n = Self.name(of: MIDIGetDestination(i)); map[n] = (map[n]?.0 ?? false, true) }
    return map.map { ["name": $0.key, "input": $0.value.0, "output": $0.value.1] }
  }

  private func announce() {
    sendEvent("onDevices", ["devices": deviceList()])
  }

  // MARK: - In

  private func receive(_ list: UnsafePointer<MIDIEventList>, _ refCon: UnsafeMutableRawPointer?) {
    let slot = Int(bitPattern: refCon)
    lock.lock(); let dev = slotNames[slot] ?? "MIDI"; lock.unlock()
    var msgs: [[Int]] = []
    for pkt in list.unsafeSequence() {
      let n = Int(pkt.pointee.wordCount)
      withUnsafeBytes(of: pkt.pointee.words) { raw in
        let w = raw.bindMemory(to: UInt32.self)
        var i = 0
        while i < min(n, w.count) {
          let word = w[i]
          let type = Int(word >> 28)
          // ★ UMP word sizes by message type: 0–2 one word, 3–4 two, 5 four … only type 2 (MIDI 1.0 voice) is ours
          let size = type <= 2 ? 1 : type <= 4 ? 2 : type == 5 ? 4 : 1
          if type == 2 {
            let status = Int((word >> 16) & 0xFF), d1 = Int((word >> 8) & 0x7F), d2 = Int(word & 0x7F)
            let hi = status & 0xF0
            msgs.append(hi == 0xC0 || hi == 0xD0 ? [status, d1] : [status, d1, d2])
          }
          i += size
        }
      }
    }
    for m in msgs { sendEvent("onMidi", ["device": dev, "data": m]) }
  }

  // MARK: - Out

  private func send(_ device: String, _ bytes: [Int]) -> Bool {
    lock.lock(); let ok = started; lock.unlock()
    guard ok, outPort != 0, !bytes.isEmpty, bytes.count <= 1024 else { return false }
    var dest: MIDIEndpointRef = 0
    for i in 0..<MIDIGetNumberOfDestinations() {
      let d = MIDIGetDestination(i)
      if Self.name(of: d) == device { dest = d; break }
    }
    guard dest != 0 else { return false }
    let data = bytes.map { UInt8(truncatingIfNeeded: $0) }
    let bufSize = 1024 + 64
    let buf = UnsafeMutableRawPointer.allocate(byteCount: bufSize, alignment: MemoryLayout<MIDIPacketList>.alignment)
    defer { buf.deallocate() }
    let list = buf.bindMemory(to: MIDIPacketList.self, capacity: 1)
    var pkt = MIDIPacketListInit(list)
    data.withUnsafeBufferPointer { p in pkt = MIDIPacketListAdd(list, bufSize, pkt, 0, data.count, p.baseAddress!) }
    return MIDISend(outPort, dest, list) == noErr
  }
}
