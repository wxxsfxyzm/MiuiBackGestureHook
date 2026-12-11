package dev.codex.miuibackgesturehook.hooks.core;

import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;

import java.util.Arrays;

/**
 * Package identity differs from the com.miui.home class namespace on POCO.
 */
public final class MiuiHomePackages {
    public static final String MIUI = "com.miui.home";
    public static final String POCO = "com.mi.android.globallauncher";

    private MiuiHomePackages() {
    }

    public static boolean isKnownPackage(String packageName) {
        return MIUI.equals(packageName) || POCO.equals(packageName);
    }

    public static boolean isLauncherProcess(String processName) {
        return isKnownPackage(processName) || (processName != null
                && (processName.startsWith(MIUI + ":") || processName.startsWith(POCO + ":")));
    }

    public static boolean isTrustedSender(String expectedPackage, String senderPackage,
                                          String[] uidPackages) {
        return isKnownPackage(expectedPackage)
                && expectedPackage.equals(senderPackage)
                && uidPackages != null && Arrays.asList(uidPackages).contains(senderPackage);
    }

    static String selectPackage(String homePackage, boolean miuiEnabled,
                                boolean pocoEnabled) {
        if (POCO.equals(homePackage) && pocoEnabled) {
            return POCO;
        }
        if (miuiEnabled) {
            return MIUI;
        }
        return pocoEnabled ? POCO : null;
    }

    public static String resolve(Context context) {
        String ownPackage = context.getPackageName();
        if (isKnownPackage(ownPackage)) {
            return ownPackage;
        }
        PackageManager pm = context.getPackageManager();
        ResolveInfo home = pm.resolveActivity(new Intent(Intent.ACTION_MAIN)
                        .addCategory(Intent.CATEGORY_HOME),
                PackageManager.ResolveInfoFlags.of(PackageManager.MATCH_DEFAULT_ONLY));
        String homePackage = home == null || home.activityInfo == null
                ? null : home.activityInfo.packageName;
        return selectPackage(homePackage, isEnabled(pm, MIUI), isEnabled(pm, POCO));
    }

    /**
     * First Xiaomi launcher build observed hiding the status bar content in Recents through
     * its own StatusBarManager disable record (8.01.03.1029; 8.01.03.338 does not).
     */
    public static final long MIUI_RECENTS_STATUS_HIDING_VERSION = 801031029L;

    static boolean hidesRecentsStatusBar(String packageName, long versionCode) {
        // Only the MIUI launcher is known to ship this behavior; POCO has no evidence yet.
        return MIUI.equals(packageName) && versionCode >= MIUI_RECENTS_STATUS_HIDING_VERSION;
    }

    /** Whether the currently selected launcher hides the status bar in Recents. */
    public static boolean selectedLauncherHidesRecentsStatusBar(Context context) {
        String packageName = resolve(context);
        if (packageName == null) return false;
        try {
            long versionCode = context.getPackageManager().getPackageInfo(packageName,
                    PackageManager.PackageInfoFlags.of(0)).getLongVersionCode();
            return hidesRecentsStatusBar(packageName, versionCode);
        } catch (PackageManager.NameNotFoundException missing) {
            return false;
        }
    }

    private static boolean isEnabled(PackageManager pm, String packageName) {
        try {
            ApplicationInfo info = pm.getApplicationInfo(packageName,
                    PackageManager.ApplicationInfoFlags.of(0));
            return info.enabled;
        } catch (PackageManager.NameNotFoundException missing) {
            return false;
        }
    }
}
