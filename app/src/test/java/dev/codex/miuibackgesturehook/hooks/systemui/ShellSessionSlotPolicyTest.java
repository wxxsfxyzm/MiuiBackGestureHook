package dev.codex.miuibackgesturehook.hooks.systemui;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

import java.util.ArrayDeque;
import java.util.Queue;
import java.util.concurrent.atomic.AtomicBoolean;

public class ShellSessionSlotPolicyTest {
    @Test
    public void laterStreamCanRecoverAfterBusyShellBecomesIdle() {
        AtomicBoolean recoveryQueued = new AtomicBoolean();
        AtomicBoolean slotOccupied = new AtomicBoolean(true);
        AtomicBoolean shellReady = new AtomicBoolean();
        Queue<Runnable> shell = new ArrayDeque<>();
        Runnable request = () -> ShellSessionSlotPolicy.enqueueRecovery(recoveryQueued,
                shell::add, slotOccupied::get, shellReady::get, () -> slotOccupied.set(false));

        request.run();
        shell.remove().run();
        assertTrue(slotOccupied.get());

        shellReady.set(true);
        request.run();
        assertTrue(slotOccupied.get());
        shell.remove().run();
        assertFalse(slotOccupied.get());
    }

    @Test
    public void delayedRecoveryDoesNotInspectAReplacedOwner() {
        AtomicBoolean ownerCurrent = new AtomicBoolean(true);
        Queue<Runnable> shell = new ArrayDeque<>();
        ShellSessionSlotPolicy.enqueueRecovery(new AtomicBoolean(), shell::add, ownerCurrent::get,
                () -> { throw new AssertionError("Late recovery inspected Shell"); },
                () -> { throw new AssertionError("Late recovery completed a replaced owner"); });

        ownerCurrent.set(false);
        shell.remove().run();
    }

    @Test
    public void keepsSlotWhenReleaseIsQueuedDuringReadinessCheck() {
        AtomicBoolean releaseQueued = new AtomicBoolean();
        AtomicBoolean slotOccupied = new AtomicBoolean(true);

        ShellSessionSlotPolicy.enqueueRecovery(new AtomicBoolean(), Runnable::run,
                () -> !releaseQueued.get(), () -> {
            releaseQueued.set(true);
            return true;
        }, () -> slotOccupied.set(false));

        assertTrue(slotOccupied.get());
        assertTrue(releaseQueued.get());
    }

    @Test
    public void noSessionDoesNotAdmitStreamWhileStartOwnershipIsUnsettled() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(false, 0L, 30L, false, false, false,
                        true, false, false));
    }

    @Test
    public void keepsCurrentSlotWhenThereIsNoSession() {
        assertEquals(ShellSessionSlotPolicy.Action.READY,
                decide(false, 29L, 30L, false, false, false,
                        false, false, false));
    }

    @Test
    public void completesSessionWhoseCompletionIsAlreadyConsumed() {
        assertEquals(ShellSessionSlotPolicy.Action.COMPLETE_PENDING,
                decide(true, 29L, 30L, true, false, false,
                        false, false, false));
    }

    @Test
    public void completedSessionDoesNotAdmitStartWhileAnotherOwnerIsUncertain() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(true, 29L, 30L, true, false, false,
                        false, true, true));
    }

    @Test
    public void resolvingOneOwnerDoesNotResolveAnother() {
        ShellSessionSlotPolicy.UncertainOwners owners = new ShellSessionSlotPolicy.UncertainOwners();
        Object oldSession = new Object();
        Object newerSession = new Object();
        owners.mark(oldSession);
        owners.mark(newerSession);

        assertTrue(owners.resolve(oldSession));
        assertFalse(owners.resolve(oldSession));
        assertTrue(owners.hasPending());
        assertTrue(owners.resolve(newerSession));
        assertFalse(owners.hasPending());
    }

    @Test
    public void repeatedRequestsForOneSessionShareAnOutstandingRecovery() {
        AtomicBoolean recoveryQueued = new AtomicBoolean();
        Queue<Runnable> shell = new ArrayDeque<>();
        Runnable request = () -> ShellSessionSlotPolicy.enqueueRecovery(recoveryQueued,
                shell::add, () -> true, () -> false, () -> { });

        request.run();
        request.run();
        assertEquals(1, shell.size());
    }

    @Test
    public void retiresUnreleasedSessionFromAnOlderPhysicalStream() {
        assertEquals(ShellSessionSlotPolicy.Action.RETIRE_ABANDONED,
                decide(true, 29L, 30L, false, false, false,
                        false, false, true));
    }

    @Test
    public void failsClosedWhileReleaseIsQueued() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(true, 29L, 30L, false, true, false,
                        false, false, true));
    }

    @Test
    public void failsClosedWhenTheShellOwnerChanged() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(true, 29L, 30L, false, false, false,
                        false, false, false));
    }

    @Test
    public void doesNotRetireTheSessionOfTheCurrentPhysicalStream() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(true, 29L, 29L, false, false, false,
                        false, false, true));
    }

    @Test
    public void failsClosedWhileStockCleanupIsPending() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(true, 29L, 30L, false, false, true,
                        false, false, true));
    }

    @Test
    public void failsClosedWhileShellStartIsInFlight() {
        assertEquals(ShellSessionSlotPolicy.Action.FAIL_CLOSED,
                decide(true, 29L, 30L, false, false, false,
                        true, false, true));
    }

    private static ShellSessionSlotPolicy.Action decide(
            boolean hasSession, long sessionStreamId, long nextStreamId,
            boolean completionConsumed, boolean releaseQueued,
            boolean awaitingStockCleanup, boolean shellStartInFlight,
            boolean shellOwnerUncertain, boolean sessionOwnerCurrent) {
        return ShellSessionSlotPolicy.beforeShellStart(
                hasSession, sessionStreamId < nextStreamId,
                completionConsumed, releaseQueued, awaitingStockCleanup,
                shellStartInFlight, shellOwnerUncertain, sessionOwnerCurrent);
    }
}
