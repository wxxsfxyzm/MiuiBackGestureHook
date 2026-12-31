"""Run with Unicorn 2 and the NDK LLVM bin directory on PATH."""

from pathlib import Path
from struct import pack, unpack
from subprocess import check_output, run
from tempfile import TemporaryDirectory

from unicorn import Uc, UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM
from unicorn import arm64_const as arm

SOURCE = Path(__file__).resolve().parents[1] / "dart_state_hooks.S"
DATA, POSE = 0x140000, 0x148000
CALLER, RESUME, POP_RESUME = 0x150000, 0x150100, 0x150200
DETECT, FIND, PARAMS, SET_TO = 0x151000, 0x151100, 0x151200, 0x151300
NULL, POOL, THREAD, STATICS = 0x160001, 0x170000, 0x180000, 0x190000
OS_SP, DART_SP, DART_FP = 0x1A8000, 0x1B8000, 0x1B8800
DETECTOR, BLUR, PARAM_OBJ = 0x161001, 0x161101, 0x161201
HOME, APP, OPEN, CLOSE, MODE = 0x162001, 0x162101, 0x162201, 0x162301, 0x162401


def assemble():
    with TemporaryDirectory() as tmp:
        run(["aarch64-linux-android36-clang", "-c", SOURCE, "-o", "hook.o"], cwd=tmp, check=True)
        undefined = [line.split()[-1] for line in
                     check_output(["llvm-nm", "-u", "hook.o"], cwd=tmp, text=True).splitlines()]
        data = {name: DATA + 16 * i for i, name in enumerate(undefined)}
        data["g_island_pose"] = POSE
        run(["ld.lld", "-Ttext=0x100000", "--entry=MiuiHomeHyosReturnHomePreviewHook",
             *[f"--defsym={k}={v}" for k, v in data.items()], "hook.o", "-o", "hook"],
            cwd=tmp, check=True)
        run(["llvm-objcopy", "-O", "binary", "-j", ".text", "hook", "code"], cwd=tmp, check=True)
        entries = {line.split()[-1]: int(line.split()[0], 16) for line in
                   check_output(["llvm-nm", "hook"], cwd=tmp, text=True).splitlines()
                   if "MiuiHomeHyos" in line}
        return (Path(tmp) / "code").read_bytes(), data, entries


class Machine:
    def __init__(self, image):
        code, self.data, self.entries = image
        self.u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.u.mem_map(0x100000, 0x100000)
        self.u.mem_write(0x100000, code)
        self.u.reg_write(arm.UC_ARM64_REG_CPACR_EL1, 3 << 20)
        self.calls = []
        self.throw_in = None
        for reg, value in {22: NULL, 26: THREAD, 27: POOL, 28: 0, 15: DART_SP,
                           29: DART_FP, 30: CALLER}.items():
            self.x(reg, value)
        self.u.reg_write(arm.UC_ARM64_REG_SP, OS_SP)
        self.u.mem_write(THREAD + 0x78, pack("<Q", STATICS))
        self.u.mem_write(POOL + 0x40, pack("<Q", 0x163001))  # uninitialized sentinel
        for slot, value in {0x100: DETECTOR, 0x108: 0x164001, 0x110: BLUR, 0x118: 0x165001}.items():
            self.u.mem_write(STATICS + slot, pack("<Q", value))
        for offset, value in {0x200: HOME, 0x208: APP, 0x210: OPEN, 0x218: CLOSE,
                              0x220: 0x166001, 0x228: MODE}.items():
            self.u.mem_write(POOL + offset, pack("<Q", value))
        for name, value in {"detector_slot": 0x100, "getx_slot": 0x108, "blur_ctrl_slot": 0x110,
                            "mgr_slot": 0x118, "home_scene_off": 0x200, "app_scene_off": 0x208,
                            "open_signal_off": 0x210, "close_signal_off": 0x218,
                            "arg_desc_off": 0x220, "getx_key_off": 0x220, "getx_arg_off": 0x220,
                            "blur_ctrl_key_off": 0x220, "blur_mode_recents_off": 0x228,
                            "pop_stale_frame_size": 0x30}.items():
            self.put("g_rhp_" + name, "I", value)
        for name, value in {"detect_fn": DETECT, "getx_find_fn": FIND, "resume_addr": RESUME,
                            "blur_app_params_fn": PARAMS, "blur_set_to_fn": SET_TO,
                            "pop_stale_resume_addr": POP_RESUME}.items():
            self.put("g_rhp_" + name, "Q", value)
        self.u.hook_add(UC_HOOK_CODE, self.dart_call, begin=DETECT, end=SET_TO + 4)

    def x(self, reg, value=None):
        name = getattr(arm, f"UC_ARM64_REG_X{reg}")
        return self.u.reg_read(name) if value is None else self.u.reg_write(name, value)

    def put(self, name, fmt, value):
        self.u.mem_write(self.data[name], pack("<" + fmt, value))

    def get(self, name):
        return unpack("<I", self.u.mem_read(self.data[name], 4))[0]

    def dart_call(self, _u, pc, _size, _user):
        # Dart owns x15; the OS stack must already be released, and each slot
        # between the Dart SP and this frame must be a Smi or tagged pointer.
        assert self.u.reg_read(arm.UC_ARM64_REG_SP) == OS_SP
        assert self.get("g_return_home_preview_active_count") == 0
        sp, fp = self.x(15), self.x(29)
        assert sp < fp == DART_SP - 0x10 and (fp - sp) % 16 == 0
        for slot in range(sp, fp, 8):
            value = unpack("<Q", self.u.mem_read(slot, 8))[0]
            assert value in (2, 4) or value & 1, hex(value)
        self.calls.append((pc, *[self.x(i) for i in (1, 2, 3, 5)]))
        if pc == self.throw_in:
            self.u.emu_stop()
            return
        result = {PARAMS: PARAM_OBJ, FIND: DETECTOR}.get(pc, NULL)
        for reg in range(1, 15):  # caller-saved
            self.x(reg, 0xDEAD0000 + reg * 2)
        self.x(16, 0xDEAD), self.x(17, 0xDEAD), self.x(0, result)
        self.u.reg_write(arm.UC_ARM64_REG_PC, self.x(30))

    def run(self, name, *ends):
        stops = []

        def stop(_u, pc, _size, _user):
            if pc in ends:
                stops.append(pc)
                self.u.emu_stop()
        self.u.hook_add(UC_HOOK_CODE, stop, begin=CALLER, end=POP_RESUME + 4)
        self.u.emu_start(self.entries[name], 0, count=5000)
        return stops[0] if stops else None


