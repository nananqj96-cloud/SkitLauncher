package com.skitlauncher

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

class SettingsActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            SkitLauncherTheme {
                SettingsScreen(onBack = { finish() })
            }
        }
    }
}

@Composable
private fun SettingsScreen(onBack: () -> Unit) {
    val ctx = LocalContext.current
    val app = ctx.applicationContext as SkitApp

    var enabled by remember { mutableStateOf(app.prefs.getBoolean(SkitApp.KEY_LARPFAST_ENABLED, true)) }
    var duration by remember {
        mutableStateOf(app.prefs.getInt(SkitApp.KEY_ANIMATION_DURATION, SkitApp.DEFAULT_ANIMATION_DURATION))
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(SkitColors.background)
            .statusBarsPadding()
            .navigationBarsPadding()
    ) {
        Row(
            modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(
                text = "\u2190", fontSize = 24.sp, color = SkitColors.onSurface,
                modifier = Modifier.clickable { onBack() }.padding(8.dp)
            )
            Spacer(modifier = Modifier.width(12.dp))
            Text(text = "Settings", fontSize = 20.sp, fontWeight = FontWeight.Medium, color = SkitColors.onSurface)
        }

        Column(
            modifier = Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Card {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(text = "LarpFast", fontSize = 16.sp, fontWeight = FontWeight.Medium, color = SkitColors.onSurface)
                        Text(
                            text = "Show app icon splash before launching",
                            fontSize = 13.sp, color = SkitColors.secondaryText,
                            modifier = Modifier.padding(top = 2.dp)
                        )
                    }
                    Switch(
                        checked = enabled,
                        onCheckedChange = {
                            enabled = it
                            app.prefs.edit().putBoolean(SkitApp.KEY_LARPFAST_ENABLED, it).apply()
                        },
                        colors = SwitchDefaults.colors(checkedThumbColor = Color.White, checkedTrackColor = SkitColors.primary)
                    )
                }
            }

            if (enabled) {
                Card {
                    Column {
                        Text(text = "Duration", fontSize = 16.sp, fontWeight = FontWeight.Medium, color = SkitColors.onSurface)
                        Text(
                            text = "${duration} ms", fontSize = 13.sp, color = SkitColors.secondaryText,
                            modifier = Modifier.padding(top = 2.dp, bottom = 8.dp)
                        )
                        Slider(
                            value = duration.toFloat(),
                            onValueChange = {
                                duration = it.toInt()
                                app.prefs.edit().putInt(SkitApp.KEY_ANIMATION_DURATION, it.toInt()).apply()
                            },
                            valueRange = 100f..2000f,
                            steps = 18,
                            colors = SliderDefaults.colors(thumbColor = SkitColors.primary, activeTrackColor = SkitColors.primary)
                        )
                        Row(
                            modifier = Modifier.fillMaxWidth().padding(top = 4.dp),
                            horizontalArrangement = Arrangement.SpaceBetween
                        ) {
                            listOf(200, 500, 1000).forEach { ms ->
                                Text(
                                    text = "${ms}ms", fontSize = 12.sp,
                                    color = if (duration == ms) SkitColors.primary else SkitColors.mutedText,
                                    modifier = Modifier.clickable {
                                        duration = ms
                                        app.prefs.edit().putInt(SkitApp.KEY_ANIMATION_DURATION, ms).apply()
                                    }
                                )
                            }
                        }
                    }
                }
            }

            Card {
                Column {
                    Text(text = "About", fontSize = 16.sp, fontWeight = FontWeight.Medium, color = SkitColors.onSurface)
                    Spacer(modifier = Modifier.height(8.dp))
                    Text(text = "SkitLauncher v1.0.0", fontSize = 13.sp, color = SkitColors.secondaryText)
                    Text(
                        text = "No ads. No tracking. Fully private.",
                        fontSize = 13.sp, color = SkitColors.mutedText,
                        modifier = Modifier.padding(top = 2.dp)
                    )
                }
            }
        }
    }
}

@Composable
private fun Card(content: @Composable () -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .background(Color.White)
            .padding(16.dp)
    ) {
        content()
    }
}
