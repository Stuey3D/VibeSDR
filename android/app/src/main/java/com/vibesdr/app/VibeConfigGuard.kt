package com.vibesdr.app

import org.json.JSONObject
import java.io.File

/**
 * ★★★ THE SERVER'S SETTINGS CANNOT BE LOST BY ACCIDENT (b101, 2026-12-04).
 *
 * Stuart's Sony (Lite b100) showed "no admin password" after its RTL-SDR dropped off USB and came back every ten
 * seconds through a standby loop, each attach relaunching the app. A force-quit showed everything was still stored:
 * the screen had been drawn from reads that had FAILED (the server process not answering, AsyncStorage not opening)
 * and treated them as "nothing stored". Nothing was overwritten that time — but one path would have done it: the
 * screen sends its whole form to the server (settings.put) as the owner edits, and an empty password field there was
 * merged over the stored password. Stuart: "i dont want other lite users to have this issue".
 *
 * So, for every Android server (Lite and the main app's Server mode), in one place with no Android types (it is tested
 * on the plain JVM — scripts/test_config_guard_kotlin.sh):
 *  ★ An EMPTY admin password is never written over a stored one, unless the owner cleared it (CLEAR_MARK, sent only
 *    when the owner emptied the field themselves). Reset all settings is the other owner-only way.
 *  ★ Every successful Start keeps a dated copy of the whole config beside the store (the last BACKUPS_KEPT).
 *  ★ Reading the settings heals: the store first, then the restore's copy (K_CONFIG), then the newest backup — and a
 *    password missing from the one chosen is taken from the next that has it, unless the owner cleared it.
 */
object VibeConfigGuard {
    const val PW = "adminPassword"
    /** ★ Sent beside an empty password ONLY when the owner emptied the field. Never stored. */
    const val CLEAR_MARK = "adminPasswordCleared"
    const val BACKUPS_KEPT = 3
    private const val BACKUP_PREFIX = "vibe_server_settings.backup-"
    private const val BACKUP_SUFFIX = ".json"

    private fun pw(o: JSONObject?) = o?.optString(PW, "") ?: ""

    /** Did this incoming config come from the owner clearing the password on purpose? */
    fun ownerCleared(incoming: JSONObject): Boolean = incoming.optBoolean(CLEAR_MARK, false) && pw(incoming).isEmpty()

    /**
     * The config to keep, given what is stored and what has just arrived. A copy of `incoming`, with the stored
     * password put back where `incoming` has none and the owner did not clear it; the mark never stored.
     */
    fun keepPassword(stored: JSONObject?, incoming: JSONObject): JSONObject {
        val out = JSONObject(incoming.toString())
        val cleared = ownerCleared(out)
        out.remove(CLEAR_MARK)
        if (pw(out).isEmpty() && !cleared) {
            val kept = pw(stored)
            if (kept.isNotEmpty()) out.put(PW, kept)
        }
        return out
    }

    class Choice(val cfg: JSONObject, val recovered: String?)

    /**
     * ★ Which stored config is the truth. `store` = the settings file (null if missing or unreadable), `restore` =
     * K_CONFIG, `backups` = newest first (asked for only when needed). `ownerCleared` = the owner cleared the password.
     * `recovered` says, in words for the log, what was taken from where; null when the store stood as it was.
     */
    fun choose(store: JSONObject?, restore: JSONObject?, backups: () -> List<JSONObject>, ownerCleared: Boolean): Choice {
        val notes = mutableListOf<String>()
        var base: JSONObject? = store?.takeIf { it.length() > 0 }
        var list: List<JSONObject>? = null
        val bk = { list ?: backups().also { list = it } }
        if (base == null) {
            base = restore?.takeIf { it.length() > 0 }?.let { notes += "the settings came from the restore's copy"; JSONObject(it.toString()) }
                ?: bk().firstOrNull { it.length() > 0 }?.let { notes += "the settings came from the newest backup"; JSONObject(it.toString()) }
        }
        if (base == null) return Choice(JSONObject(), null)
        if (pw(base).isEmpty() && !ownerCleared) {
            val fromRestore = pw(restore)
            if (fromRestore.isNotEmpty()) { base.put(PW, fromRestore); notes += "the admin password came from the restore's copy" }
            else bk().firstOrNull { pw(it).isNotEmpty() }?.let { base.put(PW, pw(it)); notes += "the admin password came from a backup" }
        }
        return Choice(base, if (notes.isEmpty()) null else notes.joinToString("; "))
    }

    // ── The backups ─────────────────────────────────────────────────────────────────────────────────────────────

    private fun backupFiles(dir: File): List<File> =
        (dir.listFiles() ?: emptyArray()).filter { it.name.startsWith(BACKUP_PREFIX) && it.name.endsWith(BACKUP_SUFFIX) }
            .sortedByDescending { it.name }   // ★ the name is a zero-padded time: newest first

    /** Keep a dated copy of a config that has settings; the oldest beyond BACKUPS_KEPT go. Never throws. */
    fun writeBackup(dir: File, cfg: JSONObject, nowMs: Long): Boolean {
        if (cfg.length() == 0) return false
        return try {
            val name = BACKUP_PREFIX + String.format(java.util.Locale.ROOT, "%015d", nowMs) + BACKUP_SUFFIX
            val tmp = File(dir, "$name.tmp")
            tmp.writeText(cfg.toString())
            if (!tmp.renameTo(File(dir, name))) { File(dir, name).writeText(cfg.toString()); tmp.delete() }
            backupFiles(dir).drop(BACKUPS_KEPT).forEach { it.delete() }
            true
        } catch (_: Throwable) { false }
    }

    /** The backups, newest first; a damaged one is skipped. */
    fun readBackups(dir: File): List<JSONObject> = backupFiles(dir).mapNotNull {
        try { JSONObject(it.readText()) } catch (_: Throwable) { null }
    }

    /** Reset all settings — the backups go with everything else. */
    fun deleteBackups(dir: File) { backupFiles(dir).forEach { it.delete() } }
}
