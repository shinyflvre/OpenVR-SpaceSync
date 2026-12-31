package app.spacesync.headset

import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONObject

import androidx.compose.ui.unit.Dp
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics

private val states = mapOf(
    "stopped" to (R.string.stopped to R.string.stopped_hint),
    "starting" to (R.string.starting to R.string.starting_hint),
    "missing" to (R.string.missing to R.string.missing_hint),
    "searching" to (R.string.searching to R.string.searching_hint),
    "checking" to (R.string.checking to R.string.checking_hint),
    "aligned" to (R.string.aligned to R.string.aligned_many),
    "holding" to (R.string.holding to R.string.holding_hint),
    "root" to (R.string.root to R.string.root_hint),
    "module" to (R.string.module to R.string.module_hint),
    "firmware" to (R.string.firmware to R.string.firmware_hint),
    "camera" to (R.string.camera to R.string.camera_hint),
    "busy" to (R.string.busy to R.string.busy_hint),
    "calibration" to (R.string.calibration to R.string.calibration_hint),
    "version" to (R.string.version to R.string.version_hint),
    "hot" to (R.string.hot to R.string.hot_hint),
    "battery" to (R.string.battery to R.string.battery_hint)
)

private val Status.newPcFound: Boolean
    get() = state == "missing" && pc.link == "found" && !pc.paired

@Composable
private fun StatusCircle(status: Status, size: Dp, send: (String) -> Unit) {
    val key = status.key
    val error = key in Status.errors
    val color = when {
        error -> Color(0xFFB23B3B)
        key == "stopped" -> Color(0xFF62626A)
        else -> Live
    }
    val (titleId, defaultHint) = if (status.newPcFound) {
        R.string.new_pc_found to R.string.new_pc_hint
    } else if (status.hint == "no_pose") {
        R.string.no_pose_title to R.string.no_pose_hint
    } else states.getValue(key)
    val hint = when {
        status.hint == "no_pose" -> defaultHint
        key == "aligned" && status.confirmed.size == 1 -> R.string.aligned_one
        key != "searching" -> defaultHint
        status.hint == "one_station" && status.confirmed.singleOrNull()?.let { it in status.channels } == true ->
            R.string.searching_one_station
        status.hint == "bright_light" -> R.string.searching_bright_light
        status.hint == "no_devices" -> R.string.searching_no_devices
        else -> defaultHint
    }
    val mark = when (key) {
        "stopped" -> R.drawable.ui_power
        "starting", "checking" -> R.drawable.ui_refresh
        "missing" -> R.drawable.ui_monitor
        "searching", "holding" -> R.drawable.ui_target
        "aligned" -> R.drawable.ui_aligned
        else -> R.drawable.ui_alert
    }
    val button = when (status.action) {
        "start" -> R.string.start to R.drawable.ui_start
        "check_again" -> R.string.check_again to R.drawable.ui_refresh
        "save_log" -> R.string.save_log to R.drawable.ui_download
        "retry" -> R.string.retry to R.drawable.ui_refresh
        "stop" -> R.string.stop to R.drawable.ui_stop
        else -> null
    }
    val cmd = when (status.action) {
        "save_log" -> "log"
        "stop" -> "stop"
        else -> "start"
    }
    val scaled = size.value / LocalDensity.current.fontScale
    val narrow = scaled < 340
    val title = stringResource(titleId)
    val description = stringResource(hint).replace("{n}", status.confirmed.size.toString())
    val label = button?.let { stringResource(it.first) }
    val baseModifier = Modifier.size(size).clip(CircleShape).background(Inset)
        .border(5.dp, color, CircleShape)
        .semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite }
    val clickable = if (button == null) baseModifier else baseModifier.clickable(
        role = Role.Button, onClickLabel = label
    ) { send(packet(cmd)) }
    Box(clickable, contentAlignment = Alignment.Center) {
        Column(
            Modifier.fillMaxWidth(0.73f).heightIn(max = size * .72f).verticalScroll(rememberScrollState()),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(if (narrow) 5.dp else 10.dp)
        ) {
            if (scaled >= 280) Glyph(mark, if (error) Warn else if (key == "stopped") Body else Live, if (narrow) 30 else 44)
            Label(title, size = when {
                narrow -> 21
                title.length > 13 -> 24
                else -> 30
            }, color = Ink, bold = true, center = true)
            Label(description, size = if (scaled < 385) 16 else 19, color = Muted, center = true)
            if (button != null && label != null) {
                HorizontalDivider(Modifier.fillMaxWidth(.8f).padding(vertical = if (narrow) 3.dp else 8.dp), color = Border)
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(9.dp)) {
                    Glyph(button.second, Ink, 20)
                    Label(label, size = if (narrow) 17 else 21, color = Ink, bold = true, center = true)
                }
            }
        }
    }
}

@Composable
internal fun Home(status: Status, height: Dp, choose: () -> Unit, send: (String) -> Unit) {
    BoxWithConstraints(Modifier.widthIn(max = 940.dp).fillMaxSize()) {
        val compact = maxWidth < 680.dp
        val columns = if (compact) 2 else 4
        val gap = if (height < 780.dp) 15.dp else 23.dp
        val itemWidth = ((maxWidth - 12.dp * (columns - 1)) / columns).coerceAtMost(225.dp)
        val circle = (height - if (compact) 445.dp else 389.dp).coerceIn(300.dp, 498.dp).coerceAtMost(maxWidth)
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState())
                .heightIn(min = maxHeight).padding(vertical = gap),
            verticalArrangement = Arrangement.spacedBy(gap, Alignment.CenterVertically),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            StatusCircle(status, circle, send)
            if (status.newPcFound) {
                Action(
                    stringResource(R.string.pc_choose),
                    Modifier.widthIn(max = 440.dp).fillMaxWidth(),
                    icon = R.drawable.ui_monitor,
                    primary = true,
                    click = choose
                )
            }
            if (status.channels.isNotEmpty()) {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    status.channels.chunked(columns).forEach { group ->
                        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp, Alignment.CenterHorizontally)) {
                            group.forEach { channel ->
                                val on = channel in status.confirmed
                                Row(
                                    Modifier.width(itemWidth).background(Tile, Shape).border(1.dp, Border, Shape)
                                        .padding(horizontal = 8.dp, vertical = 11.dp),
                                    horizontalArrangement = Arrangement.spacedBy(9.dp, Alignment.CenterHorizontally)
                                ) {
                                    if (itemWidth >= 148.dp) Box(Modifier.padding(top = 6.dp)) { Dot(on) }
                                    Column {
                                        Label(stringResource(R.string.channel).replace("{n}", channel.toString()),
                                            size = if (compact) 16 else 18, bold = true)
                                        Label(stringResource(if (on) R.string.visible else R.string.not_visible),
                                            size = 16, color = if (on) Live else Muted)
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (!status.newPcFound) Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                val name = status.pc.name.takeIf { status.pc.link != "none" && it.isNotBlank() } ?: stringResource(R.string.pc_choose)
                Action(name, Modifier.weight(1f), if (compact) null else R.drawable.ui_monitor,
                    suffix = R.drawable.ui_down, start = true, click = choose)
            }
        }
    }
}
