"""Worst call chain per task against the task's stack (issue #91).

Used by ci_check.py; run alone on a built board it prints the chains:

    python scripts/stack_check.py <board> <build dir of that board>

Everything comes from the linked firmware, so ST's HAL and the C library
count too. Where something can't be followed (a function pointer nobody
listed, recursion, a stack pointer moved in an unknown way) it fails
instead of guessing low.
"""
import fnmatch
import os
import pathlib
import re
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# What a task switch saves on the task's own stack: the hardware's frame,
# 4 bytes of alignment, and what FreeRTOS's PendSV handler pushes. The FPU's
# registers are saved only for a task that has used it.
# port: (without FPU, with FPU)
CONTEXT = {
    "ARM_CM3": (32 + 4 + 32, 32 + 4 + 32),
    "ARM_CM7/r0p1": (32 + 4 + 36, 104 + 4 + 36 + 64),
}
# The top of the stack is rounded down to 8 bytes by xTaskCreate().
TOP_LOSS = 8
# Bytes that must be left. FreeRTOS's overflow check (method 2) takes a
# write to the last 16 as an overflow.
MIN_LEFT = 16

# Function pointers: caller -> what it can call. Patterns are allowed.
INDIRECT = {
    # rx.c's driver vtable: rx_start() calls init and poll, rx_task() the
    # wake hook, rx_poll() poll.
    "rx_start": ["sbus_init", "sbus_poll", "crsf_init", "crsf_poll"],
    "rx_task": ["board_sbus_uart_set_rx_task", "board_crsf_uart_set_rx_task"],
    "rx_poll": ["sbus_poll", "crsf_poll"],
    "shell_task": ["cmd_*", "diag_dispatch", "print_help", "usb_cdc_*", "stream_poll"],  # poll hook: `cfg stream` (#71)
    "shell_print": ["usb_cdc_*"],
    "gps_setup": ["shell_print"],  # `gps setup` prints through the CLI
    # `log` and `diag flash` print through the CLI (#127).
    "log_storage_command": ["shell_print"],
    "log_storage_diag": ["shell_print"],
    "print_no_chip": ["shell_print"],
    "cmd_list": ["shell_print"],
    "cmd_test": ["shell_print"],
    "verify": ["shell_print"],
    "cmd_read": ["shell_print"],
    # Binary download (#43): log_storage_read() streams to a sink; the
    # CLI's sink prints the framing and writes the raw bytes.
    "log_storage_read": ["read_begin", "read_data", "read_end"],
    "read_begin": ["shell_print"],
    "read_data": ["usb_cdc_write_queued"],
    "read_end": ["shell_print"],
    "blackbox_command": ["shell_print"],
    # The blackbox's tap on every IMU read (#43, imu_set_raw_listener()).
    "imu_task": ["imu_tap"],
    "_printf_common": ["__ssputs_r"],
    "_printf_i": ["__ssputs_r"],
    # No software timers are created in this firmware.
    "prvTimerTask": [],
    "prvProcessExpiredTimer": [],
    "prvReloadTimer": [],
    "USBD_RegisterClass": ["USBD_CDC_Get*"],
    # uxTaskGetSystemState() (`diag tasks`) walks each task list with a
    # writer callback.
    "prvForEachTaskInList": ["prvTaskStatusArrayWriter"],
}

# Addresses that lie in the firmware, but that no task calls through:
# interrupt callbacks, USB descriptors, and the C library's own tables.
# SVC_Handler and PendSV_Handler: with configASSERT on (#104),
# xPortStartScheduler() compares their addresses with the vector table
# (configCHECK_HANDLER_INSTALLATION); only the CPU calls them.
NOT_FROM_TASKS = ["UART_DMA*", "USBD_CDC_*", "cdc_*", "*_descriptor", "__ascii_*",
                  "prvTaskExitError", "SVC_Handler", "PendSV_Handler"]


def tool(name):
    core = pathlib.Path(os.environ.get("PLATFORMIO_CORE_DIR", pathlib.Path.home() / ".platformio"))
    return str(core / "packages/toolchain-gccarmnoneeabi/bin" / f"arm-none-eabi-{name}")


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True, encoding="utf-8",
                          errors="replace").stdout


