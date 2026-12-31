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

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.interaction.collectIsHoveredAsState
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics

internal val Base = Color(0xFF17171A)
internal val Bar = Color(0xFF111113)
internal val Inset = Color(0xFF0E0E10)
internal val Tile = Color(0xFF212125)
internal val Border = Color(0xFF34343A)
internal val Ink = Color(0xFFF4F4F6)
internal val Body = Color(0xFFD7D7DB)
internal val Muted = Color(0xFFAAAAB1)
internal val Live = Color(0xFFB587FF)
internal val Warn = Color(0xFFFFA387)
internal val Shape = RoundedCornerShape(9.dp)
internal val Sans = FontFamily(Font(R.font.manrope))
internal val Mono = FontFamily(Font(R.font.jetbrains))

@Composable
internal fun Label(
    value: String,
    modifier: Modifier = Modifier,
    size: Int = 18,
    color: Color = Body,
    bold: Boolean = false,
    center: Boolean = false,
    mono: Boolean = false
) {
    Text(
        value, modifier, fontSize = size.sp, color = color, lineHeight = (size * 1.32f).sp,
        fontFamily = if (mono) Mono else Sans,
        fontWeight = if (bold) FontWeight.SemiBold else FontWeight.Normal,
        textAlign = if (center) TextAlign.Center else TextAlign.Start
    )
}

@Composable
internal fun Glyph(id: Int, tint: Color = Body, size: Int = 23) {
    Icon(painterResource(id), null, Modifier.size(size.dp), tint)
}

@Composable
internal fun Dot(on: Boolean, warn: Boolean = false) {
    Box(Modifier.size(12.dp).background(if (on) Live else if (warn) Warn else Color(0xFF595960), CircleShape))
}

@Composable
internal fun Action(
    title: String, modifier: Modifier = Modifier, icon: Int? = null,
    enabled: Boolean = true, selected: Boolean = false, primary: Boolean = false,
    suffix: Int? = null, start: Boolean = false, click: () -> Unit
) {
    val interactions = remember { MutableInteractionSource() }
    val focused by interactions.collectIsFocusedAsState()
    val hovered by interactions.collectIsHoveredAsState()
    val color = when {
        !enabled -> Color(0xFF76767F)
        primary -> Base
        else -> Ink
    }
    val bg = when {
        primary -> Color(0xFFE4E4E8)
        selected -> Color(0xFF413755)
        focused || hovered -> Color(0xFF2C2C31)
        else -> Color(0xFF242428)
    }
    val highlight = selected || focused
    Row(
        modifier.heightIn(min = 56.dp).clip(Shape).background(bg)
            .border(if (highlight) 2.dp else 1.dp, if (highlight) Live else Border, Shape)
            .clickable(interactionSource = interactions, indication = LocalIndication.current,
                enabled = enabled, role = Role.Button, onClick = click)
            .padding(horizontal = 14.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(10.dp, if (start) Alignment.Start else Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically
    ) {
        icon?.let { Glyph(it, color) }
        Label(title, Modifier.weight(1f, fill = start), 18, color, true, !start)
        suffix?.let { Glyph(it, color) }
    }
}

@Composable
private fun TabLabel(id: Int, active: Boolean, compact: Boolean, click: () -> Unit) {
    Box(
        Modifier.heightIn(min = 62.dp).semantics { selected = active }
            .clickable(role = Role.Tab, onClick = click),
        contentAlignment = Alignment.Center
    ) {
        Row(
            Modifier.padding(horizontal = if (compact) 9.dp else 24.dp),
            horizontalArrangement = Arrangement.spacedBy(10.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            if (!compact && id == R.string.tab_settings) Glyph(R.drawable.ui_gear, if (active) Ink else Muted)
            Label(stringResource(id), size = if (compact) 16 else 19, color = if (active) Ink else Muted, bold = true)
        }
        if (active) Box(Modifier.matchParentSize().wrapContentHeight(Alignment.Bottom).height(3.dp).background(Ink))
    }
}

@Composable
fun SpaceSyncApp(
    status: Status, autoStart: Boolean, language: String, onAutoStart: (Boolean) -> Unit,
    onLanguage: (String) -> Unit, send: (String) -> Unit, onSettingsOpen: () -> Unit
) {
    var settings by rememberSaveable { mutableStateOf(false) }
    var sheet by rememberSaveable { mutableStateOf("") }
    BackHandler(enabled = settings && sheet.isEmpty() && status.pair == null) { settings = false }
    LaunchedEffect(status.pair?.id) { if (status.pair != null) sheet = "" }

    MaterialTheme(colorScheme = darkColorScheme(primary = Live, background = Base, surface = Tile, onSurface = Ink)) {
        BoxWithConstraints(Modifier.fillMaxSize().background(Base).safeDrawingPadding()) {
            val compact = maxWidth < 560.dp
            val gutter = if (compact) 12.dp else 32.dp
            val height = maxHeight
            val app = stringResource(R.string.app_name)
            Column(Modifier.fillMaxSize()) {
                Row(
                    Modifier.fillMaxWidth().background(Bar).heightIn(min = 62.dp).padding(horizontal = gutter),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Image(painterResource(R.drawable.ic_launcher_foreground), null, Modifier.size(58.dp))
                    Label(app, size = 21, color = Ink, bold = true)
                }
                Row(
                    Modifier.fillMaxWidth().padding(horizontal = gutter),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    TabLabel(R.string.tab_main, !settings, compact) { settings = false }
                    TabLabel(R.string.tab_settings, settings, compact) { settings = true; onSettingsOpen() }
                    Spacer(Modifier.weight(1f))
                    val link = status.pc.link
                    Row(
                        Modifier.background(Tile, Shape).border(1.dp, Border, Shape)
                            .padding(horizontal = if (compact) 7.dp else 16.dp, vertical = 10.dp),
                        horizontalArrangement = Arrangement.spacedBy(9.dp),
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        if (!compact) Dot(link == "connected", link == "none")
                        val res = when (link) {
                            "connected" -> R.string.pc_connected
                            "found" -> R.string.pc_found
                            else -> R.string.pc_disconnected
                        }
                        Label(stringResource(res), size = 16)
                    }
                }
                HorizontalDivider(color = Border)
                Box(Modifier.weight(1f).fillMaxWidth().padding(horizontal = gutter), contentAlignment = Alignment.TopCenter) {
                    if (settings) {
                        Settings(status, autoStart, language, onAutoStart, { sheet = "language" }, { send(packet("log")) })
                    } else {
                        Home(status, height, { sheet = "pc" }, send)
                    }
                }
                Row(
                    Modifier.fillMaxWidth().background(Bar).padding(horizontal = gutter, vertical = 10.dp),
                    verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    Label(listOf(app, status.info.headset).filter { it.isNotBlank() }.joinToString(" · "), Modifier.weight(1f), 16, Muted)
                    if (status.info.app.isNotBlank()) Label("v" + status.info.app, size = 16, color = Muted, mono = true)
                }
            }
        }
        Dialogs(status, sheet, { sheet = it }, language, onLanguage, send)
    }
}
