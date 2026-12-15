package com.jadoo.amp.ui.components

import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.GraphicEq
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import com.jadoo.amp.R
import com.jadoo.amp.audio.NativeEngine
import com.jadoo.amp.settings.EngineMode
import com.jadoo.amp.settings.ProcessingMode
import com.jadoo.amp.settings.PsychoBass

/**
 * EXPERIMENTAL (not part of the original JadOO DSP): the Psychoacoustic Bass switch, last in the effects list and
 * only shown on the phone speaker. Its settings are on their own page ([com.jadoo.amp.ui.PsychoBassScreen]).
 */
@Composable
fun PsychoBassRow(masterEnabled: Boolean, onAdjust: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val p by PsychoBass.settings.collectAsState()
    val mode by EngineMode.mode.collectAsState()
    val native by NativeEngine.state.collectAsState()
    LaunchedEffect(Unit) { PsychoBass.load(context) }
    val usable = mode == ProcessingMode.Library && native.available && !native.outdatedModule
    FeatureRow(
        icon = Icons.Default.GraphicEq,
        title = stringResource(R.string.dash_psy_switch),
        subtitle = when {
            !usable -> stringResource(R.string.dash_psy_sub_unavailable)
            p.enabled -> stringResource(R.string.dash_psy_sub_on)
            else -> stringResource(R.string.dash_psy_sub_off)
        },
        checked = p.enabled && usable,
        enabled = masterEnabled && usable,
        onCheckedChange = { on -> PsychoBass.update(context, scope) { it.copy(enabled = on) } }
    ) {
        FilledTonalButton(
            onClick = onAdjust, modifier = Modifier.fillMaxWidth(),
            colors = jadooTonalButtonColors(), border = jadooTonalButtonBorder()
        ) { Text(stringResource(R.string.dash_psy_adjust)) }
    }
}
