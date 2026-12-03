// SPDX-License-Identifier: Apache-2.0
package dev.codex.miuibackgesturehook.tile

import android.app.Activity
import android.app.BroadcastOptions
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.SharedPreferences
import android.os.Bundle
import android.os.SystemClock
import android.service.quicksettings.TileService
import android.widget.Toast
import dev.codex.miuibackgesturehook.NativeHookStatusProtocol
import dev.codex.miuibackgesturehook.R

object ContextualSearchTile {
    const val ACTION_TRIGGER = "dev.codex.miuibackgesturehook.action.CONTEXTUAL_SEARCH_TILE"
    const val EXTRA_REQUEST_UPTIME = "contextual_search_tile_uptime_ms"
    const val EXTRA_DELAY = "tile_delay_ms"
    const val MAX_DELAY_MS = 2000
    const val DEFAULT_DELAY_MS = 400

    fun preferences(context: Context): SharedPreferences =
        context.getSharedPreferences("contextual_search_tile", Context.MODE_PRIVATE)

    fun delayMs(preferences: SharedPreferences): Int =
        preferences.getInt(EXTRA_DELAY, DEFAULT_DELAY_MS).coerceIn(0, MAX_DELAY_MS)
}

class ContextualSearchTileService : TileService() {
    override fun onClick() {
        super.onClick()
        if (isLocked) unlockAndRun(::openTrigger) else openTrigger()
    }

    private fun openTrigger() {
        val trigger = Intent(this, ContextualSearchTileActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        startActivityAndCollapse(
            PendingIntent.getActivity(
                this, 0, trigger, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_ONE_SHOT,
            ),
        )
    }
}

/** Gives the control center a windowless launch target so the underlying app stays visible. */
class ContextualSearchTileActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        finish()
        if (savedInstanceState != null) return

        val app = applicationContext
        val request = Intent(ContextualSearchTile.ACTION_TRIGGER)
            .setPackage(NativeHookStatusProtocol.SYSTEM_UI_PACKAGE)
            .putExtra(ContextualSearchTile.EXTRA_REQUEST_UPTIME, SystemClock.uptimeMillis())
            .putExtra(
                ContextualSearchTile.EXTRA_DELAY,
                ContextualSearchTile.delayMs(ContextualSearchTile.preferences(app)),
            )
        val options = BroadcastOptions.makeBasic().setShareIdentityEnabled(true).toBundle()
        app.sendOrderedBroadcast(
            request, null, options,
            object : BroadcastReceiver() {
                override fun onReceive(context: Context, intent: Intent) {
                    if (resultCode != RESULT_OK) {
                        Toast.makeText(app, R.string.contextual_search_tile_unavailable, Toast.LENGTH_SHORT).show()
                    }
                }
            },
            null, RESULT_CANCELED, null, null,
        )
    }
}
