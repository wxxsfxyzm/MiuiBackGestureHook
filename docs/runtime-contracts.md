# Runtime contracts

This document describes behavior that cross-process fixes must preserve. Read the section
relevant to a change and inspect its current implementation/tests. Specific call sites,
instruction shapes and old experiment recipes are not permanent design or approval limits.
Repository-wide safety and authorization boundaries are in [AGENTS.md](../AGENTS.md).

## Platform and process roles

The AOSP reference baseline is `android-16.0.0_r1` (commit
`99b01a65cc4c104933788b3143285ab6bae65827`). Confirm against that revision when changing
framework contracts; checked-in reference snippets are not automatically the exact baseline.

| Process | Android 16 | Android 17+ |
| --- | --- | --- |
| SystemUI | Gesture admission, BackPanel, Shell integration and CTS platform caller | Same side-gesture ownership; no Android 16 CTS handle receiver |
| MiuiHome | Java launcher hooks and standard Shell runner | APK native entry via HYOS; no launcher Java hooks |
| POCO Launcher | Selected-package Java compatibility | APK native entry via HYOS; no launcher Java hooks |
| system_server | Existing compatibility and selected-Activity opt-in | Same narrowly scoped responsibilities |
| Google App | Optional Live Translate and Lensient/Ask Screen | Preserve supported feature/version gates; do not broaden them |

Launcher package selection binds resources, targets and package/UID authentication for an
entire process generation. Home classification uses the resolved HOME/SECONDARY_HOME
component, so launcher-owned settings do not become idle Home by package-name inference.

## Side input and system bars

- The native physical edge window retains DOWN targeting, touch regions and redirect/exclusion
  decisions. SystemUI's monitor remains a spy until its pending DOWN exactly matches the
  launcher's accepted event identity, display, edge and arbiter generation.
- On Android 17 the Side trigger area reaches MiuiHome only as system gesture exclusion:
  system_server adds the main-display side-frame rows outside the configured band to both the
  restricted and unrestricted regions after the native calculation, outside the per-window exclusion limit.
  MiuiHome keeps its edge windows and performs the redirect itself; SystemUI applies the same
  band with matching rounding. Immersive side swipes outside the band follow the same exclusion,
  so they reach the application without requesting transient bars. Default preferences leave the
  native region untouched. SystemUI and WMS share integer band boundaries and read height/position
  from one preference snapshot. Remote preference connection/retries run outside the WMS global
  lock; unreadable state restores native exclusion. Hot reload retires the listener and queued
  refreshes, replaces the calculation hook, and refreshes the current local WMS owner immediately.
  Optional strips are prepared on copies and published only when both resulting regions fit
  MiuiHome's 64-rectangle callback limit. Rejected preparation leaves this traversal's native
  output intact; never truncate app exclusions or reuse a previous module region. An originally
  oversized native region retains Xiaomi's own behavior and is not repaired by this extension.
  Pass-through changes delivery only; it does not override application gesture feature policies.
- Existing admission uses an 8dp outward threshold with non-terminal direction qualification:
  outward motion at least half the absolute vertical motion. A vertical-leading sample can
  still qualify later. Callback progress uses display width, not the old fixed 220dp distance.
- BackPanel owns thresholds, release commit/cancel and default haptics. Shell receives ordered
  tracker updates after panel callbacks; a rejected/cancelled stream cannot be revived after
  Shell cleanup. Ordinary BACK fallback is restricted to the existing proven native-commit
  or legacy-null-navigation cases; callback-only probes and uncertain/null targets cancel.
- Default admission follows the matching display's native bar-visibility state and transient-bar
  policy. A verified module-owned headless lease can cover intentionally absent NavigationBar
  and Taskbar owners; lifecycle uncertainty does not manufacture a bar window or Taskbar state.
- Explicit fullscreen direct-back mode bypasses only hidden-bar admission and transient yield,
  with its preference and readable display state captured at DOWN. Authentication, exclusion,
  ownership and commit policy still apply. Native mouse-hover/top/bottom/other-display requests
  remain outside the exact side-gesture transient-bar correction.
- IME sensitivity/insets must preserve the native edge owner's accepted-DOWN boundary and
  exclusion behavior. Preserve window-requested bar appearance; use the native auto-hide
  lifecycle rather than module timers or forced Insets visibility.

## Home, Recents and overlays

- Idle Home remains unclaimed. Overview, drawer, Home children/editing and assistant overlays
  probe Shell once at DOWN and accept only a standard TYPE_CALLBACK; otherwise leave input
  unpilfered. NotificationShade/Control Center over Home takes precedence over launcher state.