class Function:
    def __init__(self, name):
        self.name, self.frame, self.calls, self.tails = name, 0, set(), set()
        self.indirect, self.unknown, self.fpu = False, None, False


SHRINK = re.compile(r"^(?:sub|subs|sub\.w|subw)\tsp, (?:sp, )?#(\d+)")
PREDEC = re.compile(r"^(?:str|strd|str\.w)\S*\t.*\[sp, #-(\d+)\]!")
GROW_OK = re.compile(r"^(?:add|adds|add\.w|addw)\tsp, (?:sp, )?#\d+|^(?:pop|vpop|ldmia|vldmia)|\[sp\], #\d+")
BRANCH = re.compile(r"^(b|bl|blx|b[a-z]{2})(?:\.[nw])?\t([0-9a-f]+) <")
CBZ = re.compile(r"^cbn?z\t\w+, ([0-9a-f]+) <")


def register_bytes(text):
    n = 0
    for part in text.split(","):
        ends = re.findall(r"([rsd])(\d+)", part)
        size = 8 if part.strip().startswith("d") else 4
        n += size * (int(ends[1][1]) - int(ends[0][1]) + 1 if "-" in part else 1)
    return n


def disassemble(elf):
    functions, current, address = {}, None, 0
    order, code = [], {}
    for line in run(tool("objdump"), "-d", "--no-show-raw-insn", str(elf)).splitlines():
        head = re.match(r"([0-9a-f]+) <(.+)>:$", line)
        if head:
            address = int(head[1], 16)
            current = functions[address] = Function(head[2])
            order.append(address)
            code[address] = []
        elif current and re.match(r"\s*[0-9a-f]+:\t", line):
            at, ins = line.split("\t", 1)
            ins = re.sub(r"\s*[;@].*$", "", ins.strip())
            if not ins.startswith((".word", ".short", ".byte")):
                code[address].append((int(at.strip(" :"), 16), ins))

    def owner(target):
        # A branch may go into the middle of another symbol (assembly).
        return max((a for a in order if a <= target), default=None)

    for i, start in enumerate(order):
        f = functions[start]
        for at, ins in code[start]:
            f.fpu |= ins.startswith("v")
            shrink, pre = SHRINK.match(ins), PREDEC.match(ins)
            if shrink or pre:
                f.frame += int((shrink or pre)[1])
            elif ins.startswith(("push", "vpush", "stmdb\tsp!", "stmdb.w\tsp!", "vstmdb\tsp!")):
                f.frame += register_bytes(re.search(r"\{(.*)\}", ins)[1])
            elif re.match(r"^\S+\tsp\b", ins) and not GROW_OK.search(ins) and not ins.startswith("cmp"):
                f.unknown = ins

            branch, cbz = BRANCH.match(ins), CBZ.match(ins)
            if branch or cbz:
                target = owner(int((branch or cbz)[2 if branch else 1], 16))
                if branch and branch[1] in ("bl", "blx"):
                    f.calls.add(target)
                elif target != start:
                    f.tails.add(target)
            elif re.match(r"^blx\t|^bx\t(?!lr)|^bx[a-z]{2}\t(?!lr)", ins):
                f.indirect = True
        # Assembly may run on into the next symbol. Padding at the end isn't
        # code (`movs r0, r0` is how two zero bytes disassemble).
        body = [ins for _, ins in code[start] if not re.match(r"nop|movs\tr0, r0$", ins)]
        if body and i + 1 < len(order):
            last = body[-1]
            ends = re.match(r"^(b|b\.n|b\.w|bx)\t|^(pop|ldmia).*pc\}|^ldr\S*\tpc|^udf", last)
            if not ends and not last.startswith(("bl\t", "blx\t")):
                f.tails.add(order[i + 1])
    return functions


