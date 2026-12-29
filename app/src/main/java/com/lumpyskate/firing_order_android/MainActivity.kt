package com.lumpyskate.firing_order_android

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt
import kotlin.time.Duration.Companion.milliseconds

object NativeEngine {
    init {
        System.loadLibrary("firingorder")
    }

    external fun nativeGetEngineCount(): Int
    external fun nativeGetEngineName(index: Int): String
    external fun nativeGetEngineBlurb(index: Int): String
    external fun nativeGetEngineRedline(index: Int): Double
    external fun nativeGetEngineMaxGears(index: Int): Int
    external fun nativeIsPropeller(index: Int): Boolean

    external fun nativeStartAudio(engineIndex: Int): Boolean
    external fun nativeStopAudio()
    external fun nativeSelectEngine(engineIndex: Int)

    external fun nativeSetGas(gas: Float)
    external fun nativeSetBrake(brake: Float)
    external fun nativeSetClutch(clutch: Float)
    external fun nativeShiftUp()
    external fun nativeShiftDown()
    external fun nativeShiftNeutral()
    external fun nativeToggleIgnition()
    external fun nativeColdStart()
    external fun nativeSetAutoDrive(on: Boolean)
    external fun nativeSetAutomaticGearbox(on: Boolean)
    external fun nativeSetTractionControl(on: Boolean)
    external fun nativeSetStallMode(on: Boolean)
    external fun nativeSetMic(mic: Int)
    external fun nativeSetVolume(vol: Float)
    external fun nativePollTelemetry(outValues: DoubleArray, outFlags: IntArray)
    external fun nativeGetLastError(): String
}

data class EngineInfo(
    val name: String,
    val blurb: String,
    val redline: Double,
    val maxGears: Int,
    val isPropeller: Boolean
)

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            MaterialTheme(
                colorScheme = darkColorScheme(
                    primary = Color(0xFFFF6D00),
                    secondary = Color(0xFFFFAB40),
                    background = Color(0xFF0E1014),
                    surface = Color(0xFF181B22),
                    error = Color(0xFFCF6679)
                )
            ) {
                Surface(
                    modifier = Modifier.fillMaxSize(),
                    color = MaterialTheme.colorScheme.background
                ) {
                    FiringOrderCockpit()
                }
            }
        }
    }

    override fun onStop() {
        if (!isChangingConfigurations) {
            NativeEngine.nativeStopAudio()
        }
        super.onStop()
    }

    override fun onDestroy() {
        if (!isChangingConfigurations) {
            NativeEngine.nativeStopAudio()
        }
        super.onDestroy()
    }
}

