package com.jadoo.amp.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.jadoo.amp.R
import com.jadoo.amp.audio.NativeEngine
import com.jadoo.amp.settings.EngineMode
import com.jadoo.amp.settings.ProcessingMode
import com.jadoo.amp.settings.PsychoBass
import com.jadoo.amp.settings.PsychoBassSettings
import kotlin.math.roundToInt

/**
 * EXPERIMENTAL (not part of the original JadOO DSP): the Psychoacoustic Bass group,
 * last on the dashboard. Every knob of the native virtual bass is here.
 */
@Composable
fun PsychoBassSection() {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val p by PsychoBass.settings.collectAsState()
    val mode by EngineMode.mode.collectAsState()
    val native by NativeEngine.state.collectAsState()
    LaunchedEffect(Unit) { PsychoBass.load(context) }

    val usable = mode == ProcessingMode.Library && native.available && !native.outdatedModule
    val upd = { f: (PsychoBassSettings) -> PsychoBassSettings -> PsychoBass.update(context, scope, f) }

    GroupHeader(stringResource(R.string.dash_psy_title))
    FeatureGroup {
        SettingToggleRow(
            title = stringResource(R.string.dash_psy_switch),
            subtitle = when {
                !usable -> stringResource(R.string.dash_psy_sub_unavailable)
                p.enabled -> stringResource(R.string.dash_psy_sub_on)
                else -> stringResource(R.string.dash_psy_sub_off)
            },
            checked = p.enabled && usable,
            onCheckedChange = { on -> upd { it.copy(enabled = on) } },
            enabled = usable
        )
        if (usable) {
            PsyKnob(stringResource(R.string.dash_psy_fc, p.fc.roundToInt()), stringResource(R.string.dash_psy_fc_desc),
                p.fc, 60f..250f) { v -> upd { it.copy(fc = v.roundToInt().toFloat()) } }
            PsyKnob(stringResource(R.string.dash_psy_k, p.k), stringResource(R.string.dash_psy_k_desc),
                p.k.toFloat(), 1f..6f, steps = 4) { v -> upd { it.copy(k = v.roundToInt()) } }
            PsyKnob(stringResource(R.string.dash_psy_transient, db(p.transientDb)), stringResource(R.string.dash_psy_transient_desc),
                p.transientDb, -60f..30f) { v -> upd { it.copy(transientDb = v) } }
            PsyKnob(stringResource(R.string.dash_psy_harmonic, db(p.harmonicDb)), stringResource(R.string.dash_psy_harmonic_desc),
                p.harmonicDb, -40f..30f) { v -> upd { it.copy(harmonicDb = v) } }
            PsyKnob(stringResource(R.string.dash_psy_alpha_low, db(p.alphaLow)), stringResource(R.string.dash_psy_alpha_low_desc),
                p.alphaLow, 0f..60f) { v -> upd { it.copy(alphaLow = v) } }
            PsyKnob(stringResource(R.string.dash_psy_alpha_high, db(p.alphaHigh)), stringResource(R.string.dash_psy_alpha_high_desc),
                p.alphaHigh, 0f..60f) { v -> upd { it.copy(alphaHigh = v) } }
            PsyKnob(stringResource(R.string.dash_psy_threshold, db(p.thresholdDb)), stringResource(R.string.dash_psy_threshold_desc),
                p.thresholdDb, -90f..-3f) { v -> upd { it.copy(thresholdDb = v) } }
            PsyKnob(stringResource(R.string.dash_psy_tau, (p.tau * 1000f).roundToInt()), stringResource(R.string.dash_psy_tau_desc),
                p.tau, 0.005f..0.3f) { v -> upd { it.copy(tau = v) } }
            TextButton(
                onClick = { upd { PsychoBassSettings(enabled = it.enabled) } },
                modifier = Modifier.padding(horizontal = 12.dp)
            ) { Text(stringResource(R.string.dash_psy_reset)) }
        }
    }
}

private fun db(v: Float): String = String.format(java.util.Locale.US, "%.1f", v)

@Composable
private fun PsyKnob(
    title: String,
    desc: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    steps: Int = 0,
    onChange: (Float) -> Unit
) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 8.dp)) {
        Text(title, style = MaterialTheme.typography.bodyLarge)
        Text(desc, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Slider(
            value = value.coerceIn(range.start, range.endInclusive),
            onValueChange = onChange,
            valueRange = range,
            steps = steps,
            colors = SliderDefaults.colors(
                activeTrackColor = MaterialTheme.colorScheme.primary,
                inactiveTrackColor = MaterialTheme.colorScheme.surfaceContainerHighest,
                thumbColor = MaterialTheme.colorScheme.primary
            )
        )
    }
}