def tasks(port_config, features, functions):
    """[(task function, stack bytes)], from the source, checked against the
    number of calls to xTaskCreate() in the firmware by check(). A stack is
    configMINIMAL_STACK_SIZE times a number or a macro: the board's own
    (board_features.h), else the source file's #define."""
    minimal = int(re.search(r"configMINIMAL_STACK_SIZE\s+(\d+)", port_config)[1])
    timer = int(re.search(r"configTIMER_TASK_STACK_DEPTH\s+(\d+)", port_config)[1])
    found = [("prvIdleTask", 4 * minimal), ("prvTimerTask", 4 * timer)]
    present = {f.name for f in functions.values()}
    for path in [*ROOT.glob("lib/**/*.c"), *ROOT.glob("src/**/*.c"), *ROOT.glob("boards/**/*.c")]:
        text = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(encoding="utf-8"), flags=re.S)
        for name, times in re.findall(
                r"xTaskCreate\(\s*(\w+)\s*,\s*\"[^\"]*\"\s*,\s*configMINIMAL_STACK_SIZE\s*(?:\*\s*(\w+))?\s*,", text):
            if name in present:
                if times and not times.isdigit():
                    times = (re.search(rf"#define\s+{times}\s+(\d+)", features)
                             or re.search(rf"#define\s+{times}\s+(\d+)", text))[1]
                found.append((name, 4 * minimal * int(times or 1)))
    return found


