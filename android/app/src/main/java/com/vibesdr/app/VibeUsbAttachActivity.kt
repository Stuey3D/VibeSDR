package com.vibesdr.app

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Bundle
import android.os.PowerManager
import android.util.Log

/**
 * ★★★ b101 THE RADIO'S ATTACH, WITHOUT THE SCREEN (2026-12-04, Stuart's Sony on Lite b100).
 *
 * The TV kept starting a standby transition that cut USB power, so the RTL-SDR dropped off and came back every ~10 s,
 * for hours — and every attach LAUNCHED the app's activity (USB_DEVICE_ATTACHED). Each launch was a fresh React screen
 * reading its settings while the device was going to sleep; the screen came up saying "no admin password" on a server
 * whose settings were all still stored (a force-quit showed them), and the server did not come back.
 *
 * The attach filter now lives HERE, on a window-less activity. What the attach is for stays: Android grants the radio
 * to the app in the same step (the owner's "use by default"), and the server hears of it (VibeServerLink.radioAttached
 * — the blip resume or the hand-back, in the server's process). The SCREEN opens only when someone could be looking at
 * it and no server is armed: a dongle plugged into a phone in use (the main app's Local Hardware, a first Lite setup).
 * A serving device picks its radio back up by itself; there is nothing for the screen to do.
 * ★ Android keeps the USB "always open with" choice per PACKAGE, so moving the filter loses nobody's default.
 */
class VibeUsbAttachActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        try { handle(intent) } catch (t: Throwable) { Log.w(TAG, "attach: $t") }
        finish()
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        try { handle(intent) } catch (t: Throwable) { Log.w(TAG, "attach: $t") }
        finish()
    }

    private fun handle(i: Intent?) {
        if (i?.action != UsbManager.ACTION_USB_DEVICE_ATTACHED) return
        @Suppress("DEPRECATION")
        val dev = i.getParcelableExtra<UsbDevice>(UsbManager.EXTRA_DEVICE)
        val interactive = (getSystemService(Context.POWER_SERVICE) as? PowerManager)?.isInteractive ?: true
        val armed = VibeServerRestore.isArmedFresh(this)
        if (!shouldOpenScreen(interactive, armed)) {
            Log.i(TAG, "radio attached (${dev?.deviceName ?: "?"}) — not opening the screen " +
                       "(${if (!interactive) "the display is off" else "a server is armed and picks it up itself"})")
            VibeServerLink.radioAttached(this, dev, "radio attached (${dev?.deviceName ?: "a radio"})")
            return
        }
        // ★ The screen's own attach handling (usbLaunchPending, radioAttached) runs as before: same action, same extras.
        val open = packageManager.getLaunchIntentForPackage(packageName) ?: return
        open.action = UsbManager.ACTION_USB_DEVICE_ATTACHED
        open.removeCategory(Intent.CATEGORY_LAUNCHER)
        i.extras?.let { open.putExtras(it) }
        open.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        startActivity(open)
    }

    companion object {
        private const val TAG = "VibeUsbAttach"
        /** The whole rule, kept apart so it reads plainly: a screen nobody can see, or one a running server does not need,
         *  is not opened. */
        @JvmStatic fun shouldOpenScreen(interactive: Boolean, armed: Boolean): Boolean = interactive && !armed
    }
}
