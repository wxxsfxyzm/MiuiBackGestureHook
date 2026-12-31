"""Run with Unicorn 2 and the NDK LLVM bin directory on PATH."""

from pathlib import Path
from struct import pack, unpack
from subprocess import check_output, run
from tempfile import TemporaryDirectory

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn import arm64_const as arm

POSE, SITE, EPOCH = 0x110000, 0x111000, 0x112000
START_EXIT, SPRING_EXIT = 0x10FE00, 0x10FF00
CALLER = 0x10CC00


def assemble():
    source = Path(__file__).resolve().parents[1] / "island_spring_hook.S"
    with TemporaryDirectory() as tmp:
        run(["aarch64-linux-android36-clang", "-c", source, "-o", "hook.o"],
            cwd=tmp, check=True)
        run(["ld.lld", "-Ttext=0x100000", "--entry=MiuiHomeHyosIslandStartHook",
             f"--defsym=g_island_pose={POSE}", f"--defsym=g_island_site={SITE}",
             f"--defsym=g_dart_state_owner_epoch={EPOCH}", "hook.o", "-o", "hook"],
            cwd=tmp, check=True)
        run(["llvm-objcopy", "-O", "binary", "-j", ".text", "hook", "code"],
            cwd=tmp, check=True)
        symbols = check_output(["llvm-nm", "hook"], cwd=tmp, text=True)
        entries = {line.split()[-1]: int(line.split()[0], 16)
                   for line in symbols.splitlines() if "MiuiHomeHyos" in line}
        return (Path(tmp) / "code").read_bytes(), entries


