#!/bin/bash
# test_config_guard_kotlin.sh — ★★★ b101 the Android server's settings guard (VibeConfigGuard.kt) and the USB attach rule
# (VibeUsbAttachActivity.shouldOpenScreen), on the plain JVM. Stuart's Sony (Lite b100, 2026-12-04) showed "no admin
# password" over intact settings after a standby USB attach loop; "i dont want other lite users to have this issue".
# Proves: an empty password never replaces a stored one unless the owner cleared it; Start backups keep the last three;
# reading heals from the store → the restore's copy → the newest backup; the owner's clear is never healed back; the
# attach opens the screen only when it is on and no server is armed.
# No kotlinc is installed here: this drives the Kotlin compiler Gradle cached for the Android build (as
# test_audioSelfHeal_kotlin.sh does), with org.json from the same cache standing in for Android's.
set -euo pipefail
cd "$(dirname "$0")/.."
G="$HOME/.gradle/caches/modules-2/files-2.1"
jar() { find "$G/$1" -name "$2" ! -name '*sources*' | sort | tail -1; }
KC=$(jar org.jetbrains.kotlin/kotlin-compiler-embeddable 'kotlin-compiler-embeddable-2.1.20.jar')
STD=$(jar org.jetbrains.kotlin/kotlin-stdlib 'kotlin-stdlib-2.1.20.jar')
JSON=$(jar org.json/json 'json-*.jar')
CP="$KC:$STD:$(jar org.jetbrains.kotlin/kotlin-script-runtime 'kotlin-script-runtime-2.1.20.jar'):$(jar org.jetbrains.kotlin/kotlin-reflect 'kotlin-reflect-2.1.0.jar'):$(jar org.jetbrains.intellij.deps/trove4j 'trove4j-1.0.20200330.jar'):$(jar org.jetbrains.kotlinx/kotlinx-coroutines-core-jvm 'kotlinx-coroutines-core-jvm-1.6.4.jar'):$(jar org.jetbrains/annotations 'annotations-13.0.jar'):$(jar org.jetbrains.kotlin/kotlin-daemon-embeddable 'kotlin-daemon-embeddable-2.1.20.jar')"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# ★ The attach rule is copied out of the activity by its marker line, so the test reads the shipped expression.
RULE=$(grep -o 'fun shouldOpenScreen(interactive: Boolean, armed: Boolean): Boolean = .*' \
       android/app/src/main/java/com/vibesdr/app/VibeUsbAttachActivity.kt)
[ -n "$RULE" ] || { echo "FAIL could not find shouldOpenScreen in VibeUsbAttachActivity.kt"; exit 1; }
cat > "$T/Main.kt" <<'KT'
import com.vibesdr.app.VibeConfigGuard as G
import org.json.JSONObject
import java.io.File

// RULE-HERE

var fail = 0; var pass = 0
fun ok(c: Boolean, what: String) { if (c) pass++ else fail++; println((if (c) "  ok   " else "  FAIL ") + what) }
fun j(s: String) = JSONObject(s)