- Broadcast state belongs to an authenticated sender, arbiter generation and live native/Dart
  owner. Old/destroyed launcher instances cannot overwrite replacements. A new generation
  needs fresh publication; Android 17 ignores legacy Java editing state.
- Native Home-child state follows the complete publication outcome, including false and early
  ineligibility. Do not infer completion from timeouts or clear multilevel UI after one BACK.
  A completed native Home publication can also end that owner's stale Overview observation.
- State publication caches what was actually sent, including its owner/generation. An A -> B -> A
  update during a send still needs corrective A after B; do not mark unsent live state delivered.
- XiaoAi visibility observes the exact native provider's `isEnter` decode. Resolve its
  `type_from` read through either the direct import or a proven owned-string adapter,
  and prove the matching boolean/state compare and release store. Missing or ambiguous
  graphs disable only this observation; they never admit idle Home or bypass Shell callbacks.
- NavigationBar/Taskbar lifecycle changes reconcile real and module-owned headless listeners;
  never forge lifecycle booleans or introduce another touchable shield.

## OPEN interruption and predictive transitions

- Keep Xiaomi's reversible in-app OPEN interruption beside the ordinary AOSP predictive path.
  Capture transitions on their owner and verify animators on the animation executor. Native
  animators finish/reverse themselves; input code consumes immutable identity-bound snapshots.
- If the exact accepted OPEN normally loses reversibility while input is down, an ordinary Shell
  handoff can use accumulated coordinates. Cancellation, replacement or stale input is not that
  handoff. An accepted native merge and an ordinary BACK must never both commit the attempt.
- Launcher OPEN uses a distinct native remote-animation owner. Availability is published only
  after its native state is current, and commands revalidate the same generation at commit.
  Missing/rejected commands receive only the existing one-BACK fallback; cancellation sends none.
- Native Recents task reuse may display an expanding app while Home remains the top task.
  Admit this interval only from a live Shell-owned controller/task/transition receipt for its
  current App direction, independently of bar-follow preferences. MiuiHome may publish its
  Recents exit after that receipt; while the verified attempt is active, a still-visible
  overview flag is stale and the stream is not a Recents-screen gesture. Revalidate on Shell before
  pilfer/start and null-navigation fallback; Home direction, target replacement, cleanup and
  reload revoke opening admission. Only a successful native finish WCT placing that exact task
  on top may hand an already accepted attempt to the same foreground task/token/component;
  cancellation or a successor cannot authorize that handoff. Preserve matching accepted-DOWN.
  A new LAUNCH_FROM_HOME OPEN, or its TO_FRONT reuse of an existing task from the Recents
  overview, may already have its app on top and finish with an empty WCT
  or one restoreTransientOrder operation for its exact closing fullscreen Home participant
  with at most that Home's default or native closing-leaf do-not-PiP Change (all instance
  fields equal to a reference built through the current framework API) and no other operation;
  its exact opening participant/native App direction and successful finish callback replace
  the pending-reorder proof, while the same final foreground identity checks still apply.
- If that Recents OPEN ends while an admitted stream is still held,
  wait for Shell idle, cancel only its exact null-navigation probe without BACK, then reuse
  the accumulated-coordinate Shell start. A released, cancelled, replaced or stale attempt
  cannot restart. Handoff is independent of Activity count and the Return-to-Home preview
  preference; Shell resolves the actual destination, and the optional preview runner remains
  gated by its own preference.
- Preserve all four navigation families: callback, cross-Activity, cross-Task and return-to-Home.
  Restore backed registry/runner wiring before inventing animation code. Missing native objects
  or unreadable shape/state do not authorize guessed Surfaces or broad compatibility rules.
- Prepared-transition corrections require immutable Activity/Task/fragment identities, roles,
  flags, bounds, display, rotation and leash ownership/layers. Correct only the proven faulty role
  in the native transaction. Preserve embedded-child and fixed-rotation handling; a component
  name alone neither identifies an Activity instance nor makes two instances ambiguous.
- Targets arriving after prepare resume only the exact held original invocation on the Shell
  owner. Waiting runners stay finished until targets/animation or terminal cleanup arrive;
  unknown reflection results are not permission to finish early. Invoke/cancel reaches the runner
  through normal post-commit before navigation cleanup.
- Preserve native Activity/TaskFragment promotion and feature-flag decisions in system_server.
  Compatibility hooks change only proven shapes; other transitions retain platform behavior.

