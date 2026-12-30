package com.skitlauncher

import android.app.Activity
import android.content.Context
import android.content.Intent
import kotlinx.coroutines.*
import java.util.concurrent.ConcurrentHashMap

/**
 * Manages parallel LarpFast sessions.
 * Each session tracks an app being "larped" - showing its icon while the real app loads.
 * Sessions can be opened, closed, and canceled independently and in parallel.
 */
object LarpFastManager {

    data class Session(
        val id: String,
        val appInfo: AppInfo,
        val state: State = State.OPENING,
        val startTime: Long = System.currentTimeMillis()
    ) {
        enum class State { OPENING, OPEN, CLOSING, CLOSED }
    }

    private val activeSessions = ConcurrentHashMap<String, Session>()
    private var sessionCounter = 0

    fun isEnabled(context: Context): Boolean {
        val app = context.applicationContext as SkitApp
        return app.prefs.getBoolean(SkitApp.KEY_LARPFAST_ENABLED, true)
    }

    fun getDuration(context: Context): Int {
        val app = context.applicationContext as SkitApp
        return app.prefs.getInt(
            SkitApp.KEY_ANIMATION_DURATION,
            SkitApp.DEFAULT_ANIMATION_DURATION
        )
    }

    fun startLarpSession(context: Context, appInfo: AppInfo): String {
        val id = "larp_${++sessionCounter}"
        val session = Session(id = id, appInfo = appInfo)
        activeSessions[id] = session

        val intent = Intent(context, LarpFastActivity::class.java).apply {
            putExtra(LarpFastActivity.EXTRA_SESSION_ID, id)
            putExtra(LarpFastActivity.EXTRA_APP_LABEL, appInfo.label)
            putExtra(LarpFastActivity.EXTRA_PACKAGE_NAME, appInfo.packageName)
            putExtra(LarpFastActivity.EXTRA_DURATION, getDuration(context))
            flags = Intent.FLAG_ACTIVITY_NEW_TASK or
                    Intent.FLAG_ACTIVITY_NO_ANIMATION or
                    Intent.FLAG_ACTIVITY_MULTIPLE_TASK
        }
        context.startActivity(intent)
        return id
    }

    fun updateSessionState(id: String, state: Session.State) {
        activeSessions[id]?.let { current ->
            activeSessions[id] = current.copy(state = state)
        }
    }

    fun endSession(id: String) {
        activeSessions.remove(id)
    }

    fun getSession(id: String): Session? = activeSessions[id]

    fun getActiveSessionCount(): Int = activeSessions.size
}
