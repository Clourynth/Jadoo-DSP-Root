package com.jadoo.amp.settings

import android.content.Context
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.floatPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

private val Context.psyDataStore by preferencesDataStore(name = "psycho_bass")

/**
 * EXPERIMENTAL, not part of the original JadOO DSP. Settings of the hybrid virtual
 * bass (Moliner / Ramo / Valimaki, DAFx-20) that runs inside the Native Engine.
 * Ranges and defaults mirror native/experimental/virtualbass/vbass.h.
 */
data class PsychoBassSettings(
    val enabled: Boolean = false,
    val fc: Float = 120f,
    val k: Int = 3,
    val transientDb: Float = 10f,
    val harmonicDb: Float = 0f,
    val alphaLow: Float = 10f,
    val alphaHigh: Float = 3f,
    val thresholdDb: Float = -40f,
    val tau: Float = 0.05f,
) {
    fun clamped(): PsychoBassSettings {
        val low = alphaLow.coerceIn(0f, 60f)
        return copy(
            fc = fc.coerceIn(60f, 250f),
            k = k.coerceIn(1, 6),
            transientDb = transientDb.coerceIn(-60f, 30f),
            harmonicDb = harmonicDb.coerceIn(-40f, 30f),
            alphaLow = low,
            alphaHigh = alphaHigh.coerceIn(0f, low),
            thresholdDb = thresholdDb.coerceIn(-90f, -3f),
            tau = tau.coerceIn(0.005f, 0.3f),
        )
    }
}

object PsychoBass {
    private val ON = booleanPreferencesKey("enabled")
    private val FC = floatPreferencesKey("fc")
    private val K = floatPreferencesKey("k")
    private val TR = floatPreferencesKey("transient_db")
    private val HA = floatPreferencesKey("harmonic_db")
    private val AL = floatPreferencesKey("alpha_low")
    private val AH = floatPreferencesKey("alpha_high")
    private val TH = floatPreferencesKey("threshold_db")
    private val TAU = floatPreferencesKey("tau")

    private val _settings = MutableStateFlow(PsychoBassSettings())
    val settings: StateFlow<PsychoBassSettings> = _settings.asStateFlow()

    @Volatile private var loaded = false

    suspend fun load(context: Context) {
        if (loaded) return
        val p = try {
            context.applicationContext.psyDataStore.data.first()
        } catch (_: Exception) {
            null
        } ?: return
        if (loaded) return // an update() raced ahead of the read: it wins
        val d = PsychoBassSettings()
        _settings.value = PsychoBassSettings(
            enabled = p[ON] ?: d.enabled,
            fc = p[FC] ?: d.fc,
            k = (p[K] ?: d.k.toFloat()).toInt(),
            transientDb = p[TR] ?: d.transientDb,
            harmonicDb = p[HA] ?: d.harmonicDb,
            alphaLow = p[AL] ?: d.alphaLow,
            alphaHigh = p[AH] ?: d.alphaHigh,
            thresholdDb = p[TH] ?: d.thresholdDb,
            tau = p[TAU] ?: d.tau,
        ).clamped()
        loaded = true
    }

    fun update(context: Context, scope: CoroutineScope, change: (PsychoBassSettings) -> PsychoBassSettings) {
        loaded = true
        val n = change(_settings.value).clamped()
        _settings.value = n
        val app = context.applicationContext
        scope.launch {
            app.psyDataStore.edit {
                it[ON] = n.enabled; it[FC] = n.fc; it[K] = n.k.toFloat()
                it[TR] = n.transientDb; it[HA] = n.harmonicDb
                it[AL] = n.alphaLow; it[AH] = n.alphaHigh
                it[TH] = n.thresholdDb; it[TAU] = n.tau
            }
        }
    }
}
