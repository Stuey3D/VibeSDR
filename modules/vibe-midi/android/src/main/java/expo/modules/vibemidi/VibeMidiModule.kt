package expo.modules.vibemidi

import android.Manifest
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.pm.PackageManager
import android.os.ParcelUuid
import android.media.midi.MidiDevice
import android.media.midi.MidiDeviceInfo
import android.media.midi.MidiInputPort
import android.media.midi.MidiManager
import android.media.midi.MidiOutputPort
import android.media.midi.MidiReceiver
import android.os.Build
import android.os.Handler
import android.os.Looper
import expo.modules.kotlin.modules.Module
import expo.modules.kotlin.modules.ModuleDefinition

/**
 * ★★ beta98 MIDI CONTROLLERS IN THE APP — Android (android.media.midi, API 23+; USB class-compliant controllers need
 * no permission). This file only REPORTS and SENDS: each MIDI 1.0 channel message a device sends goes to JS as
 * onMidi { device, data } (device = the device's product name, as Web MIDI shows it, so presets match), and
 * send(device, bytes) writes to the device's first input port (its lights, its screen's SysEx). Every mapping
 * decision is the shared engine's (src/utils/controllers/).
 *
 * ★ Nothing runs until start(). A phone without the MIDI service (FEATURE_MIDI) reports no devices — never a crash.
 * ★ A device's OUTPUT port is what we READ (the device's output → us); its INPUT port is what we WRITE.
 * ★ onSend may carry several messages, with running status: split here so JS always gets one message per event.
 */
class VibeMidiModule : Module() {
  private var mm: MidiManager? = null
  private val open = HashMap<Int, Opened>()          // device id → what we opened
  private val main = Handler(Looper.getMainLooper())
  private var cb: MidiManager.DeviceCallback? = null

  private class Opened(val name: String, val dev: MidiDevice, val outs: List<MidiOutputPort>, var inPort: MidiInputPort?)

  override fun definition() = ModuleDefinition {
    Name("VibeMidi")
    Events("onMidi", "onDevices")

    Function("start") { start() }
    Function("stop") { stop() }
    Function("send") { device: String, bytes: List<Int> -> send(device, bytes) }
    Function("devices") { deviceList() }
    // ★★ Phase 2 BLUETOOTH MIDI: a controller PAIRED in Android's Bluetooth settings is opened here (MidiManager
    //    .openBluetoothDevice). Needs the Bluetooth permission (BLUETOOTH_CONNECT on Android 12+), which this build does
    //    NOT declare yet — bluetoothState() says so, and the card draws no Bluetooth key until it can work.
    Function("bluetoothState") { bluetoothState() }
    Function("openBluetooth") { openBluetooth() }
    OnDestroy { stop() }
  }

  private fun ctx(): Context? = appContext.reactContext

  private fun start() {
    if (mm != null) return
    val c = ctx() ?: return
    if (!c.packageManager.hasSystemFeature(PackageManager.FEATURE_MIDI)) return
    val m = c.getSystemService(Context.MIDI_SERVICE) as? MidiManager ?: return
    mm = m
    val callback = object : MidiManager.DeviceCallback() {
      override fun onDeviceAdded(info: MidiDeviceInfo) { openDevice(info); announce() }
      override fun onDeviceRemoved(info: MidiDeviceInfo) { closeDevice(info.id); announce() }
    }
    cb = callback
    m.registerDeviceCallback(callback, main)
    for (info in allDevices(m)) openDevice(info)
    announce()
  }

  @Suppress("DEPRECATION")
  private fun allDevices(m: MidiManager): List<MidiDeviceInfo> =
    if (Build.VERSION.SDK_INT >= 33) m.getDevicesForTransport(MidiManager.TRANSPORT_MIDI_BYTE_STREAM).toList()
    else m.devices.toList()

