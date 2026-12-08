import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
from zipfile import ZipFile

from safe_lsposed_native_deploy import (
    ApkIdentity,
    CommandResult,
    Deployer,
    LauncherProcess,
    LogSnapshot,
    MIUI_HOME,
    NATIVE_LAUNCHER_LIST,
    POCO_HOME,
    parse_args,
    read_native_launchers,
)


class RecordingDeployer(Deployer):
    def __init__(self):
        self.commands = []

    def invoke_adb(self, arguments, *, allow_failure=False):
        self.commands.append(list(arguments))
        return CommandResult(0, ("Success",), "Success")


class PackageInstallationTest(unittest.TestCase):
    def test_debug_backup_remains_installable_with_rollback_and_downgrade_flags(self):
        for rollback in (False, True):
            for downgrade in (False, True):
                with self.subTest(rollback=rollback, downgrade=downgrade):
                    deployer = RecordingDeployer()
                    apk = Path("test-only-backup.apk")
                    deployer.install_apk(
                        apk,
                        enable_rollback=rollback,
                        allow_downgrade=downgrade,
                        allow_failure=downgrade,
                    )
                    command, = deployer.commands
                    self.assertEqual(command[0], "install")
                    self.assertEqual(command.count("-t"), 1)
                    self.assertIn("-r", command)
                    self.assertEqual("-d" in command, downgrade)
                    self.assertEqual("--enable-rollback" in command, rollback)
                    if rollback:
                        index = command.index("--enable-rollback")
                        self.assertEqual(command[index + 1], "2")
                    self.assertEqual(command[-1], str(apk))


class LauncherSelectionTest(unittest.TestCase):
    def test_home_and_enabled_packages_choose_the_same_owner_as_runtime(self):
        for home, enabled, expected in (
            (POCO_HOME, (MIUI_HOME, POCO_HOME), POCO_HOME),
            ("third.party", (POCO_HOME,), POCO_HOME),
            ("third.party", (MIUI_HOME, POCO_HOME), MIUI_HOME),
            (POCO_HOME, (MIUI_HOME,), MIUI_HOME),
            (None, (POCO_HOME,), POCO_HOME),
        ):
            with self.subTest(home=home, enabled=enabled):
                deployer = RecordingDeployer()
                component = f"{home}/.Home" if home else "No activity found"
                with patch.object(deployer, "invoke_adb", side_effect=[
                    CommandResult(0, (component,), component),
                    CommandResult(0, tuple(f"package:{name}" for name in enabled), ""),
                ]):
                    self.assertEqual(deployer.resolve_launcher_package(), expected)

    def test_no_enabled_launcher_rejects_deployment(self):
        deployer = RecordingDeployer()
        with patch.object(deployer, "invoke_adb", side_effect=[
            CommandResult(0, ("No activity found",), "No activity found"),
            CommandResult(0, (), ""),
        ]):
            with self.assertRaisesRegex(RuntimeError, "No enabled"):
                deployer.resolve_launcher_package()

    def test_process_lookup_uses_only_the_selected_package(self):
        deployer = RecordingDeployer()
        with patch.object(deployer, "invoke_root", return_value=CommandResult(0, ("123:45",), "")) as root:
            self.assertEqual(deployer.get_launcher_processes(POCO_HOME), [LauncherProcess(123, 45)])
        command, = root.call_args.args
        self.assertIn(f"pkg={POCO_HOME}", command)
        self.assertNotIn("resolve-activity", command)


class RollbackTest(unittest.TestCase):
    def test_rollback_uses_verified_backup_capabilities_and_keeps_mapping_checks(self):
        for declared_poco in (False, True):
            with self.subTest(declared_poco=declared_poco), TemporaryDirectory() as directory:
                backup = Path(directory) / "backup.apk"
                with ZipFile(backup, "w") as archive:
                    if declared_poco:
                        archive.writestr(NATIVE_LAUNCHER_LIST, f"{MIUI_HOME}\n{POCO_HOME}\n")
                expected = {MIUI_HOME, POCO_HOME} if declared_poco else {MIUI_HOME}
                self.assertEqual(read_native_launchers(backup), expected)

                deployer = RecordingDeployer()
                restored = ApkIdentity("/restored/base.apk", "original", "dev:inode:size", 7)
                deployer.get_installed_apk_path = lambda: restored.path
                deployer.get_remote_apk_identity = lambda _: restored
                deployer.get_latest_tombstone = lambda: "unchanged"
                deployer.get_exact_spawner_pid = lambda: 41
                deployer.stop_exact_spawner = lambda _: 42
                with (
                    patch.object(deployer, "get_launcher_processes", return_value=[LauncherProcess(10, 41)]) as processes,
                    patch.object(deployer, "start_and_wait_launcher", return_value=LauncherProcess(11, 42)) as start,
                    patch.object(deployer, "wait_native_ready_status") as native_status,
                    patch.object(deployer, "assert_launcher_still_active") as verify_identity,
                ):
                    result = deployer.invoke_rollback(backup, "original", POCO_HOME, expected)
                    self.assertIn("rollback=restored", result)
                    processes.assert_called_once_with(POCO_HOME)
                    start.assert_called_once_with(POCO_HOME, 42, [10], restored)
                    verify_identity.assert_called_once_with(POCO_HOME, LauncherProcess(11, 42), restored)
                    if declared_poco:
                        native_status.assert_called_once_with(11, POCO_HOME)
                    else:
                        native_status.assert_not_called()
                        self.assertIn("native_status=not-declared-by-restored-apk", result)
                    start.side_effect = RuntimeError("APK mapping missing")
                    result = deployer.invoke_rollback(backup, "original", POCO_HOME, expected)
                    self.assertIn("rollback=apk-restored,activation=unverified", result)


