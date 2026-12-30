package com.skitlauncher

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.LauncherApps
import android.content.pm.ResolveInfo
import android.graphics.drawable.Drawable
import android.os.UserManager

data class AppInfo(
    val label: String,
    val packageName: String,
    val componentName: ComponentName,
    val icon: Drawable,
    val userHandle: android.os.UserHandle
) {
    fun launchIntent(context: Context): Intent {
        return Intent(Intent.ACTION_MAIN).apply {
            addCategory(Intent.CATEGORY_LAUNCHER)
            component = componentName
            flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED
        }
    }
}

object AppLoader {
    fun getInstalledApps(context: Context): List<AppInfo> {
        val launcherApps = context.getSystemService(Context.LAUNCHER_APPS_SERVICE) as LauncherApps
        val userManager = context.getSystemService(Context.USER_SERVICE) as UserManager
        val apps = mutableListOf<AppInfo>()

        for (profile in userManager.userProfiles) {
            val activityList = launcherApps.getActivityList(null, profile)
            for (info in activityList) {
                if (info.applicationInfo.packageName == context.packageName) continue
                val componentName = ComponentName(
                    info.applicationInfo.packageName,
                    info.name
                )
                val icon = try {
                    info.applicationInfo.loadIcon(context.packageManager)
                } catch (_: Exception) {
                    context.packageManager.defaultActivityIcon
                }
                apps.add(
                    AppInfo(
                        label = info.label.toString(),
                        packageName = info.applicationInfo.packageName,
                        componentName = componentName,
                        icon = icon,
                        userHandle = profile
                    )
                )
            }
        }
        return apps.sortedBy { it.label.lowercase() }
    }
}
