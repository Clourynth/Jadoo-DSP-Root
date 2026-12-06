package com.jadoo.amp.nativefx

import android.Manifest
import android.content.Intent
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.jadoo.amp.audio.NativeEngine
import com.jadoo.amp.ui.theme.JadOOampTheme

class NativeTestActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (Build.VERSION.SDK_INT >= 33) {
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1)
        }
        setContent {
            JadOOampTheme {
                Surface(Modifier.fillMaxSize()) { TestScreen() }
            }
        }
    }

    private fun startEngine() =
        startForegroundService(Intent(this, NativeEngineService::class.java))

    private fun stopEngine() = stopService(Intent(this, NativeEngineService::class.java))

    @Composable
    private fun TestScreen() {
        val st by NativeEngine.state.collectAsState()
        var gain by remember { mutableFloatStateOf(0f) }
        var bypass by remember { mutableStateOf(false) }
        var diag by remember { mutableStateOf("") }

        Column(
            Modifier.verticalScroll(rememberScrollState()).padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            Text("JadOO native engine, stage 2", style = MaterialTheme.typography.titleLarge)
            Text(
                "Needs the jadoodsp_fx module installed and the phone rebooted. " +
                    "The effect is created on the global output mix (session 0)."
            )
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Button(onClick = { startEngine() }) { Text("Start") }
                OutlinedButton(onClick = { stopEngine() }) { Text("Stop") }
            }
            Text(
                "created=${st.created}  enabled=${st.enabled}  control=${st.hasControl}\n${st.message}",
                style = MaterialTheme.typography.bodyMedium,
            )

            Text("Gain: ${"%.1f".format(gain)} dB")
            Slider(
                value = gain,
                onValueChange = { gain = it; NativeEngine.setGainDb(it) },
                valueRange = NativeEngine.GAIN_MIN_DB..NativeEngine.GAIN_MAX_DB,
            )
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                for (db in listOf(0f, -6f, -12f)) {
                    OutlinedButton(onClick = { gain = db; NativeEngine.setGainDb(db) }) {
                        Text("${db.toInt()} dB")
                    }
                }
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Switch(checked = bypass, onCheckedChange = { bypass = it; NativeEngine.setBypass(it) })
                Text("Bypass (library passes audio through untouched)")
            }
            OutlinedButton(onClick = {
                diag = NativeEngine.readDiagnostics()
                    ?.entries?.joinToString("\n") { "${it.key} = ${it.value}" }
                    ?: "Effect not running"
            }) { Text("Read library counters") }
            if (diag.isNotEmpty()) Text(diag, style = MaterialTheme.typography.bodyMedium)
        }
    }
}