def exercise(code, entries, case):
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0x100000, 0x100000)
    u.mem_write(0x100000, code)

    def put(p, fmt, *values):
        u.mem_write(p, pack("<" + fmt, *values))

    def get(p, fmt):
        return unpack("<" + fmt, u.mem_read(p, len(fmt) * 8))

    null, pp, thread = 0x130001, 0x130000, 0x160000
    parent, fp, array, cache = 0x122000, 0x121000, 0x174001, 0x175001
    for reg, value in [(1, array), (22, null), (26, thread), (27, pp), (28, 0)]:
        u.reg_write(getattr(arm, f"UC_ARM64_REG_X{reg}"), value)
    u.reg_write(arm.UC_ARM64_REG_SP, 0x120000)
    home = case.startswith("home")
    put(SITE, "7Q", SPRING_EXIT, 0x2A630 if home else 0x2A628, 0x2E00, START_EXIT,
        CALLER, 0x4568, 0x2A628 if home else 0x2A630)
    put(EPOCH, "Q", 99)
    put(POSE, "IIQii4dQQ", 0, 1, 99, 10, 22, .45, .60, .80, .80, 0, 2**64 - 1)
    put(parent - 8, "Q", 0x171001)
    put(parent - 0x18, "Q", null + 48)
    put(parent - 0x30, "QQ", 0x171001, 0x173001)
    put(fp, "QQ", parent, CALLER)
    put(fp - 0x38, "QQ", 0x171001, 0x173001)
    put(0x171014, "II", 0x172001, null + 32)
    put(pp + 0x2A628, "Q", 0x172001)
    put(pp + 0x2A630, "Q", 0x172101)
    put(0x173020, "I", null)

    # Isolate statics, controller and one app holder.
    put(thread + 0x78, "Q", 0x180000)
    put(0x184568, "Q", cache)
    put(0x182E00, "Q", 0x181001)
    put(0x181024, "I", 0x182001)
    # isElement pairs with the animation type: true for ELEMENT, false for HOME.
    put(0x182024, "I", null + (48 if case in ("home", "element_mismatch") else 32))
    put(0x182008, "I", 0x182101)
    put(0x182110, "I", 0x183001)
    put(0x183000, "I", 92 << 12)
    put(0x18300C, "II", 2, 0x184001)
    put(0x184000, "I", 90 << 12)
    put(0x18400C, "II", 2, 0x185001)
    put(0x185008, "I", 0x186001)
    put(0x186008, "QQ", 10, 22)

    put(array - 1, "I", 90 << 12)
    put(array + 11, "I", 40)
    boxes = [0x190001 + i * 0x100 for i in range(4)]
    for slot, record, value in zip([19, 27, 35, 59], boxes, [200, 425, 400, 850]):
        put(array + slot, "I", record)
        put(record - 1, "I", 67 << 12)
        put(record + 15, "II", record + 96, record + 48)
        put(record + 47, "I4xd", 62 << 12, value)
        put(record + 103, "d", 32)
    put(cache + 7, "4d", 400, 850, 0, 0)

    def invoke(name, frame, end):
        u.reg_write(arm.UC_ARM64_REG_X29, frame)
        u.reg_write(arm.UC_ARM64_REG_NZCV, 0x90000000)
        for i in range(4):
            u.reg_write(arm.UC_ARM64_REG_Q0 + i, 2**80 + i)
        u.emu_start(entries[f"MiuiHomeHyosIsland{name}Hook"], end, count=600)
        assert u.reg_read(arm.UC_ARM64_REG_PC) == end
        assert u.reg_read(arm.UC_ARM64_REG_NZCV) == 0x90000000
        for i in range(4):
            assert u.reg_read(arm.UC_ARM64_REG_Q0 + i) == 2**80 + i

    invoke("Start", parent, START_EXIT)
    if case.endswith("mismatch"):
        assert get(POSE + 56, "Q") == (0,)  # never staged
        assert get(POSE, "Q") == (1 << 32,)  # unlocked and still Bound
        return
    assert get(POSE + 56, "Q") == (parent,)
    assert get(cache + 7, "dddd") == (400, 850, 0, 0)
    if case in ("interrupted", "warm", "busy_restart"):
        # Same stack address, same task and layer, no intervening broadcast.
        if case == "warm":
            put(parent - 0x18, "Q", null + 32)
        if case == "busy_restart":
            put(POSE, "I", 1)
        invoke("Start", parent, START_EXIT)
        put(POSE, "I", 0)
    elif case == "revoked":
        put(POSE + 4, "I", 0)
    elif case == "expired":
        put(POSE + 64, "Q", 0)
    elif case == "owner":
        put(EPOCH, "Q", 100)
    elif case == "task":
        put(0x186008, "Q", 11)
    elif case == "layer":
        put(0x186010, "Q", 23)
    elif case == "busy":
        put(POSE, "I", 1)
    elif case == "caller":
        put(fp + 8, "Q", CALLER + 4)
    elif case == "array":
        put(array + 11, "I", 38)
    elif case == "box":
        put(boxes[3] + 47, "I", 0)
    elif case == "geometry":
        put(boxes[1] + 55, "d", 420)
    elif case == "cache":
        put(cache + 7, "d", 399)
    before = u.mem_read(0x170000, 0x30000)
    invoke("Spring", fp, SPRING_EXIT)
    if case not in ("ok", "home"):
        assert u.mem_read(0x170000, 0x30000) == before, case
        return
    assert get(cache + 7, "dddd") == (320, 680, 170, 20)
    assert [get(r + 55, "d")[0] for r in boxes] == [180, 510, 320, 680]
    assert all(get(r + 103, "d") == (32,) for r in boxes)
    assert u.mem_read(0x171018, 4) == pack("<I", null + 48)
    assert u.mem_read(POSE + 4, 4) == pack("<I", 3)


if __name__ == "__main__":
    binary, symbols = assemble()
    for scenario in ("ok", "interrupted", "warm", "busy_restart", "revoked",
                     "expired", "owner", "task", "layer", "busy", "caller",
                     "array", "box", "geometry", "cache", "home",
                     "home_mismatch", "element_mismatch"):
        exercise(binary, symbols, scenario)
        print(scenario, "passed")
