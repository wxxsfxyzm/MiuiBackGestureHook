package dev.codex.miuibackgesturehook.hooks.systemui;

import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;
import java.util.concurrent.Executor;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;

final class ShellSessionSlotPolicy {
    enum Action {
        READY,
        COMPLETE_PENDING,
        RETIRE_ABANDONED,
        FAIL_CLOSED
    }

    private ShellSessionSlotPolicy() {
    }

    static Action beforeShellStart(
            boolean hasSession, boolean olderStream,
            boolean completionConsumed, boolean releaseQueued,
            boolean awaitingStockCleanup, boolean shellStartInFlight,
            boolean shellOwnerUncertain, boolean sessionOwnerCurrent) {
        if (shellStartInFlight || shellOwnerUncertain) {
            return Action.FAIL_CLOSED;
        }
        if (!hasSession) {
            return Action.READY;
        }
        if (completionConsumed) {
            return Action.COMPLETE_PENDING;
        }
        if (!olderStream || releaseQueued || awaitingStockCleanup || !sessionOwnerCurrent) {
            return Action.FAIL_CLOSED;
        }
        return Action.RETIRE_ABANDONED;
    }

    static void enqueueRecovery(AtomicBoolean queued, Executor owner,
                                BooleanSupplier isStillEligible, BooleanSupplier isShellReady,
                                Runnable complete) {
        if (!queued.compareAndSet(false, true)) {
            return;
        }
        try {
            owner.execute(() -> {
                try {
                    if (isStillEligible.getAsBoolean() && isShellReady.getAsBoolean()
                            && isStillEligible.getAsBoolean()) {
                        complete.run();
                    }
                } finally {
                    queued.set(false);
                }
            });
        } catch (RuntimeException failure) {
            queued.set(false);
            throw failure;
        }
    }

    static void enqueueCancellation(AtomicBoolean queued, Executor owner,
                                    BooleanSupplier isStillEligible, Runnable cancel) {
        if (!queued.compareAndSet(false, true)) {
            return;
        }
        try {
            owner.execute(() -> {
                try {
                    if (isStillEligible.getAsBoolean()) {
                        cancel.run();
                    }
                } finally {
                    queued.set(false);
                }
            });
        } catch (RuntimeException failure) {
            queued.set(false);
            throw failure;
        }
    }

    static boolean shouldCancelReplacedCallbackSession(
            boolean olderStream, boolean callbackNavigation,
            boolean hasSessionInput, boolean hasCurrentInput,
            long sessionDownTime, int sessionDeviceId,
            int sessionSource, int sessionDisplayId,
            long currentDownTime, int currentDeviceId,
            int currentSource, int currentDisplayId) {
        return olderStream
                && callbackNavigation
                && hasSessionInput
                && hasCurrentInput
                && currentDownTime > sessionDownTime
                && currentDeviceId == sessionDeviceId
                && currentSource == sessionSource
                && currentDisplayId == sessionDisplayId;
    }

    // Access is guarded by the driver's lifecycle lock.
    static final class UncertainOwners {
        private final Set<Object> pending = Collections.newSetFromMap(new IdentityHashMap<>());

        void mark(Object owner) {
            pending.add(owner);
        }

        boolean resolve(Object owner) {
            return pending.remove(owner);
        }

        boolean hasPending() {
            return !pending.isEmpty();
        }
    }
}
