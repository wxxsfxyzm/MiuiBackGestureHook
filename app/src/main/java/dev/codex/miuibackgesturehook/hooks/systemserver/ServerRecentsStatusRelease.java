package dev.codex.miuibackgesturehook.hooks.systemserver;

import android.content.SharedPreferences;
import android.os.Handler;
import android.os.IBinder;
import android.os.SystemClock;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;
import java.util.function.BiConsumer;
import java.util.function.Supplier;

import dev.codex.miuibackgesturehook.hooks.core.MiuiHomePackages;
import io.github.libxposed.api.XposedInterface;

/**
 * The HyperOS launcher hides status content in Recents through its own StatusBarManager disable
 * record, and clears it only after the opened card settles. When the native App-bar follow starts
 * revealing an App bar, this masks only that launcher record's Recents bits from the merged disable
 * state, so the content follows the native animation. The record itself is never edited; any new
 * launcher request for the same token, a Home-bar target, retirement or record removal ends the mask.
 */
final class ServerRecentsStatusRelease {
    /** DISABLE_CLOCK | DISABLE_SYSTEM_INFO | DISABLE_NOTIFICATION_ICONS, as requested in Recents. */
    static final int RECENTS_FLAGS = 0x00920000;
    static final String GATHER_ID = "server_recents_status_release_gather";
    static final String MANAGE_ID = "server_recents_status_release_manage";
    static final int NONE = 0;
    static final int RELEASE = 1;
    static final int RESTORE = -1;

    private static final String SERVICE = "com.android.server.statusbar.StatusBarManagerService";
    private static final String[] SERVICE_CALLERS = {"disableForUser", "disable2ForUser", "disable",
            "disable2", "disableLocked", "disableAllDisplaysLocked", "setDisableFlags",
            "-$$Nest$msetDisableFlags", "registerStatusBar", "registerStatusBarForAllDisplays",
            "manageDisableListLocked", "gatherDisableActionsLocked"};

    private final BiConsumer<String, Throwable> log;
    private final ThreadLocal<Boolean> reapplying = new ThreadLocal<>();
    // Incremented under the service lock for every launcher-package record request.
    private final AtomicLong launcherRequests = new AtomicLong();
    private volatile boolean ready;
    // Reveal for the current native App-bar target. Created on the bar owner thread;
    // cleared there, on the service handler, or by a launcher request.
    private volatile Arm armed;
    // Whether the launcher's latest primary request carried the Recents bits. A hint for
    // the visual Home-bar override only; release() still proves the exact record.
    private volatile boolean launcherHiding;
    private volatile boolean retired;
    private volatile Object service;
    // Mutated only while holding the service's mLock.
    private volatile Object masked;
    private Class<?> serviceClass;
    private Method gather;
    private Method manage;
    private Method disableLocked;
    private Field lockField;
    private Field contextField;
    private Field handlerField;
    private Field recordsField;
    private Field currentUserField;
    private Field recordUser;
    private Field recordWhat1;
    private Field recordToken;
    private Field recordPackage;

    private static final long PREFERENCE_RETRY_MS = 5000L;
    private final RecentsStatusPreferences preferences;
    // Selected launcher whose Recents bits are always masked while the opt-in is on.
    // Written on the service handler while holding the service lock.
    private volatile String persistentPackage;
    private volatile long preferenceRetryUptime;
    private final java.util.concurrent.atomic.AtomicBoolean applyScheduled =
            new java.util.concurrent.atomic.AtomicBoolean();

    ServerRecentsStatusRelease(BiConsumer<String, Throwable> log,
                               Supplier<SharedPreferences> preferences) {
        this.log = log;
        this.preferences = new RecentsStatusPreferences(preferences, enabled -> {
            try { post(this::applyPersistent); }
            catch (Throwable failure) { log.accept("Recents status opt-in dispatch failed", failure); }
        }, log);
    }

