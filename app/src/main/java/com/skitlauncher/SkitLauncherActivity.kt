package com.skitlauncher

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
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
import java.util.*

class SkitLauncherActivity : ComponentActivity() {

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            SkitLauncherTheme {
                HomeScreen()
            }
        }
    }

    override fun onResume() {
        super.onResume()
    }
}

@Composable
fun HomeScreen() {
    val context = LocalContext.current
    val apps = remember { mutableStateListOf<AppInfo>() }
    val dockApps = remember { mutableStateListOf<AppInfo>() }
    var showSettings by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        val allApps = AppLoader.getInstalledApps(context)
        apps.clear()
        apps.addAll(allApps)

        val app = context.applicationContext as SkitApp
        val dockPackages = app.prefs.getStringSet(SkitApp.KEY_DOCK_APPS, emptySet()) ?: emptySet()
        val docked = allApps.filter { it.packageName in dockPackages }
        dockApps.clear()
        dockApps.addAll(docked.take(5))

        if (dockApps.isEmpty() && allApps.isNotEmpty()) {
            dockApps.addAll(allApps.take(4))
        }
    }

    if (showSettings) {
        LaunchedEffect(Unit) {
            context.startActivity(Intent(context, SettingsActivity::class.java))
            showSettings = false
        }
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .pointerInput(Unit) {
                detectVerticalDragGestures(
                    onDragEnd = { },
                    onVerticalDrag = { _, dragAmount ->
                        if (dragAmount < -80f) {
                            context.startActivity(
                                Intent(context, AppDrawerActivity::class.java)
                            )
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
            // Clock header
            ClockHeader()

            Spacer(modifier = Modifier.height(16.dp))

            // App grid
            Box(modifier = Modifier.weight(1f)) {
                val gridApps = apps.filter { it !in dockApps }
                LazyVerticalGrid(
                    columns = GridCells.Fixed(4),
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(horizontal = 16.dp),
                    verticalArrangement = Arrangement.spacedBy(20.dp),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                    contentPadding = PaddingValues(vertical = 8.dp)
                ) {
                    items(gridApps) { app ->
                        AppIconItem(
                            app = app,
                            onClick = { launchApp(context, app) }
                        )
                    }
                }

                // Swipe-up hint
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

            // Dock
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
                        AppIconItem(
                            app = app,
                            size = 52,
                            showLabel = false,
                            onClick = { launchApp(context, app) }
                        )
                    }
                }
            }
        }

        // Settings button (top right)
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
fun ClockHeader() {
    val currentTime = remember { mutableStateOf(getTimeString()) }
    val currentDate = remember { mutableStateOf(getDateString()) }

    LaunchedEffect(Unit) {
        while (true) {
            kotlinx.coroutines.delay(10000)
            currentTime.value = getTimeString()
        }
    }

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 24.dp, vertical = 16.dp),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Text(
            text = currentTime.value,
            fontSize = 56.sp,
            fontWeight = FontWeight.Light,
            color = SkitColors.onSurface,
            letterSpacing = (-2).sp
        )
        Text(
            text = currentDate.value,
            fontSize = 14.sp,
            fontWeight = FontWeight.Normal,
            color = SkitColors.secondaryText,
            letterSpacing = 0.1.sp
        )
    }
}

@Composable
fun AppIconItem(
    app: AppInfo,
    size: Int = 56,
    showLabel: Boolean = true,
    onClick: () -> Unit
) {
    val iconBitmap = remember(app.packageName) {
        try {
            app.icon.toBitmap(width = size * 2, height = size * 2).asImageBitmap()
        } catch (_: Exception) {
            null
        }
    }

    Column(
        modifier = Modifier
            .width((size + 16).dp)
            .clickable(onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Box(
            modifier = Modifier
                .size(size.dp)
                .clip(RoundedCornerShape(12.dp)),
            contentAlignment = Alignment.Center
        ) {
            iconBitmap?.let { bitmap ->
                Image(
                    bitmap = bitmap,
                    contentDescription = app.label,
                    modifier = Modifier.fillMaxSize()
                )
            }
        }
        if (showLabel) {
            Spacer(modifier = Modifier.height(4.dp))
            Text(
                text = app.label,
                fontSize = 11.sp,
                fontWeight = FontWeight.Normal,
                color = SkitColors.onSurface,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth()
            )
        }
    }
}

private fun launchApp(context: android.content.Context, app: AppInfo) {
    if (LarpFastManager.isEnabled(context)) {
        LarpFastManager.startLarpSession(context, app)
    } else {
        context.startActivity(app.launchIntent(context))
    }
}

private fun getTimeString(): String {
    return SimpleDateFormat("HH:mm", Locale.getDefault()).format(Date())
}

private fun getDateString(): String {
    return SimpleDateFormat("EEEE, MMMM d", Locale.getDefault()).format(Date())
}
