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

import androidx.compose.foundation.selection.toggleable

internal val languageChoices = listOf(
    "" to R.string.language_system,
    "en" to R.string.language_en,
    "ja" to R.string.language_ja,
    "zh" to R.string.language_zh,
    "ko" to R.string.language_ko
)

@Composable
internal fun Settings(
    status: Status, autoStart: Boolean, language: String, onAutoStart: (Boolean) -> Unit,
    selectLanguage: () -> Unit, saveLog: () -> Unit
) {
    BoxWithConstraints(Modifier.widthIn(max = 960.dp).fillMaxSize()) {
        val columns = (maxWidth.value / 188).toInt().coerceIn(1, 4)
        val infoColumns = if (maxWidth >= 710.dp) 2 else 1
        val w = maxWidth
        Column(
            Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(vertical = 14.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Row(
                Modifier.fillMaxWidth().heightIn(min = 60.dp)
                    .toggleable(value = autoStart, role = Role.Switch, onValueChange = onAutoStart),
                horizontalArrangement = Arrangement.spacedBy(14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Label(stringResource(R.string.auto_start), Modifier.weight(1f), bold = true)
                Switch(
                    checked = autoStart, onCheckedChange = null,
                    colors = SwitchDefaults.colors(checkedTrackColor = Live, checkedThumbColor = Base)
                )
            }
            HorizontalDivider(color = Border)
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Label(stringResource(R.string.language), Modifier.weight(1f), bold = true)
                val label = languageChoices.firstOrNull { it.first == language }?.second ?: R.string.language_system
                Action(stringResource(label), Modifier.width(minOf(210.dp, w * .53f)),
                    suffix = R.drawable.ui_down, start = true, click = selectLanguage)
            }
            HorizontalDivider(color = Border)
            Label(stringResource(R.string.cameras), size = 20, color = Ink, bold = true)
            if (status.cameras.isEmpty()) Label(stringResource(R.string.unknown), color = Muted)
            status.cameras.chunked(columns).forEach { group ->
                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    group.forEach { camera ->
                        Column(
                            Modifier.width((w - 12.dp * (columns - 1)) / columns).background(Tile, Shape).padding(14.dp)
                        ) {
                            Row(verticalAlignment = Alignment.CenterVertically) {
                                Label("SLAM " + camera.id, Modifier.weight(1f), bold = true)
                                Dot(camera.running)
                            }
                            Spacer(Modifier.height(6.dp))
                            Label(
                                stringResource(if (camera.running) R.string.camera_running else R.string.camera_stopped),
                                size = 16, color = Muted
                            )
                            Label(camera.fps.toString() + " fps", mono = true)
                        }
                    }
                }
            }
            Label(stringResource(R.string.about), size = 20, color = Ink, bold = true)
            val details = listOf(
                R.string.app_version to status.info.app,
                R.string.headset to status.info.headset,
                R.string.firmware_label to status.info.firmware,
                R.string.license to "AGPL-3.0"
            )
            details.chunked(infoColumns).forEach { group ->
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    group.forEach { (id, value) ->
                        Row(
                            Modifier.weight(1f).background(Tile, Shape).padding(14.dp),
                            horizontalArrangement = Arrangement.spacedBy(12.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Label(stringResource(id), Modifier.weight(1f), 16, Muted)
                            Label(if (value.isBlank()) stringResource(R.string.unknown) else value,
                                Modifier.weight(1.2f, fill = false), 16, mono = id == R.string.firmware_label || id == R.string.app_version)
                        }
                    }
                }
            }
            Action(stringResource(R.string.save_log), Modifier.widthIn(min = 160.dp, max = 260.dp),
                R.drawable.ui_download, click = saveLog)
        }
    }
}
