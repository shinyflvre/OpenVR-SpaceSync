package app.spacesync.headset

import android.app.Application
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder

internal object Session {
    private var controller: HeadsetController? = null
    private var screens = 0

    fun attach(app: Application): HeadsetController {
        screens++
        return controller ?: create(app).also {
            controller = it
            it.start()
        }
    }

    fun detach() {
        screens--
        closeIfUnused()
    }

    fun shown() {
        controller?.onVisible()
    }

    fun current(): HeadsetController? = controller

    fun wake(app: Application): HeadsetController? {
        if (controller == null && app.startsAlone()) {
            controller = create(app).also { it.start() }
        }
        return controller
    }

    fun closeIfUnused() {
        val value = controller ?: return
        if (screens > 0 || value.active) return
        controller = null
        value.close()
    }

    private fun create(app: Application): HeadsetController {
        val sample = BuildConfig.SAMPLE_STATE
        val source = if (sample.isEmpty()) NativeStatusSource(app) else SampleStatusSource(sample)
        return HeadsetController(app, source, ServiceNotification(app))
    }
}

internal class ServiceNotification(private val app: Context) : NotificationSink {
    private enum class Phase { IDLE, REQUESTED, PROMOTED }

    private val notification = TrackingNotification(app)
    private var phase = Phase.IDLE
    private var shown: String? = null

    override fun update(active: Boolean, message: String, context: Context): Boolean {
        when {
            active && phase == Phase.IDLE -> {
                phase = Phase.REQUESTED
                shown = message
                try {
                    app.startForegroundService(Intent(app, TrackingService::class.java))
                } catch (_: RuntimeException) {
                    phase = Phase.IDLE
                    return false
                }
            }
            active && phase == Phase.PROMOTED && shown != message -> {
                shown = message
                notification.show(message, context)
            }
            !active -> cancel()
        }
        return true
    }

    override fun cancel() {
        if (phase != Phase.PROMOTED) return
        phase = Phase.IDLE
        app.stopService(Intent(app, TrackingService::class.java))
    }

    override fun onPromoted() {
        phase = Phase.PROMOTED
    }

    override fun onDestroyed() {
        phase = Phase.IDLE
    }
}

class StartReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_BOOT_COMPLETED && intent.action != Intent.ACTION_MY_PACKAGE_REPLACED) return
        if (!context.startsAlone()) return
        try {
            context.startForegroundService(Intent(context, TrackingService::class.java))
        } catch (_: RuntimeException) {
        }
    }
}

class TrackingService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val controller = Session.wake(application)
        val context = controller?.context ?: this
        val message = controller?.message ?: context.getString(R.string.stopped)
        val notification = TrackingNotification(this).build(context, message)
        val promoted = try {
            if (Build.VERSION.SDK_INT >= 34) {
                startForeground(TrackingNotification.ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
            } else startForeground(TrackingNotification.ID, notification)
            true
        } catch (_: RuntimeException) {
            false
        }
        if (promoted) controller?.onServicePromoted() else controller?.onServiceRefused()
        val keep = controller?.active == true
        if (!promoted || !keep) stopSelfResult(startId)
        return if (keep) START_STICKY else START_NOT_STICKY
    }

    override fun onDestroy() {
        Session.current()?.onServiceDestroyed()
        Session.closeIfUnused()
        super.onDestroy()
    }
}
