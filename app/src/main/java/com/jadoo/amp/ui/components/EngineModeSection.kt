package com.jadoo.amp.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import com.jadoo.amp.R
import com.jadoo.amp.audio.NativeEngine
import com.jadoo.amp.settings.EngineMode
import com.jadoo.amp.settings.ProcessingMode

/**
 * The Engine group in settings: one switch between DynamicsProcessing (all
 * features) and the native library (only the ported features). The service
 * watches [EngineMode] and does the switching, so this only writes the choice.
 */
@Composable
fun EngineModeSection(onHelpClick: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val mode by EngineMode.mode.collectAsState()
    val native by NativeEngine.state.collectAsState()
    LaunchedEffect(Unit) { EngineMode.load(context) }

    val library = mode == ProcessingMode.Library
    // Find the module without the power switch: ask the audio server for it.
    LaunchedEffect(library) {
        if (!NativeEngine.state.value.created) {
            kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { NativeEngine.probe() }
        }
    }
    val usable = native.created || (native.available && !native.outdatedModule)
    LaunchedEffect(usable) { if (usable) EngineMode.onModuleUsable() }
    val subtitle = when {
        !library && !usable && native.outdatedModule -> stringResource(R.string.dash_engine_on_outdated)
        !library && !usable -> stringResource(R.string.dash_engine_not_installed)
        !library -> stringResource(R.string.dash_engine_off)
        native.outdatedModule -> stringResource(R.string.dash_engine_on_outdated)
        native.created -> stringResource(R.string.dash_engine_on_ok)
        native.available -> stringResource(R.string.dash_engine_on_ready)
        else -> stringResource(R.string.dash_engine_on_missing, native.message)
    }
    val frameMs by EngineMode.frameMs.collectAsState()
    GroupHeader(stringResource(R.string.dash_group_engine))
    FeatureGroup {
        SettingToggleRow(
            title = stringResource(R.string.dash_engine_library_title),
            subtitle = subtitle,
            checked = library && usable,
            onCheckedChange = { on ->
                EngineMode.set(context, if (on) ProcessingMode.Library else ProcessingMode.Dynamics, scope)
            },
            onHelpClick = onHelpClick,
            enabled = usable
        )
        if (library) {
            // Frame sizes are powers of two, so the slider only has the real stops.
            val stops = FRAME_STOPS_MS
            val index = stops.indices.minByOrNull { kotlin.math.abs(stops[it] - frameMs) } ?: stops.lastIndex
            Column(Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 8.dp)) {
                Text(
                    stringResource(R.string.dash_engine_frame_title, FRAME_LABELS[index]),
                    style = MaterialTheme.typography.bodyLarge
                )
                Text(
                    stringResource(R.string.dash_engine_frame_desc),
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant
                )
                Slider(
                    value = index.toFloat(),
                    onValueChange = { v ->
                        val i = v.roundToInt().coerceIn(0, stops.lastIndex)
                        if (i != index) EngineMode.setFrameMs(context, stops[i], scope)
                    },
                    valueRange = 0f..stops.lastIndex.toFloat(),
                    steps = stops.size - 2,
                    colors = SliderDefaults.colors(
                        activeTrackColor = MaterialTheme.colorScheme.primary,
                        inactiveTrackColor = MaterialTheme.colorScheme.surfaceContainerHighest,
                        thumbColor = MaterialTheme.colorScheme.primary
                    )
                )
            }
        }
    }
}

/** Preferred frame durations (ms) the slider offers; the engine rounds each up to a power-of-two block. */
private val FRAME_STOPS_MS = floatArrayOf(2.5f, 5f, 10f, 21f, 42f)

/** What those stops come to at 48 kHz (blocks of 128 to 2048 samples). */
private val FRAME_LABELS = arrayOf("2.7 ms", "5.3 ms", "10.7 ms", "21 ms", "42 ms (Android Engine)")