## Return to Home and appearance

- On Android 17+ the native launcher registers no Return-to-Home runner, so Xiaomi's
  committed CLOSE (EXIT_TO_HOME, `SfAnim` CLOSE_TO_HOME) is the default. The experimental
  icon preview (default off, Android 17+ only) registers a dedicated SystemUI
  `CrossTaskBackAnimation` runner for type 1 only while enabled and withdraws only a runner
  of that type it installed. Its blur/dim scrim is non-touchable and owned by that preview.
  When the current launcher owner advertises support for this SystemUI generation, Home draws
  its own app-state background instead and SystemUI creates no scrim; otherwise the scrim and
  its release timing are unchanged.
- A launcher-owned preview is identified by SystemUI generation and gesture sequence from start
  through commit. Heartbeats only renew an expiring route guard and never restart a preview.
  Cancel, handoff timeout and hot reload close it once, also after its handoff was accepted. A
  new SystemUI generation closes an uncommitted orphan. Suppression of Xiaomi's stale-route
  cleanup always expires, including for an unclaimed island pose.
- At commit the preview freezes the pose and rejects from Shell's merge only the CLOSE containing
  the exact committed task, so Xiaomi's route owns the flight; cancel and timeout restore all
  preview state. MiuiHome native rewrites the SfAnim CLOSE_TO_HOME start geometry from a fresh
  SystemUI-UID-authenticated handoff that matches the task.
- For a local CLOSE_TO_ELEMENT flight into the dynamic island, or a local CLOSE_TO_HOME flight
  whose surface controller is not an element, SystemUI binds that same handoff to the CLOSE
  wrapper layer once it exists. Require the same generation, sequence, task and frozen rectangle,
  then match the launcher's single app holder by task and layer. Superseding handoffs and
  SystemUI generation changes retire pending poses. Every start clears the previous invocation,
  including warm starts and lock contention. Only a cold local start can stage a pose. Recheck
  freshness, caller, owner, task and layer before writing the live cache and four fresh spring
  values together on the Dart mutator. Rejection leaves both unchanged. Unbound SfAnim returns
  bypass the pose lock. A bound record remains pending on contention and can be claimed only
  once. Preserve the native target, running springs and completion path.
- On Android 16, Return-to-Home uses the standard Shell launcher callback/runner. One
  native WindowElement / spring owns predictive preview and the matching Xiaomi CLOSE,
  including legitimate reuse and OPEN interruption. Do not replace a still-owned spring or
  finish callback prematurely.
- Match commit signals, runner targets and task/surface identity across prepare, commit and
  cleanup. Keep handoff transactions compositor-atomic; never expose a fullscreen restore
  before the native reparent/geometry transaction. A delayed command needs its immutable
  session identity, not the identity of whichever gesture is current later.
- Native closing providers own application pixels, floating-icon lifecycle, finish callbacks
  and Surface cleanup. Preview blur, wallpaper and shortcut-layer state stay on their owner
  Looper and transfer only to the exact successor; cancellation restores only unchanged owned
  state. Concurrent launcher OPEN must not be overwritten by old CLOSE cleanup.
- Preserve the existing status/navigation-bar follow behavior and each window's requested
  appearance across cancellation and target replacement. Experimental slide, indicator,
  haptic and material options keep their feature gates and native lifecycle; visual-only
  overlays are non-touchable and cannot select commit, change routing or force platform support.
- Launchers that hide status content in Recents keep their own StatusBarManager disable record.
  The native Home bar stays opaque there with only that record hiding its content. When the
  native follow commits an App-bar target while the launcher hides, only native Folme frame
  writes of the Home container alpha become 0 (the Home target is already 0; Folme state is
  untouched). After such a frame is applied, system_server masks only those Recents bits of
  the single current Home launcher's record from the merged state, so content follows the
  App bar from the start of the card; the record itself is never edited. Any launcher request,
  a Home-bar target, record removal or hot reload ends the override and mask. Ambiguity keeps
  Xiaomi's timing.
- While the launcher hides Recents content and the native follow targets the Home bar, that
  bar has nothing to show, but SystemUI animates the content out; a fast gesture makes the
  launcher hide just as the Home bar fades in. Native frame writes of the Home container
  alpha then stay 0 up to native 0.6 and map 0.6..1 onto 0..1, so the final frame is opaque.
