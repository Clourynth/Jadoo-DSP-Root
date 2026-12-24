package com.jadoo.amp.audio

import android.media.audiofx.AudioEffect
import android.util.Log
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.lang.reflect.InvocationTargetException
import java.lang.reflect.Method
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.UUID

/**
 * Bridge to the JadOO native effect library (module "jadoodsp_fx", engine v2).
 *
 * The library is loaded by the audio HAL, not by this app: this class only asks
 * the framework for an instance of it on the global output mix (session 0) and
 * sends it parameters. If the KernelSU module is not installed the effect does
 * not exist and [start] reports that instead of failing silently.
 *
 * Wire format (see native/src/jadoo_fx.c): parameter = int32 LE id, value = 4
 * bytes LE, or a fixed-size table (EQ gains, MBC band, PostEQ).
 */
object NativeEngine {
    private const val TAG = "NativeEngine"

    /** EFFECT_TYPE_NULL: how the framework addresses an effect by implementation UUID only. */
    val EFFECT_TYPE_NULL: UUID = UUID.fromString("ec7178ec-e5e1-4432-a3f4-4657e6795210")
    val EFFECT_UUID: UUID = UUID.fromString("54f28b42-a800-4422-acde-1a718d016591")
    const val SESSION_GLOBAL = 0

    const val PARAM_BYPASS = 0x0002
    const val PARAM_PRE_GAIN_DB = 0x0010
    const val PARAM_POST_GAIN_DB = 0x0011
    const val PARAM_LIMITER_THRESHOLD_DB = 0x0012
    const val PARAM_LIMITER_SHAPE = 0x0013
    const val PARAM_EQ_GAINS = 0x0030
    const val EQ_BANDS = 15
    const val PARAM_MBC_COUNT = 0x0040
    const val PARAM_MBC_BAND = 0x0041
    const val PARAM_POST_EQ = 0x0042
    const val PARAM_FRAME_MS = 0x0050
    const val PARAM_PSY_BASS = 0x0060
    const val PARAM_PSY_BASS_R = 0x0061
    const val PARAM_JEQ = 0x0070
    const val MBC_MAX_BANDS = 32
    const val PARAM_VERSION = 0x0100
    const val PARAM_SAMPLE_RATE = 0x0101
    const val PARAM_CHANNELS = 0x0102
    const val PARAM_FORMAT = 0x0103
    const val PARAM_PROCESS_CALLS = 0x0104
    const val PARAM_CLIP_HITS = 0x0105

    /** The library this app expects; an older module reports a lower number. */
    const val EXPECTED_VERSION = 16

    const val GAIN_MIN_DB = -12f
    const val GAIN_MAX_DB = 12f

    data class State(
        val created: Boolean = false,
        val enabled: Boolean = false,
        val hasControl: Boolean = false,
        val outdatedModule: Boolean = false,
        /** The module's effect is registered with the audio server (found without power on). */
        val available: Boolean = false,
        val message: String = "Not started",
    )

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state.asStateFlow()

    private var effect: AudioEffect? = null
    private var setParamMethod: Method? = null
    private var getParamMethod: Method? = null

