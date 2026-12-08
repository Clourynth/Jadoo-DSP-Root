package com.jadoo.amp.settings

import android.content.Context
import androidx.datastore.preferences.core.edit
import com.jadoo.amp.audio.NativeEngine
import androidx.datastore.preferences.core.floatPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

private val Context.engineDataStore by preferencesDataStore(name = "engine_mode")

/**
 * Which engine produces the sound.
 *
 * [Dynamics]: the Android Engine, Android's DynamicsProcessing (the default).
 * [Library]: the Native Engine, the jadoodsp effect library loaded by the audio
 * HAL through the systemless module. DynamicsProcessing is never created while
 * this mode is on.
 */
enum class ProcessingMode { Dynamics, Library }

/** Process-wide holder so the settings screen and the service share one value. */
object EngineMode {
    private val KEY = stringPreferencesKey("processing_mode")

    private val _mode = MutableStateFlow(ProcessingMode.Dynamics)
    val mode: StateFlow<ProcessingMode> = _mode.asStateFlow()

    private val FRAME_KEY = floatPreferencesKey("native_frame_ms")

    /** Frame duration the Native Engine asks for, ms. 42 is what DynamicsProcessing gets. */
    const val DEFAULT_FRAME_MS = 42f
    private val _frameMs = MutableStateFlow(DEFAULT_FRAME_MS)
    val frameMs: StateFlow<Float> = _frameMs.asStateFlow()

    @Volatile private var loaded = false

    /** The choice the user made (null = never chose); kept even while the module is unusable. */
    @Volatile private var storedChoice: ProcessingMode? = null

    private fun isUsable(p: NativeEngine.State?) =
        p != null && (p.created || (p.available && !p.outdatedModule))

    /**
     * Reads the stored choice and checks the module. The Native Engine is only
     * ever active while a compatible library is detected: without one the mode
     * is forced to the Android Engine (the stored choice is kept, so it comes
     * back once the module is usable again). Until the module is detected the
     * check repeats on the next call.
     */
    suspend fun load(context: Context) {
        if (loaded) return
        val prefs = try {
            context.applicationContext.engineDataStore.data.first()
        } catch (_: Exception) {
            null
        }
        val stored = prefs?.get(KEY)
            ?.let { name -> ProcessingMode.entries.firstOrNull { it.name == name } }
        // Short retries: right after boot the audio server may not list the effect yet.
        val usable = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
            var ok = isUsable(NativeEngine.probe())
            var tries = 0
            while (!ok && tries < 2) {
                kotlinx.coroutines.delay(700)
                ok = isUsable(NativeEngine.probe())
                tries++
            }
            ok
        }
        if (loaded) return // a set() raced ahead of the read: it wins
        _frameMs.value = prefs?.get(FRAME_KEY)?.coerceIn(2f, 100f) ?: DEFAULT_FRAME_MS
        storedChoice = stored
        // No stored choice: Native Engine is the default whenever the module is usable.
        _mode.value = if (usable) (stored ?: ProcessingMode.Library) else ProcessingMode.Dynamics
        loaded = usable
    }

    /** Called when the module becomes usable after load() found none: restores the user's choice. */
    fun onModuleUsable() {
        if (_mode.value == ProcessingMode.Dynamics && (storedChoice ?: ProcessingMode.Library) == ProcessingMode.Library) {
            _mode.value = ProcessingMode.Library
        }
        loaded = true
    }

    fun setFrameMs(context: Context, ms: Float, scope: CoroutineScope) {
        loaded = true
        _frameMs.value = ms
        val app = context.applicationContext
        scope.launch { app.engineDataStore.edit { it[FRAME_KEY] = ms } }
    }

    fun set(context: Context, mode: ProcessingMode, scope: CoroutineScope) {
        // The Native Engine cannot be switched on without a compatible library.
        if (mode == ProcessingMode.Library && !isUsable(NativeEngine.state.value)) return
        loaded = true
        storedChoice = mode
        _mode.value = mode
        val app = context.applicationContext
        scope.launch { app.engineDataStore.edit { it[KEY] = mode.name } }
    }
}
