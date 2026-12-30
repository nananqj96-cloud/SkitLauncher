package com.skitlauncher.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color

/**
 * Bubblegum-themed wallpaper: soft warm pink to peach gradient.
 * No blobs, no glows — a clean, calm vertical gradient.
 */
@Composable
fun WallpaperBackground() {
    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(
                Brush.verticalGradient(
                    colors = listOf(
                        Color(0xFFFFF5F7),
                        Color(0xFFFFF1F5),
                        Color(0xFFFCE7F3),
                        Color(0xFFFBCFE8)
                    )
                )
            )
    )
}
