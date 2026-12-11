package dev.codex.miuibackgesturehook.hooks.systemserver;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class ServerRecentsStatusReleaseTest {
    @Test
    public void appTargetReleasesOnlyWhenNativeCommitted() {
        assertEquals(ServerRecentsStatusRelease.RELEASE,
                ServerRecentsStatusRelease.direction(0f, 1f, false, true));
        // Split-screen early return leaves the previous Home target committed.
        assertEquals(ServerRecentsStatusRelease.NONE,
                ServerRecentsStatusRelease.direction(0f, 1f, true, false));
    }

    @Test
    public void homeTargetRestoresLauncherState() {
        assertEquals(ServerRecentsStatusRelease.RESTORE,
                ServerRecentsStatusRelease.direction(1f, 0f, true, false));
        assertEquals(ServerRecentsStatusRelease.NONE,
                ServerRecentsStatusRelease.direction(1f, 1f, true, true));
        assertEquals(ServerRecentsStatusRelease.NONE,
                ServerRecentsStatusRelease.direction(0f, 0f, false, false));
    }

    @Test
    public void onlyTheCurrentHomeLauncherRecordIsEligible() {
        int recents = ServerRecentsStatusRelease.RECENTS_FLAGS;
        assertTrue(ServerRecentsStatusRelease.eligible("com.miui.home", "com.miui.home", recents, 0, 0));
        assertTrue(ServerRecentsStatusRelease.eligible("com.mi.android.globallauncher",
                "com.mi.android.globallauncher", recents, 0, 0));
        assertFalse(ServerRecentsStatusRelease.eligible("com.mi.android.globallauncher",
                "com.miui.home", recents, 0, 0));
        assertFalse(ServerRecentsStatusRelease.eligible("com.android.systemui",
                "com.android.systemui", recents, 0, 0));
        assertFalse(ServerRecentsStatusRelease.eligible("com.miui.home", "com.miui.home", 0, 0, 0));
        assertFalse(ServerRecentsStatusRelease.eligible("com.miui.home", "com.miui.home", recents, 10, 0));
        assertFalse(ServerRecentsStatusRelease.eligible("com.miui.home", null, recents, 0, 0));
    }

    @Test
    public void hiddenHomeFadeInIsDeferredButEndsOpaque() {
        assertEquals(0f, ServerRecentsStatusRelease.deferredHomeAlpha(0f), 0f);
        assertEquals(0f, ServerRecentsStatusRelease.deferredHomeAlpha(0.6f), 0f);
        assertEquals(0.5f, ServerRecentsStatusRelease.deferredHomeAlpha(0.8f), 1e-6f);
        assertEquals(1f, ServerRecentsStatusRelease.deferredHomeAlpha(1f), 0f);
    }

    @Test
    public void maskKeepsUnrelatedLauncherFlags() {
        int expand = 0x00010000;
        assertEquals(expand, ServerRecentsStatusRelease.masked(ServerRecentsStatusRelease.RECENTS_FLAGS | expand));
        assertEquals(0, ServerRecentsStatusRelease.masked(0x00920000));
    }
}