fun main() {
    println("── keepPassword: an empty password never replaces a stored one ──")
    val stored = j("""{"name":"Sony","adminPassword":"hunter2","maxUsers":4}""")
    val form = j("""{"name":"Sony","adminPassword":"","maxUsers":4}""")
    ok(G.keepPassword(stored, form).optString("adminPassword") == "hunter2", "a screen that lost its copy sends \"\" — the stored password stays")
    ok(G.keepPassword(stored, j("""{"name":"Sony"}""")).optString("adminPassword") == "hunter2", "a config without the key keeps it too")
    ok(G.keepPassword(stored, j("""{"adminPassword":"new1"}""")).optString("adminPassword") == "new1", "a NEW password replaces it")
    val cleared = G.keepPassword(stored, j("""{"adminPassword":"","adminPasswordCleared":true}"""))
    ok(cleared.optString("adminPassword") == "" && !cleared.has("adminPasswordCleared"), "the owner's own clear removes it; the mark is never stored")
    ok(!G.ownerCleared(j("""{"adminPassword":"x","adminPasswordCleared":true}""")), "a mark beside a password is not a clear")
    ok(G.keepPassword(null, form).optString("adminPassword") == "", "nothing stored, nothing invented")
    ok(form.optString("adminPassword") == "", "the incoming config is not changed in place")

    println("── choose: the store, then the restore's copy, then the newest backup ──")
    val full = j("""{"name":"Sony","adminPassword":"hunter2","maxUsers":4}""")
    var asked = 0
    val none = { asked++; emptyList<JSONObject>() }
    var c = G.choose(full, j("{}"), none, false)
    ok(c.recovered == null && c.cfg.optString("adminPassword") == "hunter2" && asked == 0, "a whole store stands, backups never read")
    c = G.choose(null, full, none, false)
    ok(c.cfg.optString("name") == "Sony" && c.cfg.optString("adminPassword") == "hunter2" && c.recovered != null, "a missing store comes from the restore's copy, said in the log")
    c = G.choose(j("{}"), j("{}"), { listOf(full) }, false)
    ok(c.cfg.optInt("maxUsers") == 4 && c.cfg.optString("adminPassword") == "hunter2", "an empty store and restore copy come from the newest backup")
    c = G.choose(j("""{"name":"Sony","adminPassword":""}"""), full, none, false)
    ok(c.cfg.optString("adminPassword") == "hunter2" && c.cfg.optString("name") == "Sony", "a store that LOST the password gets it back from the restore's copy")
    c = G.choose(j("""{"name":"Sony2"}"""), j("""{"name":"x"}"""), { listOf(j("""{"adminPassword":"old"}"""), full) }, false)
    ok(c.cfg.optString("adminPassword") == "old" && c.cfg.optString("name") == "Sony2", "…or from the newest backup that has one, the store's other settings kept")
    c = G.choose(j("""{"name":"Sony"}"""), full, { listOf(full) }, true)
    ok(c.cfg.optString("adminPassword") == "" && c.recovered == null, "the OWNER's clear is never healed back")
    c = G.choose(null, null, none, false)
    ok(c.cfg.length() == 0 && c.recovered == null, "a first run stays empty — nothing invented")

    println("── backups: one per Start, the last three ──")
    val dir = File(System.getProperty("java.io.tmpdir"), "vcg-" + System.nanoTime()).apply { mkdirs() }
    try {
        ok(!G.writeBackup(dir, j("{}"), 1000), "an empty config is not backed up")
        for (i in 1..5) G.writeBackup(dir, j("""{"n":$i,"adminPassword":"p$i"}"""), 1_000_000L + i)
        val b = G.readBackups(dir)
        ok(b.size == 3 && b.map { it.optInt("n") } == listOf(5, 4, 3), "five Starts keep the newest three, newest first (got ${b.map { it.optInt("n") }})")
        File(dir, "vibe_server_settings.backup-999999999999999.json").writeText("{damaged")
        ok(G.readBackups(dir).map { it.optInt("n") } == listOf(5, 4, 3), "a damaged backup is skipped")
        ok(dir.listFiles()!!.none { it.name.endsWith(".tmp") }, "no temporary file left behind")
        G.deleteBackups(dir)
        ok(G.readBackups(dir).isEmpty(), "reset deletes them")
    } finally { dir.deleteRecursively() }

    println("── the USB attach (VibeUsbAttachActivity) ──")
    ok(shouldOpenScreen(true, false), "display on, no server: open the screen (Local Hardware, a first setup)")
    ok(!shouldOpenScreen(false, false), "display off (the Sony's standby loop): no screen")
    ok(!shouldOpenScreen(true, true), "a server armed: it picks its radio up itself, no screen")
    ok(!shouldOpenScreen(false, true), "both: no screen")

    println(if (fail == 0) "test_config_guard_kotlin: all $pass passed" else "test_config_guard_kotlin: $fail FAILED")
    kotlin.system.exitProcess(if (fail == 0) 0 else 1)
}
KT
printf '%s\n' "$RULE" >> "$T/Main.kt"
java -cp "$CP" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-reflect -no-stdlib -cp "$STD:$JSON" -d "$T/out" \
  android/app/src/main/java/com/vibesdr/app/VibeConfigGuard.kt "$T/Main.kt" 2>&1 | grep -v "^warning" || true
java -cp "$T/out:$STD:$JSON" MainKt
