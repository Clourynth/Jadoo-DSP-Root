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
 * Bridge to the JadOO native effect library (module "jadoodsp_fx").
 *
 * The library is loaded by the audio HAL, not by this app: this class only asks
 * the framework for an instance of it on the global output mix (session 0) and
 * sends it parameters. If the KernelSU module is not installed the effect does
 * not exist and [start] reports that instead of failing silently.
 *
 * Wire format (see jadoo_fx.c): parameter = int32 LE id, value = 4 bytes LE.
 */
object NativeEngine {
    private const val TAG = "NativeEngine"

    /** EFFECT_TYPE_NULL: how the framework addresses an effect by implementation UUID only. */
    val EFFECT_TYPE_NULL: UUID = UUID.fromString("ec7178ec-e5e1-4432-a3f4-4657e6795210")
    val EFFECT_UUID: UUID = UUID.fromString("54f28b42-a800-4422-acde-1a718d016591")
    const val SESSION_GLOBAL = 0

    const val PARAM_GAIN_DB = 0x0001
    const val PARAM_BYPASS = 0x0002
    const val PARAM_VERSION = 0x0100
    const val PARAM_SAMPLE_RATE = 0x0101
    const val PARAM_CHANNELS = 0x0102
    const val PARAM_FORMAT = 0x0103
    const val PARAM_PROCESS_CALLS = 0x0104

    const val GAIN_MIN_DB = -24f
    const val GAIN_MAX_DB = 12f

    data class State(
        val created: Boolean = false,
        val enabled: Boolean = false,
        val hasControl: Boolean = false,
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
            publish(
                State(
                    created = true,
                    enabled = en == AudioEffect.SUCCESS,
                    hasControl = fx.hasControl(),
                    message = "Effect created on session 0, setEnabled=$en, library version=$ver",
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
    fun setGainDb(db: Float): Int {
        val v = db.coerceIn(GAIN_MIN_DB, GAIN_MAX_DB)
        val r = writeParam(PARAM_GAIN_DB, floatBytes(v))
        publish(_state.value.copy(message = "gain ${"%.1f".format(v)} dB -> status $r"))
        return r
    }

    @Synchronized
    fun setBypass(bypass: Boolean): Int {
        val r = writeParam(PARAM_BYPASS, intBytes(if (bypass) 1 else 0))
        publish(_state.value.copy(message = "bypass=$bypass -> status $r"))
        return r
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
