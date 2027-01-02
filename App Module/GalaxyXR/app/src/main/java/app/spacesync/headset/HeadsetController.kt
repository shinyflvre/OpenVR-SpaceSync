package app.spacesync.headset

import android.Manifest
import android.app.Application
import android.content.Context
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.widget.Toast
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.util.Locale
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

internal fun packet(cmd: String, vararg fields: Pair<String, Any>): String =
    JSONObject().apply {
        put("cmd", cmd)
        fields.forEach { (key, value) -> put(key, value) }
    }.toString()

private const val MAX_LOG_BYTES = 256 * 1024
private const val START_MS = 5_000L
private const val LOG_MS = 5_000L
private const val FIRST_RETRY_MS = 3_000L
private const val RETRY_MS = 30_000L
private val permanent = setOf("firmware", "calibration")
private val keptStates = setOf("starting", "missing", "searching", "checking", "aligned", "holding", "hot", "battery")
private val languages = setOf("", "en", "ja", "zh", "ko")
private val titles = mapOf(
    "starting" to R.string.starting,
    "missing" to R.string.missing,
    "searching" to R.string.searching,
    "checking" to R.string.checking,
    "aligned" to R.string.aligned,
    "holding" to R.string.holding,
    "root" to R.string.root,
    "module" to R.string.module,
    "firmware" to R.string.firmware,
    "busy" to R.string.busy,
    "calibration" to R.string.calibration,
    "version" to R.string.version,
    "hot" to R.string.hot,
    "battery" to R.string.battery
)

internal fun Context.localized(language: String): Context {
    if (language.isEmpty()) return this
    val config = Configuration(resources.configuration)
    config.setLocale(Locale.forLanguageTag(language))
    return createConfigurationContext(config)
}

internal fun Context.startsAlone(): Boolean =
    getSharedPreferences("spacesync", Context.MODE_PRIVATE).run { getBoolean("auto_start", true) && getBoolean("paired", false) }

