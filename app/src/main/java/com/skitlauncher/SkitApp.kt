package com.skitlauncher

import android.app.Application
import android.content.SharedPreferences
import androidx.preference.PreferenceManager

class SkitApp : Application() {
    lateinit var prefs: SharedPreferences
        private set

    override fun onCreate() {
        super.onCreate()
        prefs = PreferenceManager.getDefaultSharedPreferences(this)
    }

    companion object {
        const val KEY_LARPFAST_ENABLED = "larpfast_enabled"
        const val KEY_ANIMATION_DURATION = "animation_duration_ms"
        const val KEY_DOCK_APPS = "dock_apps"
        const val DEFAULT_ANIMATION_DURATION = 500
    }
}