    /**
     * Schedule connect/apply on the service handler without blocking. Safe while the caller
     * holds the service lock: it only posts; remote reads run later on the handler.
     */
    private void scheduleApply(Object owner) {
        if (retired || owner == null || handlerField == null) return;
        if (preferences.connected() && (!preferences.enabled() || persistentPackage != null)) return;
        if (!applyScheduled.compareAndSet(false, true)) return;
        try {
            ((Handler) handlerField.get(owner)).post(() -> {
                applyScheduled.set(false);
                if (retired) return;
                connectPreferences();
                applyPersistent();
            });
        } catch (Throwable failure) {
            applyScheduled.set(false);
        }
    }

    /** Connect the opt-in outside every service lock; retried from later handler work. */
    void connectPreferences() {
        if (retired || preferences.connected()) return;
        long now = SystemClock.uptimeMillis();
        if (now < preferenceRetryUptime) return;
        preferenceRetryUptime = now + PREFERENCE_RETRY_MS;
        preferences.connect();
    }

    /** Service handler: bind the opt-in to the current selected launcher and re-dispatch. */
    private void applyPersistent() {
        try {
            Object owner = service();
            if (owner == null) return;
            String next = null;
            if (preferences.enabled()) {
                String home = MiuiHomePackages.resolve((android.content.Context) contextField.get(owner));
                if (MiuiHomePackages.isKnownPackage(home)) next = home;
            }
            synchronized (lockField.get(owner)) {
                if (retired) return;
                String previous = persistentPackage;
                if (next == null ? previous == null : next.equals(previous)) return;
                persistentPackage = next;
                redispatchLauncherLocked(owner);
                log.accept("Recents status bar kept visible=" + (next != null)
                        + ", launcher=" + (next == null ? previous : next), null);
            }
        } catch (Throwable failure) {
            log.accept("Recents status opt-in update failed", failure);
        }
    }

    /** Recompute the merged state through each launcher record's own unchanged request. */
    private void redispatchLauncherLocked(Object owner) throws ReflectiveOperationException {
        int user = currentUserField.getInt(owner);
        for (Object record : new java.util.ArrayList<>((List<?>) recordsField.get(owner))) {
            if (recordUser.getInt(record) == user
                    && MiuiHomePackages.isKnownPackage((String) recordPackage.get(record))) {
                reapply(owner, record);
            }
        }
    }

    /** Pure direction decision from the native call and its committed visibility fields. */
    static int direction(float endHome, float endApp, boolean lastHomeVisible, boolean lastAppVisible) {
        boolean app = Float.compare(endApp, 1f) == 0;
        boolean home = Float.compare(endHome, 1f) == 0;
        // animateStatusBarTo can return before committing (split screen); require both to agree.
        if (app && !home && lastAppVisible && !lastHomeVisible) return RELEASE;
        if (home && !app && lastHomeVisible && !lastAppVisible) return RESTORE;
        return NONE;
    }

    static boolean eligible(String recordPackage, String homePackage, int what1,
                            int recordUser, int currentUser) {
        return MiuiHomePackages.isKnownPackage(homePackage) && homePackage.equals(recordPackage)
                && recordUser == currentUser && (what1 & RECENTS_FLAGS) != 0;
    }

    static int masked(int what1) {
        return what1 & ~RECENTS_FLAGS;
    }

    Method gatherMethod() { return gather; }
    Method manageMethod() { return manage; }