def address_taken(elf, functions):
    """Functions whose address lies in the firmware as data: the possible
    targets of function pointers. The vector table (interrupts) not counted.
    The relocations say which words are addresses (built with
    --emit-relocs): a plain number may look just like one."""
    relocated = {int(m[1], 16) for m in re.finditer(
        r"^([0-9a-f]{8})\s+[0-9a-f]{8}\s+R_ARM_(?:ABS32|TARGET1)\b", run(tool("readelf"), "-rW", str(elf)), re.M)}
    data = elf.read_bytes()
    shoff, = struct.unpack_from("<I", data, 32)
    entsize, count, names = struct.unpack_from("<HHH", data, 46)
    sections = [struct.unpack_from("<10I", data, shoff + i * entsize) for i in range(count)]
    strings = sections[names][4]
    taken = set()
    for s in sections:
        name = data[strings + s[0]:data.index(b"\0", strings + s[0])].decode()
        # PROGBITS and in memory. Other section types hold no pointers.
        if s[1] == 1 and s[2] & 2 and name != ".isr_vector":
            body = data[s[4]:s[4] + s[5]]
            for i, (word,) in enumerate(struct.iter_unpack("<I", body[:len(body) // 4 * 4])):
                if s[3] + 4 * i in relocated and word & 1 and word - 1 in functions:
                    taken.add(word - 1)
    return taken


class Checker:
    def __init__(self, elf, build_dir, board, port, config, features):
        self.functions = disassemble(elf)
        self.by_name = {}
        for a, f in self.functions.items():
            self.by_name.setdefault(f.name, []).append(a)
        self.board, self.port, self.failures, self.cache = board, port, [], {}
        self.taken = address_taken(elf, self.functions)
        self.tasks = tasks(config, features, self.functions)
        self.compiled = {}
        for su in build_dir.rglob("*.su"):
            for line in su.read_text(encoding="utf-8").splitlines():
                where, size, kind = line.split("\t")
                self.compiled.setdefault(where.rsplit(":", 1)[1], []).append((int(size), kind))

    def fail(self, text):
        if text not in self.failures:
            self.failures.append(text)

    def targets(self, f):
        if f.name not in INDIRECT:
            self.fail(f"{f.name} calls through a function pointer that isn't listed in INDIRECT")
            return []
        return [a for a in self.taken | {x for n in INDIRECT[f.name] for x in self.by_name.get(n, [])}
                if any(fnmatch.fnmatchcase(self.functions[a].name, p) for p in INDIRECT[f.name])]

    def depth(self, address, path=()):
        """(bytes, chain) from this function and down."""
        if address in self.cache:
            return self.cache[address]
        f = self.functions[address]
        if address in path:
            names = [self.functions[a].name for a in path[path.index(address):]]
            self.fail("recursion: " + " > ".join([*names, f.name]))
            return 0, ()
        if f.unknown:
            self.fail(f"{f.name}: can't follow the stack through `{f.unknown}`")
        below = set(f.calls)
        if f.indirect:
            below |= set(self.targets(f))
        # A compiled function has given its frame back before a tail call.
        # Assembly and the C library: assume that it hasn't.
        compiled = f.name in self.compiled
        best = (f.frame, (f.name,))
        for a in below | f.tails:
            size, chain = self.depth(a, path + (address,))
            size += 0 if compiled and a in f.tails and a not in below else f.frame
            if size > best[0]:
                best = (size, (f.name,) + chain)
        self.cache[address] = best
        return best

    def reachable(self, address, seen):
        if address not in seen:
            seen.add(address)
            f = self.functions[address]
            for a in f.calls | f.tails | (set(self.targets(f)) if f.indirect else set()):
                self.reachable(a, seen)
        return seen

    def check(self):
        listed = [p for ps in INDIRECT.values() for p in ps] + NOT_FROM_TASKS + [n for n, _ in self.tasks]
        # Every task's own address must be there, or the list is broken.
        for name, _ in self.tasks:
            if not self.taken & set(self.by_name.get(name, [])):
                self.fail(f"task {name}: address not found, is the build without --emit-relocs?")
        for a in self.taken:
            name = self.functions[a].name
            if not any(fnmatch.fnmatchcase(name, p) for p in listed):
                self.fail(f"{name}'s address is used, but it's listed neither in INDIRECT nor NOT_FROM_TASKS")

        # The disassembly must never show less than the compiler does.
        for address, f in self.functions.items():
            sizes = self.compiled.get(f.name)
            if sizes and len(sizes) == 1 and f.frame < sizes[0][0]:
                self.fail(f"{f.name}: {f.frame} bytes in the disassembly, {sizes[0][0]} from the compiler")

        created = self.by_name.get("xTaskCreate", [None])[0]
        listing = [a for a, f in self.functions.items() if created in f.calls | f.tails]
        if len(listing) != len(self.tasks):
            self.fail(f"{len(listing)} functions call xTaskCreate(), {len(self.tasks)} tasks found: "
                      + ", ".join(sorted(self.functions[a].name for a in listing)))

        rows = []
        for name, stack in self.tasks:
            if len(self.by_name.get(name, [])) != 1:
                self.fail(f"task {name}: {len(self.by_name.get(name, []))} functions with that name")
                continue
            size, chain = self.depth(self.by_name[name][0])
            fpu = any(self.functions[a].fpu for a in self.reachable(self.by_name[name][0], set()))
            left = stack - TOP_LOSS - CONTEXT[self.port][fpu] - size
            rows.append((left, name, stack, chain))
            if left < MIN_LEFT:
                self.fail(f"task {name}: {left} of {stack} bytes left, at least {MIN_LEFT} needed: "
                          + " > ".join(f"{n}" for n in chain))
        return sorted(rows)


def check(board, build_dir):
    ini = (ROOT / "platformio.ini").read_text(encoding="utf-8")
    board_dir = board.replace("_test", "")
    # A whole line: comments mention the sections too.
    section = re.split(rf"^\[env:{board_dir}\]$", ini, flags=re.M)[1]
    port = re.search(r"^custom_helm_freertos_port = (\S+)", section, re.M)[1]
    config = (ROOT / "boards" / board_dir / "FreeRTOSConfig.h").read_text(encoding="utf-8")
    features = (ROOT / "boards" / board_dir / "board_features.h").read_text(encoding="utf-8")
    c = Checker(build_dir / "firmware.elf", build_dir, board, port, config, features)
    return c.check(), c.failures, c


if __name__ == "__main__":
    result, problems, checker = check(sys.argv[1], pathlib.Path(sys.argv[2]))
    for left, name, stack, chain in result:
        print(f"{name}: {left} of {stack} left")
        for n in chain:
            print("   ", max(checker.functions[a].frame for a in checker.by_name[n]), n)
    print("\n".join(problems))
    sys.exit(1 if problems else 0)
