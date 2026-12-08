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

    /** Reads the stored choice once; later calls are no-ops. */
    suspend fun load(context: Context) {
        if (loaded) return
        val prefs = try {
            context.applicationContext.engineDataStore.data.first()
        } catch (_: Exception) {
            null
        }
        val stored = prefs?.get(KEY)
            ?.let { name -> ProcessingMode.entries.firstOrNull { it.name == name } }
        // With no stored choice the Native Engine is the default whenever the
        // module is installed (and current); otherwise the Android Engine.
        val probe = if (stored == null) {
            kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { NativeEngine.probe() }
        } else null
        if (loaded) return // a set() raced ahead of the read: it wins
        _frameMs.value = prefs?.get(FRAME_KEY)?.coerceIn(2f, 100f) ?: DEFAULT_FRAME_MS
        if (stored != null) {
            _mode.value = stored
            loaded = true
        } else {
            val usable = probe != null && (probe.created || (probe.available && !probe.outdatedModule))
            _mode.value = if (usable) ProcessingMode.Library else ProcessingMode.Dynamics
            // Without a module yet the check is repeated on the next load (settings opened).
            loaded = usable
        }
    }

    fun setFrameMs(context: Context, ms: Float, scope: CoroutineScope) {
        loaded = true
        _frameMs.value = ms
        val app = context.applicationContext
        scope.launch { app.engineDataStore.edit { it[FRAME_KEY] = ms } }
    }

    fun set(context: Context, mode: ProcessingMode, scope: CoroutineScope) {
        loaded = true
        _mode.value = mode
        val app = context.applicationContext
        scope.launch { app.engineDataStore.edit { it[KEY] = mode.name } }
    }
}
