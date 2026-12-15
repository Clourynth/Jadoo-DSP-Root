package com.jadoo.amp.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.jadoo.amp.R
import com.jadoo.amp.settings.PsychoBass
import com.jadoo.amp.settings.PsychoBassSettings
import com.jadoo.amp.ui.components.FeatureGroup
import com.jadoo.amp.ui.components.GlassPinnedLayout
import com.jadoo.amp.ui.components.GlassTopBar
import com.jadoo.amp.ui.components.SettingToggleRow
import com.jadoo.amp.ui.components.glassContentSource
import com.jadoo.amp.ui.theme.LocalUiStyle
import com.jadoo.amp.ui.theme.UiStyle
import kotlin.math.roundToInt

/**
 * EXPERIMENTAL (not part of the original JadOO DSP): every setting of the Psychoacoustic Bass on a page of its own,
 * laid out like the parametric EQ page. L and R pick the channel being edited; "Link left and right" makes one set of
 * settings drive both channels (and hides the pills).
 */
@Composable
fun PsychoBassScreen(onNavigateBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val p by PsychoBass.settings.collectAsState()
    LaunchedEffect(Unit) { PsychoBass.load(context) }
    var rightSide by remember { mutableStateOf(false) }
    val showRight = rightSide && !p.linked
    val cur: PsychoBassSettings = if (showRight) (p.right ?: p.asChannel()) else p
    val upd = { f: (PsychoBassSettings) -> PsychoBassSettings ->
        PsychoBass.update(context, scope) { it.editChannel(showRight, f) }
    }

    val glass = LocalUiStyle.current == UiStyle.LiquidGlass
    val topBar: @Composable RowScope.() -> Unit = {
        IconButton(onClick = onNavigateBack) {
            Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.scr_cd_back))
        }
        androidx.compose.foundation.layout.Spacer(Modifier.weight(1f))
        TextButton(onClick = {
            // resets the channel being edited (both when linked); the master switch and the link choice stay
            upd { PsychoBassSettings() }
        }) { Text(stringResource(R.string.scr_reset)) }
    }
    GlassPinnedLayout(Modifier.fillMaxSize(), header = { if (glass) GlassTopBar(content = topBar) }) { headerTop ->
        Column(
            modifier = if (glass) Modifier
                .fillMaxSize()
                .glassContentSource()
                .verticalScroll(rememberScrollState())
                .padding(16.dp)
                .padding(top = headerTop)
            else Modifier
                .fillMaxSize()
                .padding(16.dp)
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(16.dp)
        ) {
            if (!glass) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, content = topBar)
            }
            Column(Modifier.padding(horizontal = 8.dp)) {
                Text(stringResource(R.string.dash_psy_title), style = MaterialTheme.typography.displaySmall)
                Text(
                    stringResource(R.string.dash_psy_page_summary),
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant
                )
            }

            // ── Channel: L / R (hidden while linked) ──
            if (!p.linked) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    FilterTypePill(
                        label = stringResource(R.string.dash_psy_left), selected = !showRight,
                        onClick = { rightSide = false }, modifier = Modifier.weight(1f)
                    )
                    FilterTypePill(
                        label = stringResource(R.string.dash_psy_right), selected = showRight,
                        onClick = { rightSide = true }, modifier = Modifier.weight(1f)
                    )
                }
            }
            FeatureGroup {
                SettingToggleRow(
                    title = stringResource(R.string.dash_psy_link),
                    subtitle = stringResource(if (p.linked) R.string.dash_psy_link_on else R.string.dash_psy_link_off),
                    checked = p.linked,
                    onCheckedChange = { on ->
                        if (on) rightSide = false
                        PsychoBass.update(context, scope) {
                            // unlinking starts the right channel as a copy of the left one
                            if (on) it.copy(linked = true) else it.copy(linked = false, right = it.right ?: it.asChannel())
                        }
                    }
                )
            }
            FeatureGroup {
                SettingToggleRow(
                    title = stringResource(R.string.dash_psy_limit),
                    subtitle = stringResource(if (cur.headroomLimit) R.string.dash_psy_limit_on else R.string.dash_psy_limit_off),
                    checked = cur.headroomLimit,
                    onCheckedChange = { on -> upd { it.copy(headroomLimit = on) } }
                )
                if (cur.headroomLimit) {
                    PsyKnob(stringResource(R.string.dash_psy_margin, db(cur.headroomMarginDb)), stringResource(R.string.dash_psy_margin_desc),
                        cur.headroomMarginDb, 0f..12f) { v -> upd { it.copy(headroomMarginDb = v) } }
                    SettingToggleRow(
                        title = stringResource(R.string.dash_psy_dynamic),
                        subtitle = stringResource(if (cur.dynamicHeadroom) R.string.dash_psy_dynamic_on else R.string.dash_psy_dynamic_off),
                        checked = cur.dynamicHeadroom,
                        onCheckedChange = { on -> upd { it.copy(dynamicHeadroom = on) } }
                    )
                }
                SettingToggleRow(
                    title = stringResource(R.string.dash_psy_leveler),
                    subtitle = stringResource(if (cur.levelerEnabled) R.string.dash_psy_leveler_on else R.string.dash_psy_leveler_off),
                    checked = cur.levelerEnabled,
                    onCheckedChange = { on -> upd { it.copy(levelerEnabled = on) } }
                )
                if (cur.levelerEnabled) {
                    PsyKnob(stringResource(R.string.dash_psy_level_target, db(cur.levelTargetDb)), stringResource(R.string.dash_psy_level_target_desc),
                        cur.levelTargetDb, -60f..-10f) { v -> upd { it.copy(levelTargetDb = v) } }
                    PsyKnob(stringResource(R.string.dash_psy_level_max, db(cur.levelMaxDb)), stringResource(R.string.dash_psy_level_max_desc),
                        cur.levelMaxDb, 0f..18f) { v -> upd { it.copy(levelMaxDb = v) } }
                }
                PsyKnob(stringResource(R.string.dash_psy_floor, cur.floorHz.roundToInt()), stringResource(R.string.dash_psy_floor_desc),
                    cur.floorHz, 10f..250f) { v -> upd { it.copy(floorHz = v.roundToInt().toFloat()) } }
                PsyKnob(stringResource(R.string.dash_psy_ceil, cur.ceilHz.roundToInt()), stringResource(R.string.dash_psy_ceil_desc),
                    cur.ceilHz, 10f..250f) { v -> upd { it.copy(ceilHz = v.roundToInt().toFloat()) } }
                PsyKnob(stringResource(R.string.dash_psy_final_hp, cur.finalHpHz.roundToInt()), stringResource(R.string.dash_psy_final_hp_desc),
                    cur.finalHpHz, 10f..250f) { v -> upd { it.copy(finalHpHz = v.roundToInt().toFloat()) } }
                PsyKnob(stringResource(R.string.dash_psy_amount, db(cur.amount)), stringResource(R.string.dash_psy_amount_desc),
                    cur.amount, 0f..15f) { v -> upd { it.copy(amount = v) } }
                PsyKnob(stringResource(R.string.dash_psy_second, db(cur.satSecond)), stringResource(R.string.dash_psy_second_desc),
                    cur.satSecond, 0f..15f) { v -> upd { it.copy(satSecond = v) } }
                PsyKnob(stringResource(R.string.dash_psy_third, db(cur.satThird)), stringResource(R.string.dash_psy_third_desc),
                    cur.satThird, 0f..15f) { v -> upd { it.copy(satThird = v) } }
                PsyKnob(stringResource(R.string.dash_psy_blend, db(cur.blend)), stringResource(R.string.dash_psy_blend_desc),
                    cur.blend, 0f..1f) { v -> upd { it.copy(blend = v) } }
                PsyKnob(
                    if (cur.dryCutoffHz < 10f) stringResource(R.string.dash_psy_dry_off) else stringResource(R.string.dash_psy_dry, cur.dryCutoffHz.roundToInt()),
                    stringResource(R.string.dash_psy_dry_desc),
                    cur.dryCutoffHz, 0f..150f
                ) { v -> upd { it.copy(dryCutoffHz = v.roundToInt().toFloat()) } }
            }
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