class LauncherVerificationTest(unittest.TestCase):
    def test_restart_during_a_ready_reply_rejects_the_original_pid(self):
        deployer = RecordingDeployer()
        deployer.assert_no_foreign_native_owner = lambda: None
        deployer.resolve_launcher_package = lambda: POCO_HOME
        deployer.get_exact_spawner_pid = lambda: 42
        identity = ApkIdentity("/active/base.apk", "current", "dev:inode:size", 7)
        deployer.get_installed_apk_path = lambda: identity.path
        deployer.get_remote_apk_identity = lambda _: identity
        with (
            patch.object(deployer, "get_launcher_processes", side_effect=[
                [LauncherProcess(10, 42)], [LauncherProcess(11, 42)],
            ]),
            patch.object(deployer, "assert_launcher_maps_current_apk") as check_mapping,
            patch.object(deployer, "wait_native_ready_status", return_value="ready") as readiness,
            patch.object(deployer, "emit") as emit,
        ):
            with self.assertRaisesRegex(RuntimeError, "changed during runtime verification"):
                deployer.verify()
            check_mapping.assert_called_once_with(10, identity)
            readiness.assert_called_once_with(10, POCO_HOME)
            emit.assert_not_called()


class HotReloadTest(unittest.TestCase):
    @patch("safe_lsposed_native_deploy.time.sleep")
    def test_strict_install_rejects_deferred_reload_without_reinstalling(self, sleep):
        deployer = RecordingDeployer()
        deployer.get_systemui_pid = lambda: 42
        deployer.read_lsposed_log_delta = lambda _: "Deferred hot reload until recents bar cleanup completes"
        with self.assertRaisesRegex(RuntimeError, "No fresh SystemUI API-102"):
            deployer.wait_api102_hot_reload(42, LogSnapshot())
        self.assertEqual(deployer.commands, [])

    def test_completed_reload_never_needs_another_install(self):
        deployer = RecordingDeployer()
        deployer.get_systemui_pid = lambda: 42
        deployer.read_lsposed_log_delta = lambda _: "Hot reloaded, build=test, process=com.android.systemui"
        self.assertIn("Hot reloaded", deployer.wait_api102_hot_reload(42, LogSnapshot()))
        self.assertEqual(deployer.commands, [])

    def test_strict_deploy_flag_is_explicit(self):
        args = parse_args(["--serial", "test", "--no-hot-reload-retry"])
        self.assertTrue(args.no_hot_reload_retry)
        self.assertFalse(parse_args(["--serial", "test"]).no_hot_reload_retry)


class StatusDeployer(RecordingDeployer):
    def __init__(self, replies):
        super().__init__()
        self.replies = replies
        self.probes = 0

    def invoke_adb(self, arguments, *, allow_failure=False):
        self.commands.append(list(arguments))
        if arguments[:3] == ["shell", "am", "start"]:
            self.probes += 1
            return CommandResult(0, ("Status: ok",), "Status: ok")
        return CommandResult(0, (), "")

    def get_lsposed_log_snapshot(self):
        return self.probes

    def read_lsposed_log_delta(self, snapshot):
        return self.replies[min(self.probes - 1, len(self.replies) - 1)]


class NativeStatusProbeTest(unittest.TestCase):
    @staticmethod
    def reply(ready, native=True):
        return (
            "Published module runtime status reply, "
            f"nativeResponse={str(native).lower()}, statusReady={str(ready).lower()}"
        )

    @patch("safe_lsposed_native_deploy.time.sleep")
    def test_initializing_launcher_can_become_ready_on_a_later_fresh_probe(self, sleep):
        deployer = StatusDeployer([self.reply(False), self.reply(False), self.reply(True)])
        result = deployer.wait_native_ready_status(123, MIUI_HOME)
        self.assertIn("authenticated_native_status=ready", result)
        self.assertEqual(deployer.probes, 3)
        self.assertEqual(sleep.call_count, 41)
        self.assertEqual(deployer.commands[-1][:3], ["shell", "am", "force-stop"])

    @patch("safe_lsposed_native_deploy.time.sleep")
    def test_not_ready_still_fails_after_the_existing_bounded_windows(self, sleep):
        deployer = StatusDeployer([self.reply(False)])
        with self.assertRaisesRegex(RuntimeError, "3 bounded probes") as failure:
            deployer.wait_native_ready_status(123, MIUI_HOME)
        self.assertIn("statusReady=false", str(failure.exception))
        self.assertEqual(deployer.probes, 3)
        self.assertEqual(sleep.call_count, 60)
        self.assertEqual(deployer.commands[-1][:3], ["shell", "am", "force-stop"])

    @patch("safe_lsposed_native_deploy.time.sleep")
    def test_systemui_only_reply_cannot_prove_native_readiness(self, sleep):
        deployer = StatusDeployer([self.reply(True, native=False)])
        with self.assertRaisesRegex(RuntimeError, "3 bounded probes"):
            deployer.wait_native_ready_status(123, MIUI_HOME)
        self.assertEqual(deployer.probes, 3)
        self.assertEqual(sleep.call_count, 60)

    @patch("safe_lsposed_native_deploy.time.sleep")
    def test_poco_requires_a_status_reply_for_its_authenticated_package(self, sleep):
        reply = self.reply(True)
        deployer = StatusDeployer([
            reply,
            reply + f", launcherPackage={MIUI_HOME}",
            reply + f", launcherPackage={POCO_HOME}",
        ])
        result = deployer.wait_native_ready_status(123, POCO_HOME)
        self.assertIn(f"launcherPackage={POCO_HOME}", result)
        self.assertEqual(deployer.probes, 3)


if __name__ == "__main__":
    unittest.main()
