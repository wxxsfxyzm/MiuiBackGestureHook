package dev.codex.miuibackgesturehook.hooks.core;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class MiuiHomePackagesTest {
    @Test
    public void recentsStatusHidingStartsWithLauncher1029() {
        assertFalse(MiuiHomePackages.hidesRecentsStatusBar(MiuiHomePackages.MIUI, 801030338L));
        assertFalse(MiuiHomePackages.hidesRecentsStatusBar(MiuiHomePackages.MIUI, 801031028L));
        assertTrue(MiuiHomePackages.hidesRecentsStatusBar(MiuiHomePackages.MIUI, 801031029L));
        assertTrue(MiuiHomePackages.hidesRecentsStatusBar(MiuiHomePackages.MIUI, 801040001L));
        assertFalse(MiuiHomePackages.hidesRecentsStatusBar(MiuiHomePackages.POCO, 900000000L));
        assertFalse(MiuiHomePackages.hidesRecentsStatusBar(null, 900000000L));
    }

    @Test
    public void bothMiuiAndPocoAreKnownPackages() {
        assertTrue(MiuiHomePackages.isKnownPackage(MiuiHomePackages.MIUI));
        assertTrue(MiuiHomePackages.isKnownPackage(MiuiHomePackages.POCO));
    }

    @Test
    public void defaultLauncherSelectsOneOwnerWhenBothPackagesExist() {
        assertEquals(MiuiHomePackages.POCO,
                MiuiHomePackages.selectPackage(MiuiHomePackages.POCO, true, true));
        assertEquals(MiuiHomePackages.MIUI,
                MiuiHomePackages.selectPackage(MiuiHomePackages.MIUI, true, true));
    }

    @Test
    public void thirdPartyHomeKeepsTheAvailableXiaomiRecentsOwner() {
        assertEquals(MiuiHomePackages.POCO,
                MiuiHomePackages.selectPackage("third.party.launcher", false, true));
        assertEquals(MiuiHomePackages.MIUI,
                MiuiHomePackages.selectPackage("third.party.launcher", true, true));
        assertEquals(MiuiHomePackages.MIUI,
                MiuiHomePackages.selectPackage(MiuiHomePackages.POCO, true, false));
    }

    @Test
    public void unreadableOrUnavailableOwnersGrantNoTrust() {
        String selected = MiuiHomePackages.selectPackage(null, false, false);
        assertNull(selected);
        assertFalse(trusted(selected, MiuiHomePackages.MIUI, new String[]{MiuiHomePackages.MIUI}));
    }

    @Test
    public void broadcastRequiresTheSelectedPackageAndItsActualUidOwnership() {
        assertTrue(trusted(MiuiHomePackages.POCO, MiuiHomePackages.POCO,
                new String[]{MiuiHomePackages.POCO}));
        assertTrue(trusted(MiuiHomePackages.MIUI, MiuiHomePackages.MIUI,
                new String[]{MiuiHomePackages.MIUI}));
        assertFalse(trusted(MiuiHomePackages.POCO, MiuiHomePackages.POCO,
                new String[]{"android", "com.android.systemui"}));
        assertFalse(trusted(MiuiHomePackages.POCO, MiuiHomePackages.MIUI,
                new String[]{MiuiHomePackages.MIUI, MiuiHomePackages.POCO}));
        assertFalse(trusted(MiuiHomePackages.MIUI, MiuiHomePackages.POCO,
                new String[]{MiuiHomePackages.MIUI, MiuiHomePackages.POCO}));
        assertFalse(trusted(MiuiHomePackages.POCO, MiuiHomePackages.POCO, null));
        assertFalse(trusted(MiuiHomePackages.POCO, null,
                new String[]{MiuiHomePackages.POCO}));
    }

    @Test
    public void prefixLookalikesNeverGainPackageOrBroadcastTrust() {
        for (String candidate : new String[]{"com.mi.android.globallauncher.fake",
                "com.miui.home.fake", "com.mi.android.globallauncher:remote", "android", null}) {
            assertFalse(MiuiHomePackages.isKnownPackage(candidate));
            assertFalse(trusted(candidate, candidate, new String[]{candidate}));
        }
    }

    @Test
    public void bothLauncherProcessFamiliesRemainProtectedDuringHotReload() {
        for (String candidate : new String[]{MiuiHomePackages.MIUI, MiuiHomePackages.POCO,
                MiuiHomePackages.MIUI + ":remote", MiuiHomePackages.POCO + ":safe_mode"}) {
            assertTrue(MiuiHomePackages.isLauncherProcess(candidate));
        }
        assertFalse(MiuiHomePackages.isLauncherProcess("com.mi.android.globallauncher.fake"));
        assertFalse(MiuiHomePackages.isLauncherProcess(null));
    }

    private static boolean trusted(String expected, String sender, String[] packages) {
        return MiuiHomePackages.isTrustedSender(expected, sender, packages);
    }
}
