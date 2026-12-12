#!/bin/bash
# test_recordHeadroom.sh — the RECORDER's headroom stage (RecordHeadroom: ios/VibeSDR/RecordBufferRing.swift and
# android/.../RecordHeadroom.kt), headless. Stuart 12-12: an iPhone recording decoded ABOVE full scale.
#  1. Swift: full-scale and +2 dB sines, and a clipped speech-like burst, through the stage → peak ≤ −1 dBFS, level
#     drop on normal material ≤ 4 dB (it is exactly the 3 dB trim), nothing below the knee is reshaped;
#  2. Swift: the SAME encoder the app uses (AVAudioFile, AAC 48 kHz stereo 128 kbit/s, Float32 in) on that material,
#     read back → decoded peak < 0 dBFS (and the same audio WITHOUT the stage shown for comparison);
#     REC_HEADROOM_WAV=<float wav> also runs a real recording's decode through it;
#  3. Kotlin: the Android port gives the same numbers (16-bit in place, as the encoder is fed).
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cat > "$T/main.swift" <<'SWIFT'
import Foundation
import AVFoundation
var fail = 0
func check(_ ok: Bool, _ m: String) { if ok { print("ok   \(m)") } else { fail += 1; print("FAIL \(m)") } }
func db(_ v: Float) -> Float { 20 * log10(max(v, 1e-12)) }
func peak(_ x: [Float]) -> Float { x.reduce(0) { max($0, abs($1)) } }
func rms(_ x: [Float]) -> Float { sqrt(x.reduce(0) { $0 + $1 * $1 } / Float(x.count)) }
func stage(_ x: [Float]) -> [Float] { x.map { RecordHeadroom.apply($0) } }
let sr = 48_000
func sine(_ amp: Float, _ hz: Float, _ sec: Double) -> [Float] {
  (0..<Int(Double(sr) * sec)).map { amp * sin(2 * .pi * hz * Float($0) / Float(sr)) } }
// speech-like: a few formant-ish partials, syllable envelope, then pushed so the peaks sit ON the rail (clipped at
// ±1, as an Int16 decode delivers them) — the shape of Stuart's 80 m file.
var seed: UInt64 = 12345
func rnd() -> Float { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return Float(seed >> 40) / Float(1 << 24) * 2 - 1 }
func speech(_ sec: Double, drive: Float) -> [Float] {
  let n = Int(Double(sr) * sec); var out = [Float](repeating: 0, count: n); var lp: Float = 0
  for i in 0..<n {
    let t = Float(i) / Float(sr)
    let env = max(0, sin(2 * .pi * 3.1 * t)) * (0.6 + 0.4 * sin(2 * .pi * 0.37 * t))
    lp += 0.25 * (rnd() - lp)
    let v = 0.5 * sin(2 * .pi * 310 * t) + 0.3 * sin(2 * .pi * 920 * t + 1) + 0.2 * sin(2 * .pi * 2300 * t) + 0.3 * lp
    out[i] = max(-1, min(1, drive * env * v))
  }
  return out
}

// ── 1. the stage ──
let fs = sine(1.0, 1000, 0.5), over = sine(1.2589254, 1000, 0.5)
check(db(peak(stage(fs))) <= -1, String(format: "full-scale sine → %.2f dBFS (≤ −1)", db(peak(stage(fs)))))
check(db(peak(stage(over))) <= -1, String(format: "+2 dB sine → %.2f dBFS (≤ −1)", db(peak(stage(over)))))
let wild = sine(4.0, 1000, 0.1)
check(peak(stage(wild)) <= RecordHeadroom.ceiling, String(format: "+12 dB sine → %.2f dBFS, held at the −1 ceiling", db(peak(stage(wild)))))
let sp = speech(4, drive: 1.15)
let spIn = rms(sp), spOut = rms(stage(sp))
print(String(format: "     speech-like: in peak %.2f rms %.1f dBFS → out peak %.2f rms %.1f dBFS", db(peak(sp)), db(spIn), db(peak(stage(sp))), db(spOut)))
check(db(peak(stage(sp))) <= -1, "clipped speech → peak ≤ −1 dBFS")
check(db(spIn) - db(spOut) <= 4 && db(spIn) - db(spOut) >= 2.9, String(format: "level drop %.2f dB (≤ 4, the 3 dB trim)", db(spIn) - db(spOut)))
var linear = true
for v in stride(from: Float(-1.12), through: 1.12, by: 0.001) where abs(RecordHeadroom.apply(v) - v * RecordHeadroom.trim) > 1e-6 { linear = false }
check(linear, "every input up to +1 dBFS is a pure −3 dB gain (no reshaping, no compression)")
var mono = true; var prev = RecordHeadroom.apply(-3)
for v in stride(from: Float(-3), through: 3, by: 0.0005) { let o = RecordHeadroom.apply(v); if o < prev { mono = false }; prev = o }
check(mono, "monotonic through the knee")

