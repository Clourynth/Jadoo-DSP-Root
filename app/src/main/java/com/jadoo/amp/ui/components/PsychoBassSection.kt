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
 * last on the dashboard. Every knob of the native NLD bass enhancer is here.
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
            SettingToggleRow(
                title = stringResource(R.string.dash_psy_limit),
                subtitle = stringResource(if (p.headroomLimit) R.string.dash_psy_limit_on else R.string.dash_psy_limit_off),
                checked = p.headroomLimit,
                onCheckedChange = { on -> upd { it.copy(headroomLimit = on) } }
            )
            if (p.headroomLimit) {
                PsyKnob(stringResource(R.string.dash_psy_margin, db(p.headroomMarginDb)), stringResource(R.string.dash_psy_margin_desc),
                    p.headroomMarginDb, 0f..12f) { v -> upd { it.copy(headroomMarginDb = v) } }
                SettingToggleRow(
                    title = stringResource(R.string.dash_psy_dynamic),
                    subtitle = stringResource(if (p.dynamicHeadroom) R.string.dash_psy_dynamic_on else R.string.dash_psy_dynamic_off),
                    checked = p.dynamicHeadroom,
                    onCheckedChange = { on -> upd { it.copy(dynamicHeadroom = on) } }
                )
            }
            SettingToggleRow(
                title = stringResource(R.string.dash_psy_leveler),
                subtitle = stringResource(if (p.levelerEnabled) R.string.dash_psy_leveler_on else R.string.dash_psy_leveler_off),
                checked = p.levelerEnabled,
                onCheckedChange = { on -> upd { it.copy(levelerEnabled = on) } }
            )
            if (p.levelerEnabled) {
                PsyKnob(stringResource(R.string.dash_psy_level_target, db(p.levelTargetDb)), stringResource(R.string.dash_psy_level_target_desc),
                    p.levelTargetDb, -60f..-10f) { v -> upd { it.copy(levelTargetDb = v) } }
                PsyKnob(stringResource(R.string.dash_psy_level_max, db(p.levelMaxDb)), stringResource(R.string.dash_psy_level_max_desc),
                    p.levelMaxDb, 0f..18f) { v -> upd { it.copy(levelMaxDb = v) } }
            }
            PsyKnob(stringResource(R.string.dash_psy_floor, p.floorHz.roundToInt()), stringResource(R.string.dash_psy_floor_desc),
                p.floorHz, 10f..250f) { v -> upd { it.copy(floorHz = v.roundToInt().toFloat()) } }
            PsyKnob(stringResource(R.string.dash_psy_ceil, p.ceilHz.roundToInt()), stringResource(R.string.dash_psy_ceil_desc),
                p.ceilHz, 10f..250f) { v -> upd { it.copy(ceilHz = v.roundToInt().toFloat()) } }
            PsyKnob(stringResource(R.string.dash_psy_final_hp, p.finalHpHz.roundToInt()), stringResource(R.string.dash_psy_final_hp_desc),
                p.finalHpHz, 10f..250f) { v -> upd { it.copy(finalHpHz = v.roundToInt().toFloat()) } }
            PsyKnob(stringResource(R.string.dash_psy_amount, db(p.amount)), stringResource(R.string.dash_psy_amount_desc),
                p.amount, 0f..15f) { v -> upd { it.copy(amount = v) } }
            PsyKnob(stringResource(R.string.dash_psy_second, db(p.satSecond)), stringResource(R.string.dash_psy_second_desc),
                p.satSecond, 0f..15f) { v -> upd { it.copy(satSecond = v) } }
            PsyKnob(stringResource(R.string.dash_psy_third, db(p.satThird)), stringResource(R.string.dash_psy_third_desc),
                p.satThird, 0f..15f) { v -> upd { it.copy(satThird = v) } }
            PsyKnob(stringResource(R.string.dash_psy_blend, db(p.blend)), stringResource(R.string.dash_psy_blend_desc),
                p.blend, 0f..1f) { v -> upd { it.copy(blend = v) } }
            PsyKnob(
                if (p.dryCutoffHz < 10f) stringResource(R.string.dash_psy_dry_off) else stringResource(R.string.dash_psy_dry, p.dryCutoffHz.roundToInt()),
                stringResource(R.string.dash_psy_dry_desc),
                p.dryCutoffHz, 0f..150f
            ) { v -> upd { it.copy(dryCutoffHz = v.roundToInt().toFloat()) } }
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