    /** Resolves the exact AOSP disable-record contract; any mismatch leaves the feature off. */
    void resolve(ClassLoader loader, java.util.function.Predicate<java.lang.reflect.Executable> deoptimize)
            throws ReflectiveOperationException {
        Class<?> owner = Class.forName(SERVICE, false, loader);
        Class<?> record = Class.forName(SERVICE + "$DisableRecord", false, loader);
        Method gatherMethod = owner.getDeclaredMethod("gatherDisableActionsLocked", int.class, int.class);
        Method manageMethod = owner.getDeclaredMethod("manageDisableListLocked", int.class, int.class,
                IBinder.class, String.class, int.class);
        Method disable = owner.getDeclaredMethod("disableLocked", int.class, int.class, int.class,
                IBinder.class, String.class, int.class);
        if (gatherMethod.getReturnType() != int.class || manageMethod.getReturnType() != void.class
                || disable.getReturnType() != void.class)
            throw new NoSuchMethodException("Status bar disable contract changed");
        Field lock = field(owner, "mLock", Object.class);
        Field context = field(owner, "mContext", android.content.Context.class);
        Field handler = field(owner, "mHandler", Handler.class);
        Field records = field(owner, "mDisableRecords", java.util.ArrayList.class);
        Field currentUser = field(owner, "mCurrentUserId", int.class);
        Field user = field(record, "userId", int.class);
        Field what1 = field(record, "what1", int.class);
        Field token = field(record, "token", IBinder.class);
        Field pkg = field(record, "pkg", String.class);
        disable.setAccessible(true);
        boolean deoptimized = true;
        // The hooked helpers are small and private; keep every caller interpreted so neither
        // the merged-state nor the record-update hook can be bypassed by inlining.
        for (Method method : owner.getDeclaredMethods())
            for (String name : SERVICE_CALLERS)
                if (method.getName().equals(name)) deoptimized &= deoptimize.test(method);
        for (Method method : record.getDeclaredMethods())
            if (!java.lang.reflect.Modifier.isAbstract(method.getModifiers()))
                deoptimized &= deoptimize.test(method);
        synchronized (this) {
            serviceClass = owner;
            gather = gatherMethod;
            manage = manageMethod;
            disableLocked = disable;
            lockField = lock;
            contextField = context;
            handlerField = handler;
            recordsField = records;
            currentUserField = currentUser;
            recordUser = user;
            recordWhat1 = what1;
            recordToken = token;
            recordPackage = pkg;
            ready = deoptimized;
        }
        if (!deoptimized) log.accept("Recents status release disabled: disable callers not deoptimized", null);
    }

    private static Field field(Class<?> owner, String name, Class<?> type) throws NoSuchFieldException {
        Field field = owner.getDeclaredField(name);
        if (field.getType() != type) throw new NoSuchFieldException(owner.getName() + "." + name);
        field.setAccessible(true);
        return field;
    }

    /** Hooked StatusBarManagerService.gatherDisableActionsLocked(userId, which); caller holds mLock. */
    Object gather(XposedInterface.Chain chain) throws Throwable {
        Object owner = chain.getThisObject();
        if (service == null && serviceClass != null && owner.getClass() == serviceClass) service = owner;
        if (ready) scheduleApply(owner);
        Object current = masked;
        String keep = persistentPackage;
        if ((current == null && keep == null) || !ready || ((Integer) chain.getArg(1)) != 1) {
            return chain.proceed();
        }
        int userId = (Integer) chain.getArg(0);
        List<?> records = (List<?>) recordsField.get(owner);
        if (current != null) {
            boolean present = false;
            for (Object record : records) present |= record == current;
            if (!present || (recordWhat1.getInt(current) & RECENTS_FLAGS) == 0) {
                masked = null;
                current = null;
                if (keep == null) return chain.proceed();
            }
        }
        int result = 0;
        for (Object record : records) {
            if (recordUser.getInt(record) != userId) continue;
            int what = recordWhat1.getInt(record);
            boolean maskRecord = record == current
                    || (keep != null && keep.equals(recordPackage.get(record)));
            result |= maskRecord ? masked(what) : what;
        }
        return result;
    }

    /** Hooked manageDisableListLocked(userId, what, token, pkg, which); caller holds mLock. */
    Object manage(XposedInterface.Chain chain) throws Throwable {
        if (reapplying.get() == null) {
            if (MiuiHomePackages.isKnownPackage((String) chain.getArg(3))) {
                launcherRequests.incrementAndGet();
                // Any launcher decision ends the current reveal and its Home-bar override.
                armed = null;
                if ((Integer) chain.getArg(4) == 1) {
                    launcherHiding = ((Integer) chain.getArg(1) & RECENTS_FLAGS) != 0;
                }
            }
            Object current = masked;
            if (current != null && recordToken.get(current) == chain.getArg(2)) {
                // The launcher made a new decision for this record: it supersedes the mask.
                masked = null;
                log.accept("Recents status release superseded by launcher request what=0x"
                        + Integer.toHexString((Integer) chain.getArg(1)), null);
            }
        }
        return chain.proceed();
    }

