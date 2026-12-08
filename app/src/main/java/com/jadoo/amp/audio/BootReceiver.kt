package com.jadoo.amp.audio

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log

/**
 * Starts [JadooDspService] after boot. Without it the service only started when a
 * player opened an effect session, which is too late for the first seconds of the
 * first song (and is refused on some ROMs when the app is in the background).
 * Boot broadcasts are exempt from the background foreground-service restriction.
 */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.action) {
            Intent.ACTION_BOOT_COMPLETED,
            "android.intent.action.QUICKBOOT_POWERON",
            "com.htc.intent.action.QUICKBOOT_POWERON" -> try {
                context.startForegroundService(Intent(context, JadooDspService::class.java))
            } catch (e: Exception) {
                Log.w("BootReceiver", "Could not start the DSP service after boot: ${e.message}")
            }
        }
    }
}
