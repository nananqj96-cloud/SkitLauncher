package com.skitlauncher.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import com.skitlauncher.SkitColors

/**
 * Lightweight liquid glass container.
 * Uses a subtle white fill with a tinted border for depth.
 * No heavy blur (which is GPU-expensive), just a clean frosted look.
 */
@Composable
fun LiquidGlass(
    modifier: Modifier = Modifier,
    content: @Composable BoxScope.() -> Unit
) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(28.dp))
            .background(
                Brush.verticalGradient(
                    colors = listOf(
                        Color(0xDDFFFFFF),
                        Color(0xC8FFFFFF)
                    )
                )
            )
            .border(
                width = 0.5.dp,
                color = SkitColors.glassBorder,
                shape = RoundedCornerShape(28.dp)
            )
            .drawBehind {
                // Subtle inner top highlight for depth
                drawLine(
                    brush = Brush.horizontalGradient(
                        colors = listOf(
                            Color.Transparent,
                            Color(0x22FFFFFF),
                            Color.Transparent
                        )
                    ),
                    start = Offset(size.width * 0.15f, 1f),
                    end = Offset(size.width * 0.85f, 1f),
                    strokeWidth = 1.5f
                )
            },
        content = content
    )
}