def preview(image, command, wakeups=1, retiring=0, blur=True, throw_in=None):
    m = Machine(image)
    m.throw_in = throw_in
    m.put("g_return_home_preview_pending_cmd", "I", command)
    m.put("g_return_home_preview_synthetic_wakeups", "I", wakeups)
    m.put("g_return_home_preview_retiring", "I", retiring)
    if not blur:
        m.put("g_rhp_blur_set_to_fn", "Q", 0)
    end = m.run("MiuiHomeHyosReturnHomePreviewHook", CALLER, RESUME)
    assert m.get("g_return_home_preview_active_count") == 0
    if throw_in is None:
        assert m.u.reg_read(arm.UC_ARM64_REG_SP) == OS_SP
    return m, end


def returned(m, end):
    return end == CALLER and m.x(0) == NULL and m.x(15) == DART_SP and m.x(29) == DART_FP


def pop(image, **state):
    m = Machine(image)
    m.x(4, 0x167001)
    m.put("g_return_home_preview_retiring", "I", state.get("retiring", 0))
    m.put("g_return_home_preview_guard_until_cntvct", "Q", state.get("guard", 0))
    m.u.mem_write(POSE + 4, pack("<I", state.get("phase", 0)))
    m.u.mem_write(POSE + 64, pack("<Q", state.get("deadline", 0)))
    m.u.reg_write(arm.UC_ARM64_REG_NZCV, 0x90000000)
    end = m.run("MiuiHomeHyosPopStaleAppRouteHook", CALLER, POP_RESUME)
    assert m.u.reg_read(arm.UC_ARM64_REG_NZCV) == 0x90000000
    assert m.u.reg_read(arm.UC_ARM64_REG_SP) == OS_SP
    if end == CALLER:
        assert m.x(0) == NULL + 0x30 and m.x(15) == DART_SP
        return True
    assert end == POP_RESUME and m.x(15) == DART_SP - 0x40
    return False


if __name__ == "__main__":
    built = assemble()
    m, end = preview(built, 1)
    assert returned(m, end) and [c[0] for c in m.calls] == [PARAMS, SET_TO, DETECT]
    assert m.calls[1][1:] == (BLUR, MODE, PARAM_OBJ, NULL + 0x20)
    assert m.calls[2][1:] == (DETECTOR, HOME, OPEN, APP)
    m, end = preview(built, 1, blur=False)
    assert returned(m, end) and [c[0] for c in m.calls] == [DETECT] and m.calls[0][3] == OPEN
    m, end = preview(built, 2)
    assert returned(m, end) and m.calls == [(DETECT, DETECTOR, HOME, CLOSE, APP)]
    print("commands passed")

    for callee in (PARAMS, SET_TO, DETECT):
        m, _ = preview(built, 1, throw_in=callee)
        assert m.calls[-1][0] == callee
    print("exceptions leave no active count")

    m, end = preview(built, 0, wakeups=1)
    assert end == CALLER and not m.calls and m.get("g_return_home_preview_synthetic_wakeups") == 0
    for arguments in ({"wakeups": 0}, {"wakeups": 0, "retiring": 1}):
        m, end = preview(built, 0, **arguments)
        assert end == RESUME and not m.calls and m.x(0) == 0x165001 and m.x(29) == DART_SP - 0x10
    print("passthrough passed")

    far = 2**64 - 1
    assert not pop(built) and pop(built, guard=far) and not pop(built, guard=far, retiring=1)
    assert pop(built, phase=1, deadline=far) and pop(built, phase=2, deadline=far)
    assert not pop(built, phase=1) and not pop(built, phase=2)
    assert not pop(built, phase=0, deadline=far) and not pop(built, phase=3, deadline=far)
    print("route guard passed")
