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

import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import kotlinx.coroutines.delay

private fun validIp(value: String): Boolean {
    val parts = value.split('.')
    return parts.size == 4 && value != "0.0.0.0" && value != "255.255.255.255" &&
        parts.all { part ->
            part.length in 1..3 && part.all { it in '0'..'9' } &&
                (part.length == 1 || part.first() != '0') && (part.toIntOrNull() ?: 256) in 0..255
        }
}

@Composable
internal fun Dialogs(
    status: Status, sheet: String, show: (String) -> Unit, language: String,
    onLanguage: (String) -> Unit, send: (String) -> Unit
) {
    val pair = status.pair
    val title = when {
        pair != null -> R.string.pair
        sheet == "language" -> R.string.language
        sheet == "pc" -> R.string.pc_choose
        sheet == "ip" -> R.string.ip_enter
        else -> return
    }
    val context = androidx.compose.ui.platform.LocalContext.current
    val rejected = stringResource(R.string.pair_declined)
    fun answer(allow: Boolean) {
        if (pair == null) return
        send(packet("pair", "id" to pair.id, "allow" to allow))
        if (!allow) android.widget.Toast.makeText(context, rejected, android.widget.Toast.LENGTH_SHORT).show()
    }
    val close: () -> Unit = { if (pair != null) answer(false) else show("") }
    Dialog(onDismissRequest = close, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Column(
            Modifier.padding(14.dp).widthIn(max = 630.dp).fillMaxWidth().imePadding()
                .clip(RoundedCornerShape(16.dp)).background(Base)
                .border(1.dp, Border, RoundedCornerShape(16.dp)).verticalScroll(rememberScrollState()).padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(15.dp)) {
                Label(stringResource(title), Modifier.weight(1f), 24, Ink, bold = true)
                IconButton(onClick = close, modifier = Modifier.size(56.dp).background(Tile, Shape)) {
                    Icon(painterResource(R.drawable.ui_close), stringResource(R.string.close), tint = Ink)
                }
            }
            when {
                pair != null -> {
                    Label(pair.name, Modifier.fillMaxWidth(), 20, bold = true, center = true)
                    Label(pair.code.chunked(3).joinToString(" "),
                        Modifier.fillMaxWidth().background(Inset, Shape).padding(vertical = 14.dp),
                        36, Live, true, true, true)
                    Label(stringResource(R.string.pair_question), Modifier.fillMaxWidth(), center = true)
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        Action(stringResource(R.string.pair_decline), Modifier.weight(1f)) { answer(false) }
                        Action(stringResource(R.string.pair_allow), Modifier.weight(1f), primary = true) { answer(true) }
                    }
                }
                sheet == "language" -> languageChoices.forEach { (tag, id) ->
                    val selected = language == tag
                    Action(stringResource(id), Modifier.fillMaxWidth(), selected = selected,
                        suffix = if (selected) R.drawable.ui_check else null, start = true) {
                        show("")
                        onLanguage(tag)
                    }
                }
                sheet == "ip" -> {
                    var ip by rememberSaveable { mutableStateOf("") }
                    var invalid by rememberSaveable { mutableStateOf(false) }
                    OutlinedTextField(
                        value = ip, onValueChange = { ip = it.take(15); invalid = false },
                        modifier = Modifier.fillMaxWidth(), isError = invalid, singleLine = true,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                        label = { Label(stringResource(R.string.ip_label), size = 16) }
                    )
                    if (invalid) Label(stringResource(R.string.ip_invalid), size = 16, color = Warn)
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        Action(stringResource(R.string.back), Modifier.weight(1f)) { show("pc") }
                        Action(stringResource(R.string.connect), Modifier.weight(1f), primary = true) {
                            invalid = !validIp(ip.trim())
                            if (!invalid) {
                                show("")
                                send(packet("connect", "ip" to ip.trim()))
                            }
                        }
                    }
                }
                else -> {
                    var scanning by remember(status.pcs) { mutableStateOf(false) }
                    LaunchedEffect(scanning) { if (scanning) { delay(1200); scanning = false } }
                    when {
                        scanning -> Label(stringResource(R.string.pc_searching), color = Muted)
                        status.pcs.isEmpty() -> Label(stringResource(R.string.pc_none), color = Muted)
                        else -> status.pcs.forEach { pc ->
                            val active = pc.id == status.pc.id
                            Action(pc.name, Modifier.fillMaxWidth(), R.drawable.ui_monitor, selected = active,
                                suffix = if (active) R.drawable.ui_check else null, start = true) {
                                show("")
                                send(packet("choose", "id" to pc.id))
                            }
                        }
                    }
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        Action(stringResource(R.string.pc_search_again), Modifier.weight(1f), R.drawable.ui_refresh, enabled = !scanning) {
                            scanning = true
                            send(packet("scan"))
                        }
                        Action(stringResource(R.string.ip_enter), Modifier.weight(1f)) { show("ip") }
                    }
                }
            }
        }
    }
}
