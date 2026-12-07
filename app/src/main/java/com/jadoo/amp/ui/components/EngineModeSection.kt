package com.jadoo.amp.ui.components

import androidx.compose.runtime.Composable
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
fun EngineModeSection() {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val mode by EngineMode.mode.collectAsState()
    val native by NativeEngine.state.collectAsState()
    LaunchedEffect(Unit) { EngineMode.load(context) }

    val library = mode == ProcessingMode.Library
    // Find the module without the power switch: ask the audio server for it.
    LaunchedEffect(library) {
        if (library && !NativeEngine.state.value.created) {
            kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { NativeEngine.probe() }
        }
    }
    val subtitle = when {
        !library -> stringResource(R.string.dash_engine_off)
        native.outdatedModule -> stringResource(R.string.dash_engine_on_outdated)
        native.created -> stringResource(R.string.dash_engine_on_ok)
        native.available -> stringResource(R.string.dash_engine_on_ready)
        else -> stringResource(R.string.dash_engine_on_missing, native.message)
    }
    GroupHeader(stringResource(R.string.dash_group_engine))
    FeatureGroup {
        SettingToggleRow(
            title = stringResource(R.string.dash_engine_library_title),
            subtitle = subtitle,
            checked = library,
            onCheckedChange = { on ->
                EngineMode.set(context, if (on) ProcessingMode.Library else ProcessingMode.Dynamics, scope)
            }
        )
    }
}
