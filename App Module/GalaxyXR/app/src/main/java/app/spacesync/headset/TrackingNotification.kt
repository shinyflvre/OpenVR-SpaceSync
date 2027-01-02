package app.spacesync.headset

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.graphics.drawable.Icon
import java.lang.ref.WeakReference

class StopReceiver : BroadcastReceiver() {
    companion object {
        private var controller = WeakReference<HeadsetController>(null)

        internal fun bind(value: HeadsetController) {
            controller = WeakReference(value)
        }

        internal fun unbind(value: HeadsetController) {
            if (controller.get() === value) controller.clear()
        }
    }

    override fun onReceive(context: Context, intent: Intent) {
        val target = controller.get()
        if (target != null) target.send("""{"cmd":"stop"}""")
        else TrackingNotification(context).cancel()
    }
}

internal interface NotificationSink {
    fun update(active: Boolean, message: String, context: Context): Boolean
    fun cancel()
    fun onPromoted()
    fun onDestroyed()
}

internal class TrackingNotification(context: Context) {
    private val manager = checkNotNull(context.getSystemService(NotificationManager::class.java))
    private val channel = "tracking"

    fun cancel() = manager.cancel(ID)

    fun show(message: String, context: Context) = manager.notify(ID, build(context, message))

    fun build(context: Context, message: String): Notification {
        val title = context.getString(R.string.app_name)
        manager.createNotificationChannel(
            NotificationChannel(channel, title, NotificationManager.IMPORTANCE_LOW)
        )
        val flags = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        val stop = PendingIntent.getBroadcast(context, ID, Intent(context, StopReceiver::class.java), flags)
        val open = PendingIntent.getActivity(
            context, ID, Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP), flags
        )
        val icon = Icon.createWithResource(context, R.drawable.ic_notification)
        return Notification.Builder(context, channel)
            .setSmallIcon(icon)
            .setContentTitle(title)
            .setContentText(message)
            .setStyle(Notification.BigTextStyle().bigText(message))
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setContentIntent(open)
            .addAction(Notification.Action.Builder(icon, context.getString(R.string.stop), stop).build())
            .build()
    }

    companion object {
        const val ID = 1
    }
}