  /** 'ok' · 'undeclared' (the manifest has no Bluetooth permission) · 'denied' (declared, not granted) · 'off' · 'none' */
  private fun bluetoothState(): String {
    val c = ctx() ?: return "none"
    if (!c.packageManager.hasSystemFeature(PackageManager.FEATURE_MIDI) ||
        !c.packageManager.hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE)) return "none"
    val perm = if (Build.VERSION.SDK_INT >= 31) Manifest.permission.BLUETOOTH_CONNECT else Manifest.permission.BLUETOOTH
    val declared = try {
      c.packageManager.getPackageInfo(c.packageName, PackageManager.GET_PERMISSIONS).requestedPermissions?.contains(perm) == true
    } catch (_: Exception) { false }
    if (!declared) return "undeclared"
    if (c.checkSelfPermission(perm) != PackageManager.PERMISSION_GRANTED) return "denied"
    val bm = c.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager ?: return "none"
    return if (bm.adapter?.isEnabled == true) "ok" else "off"
  }

  /** Open every PAIRED device that offers the BLE-MIDI service; returns how many were opened. */
  @Suppress("MissingPermission")
  private fun openBluetooth(): Int {
    if (bluetoothState() != "ok") return 0
    val m = mm ?: return 0
    val c = ctx() ?: return 0
    val bm = c.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager ?: return 0
    var n = 0
    for (d in bm.adapter?.bondedDevices ?: emptySet()) {
      val uuids = d.uuids ?: continue
      if (uuids.none { it == BLE_MIDI }) continue
      n++
      m.openBluetoothDevice(d, { dev -> if (dev != null) opened(dev, d.name ?: "Bluetooth MIDI") }, main)
    }
    return n
  }

  private fun stop() {
    val m = mm ?: return
    cb?.let { m.unregisterDeviceCallback(it) }
    cb = null
    for (id in open.keys.toList()) closeDevice(id)
    mm = null
  }

  private fun nameOf(info: MidiDeviceInfo): String {
    val p = info.properties
    return p.getString(MidiDeviceInfo.PROPERTY_PRODUCT)
      ?: p.getString(MidiDeviceInfo.PROPERTY_NAME)
      ?: "MIDI ${info.id}"
  }

  private fun openDevice(info: MidiDeviceInfo) {
    val m = mm ?: return
    if (open.containsKey(info.id)) return
    // ★ only devices that send (output ports) or receive (input ports) something
    if (info.outputPortCount == 0 && info.inputPortCount == 0) return
    m.openDevice(info, { dev -> if (dev != null) opened(dev, nameOf(info)) }, main)
  }

  /** A device is open (USB or Bluetooth): read its outputs, keep its first input for sending. */
  private fun opened(dev: MidiDevice, name: String) {
    val info = dev.info
    if (open.containsKey(info.id)) { try { dev.close() } catch (_: Exception) {}; return }
    val outs = ArrayList<MidiOutputPort>()
    for (i in 0 until info.outputPortCount) {
      val port = dev.openOutputPort(i) ?: continue
      port.connect(Splitter(name))
      outs.add(port)
    }
    val inPort = if (info.inputPortCount > 0) dev.openInputPort(0) else null
    open[info.id] = Opened(name, dev, outs, inPort)
    announce()
  }

  companion object {
    /** The BLE-MIDI service (the MIDI Association's Bluetooth LE MIDI spec). */
    val BLE_MIDI: ParcelUuid = ParcelUuid.fromString("03B80E5A-EDE8-4B33-A751-6CE34EC4C700")
  }

  private fun closeDevice(id: Int) {
    val o = open.remove(id) ?: return
    for (p in o.outs) try { p.close() } catch (_: Exception) {}
    try { o.inPort?.close() } catch (_: Exception) {}
    try { o.dev.close() } catch (_: Exception) {}
  }

  private fun deviceList(): List<Map<String, Any>> =
    open.values.map { mapOf("name" to it.name, "input" to it.outs.isNotEmpty(), "output" to (it.inPort != null)) }

  private fun announce() {
    sendEvent("onDevices", mapOf("devices" to deviceList()))
  }

  private fun send(device: String, bytes: List<Int>): Boolean {
    if (bytes.isEmpty() || bytes.size > 1024) return false
    val port = open.values.firstOrNull { it.name == device }?.inPort ?: return false
    val b = ByteArray(bytes.size) { bytes[it].toByte() }
    return try { port.send(b, 0, b.size); true } catch (_: Exception) { false }
  }

  /** One device's stream → one message per event (running status resolved, realtime bytes and SysEx input skipped). */
  private inner class Splitter(private val device: String) : MidiReceiver() {
    private var status = 0
    private val buf = IntArray(3)
    private var n = 0
    private var inSysex = false

    override fun onSend(msg: ByteArray, offset: Int, count: Int, timestamp: Long) {
      for (i in offset until offset + count) {
        val b = msg[i].toInt() and 0xFF
        if (b >= 0xF8) continue                          // realtime (clock …) may sit anywhere
        if (b == 0xF0) { inSysex = true; continue }
        if (inSysex) {
          if (b < 0x80) continue                         // a SysEx body byte: not ours
          inSysex = false
          if (b == 0xF7) continue
        }
        if (b >= 0x80) {
          if (b >= 0xF0) { status = 0; n = 0; continue } // system common: not a control
          status = b; buf[0] = b; n = 1; continue
        }
        if (status == 0) continue
        if (n == 0) { buf[0] = status; n = 1 }           // running status
        buf[n++] = b
        val hi = status and 0xF0
        val len = if (hi == 0xC0 || hi == 0xD0) 2 else 3
        if (n == len) {
          val data = buf.copyOf(len).toList()
          n = 0
          main.post { sendEvent("onMidi", mapOf("device" to device, "data" to data)) }
        }
      }
    }
  }
}
