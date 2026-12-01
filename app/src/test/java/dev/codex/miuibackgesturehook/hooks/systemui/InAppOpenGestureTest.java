package dev.codex.miuibackgesturehook.hooks.systemui;

import android.animation.Animator;

import dev.codex.miuibackgesturehook.hooks.core.HookRuntimeCore.MiuiHomeAcceptedInputToken;
import dev.codex.miuibackgesturehook.hooks.core.HookRuntimeCore.OpenTransitionSnapshot;
import dev.codex.miuibackgesturehook.hooks.systemui.SystemUiInputRuntime.InAppOpenGesture;

import org.junit.Test;

import java.util.HashMap;
import java.util.Map;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class InAppOpenGestureTest {
    private abstract static class SnapshotStates extends SystemUiInputRuntime {
        static final int ACTIVE = OPEN_SNAPSHOT_ACTIVE;
        static final int INVALID = OPEN_SNAPSHOT_INVALID;
    }

    private static final class Snapshots {
        static OpenTransitionSnapshot open(Object token) {
            OpenTransitionSnapshot snapshot = new OpenTransitionSnapshot(
                    token, new Object(), new Animator[0], 0, Runnable::run, 1L);
            snapshot.state.set(SnapshotStates.ACTIVE);
            return snapshot;
        }

        static void end(OpenTransitionSnapshot snapshot) {
            snapshot.state.set(SnapshotStates.INVALID);
        }
    }

    @Test
    public void endingAfterAdmissionKeepsTheSameOpenUntilHandoff() {
        Map<Object, OpenTransitionSnapshot> running = new HashMap<>();
        Object token = new Object();
        OpenTransitionSnapshot original = Snapshots.open(token);
        running.put(token, original);
        InAppOpenGesture gesture = new InAppOpenGesture(running);

        assertTrue(gesture.canPilfer(original, () -> {
            fail("An active OPEN does not require a predictive Shell slot");
            return false;
        }));
        assertSame(original, gesture.reversibleSnapshot());
        assertFalse(gesture.canHandoffEnded(original, true));
        Snapshots.end(original);
        running.remove(token);

        assertTrue(gesture.isBound());
        assertNull(gesture.reversibleSnapshot());
        assertTrue(gesture.canHandoffEnded(original, true));
        assertFalse(gesture.canHandoffEnded(original, false));
        assertFalse(gesture.canHandoffEnded(Snapshots.open(token), true));
    }

    @Test
    public void anOpenThatEndedBeforeAdmissionRequiresAReadyShellSlot() {
        Map<Object, OpenTransitionSnapshot> running = new HashMap<>();
        Object token = new Object();
        OpenTransitionSnapshot original = Snapshots.open(token);
        running.put(token, original);
        Snapshots.end(original);
        InAppOpenGesture gesture = new InAppOpenGesture(running);

        assertFalse(gesture.canPilfer(original, () -> false));
        assertTrue(gesture.canPilfer(original, () -> true));
        assertFalse(gesture.isBound());
        assertFalse(gesture.canHandoffEnded(original, true));
    }

    @Test
    public void replacementAndLocalCancellationRevokeTheOriginalHandoff() {
        Map<Object, OpenTransitionSnapshot> running = new HashMap<>();
        Object token = new Object();
        OpenTransitionSnapshot original = Snapshots.open(token);
        running.put(token, original);
        InAppOpenGesture gesture = new InAppOpenGesture(running);
        assertTrue(gesture.bind(original));

        OpenTransitionSnapshot successor = Snapshots.open(token);
        running.put(token, successor);
        Snapshots.end(original);
        assertFalse(gesture.bind(successor));
        assertNull(gesture.reversibleSnapshot());
        assertFalse(gesture.canHandoffEnded(original, true));

        gesture.clear();
        running.remove(token);
        assertFalse(gesture.canHandoffEnded(original, true));
        assertFalse(gesture.isBound());
    }

    @Test
    public void onlyTheBlockingShellSessionCanResumeTheHandoffOnce() {
        InAppOpenGesture gesture = new InAppOpenGesture(new HashMap<>());
        Object priorSession = new Object();
        Runnable handoff = () -> {};
        gesture.waitForShellSession(priorSession, handoff);

        assertNull(gesture.takeHandoffAfterShellSession(new Object()));
        assertSame(handoff, gesture.takeHandoffAfterShellSession(priorSession));
        assertNull(gesture.takeHandoffAfterShellSession(priorSession));

        gesture.waitForShellSession(priorSession, handoff);
        gesture.clear();
        assertNull(gesture.takeHandoffAfterShellSession(priorSession));
    }

    @Test
    public void physicalStreamRequiresAllThreeDownFields() {
        assertTrue(MiuiHomeAcceptedInputToken.matchesPhysicalStream(
                100L, 2, 4098, 100L, 2, 4098));
        assertFalse(MiuiHomeAcceptedInputToken.matchesPhysicalStream(
                100L, 2, 4098, 99L, 2, 4098));
        assertFalse(MiuiHomeAcceptedInputToken.matchesPhysicalStream(
                100L, 2, 4098, 100L, 3, 4098));
        assertFalse(MiuiHomeAcceptedInputToken.matchesPhysicalStream(
                100L, 2, 4098, 100L, 2, 8194));
    }
}
