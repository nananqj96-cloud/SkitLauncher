package com.skitlauncher

import android.app.Activity
import android.content.Intent
import android.graphics.drawable.Drawable
import android.os.Bundle
import android.view.WindowManager
import android.widget.FrameLayout
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.ComposeView
import androidx.compose.ui.unit.dp
import androidx.core.graphics.drawable.toBitmap
import kotlinx.coroutines.launch

class LarpFastActivity : Activity() {

    companion object {
        const val EXTRA_SESSION_ID = "session_id"
        const val EXTRA_APP_LABEL = "app_label"
        const val EXTRA_PACKAGE_NAME = "package_name"
        const val EXTRA_DURATION = "duration_ms"
    }

    private var sessionId: String = ""
    private var packageName: String = ""
    private var durationMs: Int = 500
    private var appLabel: String = ""
    private val scope = kotlinx.coroutines.CoroutineScope(
        kotlinx.coroutines.Dispatchers.Main + kotlinx.coroutines.SupervisorJob()
    )

    // Shared state: when true, triggers the close animation in Compose
    val closingTrigger = mutableStateOf(false)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        sessionId = intent.getStringExtra(EXTRA_SESSION_ID) ?: ""
        packageName = intent.getStringExtra(EXTRA_PACKAGE_NAME) ?: ""
        durationMs = intent.getIntExtra(EXTRA_DURATION, 500)
        appLabel = intent.getStringExtra(EXTRA_APP_LABEL) ?: ""

        window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
        window.setDimAmount(0f)

        val icon = getAppIcon(packageName)

        val composeView = ComposeView(this).apply {
            setContent {
                LarpFastScreen(
                    icon = icon,
                    appLabel = appLabel,
                    durationMs = durationMs,
                    closing = closingTrigger.value,
                    onLaunched = {
                        LarpFastManager.updateSessionState(
                            sessionId,
                            LarpFastManager.Session.State.OPEN
                        )
                        launchActualApp()
                    },
                    onFinished = {
                        LarpFastManager.updateSessionState(
                            sessionId,
                            LarpFastManager.Session.State.CLOSED
                        )
                        LarpFastManager.endSession(sessionId)
                        finish()
                    },
                    onDismiss = {
                        triggerClose()
                    }
                )
            }
        }

        setContentView(FrameLayout(this).apply {
            addView(composeView)
        })

        LarpFastManager.updateSessionState(sessionId, LarpFastManager.Session.State.OPENING)
    }

    private fun getAppIcon(pkg: String): Drawable? {
        return try {
            packageManager.getApplicationIcon(pkg)
        } catch (_: Exception) {
            null
        }
    }

    private fun launchActualApp() {
        scope.launch {
            val launchIntent = packageManager.getLaunchIntentForPackage(packageName)
                ?: return@launch
            launchIntent.addFlags(
                Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_NO_ANIMATION
            )
            startActivity(launchIntent)
        }
    }

    fun triggerClose() {
        if (closingTrigger.value) return
        closingTrigger.value = true
        LarpFastManager.updateSessionState(
            sessionId,
            LarpFastManager.Session.State.CLOSING
        )
    }

    override fun onBackPressed() {
        triggerClose()
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }
}

@Composable
fun LarpFastScreen(
    icon: Drawable?,
    appLabel: String,
    durationMs: Int,
    closing: Boolean,
    onLaunched: () -> Unit,
    onFinished: () -> Unit,
    onDismiss: () -> Unit
) {
    val iconBitmap = remember(icon) {
        icon?.toBitmap(width = 192, height = 192)?.asImageBitmap()
    }

    val openDuration = (durationMs * 0.40f).toInt().coerceAtLeast(60)
    val closeDuration = (durationMs * 0.40f).toInt().coerceAtLeast(60)
    val easeOut = CubicBezierEasing(0.22f, 1f, 0.36f, 1f)

    // Use Animatable for full control over animation lifecycle
    val progress = remember { Animatable(0f) }
    val scrimAlpha = remember { Animatable(0f) }
    val labelAlpha = remember { Animatable(0f) }
    var launched by remember { mutableStateOf(false) }
    val coroutineScope = rememberCoroutineScope()

    // Open animation
    LaunchedEffect(Unit) {
        coroutineScope.launch {
            progress.animateTo(
                targetValue = 1f,
                animationSpec = tween(durationMillis = openDuration, easing = easeOut)
            )
            if (!launched) {
                launched = true
                onLaunched()
            }
        }
        coroutineScope.launch {
            scrimAlpha.animateTo(
                targetValue = 0.5f,
                animationSpec = tween(durationMillis = openDuration, easing = easeOut)
            )
        }
        coroutineScope.launch {
            labelAlpha.animateTo(
                targetValue = 1f,
                animationSpec = tween(
                    durationMillis = openDuration,
                    delayMillis = (openDuration * 0.4f).toInt(),
                    easing = easeOut
                )
            )
        }
    }

    // Close animation
    LaunchedEffect(closing) {
        if (closing) {
            coroutineScope.launch {
                progress.animateTo(
                    targetValue = 0f,
                    animationSpec = tween(durationMillis = closeDuration, easing = easeOut)
                )
                onFinished()
            }
            coroutineScope.launch {
                scrimAlpha.animateTo(
                    targetValue = 0f,
                    animationSpec = tween(durationMillis = closeDuration, easing = easeOut)
                )
            }
            coroutineScope.launch {
                labelAlpha.animateTo(
                    targetValue = 0f,
                    animationSpec = tween(durationMillis = closeDuration, easing = easeOut)
                )
            }
        }
    }

    val p = progress.value
    val iconScale = 0.3f + p * 0.7f
    val containerSizeDp = 80f + p * 400f
    val cornerRadiusDp = 32f * (1f - p)

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = scrimAlpha.value))
            .pointerInput(Unit) {
                detectVerticalDragGestures(
                    onDragEnd = { onDismiss() },
                    onVerticalDrag = { _, dragAmount ->
                        if (dragAmount > 24f) onDismiss()
                    }
                )
            },
        contentAlignment = Alignment.Center
    ) {
        Box(
            modifier = Modifier
                .size(containerSizeDp.dp)
                .clip(RoundedCornerShape(cornerRadiusDp.dp))
                .background(Color(0xFFFFF1F5))
                .clickable { onDismiss() },
            contentAlignment = Alignment.Center
        ) {
            iconBitmap?.let { bitmap ->
                Image(
                    bitmap = bitmap,
                    contentDescription = appLabel,
                    modifier = Modifier
                        .size((56f + p * 24f).dp)
                        .scale(iconScale)
                )
            }
        }

        Text(
            text = appLabel,
            color = Color.White,
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .padding(bottom = 120.dp)
                .alpha(labelAlpha.value)
        )
    }
}
