package com.skitlauncher

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

private val Pink = Color(0xFFF472B6)
private val Accent = Color(0xFFEC4899)
private val Surface = Color(0xFFFFF1F5)
private val Background = Color(0xFFFFF5F7)
private val OnSurface = Color(0xFF1F1B1D)
private val Secondary = Color(0xFF6B5C62)
private val Muted = Color(0xFF9B8A91)
private val GlassBorder = Color(0x22F472B6)

object SkitColors {
    val primary = Pink
    val accent = Accent
    val surface = Surface
    val background = Background
    val onSurface = OnSurface
    val secondaryText = Secondary
    val mutedText = Muted
    val glass = Color(0xCCFFFFFF)
    val glassBorder = GlassBorder
    val white = Color.White
}

@Composable
fun SkitLauncherTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = lightColorScheme(
            primary = Pink,
            onPrimary = Color.White,
            surface = Surface,
            onSurface = OnSurface,
            background = Background,
            onBackground = OnSurface,
            secondary = Accent,
            tertiary = Color(0xFFFBCFE8)
        ),
        typography = Typography(),
        content = content
    )
}