// ── 2. the app's encoder ──
func encodeDecode(_ x: [Float]) throws -> [Float] {
  let url = URL(fileURLWithPath: CommandLine.arguments[1]).appendingPathComponent("t\(Int.random(in: 0..<1_000_000)).m4a")
  try write(url, x)   // its own scope: the AVAudioFile is released (the .m4a finalised) before it is read
  let r = try AVAudioFile(forReading: url, commonFormat: .pcmFormatFloat32, interleaved: false)
  let rb = AVAudioPCMBuffer(pcmFormat: r.processingFormat, frameCapacity: AVAudioFrameCount(r.length))!
  try r.read(into: rb)
  return Array(UnsafeBufferPointer(start: rb.floatChannelData![0], count: Int(rb.frameLength)))
}
func write(_ url: URL, _ x: [Float]) throws {
  let f = try AVAudioFile(forWriting: url, settings: [AVFormatIDKey: kAudioFormatMPEG4AAC, AVSampleRateKey: 48_000.0,
                          AVNumberOfChannelsKey: 2, AVEncoderBitRateKey: 128_000], commonFormat: .pcmFormatFloat32, interleaved: false)
  var off = 0
  while off < x.count {
    let n = min(4800, x.count - off)
    let b = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(n))!
    b.frameLength = AVAudioFrameCount(n)
    for i in 0..<n { b.floatChannelData![0][i] = x[off + i]; b.floatChannelData![1][i] = x[off + i] }
    try f.write(from: b); off += n
  }
}
func loadWav(_ path: String) -> [Float]? {   // float32 WAV (afconvert -d LEF32), channel 0
  guard let d = FileManager.default.contents(atPath: path), let r = d.range(of: "data".data(using: .ascii)!) else { return nil }
  let n = d.subdata(in: r.upperBound..<r.upperBound + 4).withUnsafeBytes { $0.load(as: UInt32.self) }
  let body = d.subdata(in: r.upperBound + 4..<min(d.count, r.upperBound + 4 + Int(n)))
  let all = body.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
  return stride(from: 0, to: all.count, by: 2).map { all[$0] }   // stereo → L
}
do {
  var material: [(String, [Float])] = [("full-scale sine", fs), ("+2 dB sine", over), ("clipped speech-like", sp),
                                       ("full-scale square-ish", fs.map { max(-1, min(1, $0 * 3)) })]
  if let p = ProcessInfo.processInfo.environment["REC_HEADROOM_WAV"], let w = loadWav(p) { material.append(("REAL: \(URL(fileURLWithPath: p).lastPathComponent)", w)) }
  for (name, x) in material {
    let before = db(peak(try encodeDecode(x))), after = db(peak(try encodeDecode(stage(x))))
    print(String(format: "     AAC 128k: %@  — without the stage %+.2f dBFS, with %+.2f dBFS", name, before, after))
    check(after < 0, "\(name): decoded peak < 0 dBFS through the app's AAC encoder")
  }
} catch { fail += 1; print("FAIL encoder: \(error)") }
print(fail == 0 ? "recordHeadroom swift: all pass" : "recordHeadroom swift: \(fail) FAILED")
exit(fail == 0 ? 0 : 1)
SWIFT
nice xcrun swiftc -O -o "$T/t" ios/VibeSDR/RecordBufferRing.swift "$T/main.swift"
"$T/t" "$T"

