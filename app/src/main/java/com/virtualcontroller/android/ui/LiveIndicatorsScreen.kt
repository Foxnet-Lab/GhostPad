package com.virtualcontroller.android.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.SystemClock
import android.util.Log
import android.widget.Toast
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.virtualcontroller.android.Prefs
import com.virtualcontroller.android.parser.Buttons
import com.virtualcontroller.android.parser.SteamControllerState
import com.virtualcontroller.android.service.ControllerService
import com.virtualcontroller.android.ui.component.*
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.filterNotNull
import kotlinx.coroutines.launch
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Interactive live positioning indicators + session log for debugging joystick/button
 * mapping issues (e.g. the PowerA right-stick "snaps back to center" bug).
 *
 * Includes a *guided capture* wizard: Start → 8 prompted directions (3 s each) →
 * per-direction min/max/final stick values dumped to a copyable list. Starting again
 * clears the previous run. Every frame can also be streamed to logcat (tag
 * "ControllerLive") so an adb capture matches what you see on screen.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LiveIndicatorsScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val stateFlowState by ControllerService.stateFlow.collectAsState()
    val raw by ControllerService.rawReportFlow.collectAsState()

    var logcatOn by remember { mutableStateOf(Prefs.getLiveLogcat(context)) }
    fun setLogcat(v: Boolean) { logcatOn = v; Prefs.setLiveLogcat(context, v) }

    val sessionLog = remember { mutableStateListOf<String>() }
    val logScroll = rememberScrollState()
    val uiScope = rememberCoroutineScope()
    var paused by remember { mutableStateOf(false) }
    var hz by remember { mutableIntStateOf(0) }
    val frameNo = remember { arrayOf(0) }

    fun appendLog(line: String) {
        sessionLog.add(0, line)
        if (sessionLog.size > 200) sessionLog.removeAt(sessionLog.size - 1)
        uiScope.launch { logScroll.scrollTo(0) }
    }

    fun copySessionLog() {
        if (sessionLog.isEmpty()) {
            Toast.makeText(context, "Session log is empty", Toast.LENGTH_SHORT).show()
            return
        }
        val txt = "Live Indicators session log\n" + sessionLog.joinToString("\n")
        val clip = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clip.setPrimaryClip(ClipData.newPlainText("live_session_log", txt))
        Toast.makeText(context, "Copied ${sessionLog.size} log lines", Toast.LENGTH_SHORT).show()
    }

    LaunchedEffect(Unit) {
        var last = 0L; var count = 0; var accum = 0L
        ControllerService.stateFlow.filterNotNull().collect { st ->
            val now = System.currentTimeMillis()
            if (last != 0L) {
                accum += now - last
                if (++count >= 30) {
                    hz = (1000 / (accum / count).coerceAtLeast(1)).toInt()
                    count = 0; accum = 0
                }
            }
            last = now
        }
    }

    LaunchedEffect(Unit) {
        ControllerService.stateFlow.filterNotNull().collect { st ->
            if (paused) return@collect
            frameNo[0]++
            val line = formatFrame(frameNo[0], hz, st, raw)
            sessionLog.add(0, line)
            if (sessionLog.size > 200) sessionLog.removeAt(sessionLog.size - 1)
            if (logcatOn) Log.d("ControllerLive", line)
            logScroll.scrollTo(0)
        }
    }

    val state = stateFlowState ?: SteamControllerState()
    val marker = Modifier.focusRing(SectionShape).focusable()

    Column(
        Modifier.centeredContent().verticalScroll(rememberScrollState()).padding(horizontal = 16.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        ScreenHeader("Live Indicators", subtitle = "Real-time stick/button state + frame log · $hz Hz", onBack = onBack) {
            Pill(if (paused) "PAUSED" else "LIVE")
        }

        // ── guided capture wizard ─────────────────────────────────────────────
        GuidedCaptureCard(
            onAppendLog = { line -> appendLog(line); if (logcatOn) Log.d("ControllerLive", line) },
        )

        // ── controls ──────────────────────────────────────────────────────────
        Row(
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            FilterChip(selected = !paused, onClick = { paused = !paused }, label = { Text("Pause") })
            FilterChip(selected = logcatOn, onClick = { setLogcat(!logcatOn) }, label = { Text("Log to logcat") })
            Spacer(Modifier.weight(1f))
            TextButton(onClick = {
                val st = stateFlowState
                val line = if (st != null) "== MARK ==" + formatFrame(frameNo[0], hz, st, raw)
                           else "== MARK == (no controller state)"
                appendLog(line); if (logcatOn) Log.d("ControllerLive", line)
            }) { Text("Mark frame") }
            TextButton(onClick = { sessionLog.clear() }) { Text("Clear") }
        }

        // ── sticks ────────────────────────────────────────────────────────────
        SectionTitle("Sticks (raw Int16, center 0)")
        SectionCard(marker) {
            val padSize = if (isWideScreen()) 200.dp else 140.dp
            Row(Modifier.fillMaxWidth().padding(16.dp), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
                StickPad("LEFT", state.leftJoyX, state.leftJoyY, padSize, Modifier.weight(1f))
                StickPad("RIGHT", state.rightJoyX, state.rightJoyY, padSize, Modifier.weight(1f))
            }
            HorizontalDivider(Modifier.padding(horizontal = 16.dp), color = MaterialTheme.colorScheme.outlineVariant)
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row {
                    InfoRow("LX", state.leftJoyX.toString(), Modifier.weight(1f))
                    InfoRow("LY", state.leftJoyY.toString(), Modifier.weight(1f))
                    InfoRow("RX", state.rightJoyX.toString(), Modifier.weight(1f))
                    InfoRow("RY", state.rightJoyY.toString(), Modifier.weight(1f))
                }
                Row {
                    InfoRow("LX%", norm(state.leftJoyX), Modifier.weight(1f))
                    InfoRow("LY%", norm(state.leftJoyY), Modifier.weight(1f))
                    InfoRow("RX%", norm(state.rightJoyX), Modifier.weight(1f))
                    InfoRow("RY%", norm(state.rightJoyY), Modifier.weight(1f))
                }
            }
        }

        // ── triggers ──────────────────────────────────────────────────────────
        SectionTitle("Triggers (0–32767)")
        SectionCard(marker) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                AxisBar("LT", state.leftTrigger.toInt(), signed = false)
                AxisBar("RT", state.rightTrigger.toInt(), signed = false)
            }
        }

        // ── buttons ───────────────────────────────────────────────────────────
        SectionTitle("Buttons")
        SectionCard(marker) { ButtonsRow(state) }

        // ── raw report ────────────────────────────────────────────────────────
        SectionTitle("Latest raw report (hex)")
        SectionCard(marker) {
            Text(
                raw?.let(::hexPreview) ?: "—",
                Modifier.padding(16.dp),
                style = MaterialTheme.typography.bodySmall,
                fontFamily = FontFamily.Monospace,
            )
        }

        // ── session log ───────────────────────────────────────────────────────
        SectionTitle("Session log (newest first)", trailing = {
            TextButton(onClick = { copySessionLog() }, enabled = sessionLog.isNotEmpty()) { Text("Copy all") }
        })
        SectionCard(marker) {
            if (sessionLog.isEmpty()) {
                Text(
                    "No frames yet — move a stick or press buttons. On the PowerA the GIP " +
                        "report only arrives while something changes.",
                    Modifier.padding(16.dp),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } else {
                SelectionContainer {
                    Column(
                        Modifier
                            .padding(12.dp)
                            .heightIn(max = 320.dp)
                            .verticalScroll(logScroll)
                    ) {
                        sessionLog.forEach { line ->
                            Text(
                                line,
                                Modifier.padding(vertical = 1.dp),
                                style = MaterialTheme.typography.labelSmall,
                                fontFamily = FontFamily.Monospace,
                                color = if (line.startsWith("=="))
                                    MaterialTheme.colorScheme.primary
                                else
                                    MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                }
            }
        }
        Spacer(Modifier.height(16.dp))
    }
}

// ─── Guided capture wizard ─────────────────────────────────────────────────

private val GUIDED_STEPS = listOf(
    "FORWARD — push LEFT stick up",
    "BACK — pull LEFT stick down",
    "TURN LEFT — push LEFT stick left",
    "TURN RIGHT — push LEFT stick right",
    "LOOK UP — push RIGHT stick up",
    "LOOK DOWN — push RIGHT stick down",
    "LOOK LEFT — push RIGHT stick left",
    "LOOK RIGHT — push RIGHT stick right",
)
private const val STEP_MS = 3000L
private const val SAMPLE_HZ = 60L  // sample driver, 60 Hz

private enum class GuidPhase { IDLE, RUNNING, DONE }

private data class AxisRec(val min: Int, val max: Int, val final: Int) {
    fun render() = "x%d..%d>%d".format(min, max, final)
}

private data class StepRec(
    val step: Int,
    val label: String,
    val n: Int,
    val lx: AxisRec, val ly: AxisRec, val rx: AxisRec, val ry: AxisRec,
) {
    fun render() = "%2d %-48s n=%3d  L(%s %s) R(%s %s)"
        .format(step, label, n, lx.render(), ly.render(), rx.render(), ry.render())
}

/** Accumulator for one axis over one window. */
private class AxisAcc {
    var min = Int.MAX_VALUE
    var max = Int.MIN_VALUE
    var final = 0
    fun add(v: Int) { if (v < min) min = v; if (v > max) max = v; final = v }
}

/**
 * Guided capture card. Start clears previous results, prompts through the 8 directions
 * (3 s each), then renders a copyable dump. Restarting clears again.
 */
@Composable
private fun GuidedCaptureCard(onAppendLog: (String) -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()

    var phase by remember { mutableStateOf(GuidPhase.IDLE) }
    var stepIndex by remember { mutableIntStateOf(0) }
    var remainSec by remember { mutableIntStateOf(3) }
    var live by remember { mutableStateOf(SteamControllerState()) }
    var results by remember { mutableStateOf<List<StepRec>>(emptyList()) }
    var runJob by remember { mutableStateOf<Job?>(null) }

    fun exportText(): String = buildString {
        append("Guided capture · ")
        append(SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date()))
        append(" · ${GUIDED_STEPS.size} steps × ${STEP_MS / 1000}s\n")
        results.forEach { append(it.render()).append('\n') }
    }.trimEnd()

    fun copyResults() {
        val txt = exportText()
        val clip = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clip.setPrimaryClip(ClipData.newPlainText("guided_capture", txt))
        Toast.makeText(context, "Copied ${results.size} steps to clipboard", Toast.LENGTH_SHORT).show()
        onAppendLog("== COPIED ==")
    }

    fun start() {
        runJob?.cancel()
        results = emptyList()
        phase = GuidPhase.RUNNING
        stepIndex = 0
        remainSec = 3
        runJob = scope.launch {
            val captured = mutableListOf<StepRec>()
            for (i in GUIDED_STEPS.indices) {
                stepIndex = i
                val stepStart = SystemClock.elapsedRealtime()
                val accLx = AxisAcc(); val accLy = AxisAcc()
                val accRx = AxisAcc(); val accRy = AxisAcc()
                var samples = 0
                var lastStamp = 0L
                var lastLive = SteamControllerState()
                while (SystemClock.elapsedRealtime() - stepStart < STEP_MS) {
                    val now = SystemClock.elapsedRealtime()
                    if (now - lastStamp >= 1000L / SAMPLE_HZ) {
                        lastStamp = now
                        ControllerService.stateFlow.value?.let { st ->
                            accLx.add(st.leftJoyX.toInt()); accLy.add(st.leftJoyY.toInt())
                            accRx.add(st.rightJoyX.toInt()); accRy.add(st.rightJoyY.toInt())
                            samples++
                            lastLive = st
                        }
                    }
                    remainSec = ((STEP_MS - (now - stepStart) + 999) / 1000).toInt()
                    live = lastLive
                    delay(16)
                }
                if (accLx.min == Int.MAX_VALUE) {           // no frames arrived at all
                    accLx.min = 0; accLx.max = 0
                    accLy.min = 0; accLy.max = 0
                    accRx.min = 0; accRx.max = 0
                    accRy.min = 0; accRy.max = 0
                }
                captured += StepRec(
                    i + 1, GUIDED_STEPS[i], samples,
                    accLx.let { AxisRec(it.min, it.max, it.final) },
                    accLy.let { AxisRec(it.min, it.max, it.final) },
                    accRx.let { AxisRec(it.min, it.max, it.final) },
                    accRy.let { AxisRec(it.min, it.max, it.final) },
                )
            }
            results = captured
            phase = GuidPhase.DONE
            runJob = null
            onAppendLog("== GUIDED CAPTURE DONE — copy the list ==")
        }
    }

    SectionTitle("Guided capture")
    SectionCard(modifier = Modifier.focusRing(SectionShape).focusable()) {
        Column(Modifier.fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            when (phase) {
                GuidPhase.IDLE -> {
                    Text(
                        "Scripts 8 directions through the whole stick range (3 s each) and dumps " +
                            "min/max/final values per axis to a copyable list.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Button(onClick = { start() }, Modifier.fillMaxWidth()) { Text("Start guided capture") }
                }
                GuidPhase.RUNNING -> {
                    Text(
                        "${GUIDED_STEPS[stepIndex]}",
                        style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold,
                    )
                    Text(
                        "Step ${stepIndex + 1}/${GUIDED_STEPS.size} · move for $remainSec s…",
                        style = MaterialTheme.typography.labelMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    LinearProgressIndicator(
                        progress = { (stepIndex + (3 - remainSec) / 3f) / GUIDED_STEPS.size },
                        modifier = Modifier.fillMaxWidth().height(6.dp).clip(CircleShape),
                    )
                    Row {
                        InfoRow("LX", live.leftJoyX.toString(), Modifier.weight(1f))
                        InfoRow("LY", live.leftJoyY.toString(), Modifier.weight(1f))
                        InfoRow("RX", live.rightJoyX.toString(), Modifier.weight(1f))
                        InfoRow("RY", live.rightJoyY.toString(), Modifier.weight(1f))
                    }
                    TextButton(onClick = { runJob?.cancel(); phase = GuidPhase.IDLE; results = emptyList(); runJob = null }) {
                        Text("Abort")
                    }
                }
                GuidPhase.DONE -> {
                    Text(
                        results.joinToString("\n") { it.render() },
                        Modifier.fillMaxWidth(),
                        style = MaterialTheme.typography.labelSmall,
                        fontFamily = FontFamily.Monospace,
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Button(onClick = { copyResults() }) { Text("Copy results") }
                        OutlinedButton(onClick = { start() }) { Text("Start again") }
                    }
                }
            }
        }
    }
}

// ─── helpers ───────────────────────────────────────────────────────────────

/** Compact one-line frame record — kept short enough to eyeball in logcat too. */
private fun formatFrame(frame: Int, hz: Int, st: SteamControllerState, raw: ByteArray?): String {
    val time = SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(Date())
    val rid = raw?.takeIf { it.isNotEmpty() }?.let { "%02X".format(it[0].toInt() and 0xFF) } ?: "--"
    return String.format(
        Locale.US,
        "%s #%04d ID=%s L(%d,%d) R(%d,%d) LT=%d RT=%d BTN=0x%08X HZ=%d",
        time, frame, rid,
        st.leftJoyX, st.leftJoyY, st.rightJoyX, st.rightJoyY,
        st.leftTrigger, st.rightTrigger, st.buttons, hz,
    )
}

private fun norm(s: Short): String = "%.3f".format(Locale.US, s / 32767f)

private fun hexPreview(buf: ByteArray): String = buildString {
    val n = buf.size.coerceAtMost(24)
    for (i in 0 until n) {
        append("%02X ".format(buf[i].toInt() and 0xFF))
        if (i % 8 == 7) append("\n")
    }
    if (buf.size > n) append("… (${buf.size} bytes)")
}.trimEnd()

/** 2-D stick position indicator: dot follows the raw axis value inside the pad. */
@Composable
private fun StickPad(
    label: String,
    x: Short,
    y: Short,
    padSize: androidx.compose.ui.unit.Dp,
    modifier: Modifier = Modifier,
) {
    val colors = MaterialTheme.colorScheme
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally) {
        Canvas(
            Modifier
                .size(padSize)
                .clip(CircleShape)
        ) {
            val r = this.size.minDimension / 2f - 6f
            val c = center
            drawCircle(color = colors.surfaceContainerHighest)
            drawCircle(color = colors.outlineVariant, radius = r, style = Stroke(2.dp.toPx()))
            drawLine(colors.outlineVariant, Offset(c.x - r, c.y), Offset(c.x + r, c.y), strokeWidth = 1.dp.toPx())
            drawLine(colors.outlineVariant, Offset(c.x, c.y - r), Offset(c.x, c.y + r), strokeWidth = 1.dp.toPx())
            drawCircle(colors.outline, radius = 3.dp.toPx(), center = c)
            val xN = (x / 32767f).coerceIn(-1f, 1f)
            val yN = (y / 32767f).coerceIn(-1f, 1f)
            val pos = Offset(c.x + xN * r, c.y + yN * r)
            drawCircle(colors.primary, radius = 11.dp.toPx(), center = pos)
            drawCircle(colors.onPrimary, radius = 4.5.dp.toPx(), center = pos)
        }
        Text(
            "$label  X$x  Y$y",
            Modifier.padding(top = 6.dp),
            style = MaterialTheme.typography.labelMedium,
            fontFamily = FontFamily.Monospace,
        )
    }
}

@Composable
private fun ButtonsRow(st: SteamControllerState) {
    @Composable
    fun chip(label: String, mask: Int) {
        val on = st.isButtonPressed(mask)
        Surface(
            shape = CircleShape,
            color = if (on) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceContainerHighest,
            contentColor = if (on) MaterialTheme.colorScheme.onPrimary else MaterialTheme.colorScheme.onSurfaceVariant,
        ) {
            Text(
                label, Modifier.padding(horizontal = 12.dp, vertical = 7.dp),
                style = MaterialTheme.typography.labelLarge, fontWeight = FontWeight.Bold,
            )
        }
    }
    Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            chip("A", Buttons.A); chip("B", Buttons.B); chip("X", Buttons.X); chip("Y", Buttons.Y)
            chip("▲", Buttons.DPAD_UP); chip("▼", Buttons.DPAD_DOWN); chip("◀", Buttons.DPAD_LEFT); chip("▶", Buttons.DPAD_RIGHT)
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            chip("LB", Buttons.LB); chip("RB", Buttons.RB); chip("VIEW", Buttons.VIEW); chip("GUIDE", Buttons.STEAM)
            chip("MENU", Buttons.MENU); chip("L3", Buttons.LS); chip("R3", Buttons.RS)
        }
    }
}

/** Label, value and a bar; [signed] axes are centred so zero sits in the middle. */
@Composable
private fun AxisBar(label: String, value: Int, signed: Boolean = true) {
    val fraction = if (signed) (value + 32768) / 65535f else value / 32767f
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(label, Modifier.weight(1f), style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Text(value.toString(), style = MaterialTheme.typography.labelMedium, fontFamily = FontFamily.Monospace)
        }
        LinearProgressIndicator(
            progress = { fraction.coerceIn(0f, 1f) },
            modifier = Modifier.fillMaxWidth().height(8.dp).clip(CircleShape),
            drawStopIndicator = {},
        )
    }
}