    /** Called after a committed native animateStatusBarTo on the bar owner's thread. */
    void onStatusBarTarget(Object controller, Object[] args) {
        if (!ready || retired || args == null || args.length < 2) return;
        try {
            if (persistentPackage != null || preferences.enabled()) {
                // The Home bar already shows its content in Recents: keep Xiaomi's native
                // crossfade, and refresh the launcher binding in case the default changed.
                armed = null;
                post(this::applyPersistent);
                return;
            }
            int direction = direction((Float) args[0], (Float) args[1],
                    (Boolean) ServerBarWindowBridge.read(controller, "mLastHomeBarVisible"),
                    (Boolean) ServerBarWindowBridge.read(controller, "mLastAppBarVisible"));
            if (direction == NONE) return;
            if (direction == RESTORE) {
                Arm arm = armed;
                if (arm == null) return;
                // Keep the Home bar hidden until the launcher's record is dispatched again.
                post(() -> {
                    restore();
                    if (armed == arm) armed = null;
                });
                return;
            }
            if (!launcherHiding) {
                armed = null;
                return;
            }
            // In Recents the native Home bar stays opaque and only the launcher's record
            // hides its content. Revealing would expose that content on the fading Home
            // bar beside the App bar on the card. For this App-bar target (whose native
            // Home alpha target is already 0) write 0 to the Home container on each
            // native frame, and reveal once such a frame has been applied, so the content
            // follows only the App bar from the start of the card.
            armed = new Arm(controller, launcherRequests.get());
        } catch (Throwable failure) {
            armed = null;
            log.accept("Recents status release decision unreadable; native timing kept", failure);
        }
    }

    /** Native Home alpha below which the Home bar stays hidden while the launcher hides. */
    static final float HIDDEN_HOME_FADE_START = 0.6f;

    /**
     * Native frame path only: the Home-bar container alpha to write instead of the native
     * value, or null to keep it. The native Folme state is untouched.
     *
     * <ul>
     * <li>Recents-to-App reveal: 0, so revealed content shows only on the App bar.</li>
     * <li>Home target while the launcher hides Recents content: the Home bar has nothing
     *     to show, but SystemUI animates that content out. A fast gesture makes the
     *     launcher hide at the same instant the native Home bar starts fading in, which
     *     exposes the fading content. Defer the fade-in; the final native frame (1) still
     *     writes 1.</li>
     * </ul>
     */
    Float homeAlphaOverride(Object controller, float nativeAlpha) {
        if (retired) return null;
        Arm arm = armed;
        if (arm != null && arm.controller == controller) {
            arm.overridden = true;
            return 0f;
        }
        if (persistentPackage != null || preferences.enabled() || !launcherHiding) return null;
        try {
            if (!Boolean.TRUE.equals(ServerBarWindowBridge.read(controller, "mLastHomeBarVisible"))
                    || Boolean.TRUE.equals(ServerBarWindowBridge.read(controller, "mLastAppBarVisible"))) {
                return null;
            }
        } catch (ReflectiveOperationException failure) {
            return null;
        }
        return deferredHomeAlpha(nativeAlpha);
    }

    static float deferredHomeAlpha(float nativeAlpha) {
        if (nativeAlpha <= HIDDEN_HOME_FADE_START) return 0f;
        if (nativeAlpha >= 1f) return 1f;
        return (nativeAlpha - HIDDEN_HOME_FADE_START) / (1f - HIDDEN_HOME_FADE_START);
    }

    /** Called after each native bar-follow frame (its transaction applied) on the bar owner thread. */
    void onFrame(Object controller) {
        Arm arm = armed;
        if (arm == null || arm.controller != controller || !arm.overridden || arm.posted) return;
        arm.posted = true;
        try {
            post(() -> release(arm.request));
        } catch (Throwable failure) {
            armed = null;
            log.accept("Recents status release dispatch failed; native timing kept", failure);
        }
    }