@Composable
fun FiringOrderCockpit() {
    val engines = remember {
        try {
            val count = NativeEngine.nativeGetEngineCount()
            (0 until count).map { idx ->
                EngineInfo(
                    name = NativeEngine.nativeGetEngineName(idx),
                    blurb = NativeEngine.nativeGetEngineBlurb(idx),
                    redline = NativeEngine.nativeGetEngineRedline(idx),
                    maxGears = NativeEngine.nativeGetEngineMaxGears(idx),
                    isPropeller = NativeEngine.nativeIsPropeller(idx)
                )
            }
        } catch (_: UnsatisfiedLinkError) {
            emptyList()
        }
    }

    var selectedIndex by remember { mutableIntStateOf(0) }
    var dropdownExpanded by remember { mutableStateOf(false) }
    var showSetupDialog by remember { mutableStateOf(false) }

    var audioRunning by remember { mutableStateOf(false) }
    var errorMessage by remember {
        mutableStateOf(if (engines.isEmpty()) "Native C++ library failed to load." else "")
    }
    var toastNote by remember { mutableStateOf("") }

    // Driver controls
    var gasPedalDown by remember { mutableStateOf(false) }
    var brakePedalDown by remember { mutableStateOf(false) }
    var clutchPedalDown by remember { mutableStateOf(false) }
    var latchedThrottle by remember { mutableFloatStateOf(0f) }
    var blipActive by remember { mutableStateOf(false) }

    var autoDrive by remember { mutableStateOf(false) }
    var autoGearbox by remember { mutableStateOf(false) }
    var tractionControl by remember { mutableStateOf(true) }
    var stallMode by remember { mutableStateOf(false) }
    var micIndex by remember { mutableIntStateOf(0) }
    var volume by remember { mutableFloatStateOf(0.85f) }

    // Live telemetry
    var rpm by remember { mutableDoubleStateOf(0.0) }
    var kmh by remember { mutableDoubleStateOf(0.0) }
    var kw by remember { mutableDoubleStateOf(0.0) }
    var nm by remember { mutableDoubleStateOf(0.0) }
    var liveThrottle by remember { mutableDoubleStateOf(0.0) }
    var liveBrake by remember { mutableDoubleStateOf(0.0) }
    var liveClutch by remember { mutableDoubleStateOf(0.0) }
    var boostBar by remember { mutableDoubleStateOf(0.0) }
    var slip by remember { mutableDoubleStateOf(0.0) }
    var cpuLoad by remember { mutableDoubleStateOf(0.0) }

    var gear by remember { mutableIntStateOf(0) }
    var engineRunning by remember { mutableStateOf(false) }
    var engineStarting by remember { mutableStateOf(false) }
    var limiter by remember { mutableStateOf(false) }
    var launchReady by remember { mutableStateOf(false) }
    var tcActive by remember { mutableStateOf(false) }
    var clutchSlipping by remember { mutableStateOf(false) }

    val currentEngine = engines.getOrNull(selectedIndex)
    val isProp = currentEngine?.isPropeller == true

    LaunchedEffect(gasPedalDown, latchedThrottle, blipActive) {
        val target = max(
            if (gasPedalDown) 1.0f else 0.0f,
            max(latchedThrottle, if (blipActive) 0.85f else 0.0f)
        )
        NativeEngine.nativeSetGas(target)
    }
    LaunchedEffect(brakePedalDown) {
        NativeEngine.nativeSetBrake(if (brakePedalDown) 0.90f else 0.0f)
    }
    LaunchedEffect(clutchPedalDown) {
        NativeEngine.nativeSetClutch(if (clutchPedalDown) 1.0f else 0.0f)
    }
    LaunchedEffect(blipActive) {
        if (blipActive) {
            delay(220.milliseconds)
            blipActive = false
        }
    }
    LaunchedEffect(toastNote) {
        if (toastNote.isNotBlank()) {
            delay(2500.milliseconds)
            toastNote = ""
        }
    }

    LaunchedEffect(audioRunning) {
        val vals = DoubleArray(12)
        val flags = IntArray(11)
        while (audioRunning) {
            NativeEngine.nativePollTelemetry(vals, flags)
            rpm = vals[0]
            kmh = vals[1]
            kw = vals[2]
            nm = vals[3]
            liveThrottle = vals[4]
            liveBrake = vals[6]
            liveClutch = vals[7]
            boostBar = vals[8]
            slip = vals[10]
            cpuLoad = vals[11]

            gear = flags[0]
            engineRunning = flags[1] == 1
            engineStarting = flags[2] == 1
            limiter = flags[3] == 1
            clutchSlipping = flags[5] == 1
            tcActive = flags[6] == 1
            launchReady = flags[7] == 1

            if (flags[9] == 0) {
                audioRunning = false
                val err = NativeEngine.nativeGetLastError()
                if (err.isNotBlank()) errorMessage = err
                break
            }
            if (flags[10] == 1) {
                toastNote = "Too fast for that gear (would over-rev)"
            }
            delay(30.milliseconds)
        }
        if (!audioRunning) {
            rpm = 0.0
            kmh = 0.0
            engineRunning = false
            engineStarting = false
        }
    }

    // Reusable UI sections
    val topBar: @Composable () -> Unit = {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(modifier = Modifier.weight(1f)) {
                OutlinedButton(
                    onClick = { if (engines.isNotEmpty()) dropdownExpanded = true },
                    modifier = Modifier.fillMaxWidth(),
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp)
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = currentEngine?.name ?: "No engines",
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            color = MaterialTheme.colorScheme.onSurface,
                            modifier = Modifier.weight(1f)
                        )
                        Text(" ▼", color = Color.Gray)
                    }
                }

                DropdownMenu(
                    expanded = dropdownExpanded,
                    onDismissRequest = { dropdownExpanded = false },
                    modifier = Modifier.widthIn(min = 240.dp, max = 380.dp)
                ) {
                    engines.forEachIndexed { idx, eng ->
                        DropdownMenuItem(
                            text = {
                                Column {
                                    Text(eng.name, fontWeight = FontWeight.SemiBold)
                                    Text(
                                        eng.blurb,
                                        style = MaterialTheme.typography.bodySmall,
                                        color = Color.Gray
                                    )
                                }
                            },
                            onClick = {
                                selectedIndex = idx
                                dropdownExpanded = false
                                latchedThrottle = 0f
                                if (audioRunning) {
                                    NativeEngine.nativeSelectEngine(idx)
                                }
                            }
                        )
                    }
                }
            }

            OutlinedButton(
                onClick = { showSetupDialog = true },
                contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp)
            ) {
                Text(
                    text = if (autoDrive) "⚙ Demo" else "⚙ Setup",
                    color = if (autoDrive) MaterialTheme.colorScheme.secondary else MaterialTheme.colorScheme.onSurface,
                    fontSize = 13.sp
                )
            }

            Button(
                onClick = {
                    if (audioRunning) {
                        NativeEngine.nativeStopAudio()
                        audioRunning = false
                    } else {
                        errorMessage = ""
                        NativeEngine.nativeSetMic(micIndex)
                        NativeEngine.nativeSetVolume(volume)
                        NativeEngine.nativeSetAutoDrive(autoDrive)
                        NativeEngine.nativeSetAutomaticGearbox(autoGearbox)
                        NativeEngine.nativeSetTractionControl(tractionControl)
                        NativeEngine.nativeSetStallMode(stallMode)
                        if (NativeEngine.nativeStartAudio(selectedIndex)) {
                            audioRunning = true
                        } else {
                            errorMessage = NativeEngine.nativeGetLastError()
                                .ifBlank { "Unable to start audio stream." }
                        }
                    }
                },
                enabled = engines.isNotEmpty(),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (audioRunning) Color(0xFFC62828) else Color(0xFF2E7D32)
                ),
                contentPadding = PaddingValues(horizontal = 14.dp, vertical = 8.dp)
            ) {
                Text(
                    text = if (audioRunning) "■ Stop" else "▶ Start",
                    fontWeight = FontWeight.Bold
                )
            }
        }
    }

    val clusterCard: @Composable (Boolean) -> Unit = { compact ->
        val redline = currentEngine?.redline ?: 7000.0
        val maxGears = currentEngine?.maxGears ?: 6
        val shiftNow = !isProp && gear in 1 until maxGears && rpm > redline * 0.93

        Card(
            modifier = Modifier.fillMaxWidth(),
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface)
        ) {
            Column(
                modifier = Modifier.padding(if (compact) 12.dp else 16.dp),
                verticalArrangement = Arrangement.spacedBy(if (compact) 6.dp else 10.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(verticalAlignment = Alignment.Bottom) {
                        Text(
                            text = "${rpm.roundToInt()}",
                            fontSize = if (compact) 28.sp else 38.sp,
                            fontWeight = FontWeight.Bold,
                            fontFamily = FontFamily.Monospace,
                            color = if (limiter) Color(0xFFFF5252) else MaterialTheme.colorScheme.onSurface
                        )
                        Text(
                            text = " RPM",
                            fontSize = 12.sp,
                            color = Color.Gray,
                            modifier = Modifier.padding(bottom = 4.dp)
                        )
                    }

                    val gearLabel = when {
                        isProp -> "PROP"
                        gear == 0 -> "N"
                        else -> "$gear"
                    }
                    Box(
                        modifier = Modifier
                            .clip(RoundedCornerShape(10.dp))
                            .background(
                                when {
                                    limiter -> Color(0xFFB71C1C)
                                    shiftNow -> Color(0xFF2E7D32)
                                    else -> Color(0xFF252A34)
                                }
                            )
                            .padding(horizontal = 14.dp, vertical = 6.dp)
                    ) {
                        Text(
                            text = when {
                                limiter -> "LIMIT"
                                shiftNow -> "$gearLabel ▲"
                                else -> gearLabel
                            },
                            fontSize = if (compact) 18.sp else 22.sp,
                            fontWeight = FontWeight.Bold,
                            fontFamily = FontFamily.Monospace,
                            color = Color.White
                        )
                    }
                }

                // RPM Bar
                val rpmFrac = (rpm / (redline * 1.06)).toFloat().coerceIn(0f, 1f)
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(10.dp)
                        .clip(RoundedCornerShape(5.dp))
                        .background(Color(0xFF252A34))
                ) {
                    Box(
                        modifier = Modifier
                            .fillMaxHeight()
                            .fillMaxWidth(rpmFrac)
                            .background(
                                when {
                                    rpmFrac > 0.88f -> Color(0xFFFF5252)
                                    rpmFrac > 0.72f -> Color(0xFFFFAB40)
                                    else -> Color(0xFF69F0AE)
                                }
                            )
                    )
                }

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Text("${kmh.roundToInt()} km/h", fontFamily = FontFamily.Monospace, fontSize = 13.sp)
                    Text("${kw.roundToInt()} kW", fontFamily = FontFamily.Monospace, fontSize = 13.sp)
                    Text("${nm.roundToInt()} Nm", fontFamily = FontFamily.Monospace, fontSize = 13.sp)
                    Text(
                        text = if (abs(boostBar) >= 0.05) {
                            String.format(Locale.US, "%+.2f bar", boostBar)
                        } else {
                            "NA"
                        },
                        fontFamily = FontFamily.Monospace,
                        fontSize = 13.sp,
                        color = Color.Gray
                    )
                }

                val statusMsg = when {
                    errorMessage.isNotBlank() -> errorMessage
                    toastNote.isNotBlank() -> toastNote
                    !audioRunning -> currentEngine?.blurb ?: "Tap ▶ Start to crank engine"
                    launchReady -> "LAUNCH CONTROL: release Brake!"
                    abs(slip) > 0.3 && kmh > 1.0 -> if (slip > 0) "WHEELSPIN" else "WHEELS LOCKING"
                    tcActive -> "Traction control active"
                    clutchSlipping -> "Clutch slipping"
                    engineStarting -> "Cranking starter..."
                    engineRunning -> if (autoDrive) "Demo driving (${(cpuLoad * 100).roundToInt()}% CPU)" else "Running"
                    else -> "Engine off — tap Ignition to start"
                }
                Text(
                    text = statusMsg,
                    fontSize = 12.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    color = when {
                        errorMessage.isNotBlank() -> MaterialTheme.colorScheme.error
                        toastNote.isNotBlank() || launchReady -> Color(0xFFFFAB40)
                        !audioRunning -> Color.Gray
                        engineRunning -> Color(0xFF69F0AE)
                        engineStarting -> Color(0xFFFFAB40)
                        else -> Color(0xFFFF8A65)
                    }
                )
            }
        }
    }

    val shifterAndHoldControls: @Composable () -> Unit = {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                Button(
                    onClick = { NativeEngine.nativeToggleIgnition() },
                    enabled = audioRunning,
                    colors = ButtonDefaults.buttonColors(
                        containerColor = if (engineRunning || engineStarting) Color(0xFF37474F) else MaterialTheme.colorScheme.primary
                    ),
                    modifier = Modifier.weight(1.2f),
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 8.dp)
                ) {
                    Text(
                        text = if (engineRunning || engineStarting) "Key Off" else "Ignition",
                        fontSize = 12.sp,
                        maxLines = 1
                    )
                }

                if (!isProp) {
                    OutlinedButton(
                        onClick = { NativeEngine.nativeShiftDown() },
                        enabled = audioRunning && !autoDrive,
                        modifier = Modifier.weight(1f),
                        contentPadding = PaddingValues(horizontal = 6.dp, vertical = 8.dp)
                    ) {
                        Text("Gear −", fontSize = 12.sp, fontWeight = FontWeight.Bold, maxLines = 1)
                    }
                    OutlinedButton(
                        onClick = { NativeEngine.nativeShiftNeutral() },
                        enabled = audioRunning && !autoDrive,
                        contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp)
                    ) {
                        Text("N", fontSize = 12.sp, fontWeight = FontWeight.Bold)
                    }
                    OutlinedButton(
                        onClick = { NativeEngine.nativeShiftUp() },
                        enabled = audioRunning && !autoDrive,
                        modifier = Modifier.weight(1f),
                        contentPadding = PaddingValues(horizontal = 6.dp, vertical = 8.dp)
                    ) {
                        Text("Gear +", fontSize = 12.sp, fontWeight = FontWeight.Bold, maxLines = 1)
                    }
                }

                Button(
                    onClick = {
                        if (autoDrive) {
                            autoDrive = false
                            NativeEngine.nativeSetAutoDrive(false)
                        }
                        blipActive = true
                    },
                    enabled = audioRunning,
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 8.dp)
                ) {
                    Text("Blip", fontSize = 12.sp)
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = "Hold ${(latchedThrottle * 100).roundToInt()}%",
                    fontFamily = FontFamily.Monospace,
                    fontSize = 12.sp,
                    color = Color.Gray
                )
                Slider(
                    value = latchedThrottle,
                    onValueChange = {
                        if (autoDrive) {
                            autoDrive = false
                            NativeEngine.nativeSetAutoDrive(false)
                        }
                        latchedThrottle = it
                    },
                    valueRange = 0f..1f,
                    modifier = Modifier
                        .weight(1f)
                        .height(28.dp)
                )
            }
        }
    }

    val pedalsRow: @Composable (Modifier) -> Unit = { mod ->
        Row(
            modifier = mod,
            horizontalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            if (!isProp) {
                TouchPedal(
                    label = "CLUTCH",
                    pressed = clutchPedalDown,
                    liveFill = liveClutch.toFloat(),
                    activeColor = Color(0xFF42A5F5),
                    modifier = Modifier.weight(1f),
                    onDownChanged = { clutchPedalDown = it }
                )
                TouchPedal(
                    label = "BRAKE",
                    pressed = brakePedalDown,
                    liveFill = liveBrake.toFloat(),
                    activeColor = Color(0xFFEF5350),
                    modifier = Modifier.weight(1f),
                    onDownChanged = { down ->
                        if (down && autoDrive) {
                            autoDrive = false
                            NativeEngine.nativeSetAutoDrive(false)
                        }
                        brakePedalDown = down
                    }
                )
            }
            TouchPedal(
                label = if (isProp) "THROTTLE" else "GAS",
                pressed = gasPedalDown,
                liveFill = liveThrottle.toFloat(),
                activeColor = Color(0xFF66BB6A),
                modifier = Modifier.weight(1.3f),
                onDownChanged = { down ->
                    if (down) {
                        latchedThrottle = 0f
                        if (autoDrive) {
                            autoDrive = false
                            NativeEngine.nativeSetAutoDrive(false)
                        }
                    }
                    gasPedalDown = down
                }
            )
        }
    }

    Scaffold { innerPadding ->
        BoxWithConstraints(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
                .padding(12.dp)
        ) {
            val isLandscape = maxWidth > maxHeight

            if (isLandscape) {
                Column(
                    modifier = Modifier.fillMaxSize(),
                    verticalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    topBar()
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .weight(1f),
                        horizontalArrangement = Arrangement.spacedBy(12.dp)
                    ) {
                        Column(
                            modifier = Modifier
                                .weight(1f)
                                .fillMaxHeight()
                                .verticalScroll(rememberScrollState()),
                            verticalArrangement = Arrangement.SpaceBetween
                        ) {
                            clusterCard(true)
                            Spacer(modifier = Modifier.height(8.dp))
                            shifterAndHoldControls()
                        }
                        pedalsRow(
                            Modifier
                                .weight(1.1f)
                                .fillMaxHeight()
                        )
                    }
                }
            } else {
                Column(
                    modifier = Modifier.fillMaxSize(),
                    verticalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    topBar()
                    clusterCard(false)
                    shifterAndHoldControls()
                    Spacer(modifier = Modifier.weight(1f))
                    pedalsRow(
                        Modifier
                            .fillMaxWidth()
                            .height(165.dp)
                    )
                }
            }
        }
    }

    if (showSetupDialog) {
        val micNames = listOf("Outside", "Engine bay", "Cabin")
        AlertDialog(
            onDismissRequest = { showSetupDialog = false },
            title = { Text("Car & Audio Setup") },
            text = {
                Column(
                    modifier = Modifier.verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    SetupSwitchRow("Auto-Drive Demo", autoDrive) {
                        autoDrive = it
                        NativeEngine.nativeSetAutoDrive(it)
                    }
                    if (!isProp) {
                        SetupSwitchRow("Automatic Gearbox", autoGearbox) {
                            autoGearbox = it
                            NativeEngine.nativeSetAutomaticGearbox(it)
                        }
                        SetupSwitchRow("Traction Control", tractionControl) {
                            tractionControl = it
                            NativeEngine.nativeSetTractionControl(it)
                        }
                        SetupSwitchRow("Stalling (realistic clutch)", stallMode) {
                            stallMode = it
                            NativeEngine.nativeSetStallMode(it)
                        }
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text("Microphone", fontSize = 14.sp)
                        OutlinedButton(
                            onClick = {
                                micIndex = (micIndex + 1) % 3
                                NativeEngine.nativeSetMic(micIndex)
                            }
                        ) {
                            Text(micNames[micIndex])
                        }
                    }

                    Column {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween
                        ) {
                            Text("Volume", fontSize = 14.sp)
                            Text("${(volume * 100).roundToInt()}%", fontFamily = FontFamily.Monospace)
                        }
                        Slider(
                            value = volume,
                            onValueChange = {
                                volume = it
                                NativeEngine.nativeSetVolume(it)
                            },
                            valueRange = 0f..1.4f
                        )
                    }

                    OutlinedButton(
                        onClick = {
                            autoDrive = false
                            latchedThrottle = 0f
                            NativeEngine.nativeColdStart()
                            showSetupDialog = false
                        },
                        enabled = audioRunning,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Text("Cold Start (stop & crank cold)")
                    }
                }
            },
            confirmButton = {
                TextButton(onClick = { showSetupDialog = false }) {
                    Text("Done")
                }
            }
        )
    }
}