internal class HeadsetController(
    private val app: Application,
    private val source: StatusSource,
    private val notification: NotificationSink
) : AutoCloseable {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var started = false
    private val prefs = app.getSharedPreferences("spacesync", Context.MODE_PRIVATE)
    private val main = Handler(Looper.getMainLooper())
    private val timeout = Runnable {
        status = Status(state = "error", reason = "camera", pc = status.pc)
        settle()
        recover()
    }
    private val startTimeout = Runnable { settle() }
    private var retrying = false
    private var retries = 0
    private val retry = Runnable {
        retrying = false
        if (auto && gone) source.send(packet("start") + "\n")
    }
    private val logTimeout = Runnable {
        logRequested = false
        showLogResult(false)
    }
    private var closed = false
    private var logRequested = false
    private var logData: ByteArray? = null
    var documentName by mutableStateOf<String?>(null)
        private set
    var permissionRequested = prefs.getBoolean("notification_denied", false)
    var status by mutableStateOf(Status())
        private set
    var autoStart by mutableStateOf(prefs.getBoolean("auto_start", true))
        private set
    var language by mutableStateOf(prefs.getString("language", "").orEmpty().takeIf { it in languages }.orEmpty())
        private set
    val running get() = status.cameras.any { it.running }
    private var startUntil = 0L
    private val pendingStart get() = SystemClock.elapsedRealtime() < startUntil
    val active get() = !closed && started && (pendingStart || running || status.state != "stopped" && wanted || auto)
    private val auto get() = autoStart && remembered && !autoPaused && status.key !in permanent
    private var remembered = prefs.getBoolean("paired", false)
    private var wanted = false
    private var autoPaused = false
    val context get() = app.localized(language)
    val message get() = message(context)

    private fun message(context: Context): String =
        context.getString(if (running) R.string.notification else titles[status.key] ?: R.string.camera)

    fun start() {
        if (closed || started) return
        started = true
        StopReceiver.bind(this)
        resetTimeout()
        source.start { line -> main.post { if (!closed) receive(line) } }
    }

    private fun resetTimeout() {
        main.removeCallbacks(timeout)
        main.postDelayed(timeout, 3_000L)
    }

    private fun receive(line: String) {
        val json = runCatching { JSONObject(line) }.getOrNull() ?: return
        if (json.has("log")) {
            if (logRequested) {
                logRequested = false
                main.removeCallbacks(logTimeout)
                if (!prepareLog(json.optJSONObject("log"))) showLogResult(false)
            }
            return
        }
        if (!json.has("state")) return
        val previous = status.pc
        status = Status.parse(json)
        resetTimeout()
        if (status.pc.link != "none" && (previous.link == "none" || previous.id != status.pc.id)) autoPaused = false
        val known = status.known ?: if (status.pc.paired) 1 else null
        if (known != null && known > 0 != remembered) {
            remembered = known > 0
            prefs.edit().putBoolean("paired", remembered).apply()
        }
        settle()
        startIfReady()
        recover()
    }

    private val gone get() = status.known == null && status.key in Status.errors

    private fun recover() {
        if (status.known != null) retries = 0
        if (!auto || !gone || retrying) return
        retrying = true
        main.postDelayed(retry, if (retries++ == 0) FIRST_RETRY_MS else RETRY_MS)
    }

    private fun settle() {
        if (status.state != "stopped") startUntil = 0L
        if (!pendingStart && status.key !in keptStates && !(auto && status.key in Status.errors)) wanted = false
        refreshNotification()
    }

    private fun startIfReady() {
        if (auto && !pendingStart && status.pair == null && status.state == "stopped") {
            send("""{"cmd":"start"}""")
        }
    }

    fun changeAutoStart(enabled: Boolean) {
        autoStart = enabled
        prefs.edit().putBoolean("auto_start", enabled).apply()
        if (enabled) startIfReady()
    }

    fun changeLanguage(value: String) {
        if (value !in languages) return
        language = value
        prefs.edit().putString("language", value).apply()
        refreshNotification()
    }

    fun send(line: String) {
        if (closed || !started) return
        val message = JSONObject(line)
        when (message.optString("cmd")) {
            "log" -> {
                if (logData != null || logRequested) return
                logRequested = true
                main.postDelayed(logTimeout, LOG_MS)
            }
            "realign" -> if (!status.canRealign) return
            "start" -> {
                wanted = true
                autoPaused = false
                startUntil = SystemClock.elapsedRealtime() + START_MS
                main.removeCallbacks(startTimeout)
                main.postDelayed(startTimeout, START_MS + 50L)
                refreshNotification()
                if (!wanted) return
            }
            "stop" -> {
                wanted = false
                autoPaused = true
                startUntil = 0L
            }
        }
        source.send(message.toString() + "\n")
        if (message.optString("cmd") == "stop") refreshNotification()
    }

    fun refreshNotification() {
        if (closed) return
        val keep = active
        val localized = context
        if (!notification.update(keep, message(localized), localized)) onServiceRefused()
        else if (!keep) Session.closeIfUnused()
    }

    fun onVisible() {
        refreshNotification()
        startIfReady()
    }

    fun onServicePromoted() = notification.onPromoted()

    fun onServiceDestroyed() = notification.onDestroyed()

    fun onServiceRefused() {
        notification.onDestroyed()
        if (wanted && !auto) send(packet("stop"))
    }

    fun onNotificationPermission(granted: Boolean) {
        prefs.edit().putBoolean("notification_denied", !granted).apply()
        refreshNotification()
    }

    fun onSettingsOpen() {
        if (Build.VERSION.SDK_INT < 33 || !prefs.getBoolean("notification_denied", false)) return
        if (app.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) {
            prefs.edit().remove("notification_denied").apply()
            return
        }
        if (prefs.getBoolean("notification_hint_shown", false)) return
        Toast.makeText(app.localized(language), R.string.notification_denied, Toast.LENGTH_LONG).show()
        prefs.edit().putBoolean("notification_hint_shown", true).apply()
    }

    private fun prepareLog(log: JSONObject?): Boolean {
        if (log == null) return false
        val text = log.opt("text") as? String ?: return false
        if (text.length > MAX_LOG_BYTES) return false
        val bytes = text.toByteArray(Charsets.UTF_8)
        if (bytes.size > MAX_LOG_BYTES) return false
        logData = bytes
        documentName = log.optString("name")
            .takeIf { it.matches(Regex("""[A-Za-z0-9_-]{1,100}\.txt""")) } ?: "SpaceSync.txt"
        return true
    }

    fun takeDocumentName(): String? = documentName.also { documentName = null }

    fun documentUnavailable() {
        logData = null
        showLogResult(false)
    }

    fun saveLog(uri: Uri?) {
        val bytes = logData
        logData = null
        if (uri == null) return
        if (bytes == null) {
            showLogResult(false)
            return
        }
        scope.launch {
            val saved = withContext(Dispatchers.IO) {
                runCatching {
                    checkNotNull(app.contentResolver.openOutputStream(uri, "wt")).use { it.write(bytes) }
                }.isSuccess
            }
            showLogResult(saved)
        }
    }

    private fun showLogResult(saved: Boolean) {
        val message = if (saved) R.string.log_saved else R.string.log_failed
        Toast.makeText(app.localized(language), message, Toast.LENGTH_SHORT).show()
    }

    override fun close() {
        if (closed) return
        closed = true
        StopReceiver.unbind(this)
        main.removeCallbacksAndMessages(null)
        scope.cancel()
        logData = null
        try {
            if (started && (running || status.state == "starting")) source.send(packet("stop") + "\n")
        } finally {
            try {
                source.close()
            } finally {
                if (started) notification.cancel()
            }
        }
    }
}
