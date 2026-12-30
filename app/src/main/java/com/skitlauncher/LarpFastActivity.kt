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
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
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
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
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
    private var jobScope: CoroutineScope? = null

    val closingTrigger = mutableStateOf(false)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        sessionId = intent.getStringExtra(EXTRA_SESSION_ID) ?: ""
        packageName = intent.getStringExtra(EXTRA_PACKAGE_NAME) ?: ""
        durationMs = intent.getIntExtra(EXTRA_DURATION, 500)
        appLabel = intent.getStringExtra(EXTRA_APP_LABEL) ?: ""

        window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
        window.setDimAmount(0f)

        jobScope = CoroutineScope(Dispatchers.Main + SupervisorJob())

        val icon = try {
            packageManager.getApplicationIcon(packageName)
        } catch (_: Exception) {
            null
        }

        val composeView = ComposeView(this).apply {
            setContent {
                LarpFastContent(
                    icon = icon,
                    label = appLabel,
                    duration = durationMs,
                    closing = closingTrigger.value,
                    onLaunched = {
                        LarpFastManager.updateSessionState(sessionId, LarpFastManager.Session.State.OPEN)
                        doLaunchApp()
                    },
                    onFinished = {
                        LarpFastManager.updateSessionState(sessionId, LarpFastManager.Session.State.CLOSED)
                        LarpFastManager.endSession(sessionId)
                        finish()
                    },
                    onDismiss = { doClose() }
                )
            }
        }

        setContentView(FrameLayout(this).apply { addView(composeView) })
        LarpFastManager.updateSessionState(sessionId, LarpFastManager.Session.State.OPENING)
    }

    private fun doLaunchApp() {
        jobScope?.launch {
            val intent = packageManager.getLaunchIntentForPackage(packageName) ?: return@launch
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_NO_ANIMATION)
            startActivity(intent)
        }
    }

    fun doClose() {
        if (closingTrigger.value) return
        closingTrigger.value = true
        LarpFastManager.updateSessionState(sessionId, LarpFastManager.Session.State.CLOSING)
    }

    override fun onBackPressed() {
        doClose()
    }

    override fun onDestroy() {
        jobScope?.cancel()
        super.onDestroy()
    }
}

@Composable
private fun LarpFastContent(
    icon: Drawable?,
    label: String,
    duration: Int,
    closing: Boolean,
    onLaunched: () -> Unit,
    onFinished: () -> Unit,
    onDismiss: () -> Unit
) {
    val bitmap = remember(icon) {
        icon?.toBitmap(width = 192, height = 192)?.asImageBitmap()
    }

    val openMs = (duration * 0.4f).toInt().coerceAtLeast(60)
    val closeMs = (duration * 0.4f).toInt().coerceAtLeast(60)
    val ease = CubicBezierEasing(0.22f, 1f, 0.36f, 1f)

    val progress = remember { Animatable(0f) }
    val scrim = remember { Animatable(0f) }
    val labelFade = remember { Animatable(0f) }
    var launched by remember { mutableStateOf(false) }
    val cs = rememberCoroutineScope()

    // Open phase
    LaunchedEffect(Unit) {
        cs.launch {
            progress.animateTo(1f, tween(openMs, easing = ease))
            if (!launched) { launched = true; onLaunched() }
        }
        cs.launch { scrim.animateTo(0.5f, tween(openMs, easing = ease)) }
        cs.launch {
            labelFade.animateTo(1f, tween(openMs, delayMillis = (openMs * 0.4f).toInt(), easing = ease))
        }
    }

    // Close phase
    LaunchedEffect(closing) {
        if (closing) {
            cs.launch {
                progress.animateTo(0f, tween(closeMs, easing = ease))
                onFinished()
            }
            cs.launch { scrim.animateTo(0f, tween(closeMs, easing = ease)) }
            cs.launch { labelFade.animateTo(0f, tween(closeMs, easing = ease)) }
        }
    }

    val p = progress.value
    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = scrim.value))
            .pointerInput(Unit) {
                detectVerticalDragGestures(
                    onDragEnd = { onDismiss() },
                    onVerticalDrag = { _, amount -> if (amount > 24f) onDismiss() }
                )
            },
        contentAlignment = Alignment.Center
    ) {
        Box(
            modifier = Modifier
                .size((80f + p * 400f).dp)
                .clip(RoundedCornerShape((32f * (1f - p)).dp))
                .background(Color(0xFFFFF1F5))
                .clickable { onDismiss() },
            contentAlignment = Alignment.Center
        ) {
            bitmap?.let {
                Image(
                    bitmap = it,
                    contentDescription = label,
                    modifier = Modifier
                        .size((56f + p * 24f).dp)
                        .scale(0.3f + p * 0.7f)
                )
            }
        }
        Text(
            text = label,
            color = Color.White,
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .padding(bottom = 120.dp)
                .alpha(labelFade.value)
        )
    }
}
