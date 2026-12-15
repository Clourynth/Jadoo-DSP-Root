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
 * EXPERIMENTAL, not part of the original JadOO DSP. Settings of the NLD bass enhancer
 * (a port of "bankstown", MIT) that runs inside the Native Engine. Ranges and defaults
 * are those of the original plugin. The hybrid virtual bass (native/experimental/virtualbass)
 * is kept in the repository but is not used by this build.
 */
data class PsychoBassSettings(
    /** Master switch (the main object only). */
    val enabled: Boolean = false,
    /** True: one set of settings drives both channels (the fields below). False: [right] drives the right channel. */
    val linked: Boolean = true,
    /** Settings of the right channel while [linked] is false; null = not set yet (same as the left). Main object only. */
    val right: PsychoBassSettings? = null,
    val floorHz: Float = 20f,
    val ceilHz: Float = 200f,
    val finalHpHz: Float = 200f,
    val amount: Float = 1f,
    val satSecond: Float = 1f,
    val satThird: Float = 1f,
    val blend: Float = 0.5f,
    /** Hardware headroom limit: Amount is capped by the room the system volume leaves. Not sent to the engine as such. */
    val headroomLimit: Boolean = true,
    /** Dynamic headroom (needs the headroom limit): the engine limits the harmonics by the MEASURED peaks of the signal instead of the worst case for the volume. */
    val dynamicHeadroom: Boolean = false,
    /** Safety margin below the worst-case bound, in dB; shrinks only the generated harmonics. */
    val headroomMarginDb: Float = 3f,
    /** Bass leveler: slowly lifts weak bass up to a target, never above what the headroom limit allows. */
    /** High-pass on the original bass only (the harmonics still come from the full bass); 0 = off. */
    val dryCutoffHz: Float = 0f,
    val levelerEnabled: Boolean = false,
    /** Target bass level (RMS, dBFS) at the effect. */
    val levelTargetDb: Float = -30f,
    val levelMaxDb: Float = 9f,
) {
    /** The settings of the left (or both) channel as a plain channel object, without master switch or right channel. */
    fun asChannel() = copy(enabled = false, linked = true, right = null)

    /** True when the right channel runs its own settings. */
    val split: Boolean get() = !linked && right != null

    /** Applies [f] to the left channel (or both, when linked) or to the right channel; the master fields stay. */
    fun editChannel(rightSide: Boolean, f: (PsychoBassSettings) -> PsychoBassSettings): PsychoBassSettings =
        if (!rightSide || linked) {
            val n = f(this)
            n.copy(enabled = enabled, linked = linked, right = right)
        } else {
            copy(right = f(right ?: asChannel()).asChannel())
        }

    fun clamped(): PsychoBassSettings = clampedChannel().copy(right = right?.clampedChannel()?.asChannel())

    private fun clampedChannel() = copy(
        floorHz = floorHz.coerceIn(10f, 250f),
        ceilHz = ceilHz.coerceIn(10f, 250f),
        finalHpHz = finalHpHz.coerceIn(10f, 250f),
        amount = amount.coerceIn(0f, 15f),
        satSecond = satSecond.coerceIn(0f, 15f),
        satThird = satThird.coerceIn(0f, 15f),
        blend = blend.coerceIn(0f, 1f),
        headroomMarginDb = headroomMarginDb.coerceIn(0f, 12f),
        dryCutoffHz = if (dryCutoffHz < 10f) 0f else dryCutoffHz.coerceIn(10f, 150f),
        levelTargetDb = levelTargetDb.coerceIn(-60f, -10f),
        levelMaxDb = levelMaxDb.coerceIn(0f, 18f),
    )
}

object PsychoBass {
    private val ON = booleanPreferencesKey("enabled")
    private val FLOOR = floatPreferencesKey("nld_floor")
    private val CEIL = floatPreferencesKey("nld_ceil")
    private val FHP = floatPreferencesKey("nld_final_hp")
    private val AMT = floatPreferencesKey("nld_amount")
    private val S2 = floatPreferencesKey("nld_second")
    private val S3 = floatPreferencesKey("nld_third")
    private val BL = floatPreferencesKey("nld_blend")
    private val HL = booleanPreferencesKey("headroom_limit")
    private val HM = floatPreferencesKey("headroom_margin_db")
    private val DY = booleanPreferencesKey("dynamic_headroom")
    private val LK = booleanPreferencesKey("linked")
    private val RT = androidx.datastore.preferences.core.stringPreferencesKey("right_channel")
    private val LE = booleanPreferencesKey("leveler_enabled")
    private val DC = floatPreferencesKey("dry_cutoff_hz")
    private val LT = floatPreferencesKey("leveler_target_db")
    private val LM = floatPreferencesKey("leveler_max_db")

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
            floorHz = p[FLOOR] ?: d.floorHz,
            ceilHz = p[CEIL] ?: d.ceilHz,
            finalHpHz = p[FHP] ?: d.finalHpHz,
            amount = p[AMT] ?: d.amount,
            satSecond = p[S2] ?: d.satSecond,
            satThird = p[S3] ?: d.satThird,
            blend = p[BL] ?: d.blend,
            headroomLimit = p[HL] ?: d.headroomLimit,
            headroomMarginDb = p[HM] ?: d.headroomMarginDb,
            dynamicHeadroom = p[DY] ?: d.dynamicHeadroom,
            linked = p[LK] ?: d.linked,
            right = p[RT]?.let { decodeChannel(it) },
            levelerEnabled = p[LE] ?: d.levelerEnabled,
            dryCutoffHz = p[DC] ?: d.dryCutoffHz,
            levelTargetDb = p[LT] ?: d.levelTargetDb,
            levelMaxDb = p[LM] ?: d.levelMaxDb,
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
                it[ON] = n.enabled; it[FLOOR] = n.floorHz; it[CEIL] = n.ceilHz; it[FHP] = n.finalHpHz
                it[AMT] = n.amount; it[S2] = n.satSecond; it[S3] = n.satThird; it[BL] = n.blend; it[HL] = n.headroomLimit; it[HM] = n.headroomMarginDb; it[DY] = n.dynamicHeadroom; it[LK] = n.linked; if (n.right != null) it[RT] = encodeChannel(n.right) else it.remove(RT); it[LE] = n.levelerEnabled; it[DC] = n.dryCutoffHz; it[LT] = n.levelTargetDb; it[LM] = n.levelMaxDb
            }
        }
    }
}

private fun encodeChannel(c: PsychoBassSettings): String = listOf(
    c.floorHz, c.ceilHz, c.finalHpHz, c.amount, c.satSecond, c.satThird, c.blend,
    if (c.headroomLimit) 1f else 0f, c.headroomMarginDb, if (c.dynamicHeadroom) 1f else 0f,
    c.dryCutoffHz, if (c.levelerEnabled) 1f else 0f, c.levelTargetDb, c.levelMaxDb
).joinToString(",")

private fun decodeChannel(text: String): PsychoBassSettings? {
    val v = text.split(",").map { it.toFloatOrNull() ?: return null }
    if (v.size != 14) return null
    return PsychoBassSettings(
        floorHz = v[0], ceilHz = v[1], finalHpHz = v[2], amount = v[3], satSecond = v[4], satThird = v[5], blend = v[6],
        headroomLimit = v[7] != 0f, headroomMarginDb = v[8], dynamicHeadroom = v[9] != 0f,
        dryCutoffHz = v[10], levelerEnabled = v[11] != 0f, levelTargetDb = v[12], levelMaxDb = v[13]
    ).clamped()
}