    /**
     * Looks for the module without the app's power switch: asks the audio server
     * for its registered effects, and if ours is there briefly creates it to read
     * the library version (never enabled, released at once). Does nothing while
     * the effect is running.
     */
    @Synchronized
    fun probe(): State {
        if (effect != null) return _state.value
        return try {
            exemptHiddenApi()
            val found = AudioEffect.queryEffects()?.any { it.uuid == EFFECT_UUID } == true
            if (!found) return publish(State(message = "The jadoodsp_fx effect is not registered (module missing or phone not rebooted)"))
            var ver = Int.MIN_VALUE
            try {
                val ctor = AudioEffect::class.java.getDeclaredConstructor(
                    UUID::class.java, UUID::class.java,
                    Int::class.javaPrimitiveType, Int::class.javaPrimitiveType,
                ).apply { isAccessible = true }
                val fx = ctor.newInstance(EFFECT_TYPE_NULL, EFFECT_UUID, 0, SESSION_GLOBAL) as AudioEffect
                try {
                    val get = AudioEffect::class.java
                        .getDeclaredMethod("getParameter", ByteArray::class.java, ByteArray::class.java)
                        .apply { isAccessible = true }
                    val out = ByteArray(4)
                    val r = get.invoke(fx, intBytes(PARAM_VERSION), out) as Int
                    if (r >= 0) ver = ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).int
                } finally {
                    fx.release()
                }
            } catch (t: Throwable) {
                Log.w(TAG, "probe: version read failed", t)
            }
            val stale = ver != Int.MIN_VALUE && ver != EXPECTED_VERSION
            publish(State(
                available = true, outdatedModule = stale,
                message = if (stale) "Module found, library version $ver (need $EXPECTED_VERSION)"
                else "Module found, ready"
            ))
        } catch (t: Throwable) {
            Log.w(TAG, "probe failed", t)
            publish(State(message = "Probe failed: ${t.javaClass.simpleName}: ${t.message}"))
        }
    }

    @Synchronized
    fun start(): State {
        if (effect != null) return publish(_state.value.copy(message = "Already running"))
        return try {
            exemptHiddenApi()
            val ctor = AudioEffect::class.java.getDeclaredConstructor(
                UUID::class.java, UUID::class.java,
                Int::class.javaPrimitiveType, Int::class.javaPrimitiveType,
            ).apply { isAccessible = true }
            val fx = ctor.newInstance(EFFECT_TYPE_NULL, EFFECT_UUID, 0, SESSION_GLOBAL) as AudioEffect
            setParamMethod = AudioEffect::class.java
                .getDeclaredMethod("setParameter", ByteArray::class.java, ByteArray::class.java)
                .apply { isAccessible = true }
            getParamMethod = AudioEffect::class.java
                .getDeclaredMethod("getParameter", ByteArray::class.java, ByteArray::class.java)
                .apply { isAccessible = true }
            effect = fx
            val en = fx.setEnabled(true)
            val ver = readInt(PARAM_VERSION)
            val stale = ver != EXPECTED_VERSION
            publish(
                State(
                    created = true,
                    available = true,
                    enabled = en == AudioEffect.SUCCESS,
                    hasControl = fx.hasControl(),
                    outdatedModule = stale,
                    message = if (stale)
                        "Effect created, but the module reports library version $ver (need $EXPECTED_VERSION): update the module and reboot"
                    else "Effect created on session 0, library version $ver",
                )
            )
        } catch (e: InvocationTargetException) {
            val c = e.targetException ?: e
            Log.e(TAG, "effect creation failed", c)
            publish(State(message = "Creation failed: ${c.javaClass.simpleName}: ${c.message} " +
                "(is the jadoodsp_fx module installed and the phone rebooted?)"))
        } catch (t: Throwable) {
            Log.e(TAG, "start failed", t)
            publish(State(message = "Start failed: ${t.javaClass.simpleName}: ${t.message}"))
        }
    }

    @Synchronized
    fun stop(): State {
        try {
            effect?.setEnabled(false)
            effect?.release()
        } catch (t: Throwable) {
            Log.w(TAG, "release failed", t)
        }
        effect = null
        val prev = _state.value
        return publish(State(available = prev.available, outdatedModule = prev.outdatedModule, message = "Released"))
    }

    @Synchronized
    fun setEnabled(on: Boolean): Int {
        val fx = effect ?: return AudioEffect.ERROR_NO_INIT
        val r = fx.setEnabled(on)
        publish(_state.value.copy(enabled = on && r == AudioEffect.SUCCESS, message = "setEnabled($on)=$r"))
        return r
    }

    @Synchronized
    fun setPreGainDb(db: Float): Int =
        writeParam(PARAM_PRE_GAIN_DB, floatBytes(db.coerceIn(GAIN_MIN_DB, GAIN_MAX_DB)))

    @Synchronized
    fun setPostGainDb(db: Float): Int =
        writeParam(PARAM_POST_GAIN_DB, floatBytes(db.coerceIn(GAIN_MIN_DB, GAIN_MAX_DB)))

    /** Limiter threshold in dBFS (DspEngine's -0.3 dB plus the gain-staging headroom offset). */
    @Synchronized
    fun setLimiterThresholdDb(db: Float): Int =
        writeParam(PARAM_LIMITER_THRESHOLD_DB, floatBytes(db.coerceIn(-60f, 12f)))

    /** Limiter shape: attack ms, release ms, ratio (the variant DspEngine picks). */
    @Synchronized
    fun setLimiterShape(attackMs: Float, releaseMs: Float, ratio: Float): Int {
        val buf = ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN)
        buf.putFloat(attackMs).putFloat(releaseMs).putFloat(ratio)
        return writeParam(PARAM_LIMITER_SHAPE, buf.array())
    }

    /** PreEQ band gains in dB: 15 left then 15 right (Surround splits them). */
    @Synchronized
    fun setEqGains(gains: FloatArray): Int {
        val buf = ByteBuffer.allocate(EQ_BANDS * 2 * 4).order(ByteOrder.LITTLE_ENDIAN)
        for (i in 0 until EQ_BANDS * 2) buf.putFloat(gains.getOrElse(i) { 0f }.coerceIn(-15f, 15f))
        return writeParam(PARAM_EQ_GAINS, buf.array())
    }

    /** Preferred frame duration in ms (DP's own knob): the block is the next power of two of it. */
    @Synchronized
    fun setFrameMs(ms: Float): Int = writeParam(PARAM_FRAME_MS, floatBytes(ms.coerceIn(2f, 100f)))

    /** Zero-latency EQ + limiters (module v0.10.0+): 23 floats, layout as in native/experimental/jeq/jeq.h. */
    fun setZeroEq(p: com.jadoo.amp.settings.ZeroEqSettings): Int {
        val q = p.clamped()
        val buf = ByteBuffer.allocate(23 * 4).order(ByteOrder.LITTLE_ENDIAN)
        buf.putFloat(if (q.enabled) 1f else 0f).putFloat(q.mode.toFloat()).putFloat(if (q.makima) 1f else 0f)
        buf.putFloat(if (q.boostOnlyLimiter) 1f else 0f).putFloat(if (q.outputLimiter) 1f else 0f)
        buf.putFloat(q.thresholdDb).putFloat(q.releaseMs).putFloat(q.postGainDb)
        for (g in q.gains) buf.putFloat(g)
        return writeParam(PARAM_JEQ, buf.array())
    }

    /**
     * EXPERIMENTAL Psychoacoustic Bass (not part of the original JadOO DSP): an NLD bass enhancer
     * after "bankstown" (MIT). Eight floats: enabled, floor, ceil, final high-pass, amount,
     * 2nd-harmonic drive, 3rd-harmonic drive, blend, then a soft limiter ceiling on the output (linear, 0 = off),
     * then the high-pass on the original (dry) signal in Hz (0 = off),
     * then the bass leveler: target level in dBFS at the effect and largest boost in dB (0 = off).
     */
    @Synchronized
    fun setPsychoBass(
        p: com.jadoo.amp.settings.PsychoBassSettings,
        ceiling: Float = 0f,
        levelTargetDb: Float = -30f,
        levelMaxDb: Float = 0f,
        dynamic: Boolean = false,
        dynMarginDb: Float = 3f
    ): Int {
        val q = p.clamped()
        val buf = ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN)
        buf.putFloat(if (q.enabled) 1f else 0f)
        buf.putFloat(q.floorHz).putFloat(q.ceilHz).putFloat(q.finalHpHz).putFloat(q.amount)
        buf.putFloat(q.satSecond).putFloat(q.satThird).putFloat(q.blend)
        buf.putFloat(ceiling.coerceIn(0f, 10f))
        buf.putFloat(q.dryCutoffHz)
        buf.putFloat(levelTargetDb.coerceIn(-90f, 0f)).putFloat(levelMaxDb.coerceIn(0f, 24f))
        buf.putFloat(if (dynamic) 1f else 0f).putFloat(dynMarginDb.coerceIn(0f, 12f))
        return writeParam(PARAM_PSY_BASS, buf.array())
    }

    /**
     * Psychoacoustic bass, right channel: [split] false = the right channel follows the table of [setPsychoBass];
     * true = it uses these settings (stereo only). 14 floats: split, then the same 13 fields as the main table.
     */
    @Synchronized
    fun setPsychoBassRight(
        split: Boolean,
        p: com.jadoo.amp.settings.PsychoBassSettings,
        ceiling: Float = 0f,
        levelTargetDb: Float = -30f,
        levelMaxDb: Float = 0f,
        dynamic: Boolean = false,
        dynMarginDb: Float = 3f
    ): Int {
        val q = p.clamped()
        val buf = ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN)
        buf.putFloat(if (split) 1f else 0f)
        buf.putFloat(q.floorHz).putFloat(q.ceilHz).putFloat(q.finalHpHz).putFloat(q.amount)
        buf.putFloat(q.satSecond).putFloat(q.satThird).putFloat(q.blend)
        buf.putFloat(ceiling.coerceIn(0f, 10f))
        buf.putFloat(q.dryCutoffHz)
        buf.putFloat(levelTargetDb.coerceIn(-90f, 0f)).putFloat(levelMaxDb.coerceIn(0f, 24f))
        buf.putFloat(if (dynamic) 1f else 0f).putFloat(dynMarginDb.coerceIn(0f, 12f))
        return writeParam(PARAM_PSY_BASS_R, buf.array())
    }

    /** Number of MBC bands in use (0 = MBC off). The bands themselves go in through [setMbcBand]. */
    @Synchronized
    fun setMbcCount(count: Int): Int =
        writeParam(PARAM_MBC_COUNT, intBytes(count.coerceIn(0, MBC_MAX_BANDS)))

    /** One MBC band: index, then the ten MbcBand fields in DynamicsProcessing order. */
    @Synchronized
    fun setMbcBand(index: Int, b: MbcBandSpec): Int {
        val buf = ByteBuffer.allocate(48).order(ByteOrder.LITTLE_ENDIAN)
        buf.putFloat(index.toFloat())
        buf.putFloat(b.cutoffFrequency).putFloat(b.attackTime).putFloat(b.releaseTime)
        buf.putFloat(b.ratio).putFloat(b.threshold).putFloat(b.kneeWidth)
        buf.putFloat(b.noiseGateThreshold).putFloat(b.expanderRatio)
        buf.putFloat(b.preGain).putFloat(b.postGain)
        return writeParam(PARAM_MBC_BAND, buf.array())
    }

    /** PostEQ: [bands] is 4 x (cutoff Hz, gain dB), or null to switch it off. */
    @Synchronized
    fun setPostEq(bands: FloatArray?): Int {
        val buf = ByteBuffer.allocate(36).order(ByteOrder.LITTLE_ENDIAN)
        buf.putFloat(if (bands != null) 1f else 0f)
        for (i in 0 until 8) buf.putFloat(bands?.getOrNull(i) ?: 0f)
        return writeParam(PARAM_POST_EQ, buf.array())
    }

    @Synchronized
    fun setBypass(bypass: Boolean): Int {
        return writeParam(PARAM_BYPASS, intBytes(if (bypass) 1 else 0))
    }

    /** 0 = full chain, 1 = bypass, 2 = only the psychoacoustic bass (no STFT block, no latency). */
    @Synchronized
    fun setBypassMode(mode: Int): Int {
        return writeParam(PARAM_BYPASS, intBytes(mode.coerceIn(0, 2)))
    }

    /** Diagnostic counters kept by the library; null when the effect is not running. */
    @Synchronized
    fun readDiagnostics(): Map<String, Int>? {
        if (effect == null) return null
        return linkedMapOf(
            "version" to readInt(PARAM_VERSION),
            "sampleRate" to readInt(PARAM_SAMPLE_RATE),
            "channels" to readInt(PARAM_CHANNELS),
            "format" to readInt(PARAM_FORMAT),
            "processCalls" to readInt(PARAM_PROCESS_CALLS),
        )
    }

    private fun writeParam(id: Int, value: ByteArray): Int {
        val m = setParamMethod ?: return AudioEffect.ERROR_NO_INIT
        return try {
            m.invoke(effect, intBytes(id), value) as Int
        } catch (t: Throwable) {
            Log.e(TAG, "setParameter failed", t)
            AudioEffect.ERROR
        }
    }

    /** Returns the value, or Int.MIN_VALUE when the read failed. */
    private fun readInt(id: Int): Int {
        val m = getParamMethod ?: return Int.MIN_VALUE
        return try {
            val out = ByteArray(4)
            val r = m.invoke(effect, intBytes(id), out) as Int
            if (r < 0) Int.MIN_VALUE else ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).int
        } catch (t: Throwable) {
            Log.e(TAG, "getParameter failed", t)
            Int.MIN_VALUE
        }
    }

    private fun exemptHiddenApi() {
        try {
            org.lsposed.hiddenapibypass.HiddenApiBypass.addHiddenApiExemptions("Landroid/media/audiofx/")
        } catch (t: Throwable) {
            Log.w(TAG, "hidden API exemption failed, trying plain reflection", t)
        }
    }

    private fun publish(s: State): State {
        _state.value = s
        Log.i(TAG, s.message)
        return s
    }

    private fun intBytes(v: Int): ByteArray =
        ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(v).array()

    private fun floatBytes(v: Float): ByteArray =
        ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putFloat(v).array()
}