    private static final class Arm {
        final Object controller;
        // Launcher-request epoch at the native decision: any later launcher request,
        // including its own release, invalidates this reveal.
        final long request;
        // Bar owner thread only.
        boolean overridden;
        boolean posted;
        Arm(Object controller, long request) { this.controller = controller; this.request = request; }
    }

    private Object service() throws ReflectiveOperationException {
        Object current = service;
        if (current != null) return current;
        Object binder = Class.forName("android.os.ServiceManager")
                .getMethod("getService", String.class).invoke(null, "statusbar");
        if (binder == null || binder.getClass() != serviceClass) return null;
        service = binder;
        return binder;
    }

    private void post(Runnable action) throws ReflectiveOperationException {
        Object owner = service();
        if (owner == null) return;
        ((Handler) handlerField.get(owner)).post(() -> {
            try {
                if (retired) return;
                connectPreferences();
                action.run();
            } catch (Throwable failure) {
                log.accept("Recents status release failed; native timing kept", failure);
            }
        });
    }

    /** Runs on the service Handler. The launcher-request epoch binds it to the decision instant. */
    private void release(long request) {
        try {
            Object owner = service();
            if (owner == null) return;
            // Resolve the one selected launcher before taking the service lock.
            String home = MiuiHomePackages.resolve((android.content.Context) contextField.get(owner));
            if (!MiuiHomePackages.isKnownPackage(home)) return;
            synchronized (lockField.get(owner)) {
                if (retired || masked != null || launcherRequests.get() != request) return;
                int user = currentUserField.getInt(owner);
                Object match = null;
                for (Object record : (List<?>) recordsField.get(owner)) {
                    if (!eligible((String) recordPackage.get(record), home, recordWhat1.getInt(record),
                            recordUser.getInt(record), user)) continue;
                    if (match != null) return; // Ambiguous launcher ownership grants nothing.
                    match = record;
                }
                if (match == null || !((IBinder) recordToken.get(match)).isBinderAlive()) return;
                masked = match;
                reapply(owner, match);
                log.accept("Recents status release: revealed with App bar follow, launcher what=0x"
                        + Integer.toHexString(recordWhat1.getInt(match)), null);
            }
        } catch (Throwable failure) {
            masked = null;
            log.accept("Recents status release rejected; native timing kept", failure);
        }
    }

    private void restore() {
        try {
            Object owner = service();
            if (owner == null) return;
            synchronized (lockField.get(owner)) {
                restoreLocked(owner, "homeTarget");
            }
        } catch (Throwable failure) {
            log.accept("Recents status restore failed", failure);
        }
    }

    private void restoreLocked(Object owner, String reason) throws ReflectiveOperationException {
        Object current = masked;
        if (current == null) return;
        masked = null;
        boolean present = false;
        for (Object record : (List<?>) recordsField.get(owner)) present |= record == current;
        if (present) reapply(owner, current);
        log.accept("Recents status release ended: " + reason, null);
    }

    /** Re-runs the record's own unchanged request so the service recomputes and dispatches. */
    private void reapply(Object owner, Object record) throws ReflectiveOperationException {
        reapplying.set(Boolean.TRUE);
        try {
            disableLocked.invoke(owner, 0, recordUser.getInt(record), recordWhat1.getInt(record),
                    recordToken.get(record), recordPackage.get(record), 1);
        } finally {
            reapplying.remove();
        }
    }

    /** Hot reload: stop new work and publish the unmasked state before hooks are replaced. */
    void retire() {
        retired = true;
        armed = null;
        preferences.close();
        if (masked == null && persistentPackage == null) return;
        try {
            Object owner = service();
            if (owner == null) return;
            synchronized (lockField.get(owner)) {
                restoreLocked(owner, "retired");
                if (persistentPackage != null) {
                    persistentPackage = null;
                    redispatchLauncherLocked(owner);
                }
            }
        } catch (Throwable failure) {
            masked = null;
            persistentPackage = null;
            log.accept("Recents status release retirement failed", failure);
        }
    }
}
