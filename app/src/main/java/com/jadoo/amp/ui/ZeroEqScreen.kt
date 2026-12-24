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
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.jadoo.amp.R
import com.jadoo.amp.settings.ZERO_EQ_BANDS
import com.jadoo.amp.settings.ZeroEq
import com.jadoo.amp.settings.ZeroEqSettings
import com.jadoo.amp.ui.components.FeatureGroup
import com.jadoo.amp.ui.components.GlassPinnedLayout
import com.jadoo.amp.ui.components.GlassTopBar
import com.jadoo.amp.ui.components.SettingToggleRow
import com.jadoo.amp.ui.components.glassContentSource
import com.jadoo.amp.ui.theme.LocalUiStyle
import com.jadoo.amp.ui.theme.UiStyle

/** EXPERIMENTAL (not part of the original JadOO DSP): settings page of the zero-latency equalizer. */
@Composable
fun ZeroEqScreen(onNavigateBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val p by ZeroEq.settings.collectAsState()
    LaunchedEffect(Unit) { ZeroEq.load(context) }
    val upd = { f: (ZeroEqSettings) -> ZeroEqSettings -> ZeroEq.update(context, scope, f) }

    val glass = LocalUiStyle.current == UiStyle.LiquidGlass
    val topBar: @Composable RowScope.() -> Unit = {
        IconButton(onClick = onNavigateBack) {
            Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.scr_cd_back))
        }
        androidx.compose.foundation.layout.Spacer(Modifier.weight(1f))
        TextButton(onClick = { upd { ZeroEqSettings(enabled = it.enabled) } }) { Text(stringResource(R.string.scr_reset)) }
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
                Text(stringResource(R.string.zeq_title), style = MaterialTheme.typography.displaySmall)
                Text(
                    stringResource(R.string.zeq_page_summary),
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant
                )
            }

            Text(stringResource(R.string.zeq_mode), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(horizontal = 8.dp))
            for (row in listOf(0..2, 3..5)) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    for (m in row) {
                        FilterTypePill(
                            if (m == 0) stringResource(R.string.zeq_mode_fir) else stringResource(R.string.zeq_mode_iir, 2 + 2 * m),
                            p.mode == m, { upd { it.copy(mode = m) } }, Modifier.weight(1f)
                        )
                    }
                }
            }
            Text(stringResource(R.string.zeq_interp), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(horizontal = 8.dp))
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                FilterTypePill(stringResource(R.string.zeq_interp_pchip), !p.makima, { upd { it.copy(makima = false) } }, Modifier.weight(1f))
                FilterTypePill(stringResource(R.string.zeq_interp_makima), p.makima, { upd { it.copy(makima = true) } }, Modifier.weight(1f))
            }

            Text(stringResource(R.string.zeq_bands), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(horizontal = 8.dp))
            FeatureGroup {
                for (i in 0 until 15) {
                    val hz = ZERO_EQ_BANDS[i].let { if (it >= 1000f) "${(it / 1000f).toString().removeSuffix(".0")}k" else it.toInt().toString() }
                    ZeqKnob(
                        stringResource(R.string.zeq_band_fmt, hz, db(p.gains[i])), null,
                        p.gains[i], -24f..24f
                    ) { v -> upd { s -> s.copy(gains = s.gains.toMutableList().also { it[i] = Math.round(v * 2f) / 2f }) } }
                }
            }

            FeatureGroup {
                SettingToggleRow(
                    title = stringResource(R.string.zeq_boost_limiter),
                    subtitle = stringResource(if (p.boostOnlyLimiter) R.string.zeq_boost_limiter_on else R.string.zeq_boost_limiter_off),
                    checked = p.boostOnlyLimiter,
                    onCheckedChange = { on -> upd { it.copy(boostOnlyLimiter = on) } }
                )
                SettingToggleRow(
                    title = stringResource(R.string.zeq_out_limiter),
                    subtitle = stringResource(if (p.outputLimiter) R.string.zeq_out_limiter_on else R.string.zeq_out_limiter_off),
                    checked = p.outputLimiter,
                    onCheckedChange = { on -> upd { it.copy(outputLimiter = on) } }
                )
                if (p.boostOnlyLimiter || p.outputLimiter) {
                    ZeqKnob(stringResource(R.string.zeq_threshold, db(p.thresholdDb)), stringResource(R.string.zeq_threshold_desc),
                        p.thresholdDb, -24f..-0.1f) { v -> upd { it.copy(thresholdDb = v) } }
                    ZeqKnob(stringResource(R.string.zeq_release, p.releaseMs.toInt().toString()), stringResource(R.string.zeq_release_desc),
                        p.releaseMs, 2f..1000f) { v -> upd { it.copy(releaseMs = v) } }
                }
                ZeqKnob(stringResource(R.string.zeq_postgain, db(p.postGainDb)), stringResource(R.string.zeq_postgain_desc),
                    p.postGainDb, -15f..15f) { v -> upd { it.copy(postGainDb = Math.round(v * 2f) / 2f) } }
            }
        }
    }
}

private fun db(v: Float): String = String.format(java.util.Locale.US, "%.1f", v)

@Composable
private fun ZeqKnob(
    title: String,
    desc: String?,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    onChange: (Float) -> Unit
) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 8.dp)) {
        Text(title, style = MaterialTheme.typography.bodyLarge)
        if (desc != null) Text(desc, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Slider(
            value = value.coerceIn(range.start, range.endInclusive),
            onValueChange = onChange,
            valueRange = range,
            colors = SliderDefaults.colors(
                activeTrackColor = MaterialTheme.colorScheme.primary,
                inactiveTrackColor = MaterialTheme.colorScheme.surfaceContainerHighest,
                thumbColor = MaterialTheme.colorScheme.primary
            )
        )
    }
}
