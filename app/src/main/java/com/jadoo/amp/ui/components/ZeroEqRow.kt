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
import com.jadoo.amp.settings.ZeroEq

/** EXPERIMENTAL (not part of the original JadOO DSP): switch of the zero-latency equalizer, below the Bass enhancer. */
@Composable
fun ZeroEqRow(masterEnabled: Boolean, onAdjust: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val p by ZeroEq.settings.collectAsState()
    val mode by EngineMode.mode.collectAsState()
    val native by NativeEngine.state.collectAsState()
    LaunchedEffect(Unit) { ZeroEq.load(context) }
    val usable = mode == ProcessingMode.Library && native.available && !native.outdatedModule
    FeatureRow(
        icon = Icons.Default.GraphicEq,
        title = stringResource(R.string.zeq_switch),
        subtitle = when {
            !usable -> stringResource(R.string.zeq_sub_unavailable)
            p.enabled -> stringResource(R.string.zeq_sub_on)
            else -> stringResource(R.string.zeq_sub_off)
        },
        checked = p.enabled && usable,
        enabled = masterEnabled && usable,
        onCheckedChange = { on -> ZeroEq.update(context, scope) { it.copy(enabled = on) } }
    ) {
        FilledTonalButton(
            onClick = onAdjust, modifier = Modifier.fillMaxWidth(),
            colors = jadooTonalButtonColors(), border = jadooTonalButtonBorder()
        ) { Text(stringResource(R.string.zeq_adjust)) }
    }
}
