package com.skitlauncher

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

// Bubblegum palette - unslopped: solid accent, tinted neutrals, no gradients
private val BubblegumPink = Color(0xFFF472B6)
private val BubblegumAccent = Color(0xFFEC4899)
private val BubblegumSurface = Color(0xFFFFF1F5)
private val BubblegumBackground = Color(0xFFFFF5F7)
private val BubblegumOnSurface = Color(0xFF1F1B1D)
private val BubblegumSecondaryText = Color(0xFF6B5C62)
private val BubblegumMutedText = Color(0xFF9B8A91)
private val BubblegumGlass = Color(0xCCFFFFFF)
private val BubblegumGlassBorder = Color(0x22F472B6)

val SkitColors @Composable get() = SkitColorScheme

object SkitColorScheme {
    val primary = BubblegumPink
    val accent = BubblegumAccent
    val surface = BubblegumSurface
    val background = BubblegumBackground
    val onSurface = BubblegumOnSurface
    val secondaryText = BubblegumSecondaryText
    val mutedText = BubblegumMutedText
    val glass = BubblegumGlass
    val glassBorder = BubblegumGlassBorder
    val white = Color.White
}

@Composable
fun SkitLauncherTheme(content: @Composable () -> Unit) {
    val colorScheme = lightColorScheme(
        primary = BubblegumPink,
        onPrimary = Color.White,
        surface = BubblegumSurface,
        onSurface = BubblegumOnSurface,
        background = BubblegumBackground,
        onBackground = BubblegumOnSurface,
        secondary = BubblegumAccent,
        tertiary = Color(0xFFFBCFE8)
    )

    MaterialTheme(
        colorScheme = colorScheme,
        typography = Typography(),
        content = content
    )
}
