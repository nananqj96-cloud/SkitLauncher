package com.skitlauncher

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.graphics.drawable.toBitmap
import com.skitlauncher.ui.LiquidGlass
import com.skitlauncher.ui.WallpaperBackground
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.delay

class SkitLauncherActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            SkitLauncherTheme {
                HomeScreen()
            }
        }
    }
}

@Composable
fun HomeScreen() {
    val context = LocalContext.current
    val apps = remember { mutableStateListOf<AppInfo>() }
    val dockApps = remember { mutableStateListOf<AppInfo>() }

    LaunchedEffect(Unit) {
        val all = AppLoader.getInstalledApps(context)
        apps.clear()
        apps.addAll(all)

        val skitApp = context.applicationContext as SkitApp
        val dockPkgs = skitApp.prefs.getStringSet(SkitApp.KEY_DOCK_APPS, emptySet()) ?: emptySet()
        val docked = all.filter { it.packageName in dockPkgs }
        dockApps.clear()
        if (docked.isNotEmpty()) {
            dockApps.addAll(docked.take(5))
        } else if (all.isNotEmpty()) {
            dockApps.addAll(all.take(4))
        }
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .pointerInput(Unit) {
                detectVerticalDragGestures(
                    onDragEnd = {},
                    onVerticalDrag = { _, amount ->
                        if (amount < -80f) {
                            context.startActivity(Intent(context, AppDrawerActivity::class.java))
                        }
                    }
                )
            }
    ) {
        WallpaperBackground()

        Column(
            modifier = Modifier
                .fillMaxSize()
                .statusBarsPadding()
                .navigationBarsPadding()
        ) {
            ClockHeader()
            Spacer(modifier = Modifier.height(16.dp))

            Box(modifier = Modifier.weight(1f)) {
                val gridApps = apps.filter { it !in dockApps }
                LazyVerticalGrid(
                    columns = GridCells.Fixed(4),
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 16.dp),
                    verticalArrangement = Arrangement.spacedBy(20.dp),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                    contentPadding = androidx.compose.foundation.layout.PaddingValues(vertical = 8.dp)
                ) {
                    items(gridApps) { app ->
                        AppIconItem(app = app, onClick = { launchApp(context, app) })
                    }
                }
                Text(
                    text = "Swipe up for all apps",
                    fontSize = 12.sp,
                    color = SkitColors.mutedText,
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .padding(bottom = 8.dp)
                )
            }

            Spacer(modifier = Modifier.height(8.dp))

            LiquidGlass(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 12.dp)
                    .padding(bottom = 8.dp)
            ) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 16.dp, vertical = 12.dp),
                    horizontalArrangement = Arrangement.SpaceEvenly,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    dockApps.forEach { app ->
                        AppIconItem(app = app, size = 52, showLabel = false, onClick = { launchApp(context, app) })
                    }
                }
            }
        }

        Text(
            text = "\u2699",
            fontSize = 20.sp,
            color = SkitColors.mutedText,
            modifier = Modifier
                .align(Alignment.TopEnd)
                .statusBarsPadding()
                .padding(16.dp)
                .clickable {
                    context.startActivity(Intent(context, SettingsActivity::class.java))
                }
        )
    }
}

@Composable
private fun ClockHeader() {
    var time by remember { mutableStateOf(now()) }
    val date = remember { SimpleDateFormat("EEEE, MMMM d", Locale.getDefault()).format(Date()) }

    LaunchedEffect(Unit) {
        while (true) {
            delay(10_000)
            time = now()
        }
    }

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 24.dp, vertical = 16.dp),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Text(text = time, fontSize = 56.sp, fontWeight = FontWeight.Light, color = SkitColors.onSurface)
        Spacer(modifier = Modifier.height(4.dp))
        Text(text = date, fontSize = 14.sp, color = SkitColors.secondaryText)
    }
}

@Composable
private fun AppIconItem(
    app: AppInfo,
    size: Int = 56,
    showLabel: Boolean = true,
    onClick: () -> Unit
) {
    val bmp = remember(app.packageName) {
        try { app.icon.toBitmap(size * 2, size * 2).asImageBitmap() } catch (_: Exception) { null }
    }
    Column(
        modifier = Modifier.width((size + 16).dp).clickable(onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Box(
            modifier = Modifier.size(size.dp).clip(RoundedCornerShape(12.dp)),
            contentAlignment = Alignment.Center
        ) {
            bmp?.let { Image(bitmap = it, contentDescription = app.label, modifier = Modifier.fillMaxSize()) }
        }
        if (showLabel) {
            Spacer(modifier = Modifier.height(4.dp))
            Text(
                text = app.label, fontSize = 11.sp, color = SkitColors.onSurface,
                maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth()
            )
        }
    }
}

private fun launchApp(ctx: android.content.Context, app: AppInfo) {
    if (LarpFastManager.isEnabled(ctx)) {
        LarpFastManager.startLarpSession(ctx, app)
    } else {
        ctx.startActivity(app.launchIntent(ctx))
    }
}

private fun now(): String = SimpleDateFormat("HH:mm", Locale.getDefault()).format(Date())
