package com.jadoo.amp.settings

import android.content.Context
import androidx.datastore.preferences.core.edit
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
 * [Dynamics]: Android's DynamicsProcessing, every JadOO feature (the default).
 * [Library]: the JadOO native effect library loaded by the audio HAL through
 * the KernelSU module. Only features that have been ported to the library do
 * anything in this mode; the rest are silent. DynamicsProcessing is never
 * created while this mode is on.
 */
enum class ProcessingMode { Dynamics, Library }

/** Process-wide holder so the settings screen and the service share one value. */
object EngineMode {
    private val KEY = stringPreferencesKey("processing_mode")

    private val _mode = MutableStateFlow(ProcessingMode.Dynamics)
    val mode: StateFlow<ProcessingMode> = _mode.asStateFlow()

    @Volatile private var loaded = false

    /** Reads the stored choice once; later calls are no-ops. */
    suspend fun load(context: Context) {
        if (loaded) return
        val stored = try {
            context.applicationContext.engineDataStore.data.first()[KEY]
        } catch (_: Exception) {
            null
        }
        if (loaded) return // a set() raced ahead of the read: it wins
        _mode.value = stored
            ?.let { name -> ProcessingMode.entries.firstOrNull { it.name == name } }
            ?: ProcessingMode.Dynamics
        loaded = true
    }

    fun set(context: Context, mode: ProcessingMode, scope: CoroutineScope) {
        loaded = true
        _mode.value = mode
        val app = context.applicationContext
        scope.launch { app.engineDataStore.edit { it[KEY] = mode.name } }
    }
}
