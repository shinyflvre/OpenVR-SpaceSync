package app.spacesync.headset

import android.content.Context
import android.os.SystemClock
import java.io.File
import java.io.IOException
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.TimeUnit
import org.json.JSONObject

internal class NativeStatusSource(context: Context) : StatusSource {
    private class Child(val process: Process) {
        val writer = Executors.newSingleThreadExecutor()
        val born = SystemClock.elapsedRealtime()
        @Volatile var heard = born
        @Volatile var rooted = false

        fun write(line: String) {
            try {
                writer.execute {
                    try {
                        process.outputStream.write((line.trimEnd() + "\n").toByteArray(Charsets.UTF_8))
                        process.outputStream.flush()
                    } catch (_: IOException) {
                    }
                }
            } catch (_: RejectedExecutionException) {
            }
        }

        fun release() {
            write("""{"cmd":"stop"}""")
            writer.shutdown()
            background("release") {
                writer.awaitTermination(1, TimeUnit.SECONDS)
                runCatching { process.outputStream.close() }
            }
            background("reap") {
                if (!process.waitFor(8, TimeUnit.SECONDS)) process.destroyForcibly()
            }
        }
    }

    private val packageName = context.packageName
    private val library = File(context.applicationInfo.nativeLibraryDir, "libspacesyncd.so").path
    private val timer = Executors.newSingleThreadScheduledExecutor()
    @Volatile private var child: Child? = null
    @Volatile private var listener: ((String) -> Unit)? = null
    private val paired = context.getSharedPreferences("spacesync", Context.MODE_PRIVATE).getBoolean("paired", false)
    @Volatile private var problem: String? = if (paired) "starting" else "stopped"

    override fun start(onLine: (String) -> Unit) {
        listener = onLine
        if (paired) submit { launch(null) }
        runCatching { timer.scheduleWithFixedDelay({ report() }, 500L, 1_000L, TimeUnit.MILLISECONDS) }
    }

    override fun send(line: String) {
        submit {
            val current = child
            val command = runCatching { JSONObject(line).optString("cmd") }.getOrNull()
            val start = command == "start"
            val silent = current != null && SystemClock.elapsedRealtime() - current.heard > SILENT_MS
            if (current != null && !(start && silent)) current.write(line)
            else if (start) {
                child = null
                current?.release()
                launch(line)
            } else if (command == "log") listener?.invoke("""{"log":null}""")
        }
    }

    override fun close() {
        listener = null
        submit {
            child?.release()
            child = null
        }
        timer.shutdown()
    }

    private fun submit(block: () -> Unit) {
        try {
            timer.execute { runCatching(block) }
        } catch (_: RejectedExecutionException) {
        }
    }

    private fun launch(first: String?) {
        problem = "starting"
        val script = "echo '$ROOTED'; umask 077; d=$HOME; mkdir -p \$d && cp '$library' \$d/new && chmod 700 \$d/new && " +
            "mv -f \$d/new \$d/spacesyncd || exit 20; " +
            "cmd deviceidle whitelist +$packageName >/dev/null 2>&1; " +
            "LD_LIBRARY_PATH=/vendor/lib64:/system/lib64 exec \$d/spacesyncd --dir \$d 2>/dev/null"
        val started = try {
            Child(ProcessBuilder("su", "-c", script).start())
        } catch (_: IOException) {
            problem = "root"
            report()
            return
        }
        child = started
        background("status") { read(started) }
        background("errors") { started.process.errorStream.use { input -> while (input.read() >= 0) Unit } }
        if (first != null) started.write(first)
    }

    private fun read(from: Child) {
        var reason: String? = null
        runCatching {
            from.process.inputStream.bufferedReader().useLines { lines ->
                for (line in lines) {
                    val json = runCatching { JSONObject(line) }.getOrNull() ?: continue
                    if (line == ROOTED) from.rooted = true
                    val state = json.optString("state")
                    if (state.isEmpty() && !json.has("log")) continue
                    if (state.isNotEmpty()) {
                        from.heard = SystemClock.elapsedRealtime()
                        reason = if (state == "error") json.optString("reason", "camera") else "camera"
                    }
                    submit {
                        if (child !== from) return@submit
                        if (state.isNotEmpty()) problem = null
                        listener?.invoke(line)
                    }
                }
            }
        }
        runCatching { from.process.waitFor(8, TimeUnit.SECONDS) }
        submit {
            if (child !== from) return@submit
            child = null
            from.release()
            problem = reason ?: if (from.rooted) "module" else "root"
            report()
        }
    }

    private fun report() {
        val waiting = child
        if (problem == "starting" && waiting != null && SystemClock.elapsedRealtime() - waiting.born > LAUNCH_MS) {
            problem = if (waiting.rooted) "module" else "root"
            child = null
            waiting.release()
        }
        val current = problem ?: return
        val status = JSONObject().put("protocol", 1)
        if (current == "starting" || current == "stopped") status.put("state", current)
        else status.put("state", "error").put("reason", current)
        listener?.invoke(status.toString())
    }

    private companion object {
        const val HOME = "/data/adb/spacesync"
        const val ROOTED = """{"rooted":true}"""
        const val SILENT_MS = 3_000L
        const val LAUNCH_MS = 15_000L

        fun background(name: String, block: () -> Unit) {
            Thread({ runCatching(block) }, name).apply { isDaemon = true }.start()
        }
    }
}