@Composable
fun SetupSwitchRow(
    label: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(label, fontSize = 14.sp)
        Switch(checked = checked, onCheckedChange = onCheckedChange)
    }
}

@Composable
fun TouchPedal(
    label: String,
    pressed: Boolean,
    liveFill: Float,
    activeColor: Color,
    modifier: Modifier = Modifier,
    onDownChanged: (Boolean) -> Unit
) {
    val fill = liveFill.coerceIn(0f, 1f)
    Box(
        modifier = modifier
            .fillMaxHeight()
            .clip(RoundedCornerShape(16.dp))
            .background(Color(0xFF181C24))
            .border(
                width = 2.dp,
                color = if (pressed) activeColor else Color(0xFF2D3340),
                shape = RoundedCornerShape(16.dp)
            )
            .pointerInput(Unit) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    onDownChanged(true)
                    try {
                        waitForUpOrCancellation()
                    } finally {
                        onDownChanged(false)
                    }
                }
            },
        contentAlignment = Alignment.BottomCenter
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .fillMaxHeight(fill)
                .background(activeColor.copy(alpha = 0.35f))
        )
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(12.dp),
            verticalArrangement = Arrangement.SpaceBetween,
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Text(
                text = "${(fill * 100).roundToInt()}%",
                fontFamily = FontFamily.Monospace,
                fontSize = 13.sp,
                color = if (pressed) activeColor else Color.Gray
            )
            Text(
                text = label,
                fontWeight = FontWeight.Bold,
                fontSize = 15.sp,
                color = if (pressed) Color.White else Color.LightGray
            )
        }
    }
}