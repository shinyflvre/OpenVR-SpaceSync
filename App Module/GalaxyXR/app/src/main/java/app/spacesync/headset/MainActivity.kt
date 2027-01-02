package app.spacesync.headset

import android.Manifest
import android.app.Application
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.ViewModelProvider

internal class Screen(app: Application) : AndroidViewModel(app) {
    val controller = Session.attach(app)

    override fun onCleared() {
        Session.detach()
        super.onCleared()
    }
}

private class LocalLogDocument : ActivityResultContracts.CreateDocument("text/plain") {
    override fun createIntent(context: Context, input: String): Intent =
        super.createIntent(context, input).putExtra(Intent.EXTRA_LOCAL_ONLY, true)
}

class MainActivity : ComponentActivity() {
    private val controller by lazy { ViewModelProvider(this)[Screen::class.java].controller }
    private val createDocument = registerForActivityResult(LocalLogDocument()) { uri ->
        controller.saveLog(uri)
    }
    private val notificationPermission =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { allowed ->
            controller.onNotificationPermission(allowed)
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            val language = controller.language
            val context = remember(language, LocalConfiguration.current) {
                this@MainActivity.localized(language)
            }
            val running = controller.running
            LaunchedEffect(running) {
                if (running && Build.VERSION.SDK_INT >= 33 && !controller.permissionRequested &&
                    checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
                ) {
                    controller.permissionRequested = true
                    notificationPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
                }
            }
            LaunchedEffect(controller.documentName) {
                val name = controller.takeDocumentName() ?: return@LaunchedEffect
                try {
                    createDocument.launch(name)
                } catch (_: ActivityNotFoundException) {
                    controller.documentUnavailable()
                }
            }
            CompositionLocalProvider(
                LocalContext provides context,
                LocalConfiguration provides context.resources.configuration
            ) {
                SpaceSyncApp(
                    status = controller.status,
                    autoStart = controller.autoStart,
                    language = language,
                    onAutoStart = controller::changeAutoStart,
                    onLanguage = controller::changeLanguage,
                    send = controller::send,
                    onSettingsOpen = controller::onSettingsOpen
                )
            }
        }
    }

    override fun onStart() {
        super.onStart()
        controller
        Session.shown()
    }

    override fun onResume() {
        super.onResume()
        controller.refreshNotification()
    }
}
