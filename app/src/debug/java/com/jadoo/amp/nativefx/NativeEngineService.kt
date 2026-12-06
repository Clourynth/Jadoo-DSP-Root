package com.jadoo.amp.nativefx

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import com.jadoo.amp.audio.NativeEngine

/**
 * Keeps the process (and so the AudioEffect on session 0) alive while the app is
 * in the background; the effect is released with the process otherwise.
 */
class NativeEngineService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL, "Native engine", NotificationManager.IMPORTANCE_LOW)
        )
        val n = Notification.Builder(this, CHANNEL)
            .setContentTitle("JadOO native engine")
            .setContentText("Effect on global session 0")
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setOngoing(true)
            .build()
        startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
        NativeEngine.start()
        return START_STICKY
    }

    override fun onDestroy() {
        NativeEngine.stop()
        super.onDestroy()
    }

    private companion object {
        const val CHANNEL = "native_engine"
    }
}