- The optional "show status bar in Recents" opt-in (default off; unreadable preferences grant
  nothing) masks those Recents bits of the selected launcher's record for as long as it is on,
  and skips the Home-bar override so Xiaomi's native crossfade stays intact. The settings UI
  offers it only on Android 17 with a selected MIUI launcher at 8.01.03.1029 or newer.
- Status-bar follow retries a missed startup after the native Home binder completes binding.
  Recovery runs on the View owner, revalidates the exact current Home binder/injector/View,
  and respects preference/reload generations and existing App-window retirement. It never
  assumes readiness from elapsed time or replaces an active App window for a repeated bind.
- Tasks created before `BarFollowAnimationImpl.systemReady` (the boot root Home task) may lack
  native bar containers on newer builds. Backfill only tasks without one through the native
  `setSurfaceControl` delegation when the bar lease arms; reparenting and alpha stay native.
- A Home-task controlling window is routed to the Home bar, never the App bar. The App bar
  mirrors only the native Home `status_bar_container` OLED offset, and ignores a packet whose
  single region contradicts its appearance only while its own tint transition is pending.
- Launcher receives its gesture-state callback only during its first Recents start. Shell
  delivers state 6 through that same wrapper solely for a runner it has not registered before.

## Circle to Search and Google features

- Native MarkOnly completion is not trigger permission. Observe physical cancellation before
  redirects hide later motion; do not confuse a cancelled window/monitor copy with a new native
  feature admission. Preserve the normal Fn's completion and captured callback ABI; do not
  substitute a consuming FnOnce shim or hand-written closure destruction.
- Applications use the existing native detector/manager and CTS helper. Home uses its own
  admitted UI long press: only the resolved action for exact NavLongPress may be replaced while
  CTS is enabled, retaining the original lookup/await and existing CTS branch. Keep the user's
  saved action intact. Neither route adds a recognizer or treats an upward swipe as a hold.
- Authenticated preference publication applies to the next gesture without replacing native
  hooks. CTS feature-query overrides cover only `android.software.contextualsearch` and
  `com.google.android.feature.CONTEXTUAL_SEARCH`; errors and unknown queries stay original.
- Platform caller identity is SystemUI on Android 16 and the selected native launcher on Android 17+. The Google
  provider callback has separate exact-package authentication. Preserve Google's capture,
  context, consent, upload, translation and submission flows.
- Live Translate and Lensient/Ask Screen remain independently gated and default off. Live
  Translate also requires CTS; Ask Screen preserves non-OMNI entrypoints and Google's own
  model/hint decisions. Resolve semantic markers and ownership/call relationships rather than
  obfuscated names, argument indices or a Google version number. No Labs/Phenotype spoofing.

## Predictive opt-in

- Selection starts empty and uses API-102 remote preferences; selected application processes
  are never hooked. Only their current launch ActivityInfo receives opt-in flags, with no shared
  ApplicationInfo mutation. New selection applies after a full application restart.
- Application-level metadata opt-ins are omitted and stale selections are independently ignored
  by system_server. UI metadata-read failure leaves the entry visible; server uncertainty
  preserves the platform decision. Keep the warning about incompatible internal back stacks.

## Lifecycle and evidence

- Hook installation, successful replacement, presence and backfill share lifecycle IDs. Reload
  detaches owned resources and invalidates attempts before restoration; native entry activation
  remains separate from Java hot reload. Resolve the real process/ClassLoader at cold and hot load.
- Native/Dart resolution validates the current image and exact ABI/layout, never inferring a
  live object from a historical offset. Optional resolution failure leaves unrelated paths intact.
  Assembly observations bind to owner epochs; retirement/remap repair waits for active observers.
- A driver hook deliberately calls Dart, unlike an observer. It enters at a proven function entry
  on the owning mutator, restores the OS stack before the first call and keeps every Dart stack
  slot it owns a valid tagged value, because its frame has no Dart stack map. Prove each callee's
  ABI from the current image. A thrown exception must not leak active counts or block retirement,
  and unresolved or failed paths keep the original behavior. Confirm it with a GC stress run on
  a real device; incidental GC during ordinary testing is not sufficient.
- Formal native side-handoff proof is one activation and one fresh formal gesture with matching
  accepted-DOWN, SystemUI acceptance/pilfer and Shell start in the same capture. An optional
  readiness warmup is a separate sample. Compilation, visuals and counters prove narrower facts.
- A tested fix records its artifact identity and behavioral limits. Deterministic guards belong
  in tests/scripts; captures, disassembly and experiment narratives belong in local `reports/`.
