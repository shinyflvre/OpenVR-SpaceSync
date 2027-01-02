package app.spacesync.headset

import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import org.json.JSONArray
import org.json.JSONObject

class SampleStatusSource(initial: String = "stopped") : StatusSource {
    private val handler = Handler(Looper.getMainLooper())
    private var listener: ((String) -> Unit)? = null
    private val desktop = Pc("a1b2", "SHINY-PC", true)
    private val laptop = Pc("c3d4", "LAPTOP-XR")
    private val devices = linkedMapOf(desktop.id to desktop, laptop.id to laptop)
    private var selected = desktop
    private var found = initial != "missing"
    private var pending: Pc? = null
    private var deadline = 0L
    private var scenario = when (initial) {
        "pair" -> "stopped"
        "error" -> "camera"
        else -> initial.removePrefix("searching_").removePrefix("error_")
    }
    private var showPair = initial == "pair"
    private var nextAt = 0L
    private var scanAt = 0L

    private val state: String
        get() = when (scenario) {
            in Status.states -> scenario
            in Status.hints -> "searching"
            else -> "error"
        }

    private val tick = object : Runnable {
        override fun run() {
            if (listener == null) return
            handler.postDelayed(this, 1000L)
            update()
            emit()
        }
    }

    override fun start(onLine: (String) -> Unit) {
        handler.removeCallbacks(tick)
        listener = onLine
        if (showPair) {
            showPair = false
            request(laptop)
        }
        tick.run()
    }

    override fun close() {
        handler.removeCallbacks(tick)
        listener = null
        pending = null
        nextAt = 0L
        scanAt = 0L
        scenario = "stopped"
    }

    private fun transition(to: String, seconds: Int = 0) {
        scenario = to
        nextAt = if (seconds == 0) 0L else SystemClock.elapsedRealtime() + seconds * 1000L
    }

    private fun update() {
        val now = SystemClock.elapsedRealtime()
        if (now >= deadline) pending = null
        if (scanAt != 0L && now >= scanAt) {
            scanAt = 0L
            found = true
            if (state == "missing") transition("searching", 2)
        }
        if (nextAt != 0L && now >= nextAt) {
            when (state) {
                "starting" -> if (found) transition("searching", 2) else transition("missing")
                "searching" -> transition("checking", 2)
                "checking" -> transition("aligned")
            }
        }
    }

    private fun request(device: Pc) {
        if (device.paired) {
            selected = device
            found = true
            pending = null
            scanAt = 0L
            if (state == "missing" || state in Status.realignStates) transition("searching", 2)
        } else {
            pending = device
            deadline = SystemClock.elapsedRealtime() + 60000L
        }
    }

    override fun send(line: String) {
        if (listener == null) return
        val data = runCatching { JSONObject(line) }.getOrNull() ?: return
        update()
        when (data.optString("cmd")) {
            "start" -> if (state == "stopped" || state == "error") transition("starting", 1)
            "stop" -> {
                pending = null
                scanAt = 0L
                transition("stopped")
            }
            "realign" -> if (state in Status.realignStates) transition("searching", 2)
            "scan" -> scanAt = SystemClock.elapsedRealtime() + 1000L
            "choose" -> devices[data.optString("id")]?.let { request(it) }
            "connect" -> {
                val ip = data.optString("ip")
                if (ip.isBlank() || ip.length > 45) return
                val id = "ip-$ip"
                request(devices[id] ?: Pc(id, ip))
            }
            "pair" -> {
                val device = pending ?: return
                if (device.id != data.optString("id")) return
                pending = null
                if (data.optBoolean("allow")) {
                    val paired = device.copy(paired = true)
                    devices[device.id] = paired
                    request(paired)
                }
            }
            "log" -> {
                val stamp = SimpleDateFormat("yyyyMMdd-HHmm", Locale.US).format(Date())
                val text = "SpaceSync 0.1.0\nsource=sample\nstate=$state\nscenario=$scenario\nheadset=SM-I610\n"
                val log = JSONObject().put("name", "SpaceSync-$stamp.txt").put("text", text)
                listener?.invoke(JSONObject().put("log", log).toString())
                return
            }
            else -> return
        }
        emit()
    }

    private fun Pc.json() = JSONObject().put("id", id).put("name", name).put("paired", paired)

    private fun emit() {
        val running = state == "missing" || state in Status.realignStates
        val enumerated = found && scanAt == 0L
        val pcs = JSONArray()
        if (enumerated) devices.values.forEach { pcs.put(it.json()) }
        val pc = when {
            !found -> JSONObject().put("link", "none")
            state in Status.realignStates -> selected.json().put("link", "connected")
            else -> selected.json().put("link", "found")
        }
        val pair = pending?.let {
            val seconds = ((deadline - SystemClock.elapsedRealtime() + 999L) / 1000L).coerceIn(0L, 60L)
            JSONObject().put("id", it.id).put("name", it.name).put("code", "428615").put("expiresSec", seconds)
        }
        val stations = JSONArray()
        val confirmed = when (scenario) {
            "aligned", "checking" -> listOf(1, 2, 3)
            "one_station" -> listOf(2)
            else -> emptyList()
        }
        for (channel in confirmed) {
            stations.put(JSONObject().put("channel", channel).put("state", "confirmed").put("ageMs", 120))
        }
        if (running) stations.put(JSONObject().put("channel", 4).put("state", "candidate").put("ageMs", 35))
        val cameras = JSONArray()
        for (id in 1..4) {
            cameras.put(JSONObject().put("id", id).put("running", running).put("fps", if (running) 60 else 0))
        }
        val info = JSONObject().put("app", "0.1.0").put("headset", "Galaxy XR (SM-I610)")
            .put("firmware", if (scenario == "firmware") "I610TEST" else "I610UES3AZJ2")
        val status = JSONObject().put("protocol", 1).put("state", state)
            .put("reason", if (state == "error") scenario else JSONObject.NULL)
            .put("hint", if (scenario in Status.hints) scenario else JSONObject.NULL)
            .put("pc", pc).put("pcs", pcs).put("pair", pair ?: JSONObject.NULL)
            .put("knownChannels", JSONArray(listOf(1, 2, 3, 4)))
            .put("stations", stations).put("cameras", cameras).put("info", info)
        listener?.invoke(status.toString())
    }
}
