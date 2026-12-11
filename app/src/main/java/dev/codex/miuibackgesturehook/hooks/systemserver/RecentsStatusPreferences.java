package dev.codex.miuibackgesturehook.hooks.systemserver;

import android.content.SharedPreferences;

import java.util.function.Consumer;
import java.util.function.Supplier;

import dev.codex.miuibackgesturehook.PredictiveBackPreferences;

/**
 * Cached "show status bar in Recents" opt-in. Remote reads run outside every service lock;
 * an unreadable or disconnected configuration grants no opt-in.
 */
final class RecentsStatusPreferences implements AutoCloseable {
    private final Object lock = new Object();
    private final Supplier<SharedPreferences> supplier;
    private final Consumer<Boolean> changed;
    private final java.util.function.BiConsumer<String, Throwable> log;
    private volatile SharedPreferences preferences;
    private volatile boolean enabled;
    private volatile boolean closed;
    private boolean failureLogged;
    private final SharedPreferences.OnSharedPreferenceChangeListener listener = (source, key) -> {
        if (key == null || PredictiveBackPreferences.KEY_RECENTS_SHOW_STATUS_BAR.equals(key)) read(source);
    };

    RecentsStatusPreferences(Supplier<SharedPreferences> supplier, Consumer<Boolean> changed,
                             java.util.function.BiConsumer<String, Throwable> log) {
        this.supplier = supplier;
        this.changed = changed;
        this.log = log;
    }

    boolean enabled() { return enabled; }
    boolean connected() { return preferences != null; }

    void connect() {
        if (closed || connected()) return;
        SharedPreferences candidate = null;
        try {
            candidate = supplier.get();
            synchronized (lock) {
                if (closed || connected()) return;
                preferences = candidate;
            }
            candidate.registerOnSharedPreferenceChangeListener(listener);
            if (closed || preferences != candidate) {
                unregister(candidate);
                return;
            }
            read(candidate);
        } catch (Throwable failure) {
            fail(candidate, failure);
        }
    }

    private void read(SharedPreferences source) {
        boolean next;
        try {
            Object value = source.getAll().get(PredictiveBackPreferences.KEY_RECENTS_SHOW_STATUS_BAR);
            next = Boolean.TRUE.equals(value);
        } catch (Throwable failure) {
            fail(source, failure);
            return;
        }
        boolean previous;
        synchronized (lock) {
            if (closed || preferences != source) return;
            previous = enabled;
            enabled = next;
            failureLogged = false;
        }
        if (previous != next) changed.accept(next);
    }

    private void fail(SharedPreferences source, Throwable failure) {
        boolean report;
        boolean previous;
        synchronized (lock) {
            if (closed || (source != null && preferences != source)) return;
            preferences = null;
            previous = enabled;
            enabled = false;
            report = !failureLogged;
            failureLogged = true;
        }
        unregister(source);
        if (report) log.accept("Recents status preference unavailable; launcher hiding kept", failure);
        if (previous) changed.accept(false);
    }

    @Override public void close() {
        SharedPreferences previous;
        synchronized (lock) {
            closed = true;
            previous = preferences;
            preferences = null;
            enabled = false;
        }
        unregister(previous);
    }

    private void unregister(SharedPreferences source) {
        if (source == null) return;
        try { source.unregisterOnSharedPreferenceChangeListener(listener); }
        catch (Throwable ignored) { }
    }
}
