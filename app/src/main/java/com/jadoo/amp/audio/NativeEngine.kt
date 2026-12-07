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
 * bytes LE. Only the features ported to the library are here: pre gain, post
 * gain and Mobile Bass.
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
    const val PARAM_MOBILE_BASS_ENABLE = 0x0020
    const val PARAM_MOBILE_BASS_AMOUNT = 0x0021
    const val PARAM_VERSION = 0x0100
    const val PARAM_SAMPLE_RATE = 0x0101
    const val PARAM_CHANNELS = 0x0102
    const val PARAM_FORMAT = 0x0103
    const val PARAM_PROCESS_CALLS = 0x0104
    const val PARAM_CLIP_HITS = 0x0105

    /** The library this app expects; an older module reports a lower number. */
    const val EXPECTED_VERSION = 5

    const val GAIN_MIN_DB = -12f
    const val GAIN_MAX_DB = 12f

    data class State(
        val created: Boolean = false,
        val enabled: Boolean = false,
        val hasControl: Boolean = false,
        val outdatedModule: Boolean = false,
        val message: String = "Not started",
    )

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state.asStateFlow()

    private var effect: AudioEffect? = null
    private var setParamMethod: Method? = null
    private var getParamMethod: Method? = null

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
        return publish(State(message = "Released"))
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

    @Synchronized
    fun setMobileBass(enabled: Boolean, amount: Float): Int {
        val a = writeParam(PARAM_MOBILE_BASS_AMOUNT, floatBytes(amount.coerceIn(0f, 1f)))
        val b = writeParam(PARAM_MOBILE_BASS_ENABLE, intBytes(if (enabled) 1 else 0))
        return if (a != AudioEffect.SUCCESS) a else b
    }

    @Synchronized
    fun setBypass(bypass: Boolean): Int {
        return writeParam(PARAM_BYPASS, intBytes(if (bypass) 1 else 0))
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
