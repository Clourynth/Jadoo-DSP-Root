package com.jadoo.amp.settings

import android.content.Context
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.floatPreferencesKey
import androidx.datastore.preferences.core.intPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

private val Context.zeqDataStore by preferencesDataStore(name = "zero_latency_eq")

/** Centre frequencies of the 15 bands (Hz). */
val ZERO_EQ_BANDS = floatArrayOf(25f, 40f, 63f, 100f, 160f, 250f, 400f, 630f, 1000f, 1600f, 2500f, 4000f, 6300f, 10000f, 16000f)

/**
 * EXPERIMENTAL, not part of the original JadOO DSP. Zero-latency 15-band equalizer of the Native Engine,
 * an independent implementation of the method of the JamesDSP equalizer (FIR minimum phase or IIR),
 * plus the JamesDSP-style output limiter and an optional boost-only limiter.
 */
data class ZeroEqSettings(
    val enabled: Boolean = false,
    /** 0 = FIR (minimum phase), 1..5 = IIR of order 4, 6, 8, 10, 12. */
    val mode: Int = 0,
    /** False = PCHIP, true = modified Akima. */
    val makima: Boolean = false,
    /** Limits only what the EQ boosts (other frequencies are not touched). */
    val boostOnlyLimiter: Boolean = true,
    /** JamesDSP output limiter (instant attack, exponential release) after the whole chain. */
    val outputLimiter: Boolean = false,
    val thresholdDb: Float = -0.1f,
    val releaseMs: Float = 60f,
    val postGainDb: Float = 0f,
    val gains: List<Float> = List(15) { 0f },
) {
    fun clamped() = copy(
        mode = mode.coerceIn(0, 5),
        thresholdDb = thresholdDb.coerceIn(-24f, -0.09f),
        releaseMs = releaseMs.coerceIn(1.5f, 1000f),
        postGainDb = postGainDb.coerceIn(-15f, 15f),
        gains = List(15) { (gains.getOrElse(it) { 0f }).coerceIn(-24f, 24f) },
    )
}

object ZeroEq {
    private val ON = booleanPreferencesKey("enabled")
    private val MODE = intPreferencesKey("mode")
    private val MK = booleanPreferencesKey("makima")
    private val BL = booleanPreferencesKey("boost_limiter")
    private val OL = booleanPreferencesKey("output_limiter")
    private val TH = floatPreferencesKey("threshold_db")
    private val RL = floatPreferencesKey("release_ms")
    private val PG = floatPreferencesKey("post_gain_db")
    private val GN = stringPreferencesKey("gains")

    private val _settings = MutableStateFlow(ZeroEqSettings())
    val settings: StateFlow<ZeroEqSettings> = _settings.asStateFlow()

    @Volatile private var loaded = false

    suspend fun load(context: Context) {
        if (loaded) return
        val p = try {
            context.applicationContext.zeqDataStore.data.first()
        } catch (_: Exception) {
            null
        } ?: return
        if (loaded) return
        val d = ZeroEqSettings()
        val g = p[GN]?.split(",")?.map { it.toFloatOrNull() ?: 0f } ?: d.gains
        _settings.value = ZeroEqSettings(
            enabled = p[ON] ?: d.enabled,
            mode = p[MODE] ?: d.mode,
            makima = p[MK] ?: d.makima,
            boostOnlyLimiter = p[BL] ?: d.boostOnlyLimiter,
            outputLimiter = p[OL] ?: d.outputLimiter,
            thresholdDb = p[TH] ?: d.thresholdDb,
            releaseMs = p[RL] ?: d.releaseMs,
            postGainDb = p[PG] ?: d.postGainDb,
            gains = g,
        ).clamped()
        loaded = true
    }

    fun update(context: Context, scope: CoroutineScope, change: (ZeroEqSettings) -> ZeroEqSettings) {
        loaded = true
        val n = change(_settings.value).clamped()
        _settings.value = n
        val app = context.applicationContext
        scope.launch {
            app.zeqDataStore.edit {
                it[ON] = n.enabled; it[MODE] = n.mode; it[MK] = n.makima; it[BL] = n.boostOnlyLimiter
                it[OL] = n.outputLimiter; it[TH] = n.thresholdDb; it[RL] = n.releaseMs; it[PG] = n.postGainDb
                it[GN] = n.gains.joinToString(",")
            }
        }
    }
}
