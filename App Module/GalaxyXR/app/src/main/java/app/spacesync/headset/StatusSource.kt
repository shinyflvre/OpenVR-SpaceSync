package app.spacesync.headset

import org.json.JSONObject

interface StatusSource {
    fun start(onLine: (String) -> Unit)
    fun send(line: String)
    fun close()
}

data class Pc(
    val id: String = "",
    val name: String = "",
    val paired: Boolean = false,
    val link: String = "none"
)

data class PairRequest(
    val id: String = "",
    val name: String = "",
    val code: String = "",
    val expiresSec: Int = 0
) {
    internal val isValid: Boolean
        get() = id.isNotBlank() && expiresSec > 0 && code.length == 6 && code.all { it in '0'..'9' }
}

data class Station(
    val channel: Int = 0,
    val state: String = "candidate",
    val ageMs: Long = 0L
)

data class CameraStatus(
    val id: Int = 0,
    val running: Boolean = false,
    val fps: Int = 0
)

data class Info(
    val app: String = "",
    val headset: String = "",
    val firmware: String = ""
)

data class Status(
    val state: String = "stopped",
    val reason: String? = null,
    val hint: String? = null,
    val pc: Pc = Pc(),
    val pcs: List<Pc> = emptyList(),
    val pair: PairRequest? = null,
    val knownChannels: List<Int> = emptyList(),
    val stations: List<Station> = emptyList(),
    val cameras: List<CameraStatus> = emptyList(),
    val info: Info = Info(),
    val known: Int? = null
) {
    val key: String = when (state) {
        "error" -> reason?.takeIf { it in errors } ?: "camera"
        in states -> state
        else -> "camera"
    }

    val confirmed: Set<Int> = stations.filter { it.state == "confirmed" && it.channel in 1..16 }
        .mapTo(linkedSetOf()) { it.channel }

    val channels: List<Int> = knownChannels.filter { it in 1..16 }.distinct()
        .ifEmpty { confirmed.sorted() }

    val canRealign: Boolean = key in realignStates

    val action: String? = when (key) {
        "stopped" -> "start"
        "root", "module" -> "check_again"
        "firmware", "calibration" -> "save_log"
        "camera", "busy", "hot", "battery" -> "retry"
        "version" -> null
        else -> "stop"
    }

    companion object {
        internal val realignStates = setOf("searching", "checking", "aligned", "holding")
        internal val states = setOf("stopped", "starting", "missing") + realignStates
        internal val errors = setOf("root", "module", "firmware", "camera", "busy", "calibration", "version", "hot", "battery")
        internal val hints = setOf("one_station", "bright_light", "no_devices", "no_pose")

        private fun JSONObject.text(field: String) = opt(field) as? String ?: ""

        private fun JSONObject.objects(field: String): List<JSONObject> {
            val array = optJSONArray(field) ?: return emptyList()
            return (0 until array.length()).mapNotNull { array.optJSONObject(it) }
        }

        private fun JSONObject.asPc() = Pc(
            id = text("id"),
            name = text("name"),
            paired = optBoolean("paired"),
            link = text("link").takeIf { it == "found" || it == "connected" } ?: "none"
        )

        fun parse(json: JSONObject): Status {
            val raw = json.text("state")
            val state = raw.takeIf { it in states } ?: "error"
            val reason = when {
                raw == "error" -> json.text("reason").takeIf { it in errors } ?: "camera"
                state == "error" -> "camera"
                else -> null
            }
            val pcs = json.objects("pcs").map { it.asPc() }.filter { it.id.isNotBlank() }.distinctBy { it.id }
            val selected = json.optJSONObject("pc")?.asPc() ?: Pc()
            val channels = json.optJSONArray("knownChannels")
            return Status(
                state = state,
                reason = reason,
                hint = json.text("hint").takeIf { it in hints && (state == "searching" || it == "no_pose" && state in realignStates) },
                pc = selected.copy(paired = selected.paired || pcs.any { it.id == selected.id && it.paired }),
                pcs = pcs,
                pair = json.optJSONObject("pair")?.let {
                    PairRequest(it.text("id"), it.text("name"), it.text("code"), it.optInt("expiresSec"))
                }?.takeIf { it.isValid },
                knownChannels = if (channels == null) emptyList() else (0 until channels.length())
                    .map { channels.optInt(it) }.filter { it in 1..16 }.distinct(),
                stations = json.objects("stations").map {
                    Station(it.optInt("channel"), it.text("state"), it.optLong("ageMs").coerceAtLeast(0L))
                }.filter { it.channel in 1..16 && (it.state == "confirmed" || it.state == "candidate") },
                cameras = json.objects("cameras").map {
                    CameraStatus(it.optInt("id", -1), it.optBoolean("running"), it.optInt("fps").coerceAtLeast(0))
                }.filter { it.id >= 0 }.distinctBy { it.id },
                info = json.optJSONObject("info")?.let {
                    Info(it.text("app"), it.text("headset"), it.text("firmware"))
                } ?: Info(),
                known = if (json.has("known")) json.optInt("known") else null
            )
        }
    }
}