# ── 3. Kotlin port (the compiler Gradle cached — see test_audioSelfHeal_kotlin.sh) ──
G="$HOME/.gradle/caches/modules-2/files-2.1"
jar() { find "$G/$1" -name "$2" ! -name '*sources*' 2>/dev/null | sort | tail -1; }
KC=$(jar org.jetbrains.kotlin/kotlin-compiler-embeddable 'kotlin-compiler-embeddable-2.1.20.jar')
if [ -z "$KC" ]; then echo "skip kotlin: no cached kotlin-compiler-embeddable"; exit 0; fi
STD=$(jar org.jetbrains.kotlin/kotlin-stdlib 'kotlin-stdlib-2.1.20.jar')
CP="$KC:$STD:$(jar org.jetbrains.kotlin/kotlin-script-runtime 'kotlin-script-runtime-2.1.20.jar'):$(jar org.jetbrains.kotlin/kotlin-reflect 'kotlin-reflect-2.1.0.jar'):$(jar org.jetbrains.intellij.deps/trove4j 'trove4j-1.0.20200330.jar'):$(jar org.jetbrains.kotlinx/kotlinx-coroutines-core-jvm 'kotlinx-coroutines-core-jvm-1.6.4.jar'):$(jar org.jetbrains/annotations 'annotations-13.0.jar'):$(jar org.jetbrains.kotlin/kotlin-daemon-embeddable 'kotlin-daemon-embeddable-2.1.20.jar')"
cat > "$T/Main.kt" <<'KT'
import com.vibesdr.app.RecordHeadroom
import kotlin.math.*
fun main() {
    var fail = 0
    fun check(ok: Boolean, m: String) { if (ok) println("ok   $m") else { fail++; println("FAIL $m") } }
    fun db(v: Double) = 20 * log10(max(v, 1e-12))
    // 16-bit, in place, as encodePcm feeds the encoder: a full-scale sine and a clipped (rail-to-rail) square
    val n = 48_000
    val sine = ShortArray(n) { (32767 * sin(2 * PI * 1000 * it / 48_000.0)).roundToInt().toShort() }
    val sq = ShortArray(n) { if (sin(2 * PI * 440 * it / 48_000.0) >= 0) 32767 else -32768 }.map { it.toShort() }.toShortArray()
    val rmsIn = sqrt(sine.sumOf { it.toDouble() * it } / n) / 32768
    RecordHeadroom.applyShorts(sine); RecordHeadroom.applyShorts(sq)
    val pk = max(sine.maxOf { abs(it.toInt()) }, sq.maxOf { abs(it.toInt()) }) / 32768.0
    val rmsOut = sqrt(sine.sumOf { it.toDouble() * it } / n) / 32768
    check(db(pk) <= -1, "kotlin 16-bit full-scale → %.2f dBFS (≤ −1)".format(db(pk)))
    check(abs(db(rmsIn) - db(rmsOut) - 3.0) < 0.05, "kotlin level drop %.2f dB (the 3 dB trim)".format(db(rmsIn) - db(rmsOut)))
    val le = ByteArray(4); le[0] = 0xFF.toByte(); le[1] = 0x7F; le[2] = 0x00; le[3] = 0x80.toByte()   // +32767, −32768
    RecordHeadroom.applyPcm16le(le)
    val a = (le[1].toInt() shl 8) or (le[0].toInt() and 0xFF); val b = (le[3].toInt() shl 8) or (le[2].toInt() and 0xFF)
    check(a == 23197 && b == -23198, "kotlin PCM16LE rails → +23197 / −23198 (−3.0 dBFS): got $a / $b")
    // the Swift numbers
    val pts = floatArrayOf(0f, 0.5f, -1f, 1.2589254f, -4f)
    val want = floatArrayOf(0f, 0.35397289f, -0.70794578f)
    for (i in want.indices) check(abs(RecordHeadroom.apply(pts[i]) - want[i]) < 1e-6, "kotlin apply(${pts[i]}) = ${want[i]}")
    check(RecordHeadroom.apply(1.2589254f) in 0.79f..0.8913f && -RecordHeadroom.apply(-4f) < 0.8913f, "kotlin soft knee under −1 dBFS")
    println(if (fail == 0) "recordHeadroom kotlin: all pass" else "recordHeadroom kotlin: $fail FAILED")
    if (fail != 0) kotlin.system.exitProcess(1)
}
KT
nice java -cp "$CP" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-stdlib -no-reflect -cp "$STD" -d "$T/out" \
  android/app/src/main/java/com/vibesdr/app/RecordHeadroom.kt "$T/Main.kt" 2>&1 | grep -v '^warning' || true
java -cp "$T/out:$STD" MainKt
