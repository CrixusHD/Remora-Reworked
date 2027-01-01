#!/usr/bin/env python3
"""Übersetzt und startet alle PC-Tests. Beschreibung: docs/howto/testen.md

    python tests/run.py [Test ...] [--linuxcnc ORDNER] [--config DATEI]
"""
import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TESTS = ROOT / "tests"
SOURCE = ROOT / "Remora-RT1052-cpp" / "source"
COMPONENTS = ROOT / "LinuxCNC" / "components"
BENCH = ROOT / "debugging-tool"
# Im öffentlichen Repo (tools/export_oeffentlich.py) fehlen configs/, debugging-tool/ und tests/linuxcnc_board/, die Tests dazu entfallen dort.
# Am CLAUDE.md erkannt und nicht an den Ordnern selbst: Fehlt hier einer davon, muss das auffallen
PRIVATE_REPO = (ROOT / "CLAUDE.md").is_file()
WINDOWS = os.name == "nt"
BUILD = ROOT / "build" / "tests"
OUT = BUILD  # main() legt je Lauf einen eigenen Ordner an, damit parallele Läufe sich nicht überschreiben
EXE = ".exe" if WINDOWS else ""

# (Name, Befund). Mit Befund: der Test zeigt einen bekannten, noch nicht behobenen Fehler. Nach der Korrektur meldet
# run.py "UNERWARTET GRÜN", dann hier None eintragen.
FIRMWARE_TESTS = [
    ("test_dmastepgen", None),
    ("test_spindel", None),
    ("test_a1_schrittverlust", None),
    ("test_a1_pause", None),
    ("test_a3_frequenz", None),
    ("test_a4_richtungszeiten", None),
    ("test_stepgen", None),
    ("test_comms", None),
    ("test_watchdog", None),
    ("test_b2_langes_zeitlimit", None),
    ("test_upload", None),
    ("test_pakete", None),
    ("test_link", None),
    ("test_flash", None),
    ("test_config", None),
    ("test_digitalpin", None),
    ("test_neustart", None),
    ("test_assert", None),
    ("test_nvmpg", None),
    ("test_meldungen", None),
]
HAL_TESTS = [
    ("gruen", None),
    ("verbinden", None),
    ("position", None),
    ("C-1", None),
    ("C-6", None),
    ("C-7", None),
    ("C-8", None),
    ("C-15", None),
    ("C-16", None),
    ("C-22", None),
    ("C-23", None),
    ("C-23b", None),
    ("P2-1", None),
    ("nvmpg_tasten", None),
    ("nvmpg_laden", None),
]
# echte HAL-Komponente gegen echte Firmware; "gemeinsam" auf der Befehlszeile meint alle
JOINT_TESTS = ["gemeinsam_" + case for case in ("fahrt", "neustart", "abbruch", "enable", "pakete", "gesperrt", "version", "dauerlauf")]

FIRMWARE_SOURCES = [
    "modules/module.cpp",
    "modules/DMAstepgen/DMAstepgen.cpp",
    "modules/stepgen/stepgen.cpp",
    "modules/comms/RemoraComms.cpp",
    "modules/comms/udpPacket.cpp",
    "drivers/pin/pin.cpp",
    "interrupt/interrupt.cpp",
    "thread/pruThread.cpp",
    "thread/timer.cpp",
    "thread/timerInterrupt.cpp",
    "thread/dma.cpp",
    "modules/digitalPin/digitalPin.cpp",
    "safety/watchdog.cpp",
]
FAKE_SOURCES = ["fakes/mcu/fake_mcu.cpp", "fakes/mcu/firmware_globals.cpp", "fakes/dma_player.cpp"]

# Tests, die weitere Quellen der Firmware per #include einbinden: zusätzliche Ordner und Schalter
LWIP = ROOT / "Remora-RT1052-cpp" / "lwip"
LWIP_FLAGS = ["-isystem", LWIP / "src" / "include", "-isystem", LWIP / "port"]
EXTRA_FLAGS = {
    "test_upload": ["-I", TESTS / "fakes" / "board", *LWIP_FLAGS],
    "test_link": ["-I", TESTS / "fakes" / "board", *LWIP_FLAGS],
    "test_flash": ["-I", TESTS / "fakes" / "flash", "-Wno-int-to-pointer-cast"],
    "test_assert": ["-I", TESTS / "fakes" / "board", *LWIP_FLAGS, "-I", LWIP.parent],
    "test_meldungen": ["-I", TESTS / "fakes" / "board", *LWIP_FLAGS],
}
# outputs/inputs liegen im gepackten Paket nicht auf 4 Byte, DigitalPin greift per Zeiger zu. Der Cortex-M7 darf das.
UNALIGNED = [] if WINDOWS else ["-fno-sanitize=alignment"]
EXTRA_FLAGS["test_upload"] += UNALIGNED

OK, FAIL, KNOWN, FIXED, SKIP = "OK", "FEHLER", "erwarteter Fehler", "UNERWARTET GRÜN", "ÜBERSPRUNGEN"
KNOWN_BUG_EXIT = 42  # EXIT_ERWARTETER_FEHLER in check.h


class BuildError(Exception):
    pass


def call(command, timeout=300):
    """Exit-Code und Ausgabe (stdout, stderr); Abbruch bei Zeitüberschreitung zählt als Fehler."""
    try:
        p = subprocess.run([str(c) for c in command], capture_output=True, timeout=timeout, stdin=subprocess.DEVNULL)
    except subprocess.TimeoutExpired:
        return -1, "", f"Abbruch nach {timeout} s"
    except OSError as e:
        return -1, "", str(e)
    return p.returncode, p.stdout.decode("utf-8", "replace"), p.stderr.decode("utf-8", "replace")


def build(command):
    code, out, err = call(command)
    if code != 0:
        raise BuildError((out + err).strip()[-3000:])
    return err.strip()


def judge(known, code, err):
    """Erwartet ist nur genau der Befund. Absturz, CHECK-Fehler oder ein anderer Befund bleiben Fehler."""
    if known is None:
        return OK if code == 0 else FAIL
    if code == 0:
        return FIXED
    return KNOWN if code == KNOWN_BUG_EXIT and f"BEFUND {known}" in err.splitlines() else FAIL


# ---------------------------------------------------------------- Firmware
CXX = ["g++", "-std=c++17", "-O1", "-g", "-I", TESTS / "fakes" / "mcu", "-I", TESTS]
if not WINDOWS:  # das MinGW aus CLion bringt die Bibliotheken dafür nicht mit
    CXX += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    os.environ["ASAN_OPTIONS"] = "detect_leaks=0"  # Threads und Module leben in der Firmware bis zum Ausschalten


def source_flags(name, sanitized):
    """Schalter für eine Quelle der Firmware; sanitized: mit Speicher- und UB-Prüfung."""
    if name == "thread/dma.cpp":  # vergleicht Adressen als uint32_t; am PC sind Zeiger 64 Bit breit, verglichen wird die untere Hälfte
        return ["-fpermissive"]
    if sanitized and name == "modules/digitalPin/digitalPin.cpp":  # siehe UNALIGNED
        return ["-fno-sanitize=alignment"]
    return []


def compile_firmware():
    """Firmware und Attrappen einmal übersetzen, jeder Test bindet alles ein."""
    jobs = [(SOURCE / name, ["-w", "-I", SOURCE, *source_flags(name, not WINDOWS)]) for name in FIRMWARE_SOURCES]
    jobs += [(TESTS / name, ["-Wall", "-isystem", SOURCE]) for name in FAKE_SOURCES]

    def one(job):
        source, flags = job
        target = OUT / (source.stem + ".o")
        build([*CXX, *flags, "-c", source, "-o", target])
        return target

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        return list(pool.map(one, jobs))


def firmware_test(name, known, objects):
    exe = OUT / (name + EXE)
    warnings = build([*CXX, "-Wall", *EXTRA_FLAGS.get(name, []), "-isystem", SOURCE, TESTS / (name + ".cpp"), *objects, "-o", exe])
    code, out, err = call([exe])
    text = warnings + ("\n" if warnings else "") + err.rstrip()
    if code not in (0, 1, KNOWN_BUG_EXIT):
        text += f"\n  abgestürzt oder abgebrochen, Exit-Code {code}\n" + out[-500:]
    return judge(known, code, err), text


def config_check(path):
    """Eigene Konfiguration mit der Prüfung des Boards (test_config mit Dateiname). Exit-Code und Text."""
    copy = OUT / "config.json"  # fopen() kommt unter Windows nicht mit jedem Pfad zurecht
    shutil.copyfile(path, copy)
    code, out, err = call([OUT / ("test_config" + EXE), copy])
    found = re.search(r"^GRUND (\d+) MODUL (\d+)\r?$", err, re.M)
    if code == 0 and found:
        return OK, f"  {path}"
    if not found:
        return FAIL, f"  {path}: abgebrochen, Exit-Code {code}\n{err}"
    reason, number = found.groups()
    # derselbe Klartext wie in LinuxCNC
    texts = dict(re.findall(r'case (\d+):\s*return "(.*)";', (COMPONENTS / "Remora-eth" / "remora-eth-3.0.c").read_text(encoding="utf-8")
                            .split("static const char *lock_text(uint8_t reason)\n")[1].split("default:")[0]))
    details = [line for line in out.splitlines() if re.match(r"Error - |!! |Config deserialisation - (?!Deserialization succeeded)", line)]
    return FAIL, "\n".join([f"  {path}: das Board würde sperren", f"  Grund {reason}: {texts.get(reason, 'unbekannt')}",
                            f"  Modul {number} (Eintrag in \"Modules\", ab 1 gezählt)" if number != "0" else "  Modul 0: kein einzelnes Modul",
                            *("    " + line for line in details)])


# ---------------------------------------------------------------- Uhr
def clock_test():
    """B-1: Uhr und lwIP-Timer übersetzen und laufen lassen, dazu die Stellen, die nur im Quelltext prüfbar sind."""
    exe = OUT / ("test_b1_uhr" + EXE)
    build([*CXX, "-Wall", "-I", TESTS / "fakes" / "lwip", *LWIP_FLAGS, "-isystem", SOURCE,
           TESTS / "test_b1_uhr.cpp", TESTS / "fakes" / "mcu" / "fake_mcu.cpp", "-o", exe])
    code, _, err = call([exe])
    errors = [] if code == 0 else [err.rstrip() or f"  FEHLER Exit-Code {code}"]

    text = re.sub(r"//.*", "", (SOURCE / "remora-rt1052.cpp").read_text(encoding="utf-8"))
    main_body = text[text.index("int main(void)"):]
    # nach den Takten (SystemCoreClock), vor lwIP und vor allem, was sys_now() benutzt
    order = [main_body.find(call_) for call_ in ("BOARD_InitBootClocks();", "time_init();", "initEthernet();", "sys_now()")]
    if -1 in order or order != sorted(order):
        errors.append(f"  FEHLER main(): time_init() fehlt oder steht an der falschen Stelle {order}")
    if not re.search(r"void SysTick_Handler\(void\)\s*\{\s*time_isr\(\);\s*\}", text):
        errors.append("  FEHLER SysTick_Handler() ruft time_isr() nicht auf")

    # Upload-Skripte: länger als das Löschen im Board (2 x 0,4 s), alle 3 Versuche von tftpy vor dem Zeitlimit des Boards.
    # Nach dem letzten ACK wartet das Board länger als ein Versuch, sonst trifft die Wiederholung den Neustart (D-9)
    limit = int(re.search(r"CONFIG_UPLOAD_TIMEOUT_MS\s+(\d+)U", text).group(1)) / 1000
    wait = re.search(r"#define TFTP_LAST_ACK_WAIT_MS\s+(\d+)U", (SOURCE / "tftpserver.cpp").read_text(encoding="utf-8"))
    wait = int(wait.group(1)) / 1000 if wait else 0
    scripts = [*sorted((ROOT / "LinuxCNC").glob("*/upload_config.py")), *([ROOT / "configs" / "upload_config.py"] if PRIVATE_REPO else [])]
    for script in scripts:
        found = re.findall(r"client\.upload\(.*timeout=(\d+)\)", script.read_text(encoding="utf-8"))
        if len(found) != 1 or not 0.8 < int(found[0]) < min(limit / 3, wait):
            errors.append(f"  FEHLER {script.relative_to(ROOT)}: timeout {found}, Zeitlimit des Boards {limit:.0f} s, nach dem letzten ACK {wait} s")
    expected = 3 + PRIVATE_REPO
    if len(scripts) != expected:
        errors.append(f"  FEHLER {len(scripts)} Upload-Skripte statt {expected}")
    return (FAIL if errors else OK), "\n".join(errors)


# ---------------------------------------------------------------- Beispiele für LinuxCNC
MAX_JSON = 7677  # rt1052.cpp checkJson(): zwei Flash-Sektoren ohne 512 Byte Metadaten und ohne 3 Byte Auffüllung


def ini_sections(path):
    """Abschnitt -> Schlüssel -> Liste der Werte (HALFILE steht mehrfach)."""
    sections, current = {}, None
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line.startswith("["):
            current = sections.setdefault(line[1:line.index("]")], {})
        elif "=" in line and not line.startswith(("#", ";")) and current is not None:
            key, value = (part.strip() for part in line.split("=", 1))
            current.setdefault(key, []).append(value)
    return sections


def examples_test():
    """Beispiele unter LinuxCNC/: Upload-Größe, Schrittzeiten und ob INI, HAL und JSON zueinander passen (A-2, B-4, C-3, C-9, C-12, C-18)."""
    errors = []

    def check(ok, where, text):
        if not ok:
            errors.append(f"  FEHLER {where}: {text}")

    folder = ROOT / "LinuxCNC"
    configs = {}
    loaded = (TESTS / "test_config.cpp").read_text(encoding="utf-8")  # dort lädt sie die Firmware
    for path in sorted(folder.rglob("*-rt1052*.txt")):
        name = path.relative_to(folder).as_posix()
        check(f'root + "{name}"' in loaded, name, "fehlt in test_config.cpp, files()")
        try:
            configs[path] = json.loads(path.read_text(encoding="utf-8"))
        except ValueError as e:
            return FAIL, f"  FEHLER {name}: kein gültiges JSON, {e}"
        if not isinstance(configs[path], dict) or not configs[path].get("Modules"):
            return FAIL, f"  FEHLER {name}: ohne Module"
    for path, config in configs.items():
        name = path.relative_to(folder).as_posix()
        size = len(path.read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"))  # auch mit Windows-Zeilenenden
        check(size <= MAX_JSON, name, f"{size} Byte, der Upload nimmt höchstens {MAX_JSON}")
        for module in config["Modules"]:
            if module["Type"] == "DMAstepgen":
                times = tuple(module.get(key) for key in ("Step Length", "Step Space", "Dir Setup", "Dir Hold"))
                check(times == (5, 5, 10, 10), name, f"Achse {module['Joint Number']}: Schrittzeiten {times}")

    def wheel(config):
        """Datenbits von WHA/WHB, wenn die Datei das Handrad NVMPG vorsieht."""
        if any(m["Type"] == "NVMPG" for m in config["Modules"]):
            return {m["Comment"]: m["Data Bit"] for m in config["Modules"] if m.get("Comment") in ("WHA", "WHB")}
        return None

    # C-23b: Die C-Tests setzen den Pin selbst, die Verdrahtung steht nur hier. Auch die HAL der Maschine
    hals = [*sorted(folder.glob("*/remora-ec500*.hal")), *([ROOT / "configs" / "remora-ec500.hal"] if PRIVATE_REPO else [])]
    expected = 3 + PRIVATE_REPO
    check(len(hals) == expected, "motion-enabled", f"{len(hals)} HAL-Dateien statt {expected}")
    for path in hals:
        check(re.search(r"(?m)^\s*net\s+motion-enabled\s+<=\s+motion\.motion-enabled\s+=>\s+remora\.motion-enabled\s*$", path.read_text(encoding="utf-8")),
              path.relative_to(ROOT).as_posix(), "remora.motion-enabled hängt nicht an motion.motion-enabled")

    inis = sorted(folder.glob("*/*.ini"))
    check(len(inis) == 3, "LinuxCNC", f"{len(inis)} INI-Dateien statt 3")
    for path in inis:
        name = path.relative_to(folder).as_posix()
        ini = ini_sections(path)
        files = [path.parent / f for f in ini["HAL"].get("HALFILE", ["HALFILE fehlt"]) + ini["HAL"].get("POSTGUI_HALFILE", [])]
        missing = [f.name for f in files if not f.is_file()]
        check(not missing, name, f"HAL-Dateien fehlen: {missing}")
        if missing:
            continue
        hal = files[0].read_text(encoding="utf-8")
        check("NOT TESTED ON HARDWARE" in path.read_text(encoding="utf-8").splitlines()[0], name, "Hinweis in der ersten Zeile fehlt")
        check("NOT TESTED ON HARDWARE" in hal.splitlines()[0], files[0].name, "Hinweis in der ersten Zeile fehlt")
        if "closed_loop" in name:
            check(all(f.read_text(encoding="utf-8").startswith("# DO NOT USE.") for f in (path, files[0])), name, "Hinweis DO NOT USE fehlt")
        check(ini["TRAJ"].get("NO_FORCE_HOMING") == ["0"], name, "NO_FORCE_HOMING ist nicht 0")

        # Grenze des langsamsten Generators in den JSON-Dateien des Ordners; jede Datei muss alle drei Achsen haben
        limits = []
        for config in (c for p, c in configs.items() if p.parent == path.parent):
            base = next((t["Frequency"] for t in config.get("Threads", []) if t["Thread"] == "Base"), 40000)
            joints = {m["Joint Number"] for m in config["Modules"] if m["Type"] in ("Stepgen", "DMAstepgen")}
            check({0, 1, 2} <= joints, name, f"JSON des Ordners nur mit den Achsen {sorted(joints)}")
            limits += [base / 2 if m["Type"] == "Stepgen" else 1e6 / (m["Step Length"] + m["Step Space"])
                       for m in config["Modules"] if m["Type"] in ("Stepgen", "DMAstepgen")]
        limit = min(limits)
        base_freq = int(re.search(r"loadrt remora-eth-3\.0 .*PRU_base_freq=(\d+)", hal).group(1))
        check(40000 <= base_freq <= max(limit, 40000), name, f"PRU_base_freq {base_freq}, das Board schafft {limit:.0f} Hz")  # 40000: kleinster erlaubter Wert
        for joint, axis in enumerate("XYZ"):
            values = ini[f"JOINT_{joint}"]
            absent = [key for key in ("MAX_VELOCITY", "STEPGEN_MAXVEL", "SCALE") if key not in values]
            check(not absent, name, f"Achse {joint}: {absent} fehlt")
            if absent:
                continue
            speed, top, scale = (float(values[key][0]) for key in ("MAX_VELOCITY", "STEPGEN_MAXVEL", "SCALE"))
            check(top * abs(scale) <= limit, name, f"Achse {joint}: STEPGEN_MAXVEL braucht {top * abs(scale):.0f} Hz, das Board schafft {limit:.0f}")
            check(top * abs(scale) <= base_freq, name, f"Achse {joint}: PRU_base_freq {base_freq} bremst unter STEPGEN_MAXVEL")
            check(speed * 1.05 <= top, name, f"Achse {joint}: MAX_VELOCITY {speed} ohne Reserve zu STEPGEN_MAXVEL {top}")
            check(float(ini[f"AXIS_{axis}"]["MAX_VELOCITY"][0]) <= speed, name, f"AXIS_{axis} schneller als JOINT_{joint}")
            check(values.get("VOLATILE_HOME") == ["1"], name, f"Achse {joint}: VOLATILE_HOME ist nicht 1")
            check("HOME_SEQUENCE" in values, name, f"Achse {joint}: HOME_SEQUENCE fehlt")
            check(re.search(rf"(?m)^\s*setp remora\.joint\.{joint}\.maxvel\s+\[JOINT_{joint}\]STEPGEN_MAXVEL\s*$", hal), files[0].name,
                  f"Achse {joint}: maxvel nicht gesetzt")
        # Rückmeldung vor den Reglern, Sollposition vor dem Senden: sonst kostet es einen Takt
        order = re.findall(r"(?m)^\s*addf\s+(\S+)\s+servo-thread\s*$", hal)
        control = ["j0pid.do-pid-calcs"] if "j0pid" in hal else []
        feedback = ["PRUencoder.capture-position"] if "PRUencoder" in hal else []
        expected = ["remora.read", *feedback, "remora-not-ok", "motion-command-handler", "motion-controller", *control, "remora.update-freq", "remora.write"]
        check(order == expected and len(re.findall(r"(?m)^\s*addf\s", hal)) == len(expected), files[0].name, f"Reihenfolge im Servo-Thread: {order}")

        mpg = (path.parent / "remora-nv-mpg.hal").read_text(encoding="utf-8")
        bits = {f"WH{phase}": int(bit) for phase, bit in re.findall(r"(?m)^\s*net \S+ encoder\.0\.phase-([AB]) <= remora\.input\.(\d+)", mpg)}
        # die DMA-Beispiele brauchen dafür die große Datei, das steht in ihrer Handrad-HAL
        own = [w for p, c in configs.items() if p.parent == path.parent and (w := wheel(c)) is not None]
        needed = own or [wheel(configs[folder / "ec500-rt1052-DMA.txt"])]
        check(own or "remora-nv-mpg.hal" not in [f.name for f in files], name, "Handrad geladen, aber kein NVMPG in der JSON des Ordners")
        check(len(bits) == 2 and all(bits == w for w in needed), name, f"Handrad an Bits {bits}, in der JSON {needed}")
    return (FAIL if errors else OK), "\n".join(errors) or f"  {len(configs)} JSON-Dateien und {len(inis)} INI-Dateien geprüft"


# ---------------------------------------------------------------- Prüfungen im Build-Skript
def build_script_test():
    """tools/build_firmware.py lehnt eine andere IDE und ein zu großes Image ab (Befund D-10 der Analyse)."""
    sys.path.insert(0, str(ROOT / "tools"))
    import build_firmware as script
    errors = []

    def expect(what, accepted, function, *args):
        try:
            function(*args)
            ok = True
        except script.BuildError:
            ok = False
        if ok != accepted:
            errors.append(f"  FEHLER {what}: {'angenommen' if ok else 'abgelehnt'}")

    plugins = OUT / "ide" / "ide" / "plugins"
    plugins.mkdir(parents=True)
    expect("Ordner ohne IDE", False, script.check_ide, OUT / "ide")
    (plugins / "com.nxp.mcuxpresso.ide_99.1.0.jar").touch()
    expect("andere IDE-Version", False, script.check_ide, OUT / "ide")
    (plugins / f"{script.IDE_PLUGIN}.jar").touch()
    expect("zwei IDE-Versionen", False, script.check_ide, OUT / "ide")
    (plugins / "com.nxp.mcuxpresso.ide_99.1.0.jar").unlink()
    expect("festgelegte IDE-Version", True, script.check_ide, OUT / "ide")

    project, image = ROOT / "Remora-RT1052-cpp", OUT / "image.bin"
    for size, accepted in ((0x1F0000, True), (0x1F0001, False)):
        image.write_bytes(bytes(size))
        expect(f"Image mit {size:#x} Byte", accepted, script.check_flash, project, image)
    (OUT / "leer" / "source").mkdir(parents=True)
    (OUT / "leer" / "source" / "configuration.h").touch()
    image.write_bytes(b"klein")
    expect("Adressen fehlen", False, script.check_flash, OUT / "leer", image)
    return (FAIL if errors else OK), "\n".join(errors)


# ---------------------------------------------------------------- Meldungen über das Netz
def messages_script_test():
    """tools/board_meldungen.py gegen ein nachgebildetes Board, samt Vergleich des Formats mit messageServer.h."""
    code, _, err = call([sys.executable, TESTS / "test_board_meldungen.py"])
    return (OK, "") if code == 0 else (FAIL, err.rstrip() or f"  FEHLER Exit-Code {code}")


# ---------------------------------------------------------------- Prüfstand (debugging-tool/)
def bench_firmware_test():
    """Rechenlogik der Messplatine V4 am PC, gegen dieselbe Beispieldatei wie das PC-Programm."""
    tests = sorted((BENCH / "firmware" / "pc-tests").glob("test_*.cpp"))
    if not tests:
        return FAIL, "  keine Tests in debugging-tool/firmware/pc-tests"
    logic = BENCH / "firmware" / "lib" / "logik"
    flags = [*CXX, "-Wall", "-Wextra", "-I", logic]
    out = OUT / "pruefstand"  # eigener Ordner: Namen dürfen sich mit denen der Firmware überschneiden
    out.mkdir()

    def compile_one(source):
        target = out / (source.stem + ".o")
        return target, build([*flags, "-c", source, "-o", target])

    def run_one(test):
        exe = out / (test.stem + EXE)
        try:
            warnings = build([*flags, test, *objects, "-o", exe])
        except BuildError as e:
            return False, f"  {test.stem}: nicht übersetzbar:\n{e}"
        code, _, err = call([exe, BENCH / "protokoll-beispiele.txt"])
        text = "\n".join(t for t in (warnings, err.rstrip()) if t)
        return code == 0, f"  {test.stem}: Exit-Code {code}\n{text}" if code or text else ""

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        compiled = list(pool.map(compile_one, sorted(logic.glob("*.cpp"))))
        objects = [target for target, _ in compiled]
        results = list(pool.map(run_one, tests))
    text = "\n".join(t for t in [w for _, w in compiled] + [t for _, t in results] if t)
    return OK if all(good for good, _ in results) else FAIL, text


# Zählt nur bestandene Tests: "Ran" und "skipped" zählen ein übersprungenes setUpClass verschieden, und ohne Tests oder mit lauter
# übersprungenen meldet unittest (je nach Python-Version) Erfolg.
BENCH_PC_RUNNER = """
import sys, unittest
sys.path.insert(0, sys.argv[3])  # auch Tests in Unterordnern importieren aus debugging-tool/pc
class Result(unittest.TextTestResult):
    passed = 0
    def addSuccess(self, test):
        super().addSuccess(test)
        self.passed += 1
result = unittest.TextTestRunner(resultclass=Result).run(unittest.defaultTestLoader.discover(sys.argv[1], sys.argv[2]))
if not result.passed:
    print("kein Test bestanden", file=sys.stderr)
sys.exit(0 if result.wasSuccessful() and result.passed else 1)
"""


def bench_pc_test():
    """Alle test_*.py unter debugging-tool/pc, jede Datei in einem eigenen Python, damit sich gleiche Modulnamen nicht stören."""
    tests = sorted((BENCH / "pc").rglob("test_*.py"))
    if not tests:
        return SKIP, "", "keine Tests in debugging-tool/pc"
    failed, lines = False, []
    for test in tests:
        name = test.relative_to(BENCH / "pc").as_posix()
        code, _, err = call([sys.executable, "-c", BENCH_PC_RUNNER, test.parent, test.name, BENCH / "pc"])
        if code:
            failed = True
            lines.append(f"  {name}: Exit-Code {code}\n{err.rstrip()}")
        elif "skipped=" in err:
            lines.append(f"  {name}: {err.rstrip().splitlines()[-1]}")
    return FAIL if failed else OK, "\n".join(lines)


def board_judge_test():
    """Nur das Urteil des Versuchs mit simuliertem Board, der Versuch selbst braucht LinuxCNC (tests/linuxcnc_board/README.md)."""
    code, _, err = call([sys.executable, "-B", TESTS / "linuxcnc_board" / "test_auswerten.py"])
    return (FAIL, err.rstrip()) if code else (OK, "")


PRIVATE_TESTS = [("pruefstand_firmware", bench_firmware_test), ("pruefstand_pc", bench_pc_test),
                 ("linuxcnc_board_auswerten", board_judge_test)] if PRIVATE_REPO else []


# ---------------------------------------------------------------- Start und Sperren in main()
def main_test():
    """remora-rt1052.cpp läuft am PC nicht: Sperrgründe, Boot-Kennung und Upload-Prüfung am Quelltext, ohne Kommentare."""
    text = re.sub(r"//.*", "", (SOURCE / "remora-rt1052.cpp").read_text(encoding="utf-8"))
    errors = []

    def body(head):
        """Rumpf einer Funktion bis zur schließenden Klammer am Zeilenanfang."""
        start = text.index(head)
        return text[start:text.index("\n}", start)]

    def need(where, what, *patterns):
        """Jedes Muster genau einmal und in dieser Reihenfolge."""
        found = [[m.start() for m in re.finditer(p, where)] for p in patterns]
        if any(len(f) != 1 for f in found) or found != sorted(found):
            errors.append(f"  FEHLER {what}: Fundstellen {found}")

    start = body("int main(void)")
    need(body("void jsonFromFlash(void)"), "kein gültiger Flash-Slot sperrt mit LOCK_NO_CONFIG",
         r"slot = jsonFindStored\(", r"if \(slot == 0U\)\s*\{[^{}]*configLoader\.fail\(LOCK_NO_CONFIG\);[^{}]*defaultConfig[^{}]*\}")
    need(body("void deserialiseJSON()"), "die Länge aus dem Flash gilt", r"= !configLoader\.parse\(doc, strJson\.data\(\), strJson\.length\(\)\);")
    need(start, "Safe Mode sperrt mit LOCK_SAFE_MODE und lädt nichts",
         r"if \(safeMode\)\s*\{[^{}]*configError = true;\s*configLoader\.fail\(LOCK_SAFE_MODE\);\s*\}\s*else\s*\{\s*jsonFromFlash\(\);\s*deserialiseJSON\(\);\s*\}")
    need(start, "Fehler der Konfiguration gehen vor comms->start() an lock()",
         r"getBoardType\(\);", r"configThreads\(\);", r"createThreads\(\);",
         r"\bloadModules\(\);\s*if \(!configLoader\.ok\(\)\)\s*\{\s*comms->lock\(configLoader\.reason\(\), configLoader\.moduleNumber\(\)\);\s*\}",
         r"comms->start\(\);")
    need(start, "Kennung, Ursache, lateFills und Watchdog vor comms->start()",
         r"restartInit\(resetCause\);", r"const uint32_t bootId = restartDrawBootId\(\);",
         r"if \(!watchdogStart\(WATCHDOG_TIMEOUT_MS\)\)\s*\{\s*comms->lock\(LOCK_NO_WATCHDOG\);\s*\}",
         r"comms->setBootId\(bootId\);", r"comms->setResetCause\(restartCause\(\)\);", r"comms->setLateFills\(restartLateFills\(\)\);",
         r"comms->start\(\);")
    need(start, "Meldung eines assert nach der Neustart-Ursache, vor Netz und Threads",
         r"restartInit\(resetCause\);", r"assertReport\(resetCause\);", r"initEthernet\(\);", r"createThreads\(\);")
    need(start, "Meldungen: voriger Lauf vor allen weiteren Ausgaben, Port neben den anderen, Ende des Startteils nach comms->start()",
         r"const uint32_t resetCause = printResetCause\(\);\s*messageLogBegin\(resetCause\);\s*restartInit\(resetCause\);",
         r"const uint32_t bootId = restartDrawBootId\(\);\s*messageServerSetBootId\(bootId\);",
         r"udpServer_init\(\);\s*messageServerInit\(\);", r"case ST_START:", r"comms->start\(\);",
         r"messageLogStartDone\(\);\s*currentState = ST_IDLE;\s*break;", r"case ST_IDLE:")
    need(start, "nicht gestoppter DMA-Stepgen sperrt mit LOCK_DMA_RUNNING",
         r"dmaThread->stopThread\(\);\s*DMAthreadRunning = false;\s*if \(dmaThread->DMAptr->isStopped\(\)\)\s*\{\s*comms->setStepDmaStopped\(true\);\s*\}"
         r"\s*else\s*\{\s*comms->lock\(LOCK_DMA_RUNNING\);\s*\}")
    # B-9: test_link ruft beides selbst auf
    need(start, "Netz und Linkprüfung in der Hauptschleife", r"initEthernet\(\);", r"while \(1\)", r"\bEthernetTasks\(\);", r"\bEthernetLinkTask\(\);")
    # D-9: dieselbe Prüfung wie beim Start, erst danach gilt die Datei. tftpserver.cpp speichert nur dann (test_upload)
    need(body("int8_t checkJson()"), "Upload mit der Prüfung des Starts",
         r"if \(crc32 != meta->crc32\)",
         r"upload\.checkUpload\(doc, \(const char\*\)\(XIP_BASE \+ JSON_UPLOAD_ADDRESS \+ METADATA_LEN\), meta->jsonLength\);",
         r"if \(!usable\)\s*\{[^{}]*return -1;\s*\}", r"return 1;")
    # D-9: Das Ende des Wartefensters setzt newJson, vor dem Zeitlimit und vor der Auswertung
    need(start, "Upload: Ende des Wartefensters vor der Auswertung von newJson",
         r"if \(configUploadActive\)\s*\{", r"\bIAP_tftp_poll\(\);", r"if \(newJson\)", r"else if \(configUploadAbort\)", r"> CONFIG_UPLOAD_TIMEOUT_MS\)")
    if "deserializeJson" in text:
        errors.append("  FEHLER eigener JSON-Parser neben ConfigLoader")
    return (FAIL if errors else OK), "\n".join(errors)


# ---------------------------------------------------------------- Paketformat
def struct_fields(path, name):
    """Name -> Typ der Felder in der zweiten Struktur in 'typedef union { struct {Bytes}; struct {Felder}; } name;'"""
    text = re.sub(r"//.*", "", path.read_text(encoding="utf-8"))
    end = re.search(r"\}\s*" + name + r"\s*;", text).start()
    body = re.findall(r"struct\s*\{(.*?)\}", text[text.rfind("typedef union", 0, end):end + 1], re.S)[1]
    return {field: kind for kind, field in re.findall(r"(\w+)\s+(\w+)\s*(?:\[\w+\])?\s*;", body)}


def layout_test():
    """Beide Seiten übersetzen und Offsets, Größen, Typen und Protokollkonstanten vergleichen."""
    fakes = ["-I", TESTS / "fakes" / "hal"]
    eth = COMPONENTS / "Remora-eth" / "remora-eth-3.0.c"
    mpg = COMPONENTS / "NVMPG" / "nvmpg.c"
    tables = {}
    for name, command in {
        "layout_firmware": ["g++", "-std=c++17", "-I", SOURCE, TESTS / "layout" / "layout_firmware.cpp"],
        "layout_hal": ["gcc", "-std=gnu17", "-w", *fakes, TESTS / "layout" / "layout_hal.c", "-lm"],
        "layout_nvmpg": ["gcc", "-std=gnu17", "-w", *fakes, TESTS / "layout" / "layout_nvmpg.c", "-lm"],
    }.items():
        exe = OUT / (name + EXE)
        build([*command, "-o", exe])
        code, out, err = call([exe])
        if code != 0:
            raise BuildError(f"{name}: Exit-Code {code} {err}")
        tables[name] = {key: (int(a), int(b)) for key, a, b in (line.split() for line in out.splitlines())}

    firmware, hal = tables["layout_firmware"], {**tables["layout_hal"], **tables["layout_nvmpg"]}
    del hal["KONSTANTE.ACK_SEQ_POS"]  # gibt es nur auf der HAL-Seite, Vergleich unten
    errors = [f"  FEHLER {key}: Firmware {firmware.get(key)}, HAL {hal.get(key)} (Offset, Größe)"
              for key in sorted(firmware.keys() | hal.keys()) if firmware.get(key) != hal.get(key)]

    # neue Felder müssen auf beiden Seiten stehen und in layout/fields.h eingetragen sein
    for message, sides in {"WRITE": [(SOURCE / "remora.h", "rxData_t"), (eth, "txData_t")],
                           "DATA": [(SOURCE / "remora.h", "txData_t"), (eth, "rxData_t")],
                           "MPG": [(SOURCE / "remora.h", "mpgData_t"), (mpg, "mpgData_t")]}.items():
        listed = {key.split(".")[1] for key in firmware if key.startswith(message + ".")}
        types = [struct_fields(path, name) for path, name in sides]
        for (path, name), found in zip(sides, types):
            if found.keys() != listed:
                errors.append(f"  FEHLER {path.name} {name}: Felder weichen von layout/fields.h ab: {sorted(found.keys() ^ listed)}")
        # gleiche Breite genügt nicht: float und int32_t hätten dieselben Offsets
        errors += [f"  FEHLER {message}.{field}: Firmware {types[0][field]}, HAL {types[1][field]}"
                   for field in sorted(types[0].keys() & types[1].keys()) if types[0][field] != types[1][field]]
    # die Bestätigung hat keine Struktur: Stelle der Paketnummer aus dem Quelltext
    ack = re.findall(r"reply\[(\d+)\] = staging\[offsetof\(rxData_t, seq\)\];\s*txlen = ACK_LEN;",
                     re.sub(r"//.*", "", (SOURCE / "ethernet.cpp").read_text(encoding="utf-8")))
    if [(int(n), 0) for n in ack] != [tables["layout_hal"]["KONSTANTE.ACK_SEQ_POS"]]:
        errors.append(f"  FEHLER Paketnummer in der Bestätigung: Firmware {ack}, HAL {tables['layout_hal']['KONSTANTE.ACK_SEQ_POS']}")
    fields = sum(1 for key in firmware if "." in key and not key.startswith("KONSTANTE"))
    return (FAIL if errors else OK), "\n".join(errors) or f"  {fields} Felder und die Protokollkonstanten gleich"


# ---------------------------------------------------------------- HAL-Komponenten unter Linux
def linux_path(path):
    path = str(path)
    drive = re.match(r"([A-Za-z]):[\\/]", path)
    return f"/mnt/{drive.group(1).lower()}/{path[3:]}".replace("\\", "/") if WINDOWS and drive else path


def linux(command, timeout=300):
    return call(([shutil.which("wsl") or "wsl", "-e"] if WINDOWS else []) + command, timeout)


def hal_unavailable(lcnc):
    """Grund, warum die HAL-Tests hier nicht laufen können, sonst None."""
    if WINDOWS and not shutil.which("wsl"):
        return "WSL fehlt"
    code, out, err = linux(["bash", "-c", "command -v gcc"], 120)
    if code != 0:
        return "kein gcc in WSL" if WINDOWS else "kein gcc"
    if not lcnc:
        return "LinuxCNC-Quellen nicht angegeben (LINUXCNC_SRC oder --linuxcnc)"
    return None


def hal_flags(lcnc):
    (OUT / "hal").mkdir(exist_ok=True)
    (OUT / "hal" / "config.h").write_text("")  # erzeugt sonst configure
    return ["-DRTAPI", "-D_GNU_SOURCE", "-DUSPACE", "-I", linux_path(OUT / "hal"), "-I", lcnc + "/src/rtapi", "-I", lcnc + "/src/hal"]


def hal_compile_test(flags):
    text, state = [], OK
    for path in (COMPONENTS / "Remora-eth" / "remora-eth-3.0.c", COMPONENTS / "NVMPG" / "nvmpg.c"):
        for std in ("gnu17", "gnu2x"):
            code, _, err = linux(["gcc", "-std=" + std, "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", *flags, "-c",
                                  linux_path(path), "-o", linux_path(OUT / "hal" / "component.o")])
            text.append(f"  {path.name} {std}: {'übersetzt' if code == 0 else 'FEHLER'}, {err.count('warning:')} Warnungen")
            if code != 0:
                state = FAIL
                text += [line for line in err.splitlines() if "error" in line][:10]
    return state, "\n".join(text)


def hal_c23_test(flags):
    """C-17: unter C23 passt eine Funktion ohne Parameterliste nicht zum Funktionstyp von hal_export_funct(). Ob gcc das meldet, hängt
    von der Version ab: bis 12 behandelt gnu2x die leere Liste noch wie früher, dort meldet es nur -Wstrict-prototypes."""
    def errors(source):
        code, _, err = linux(["env", "LC_ALL=C.UTF-8", "gcc", "-std=gnu2x", "-O2", "-Werror=incompatible-pointer-types", "-Werror=strict-prototypes",
                              *flags, "-c", linux_path(source), "-o", linux_path(OUT / "hal" / "component.o")])
        found = [line for line in err.splitlines() if "error:" in line]
        return found or ([] if code == 0 else [err.strip()[-500:] or f"Exit-Code {code}"])

    probe = OUT / "hal" / "leere_liste.c"  # Gegenprobe: genau dieser Fehler muss hier auffallen, sonst beweist der Test nichts
    probe.write_text('#include "rtapi.h"\n#include "hal.h"\nstatic void f();\n'
                     'int g(void);\nint g(void) { return hal_export_funct("f", f, 0, 1, 0, 1); }\nstatic void f() {}\n')
    found = errors(probe)
    proves = bool(found) and all("leere_liste.c" in line and ("prototype" in line or "incompatible pointer type" in line) for line in found)
    text = ["  Gegenprobe: " + ("leere Parameterliste wird erkannt" if proves else "leere Parameterliste NICHT erkannt, der Test beweist nichts"),
            *([] if proves else found[:5])]
    state = OK if proves else FAIL
    for path in (COMPONENTS / "Remora-eth" / "remora-eth-3.0.c", COMPONENTS / "NVMPG" / "nvmpg.c"):
        found = errors(path)
        text += [f"  {path.name} gnu2x: " + (f"{len(found)} Fehler" if found else "übersetzt"), *found[:5]]
        if found:
            state = FAIL
    return state, "\n".join(text)


def hal_tests(selected, lcnc, report):
    names = ["hal_uebersetzen", "hal_C-17"] + ["hal_" + case for case, _ in HAL_TESTS]
    if not any(selected(n) for n in names):
        return
    reason = hal_unavailable(lcnc)
    if reason:
        for n in filter(selected, names):  # Quellen angegeben, also ausdrücklich verlangt: kein Überspringen
            report(n, *((FAIL, "  nicht gelaufen: " + reason) if lcnc else (SKIP, "", reason)))
        return
    if linux(["test", "-f", lcnc + "/src/hal/hal.h"])[0] != 0:  # ausdrücklich angegeben, also kein Überspringen
        for n in filter(selected, names):
            report(n, FAIL, f"  keine LinuxCNC-Quellen unter {lcnc}")
        return
    flags = hal_flags(lcnc)
    if selected("hal_uebersetzen"):
        report("hal_uebersetzen", *hal_compile_test(flags))
    if selected("hal_C-17"):
        report("hal_C-17", *hal_c23_test(flags))
    for program in ("test_hal", "test_nvmpg"):
        exe = linux_path(OUT / "hal" / program)
        wanted = [(case, known) for case, known in HAL_TESTS if selected("hal_" + case) and case.startswith("nvmpg_") == (program == "test_nvmpg")]
        if not wanted:
            continue
        code, _, err = linux(["gcc", "-std=gnu17", "-g", "-O1", "-w", *flags, linux_path(TESTS / "hal" / (program + ".c")), "-o", exe, "-lm"])
        for case, known in wanted:
            if code != 0:
                report("hal_" + case, FAIL, err.strip()[-2000:])
                continue
            result, _, text = linux([exe, case.removeprefix("nvmpg_")])
            if result not in (0, 1, KNOWN_BUG_EXIT):
                text += f"  abgestürzt oder abgebrochen, Exit-Code {result}"
            report("hal_" + case, judge(known, result, text), text.rstrip())


def joint_build(lcnc):
    """HAL-Komponente (C) und Firmware (C++) getrennt übersetzt in ein Programm. Fehlertext, sonst None."""
    folder = TESTS / "gemeinsam"
    out = OUT / "gemeinsam"
    out.mkdir(exist_ok=True)
    check = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    cxx = ["g++", "-std=c++17", *check, "-I", TESTS / "fakes" / "mcu", "-I", TESTS]
    # im gepackten Paket liegen float und uint32_t nicht auf 4 Byte, der Cortex-M7 und der PC dürfen das
    side = [*cxx, "-Wall", "-fno-sanitize=alignment", "-isystem", SOURCE]
    jobs = [("hal_seite", ["gcc", "-std=gnu17", *check, "-fno-sanitize=alignment", "-w", *hal_flags(lcnc), "-I", COMPONENTS / "Remora-eth",
                           folder / "hal_seite.c"]),
            ("board_seite", [*side, "-I", TESTS / "fakes" / "board", *LWIP_FLAGS, folder / "board_seite.cpp"]),
            ("test_gemeinsam", [*side, folder / "test_gemeinsam.cpp"])]
    jobs += [(Path(name).stem, [*cxx, "-w", "-I", SOURCE, *source_flags(name, True), SOURCE / name]) for name in FIRMWARE_SOURCES]
    jobs += [(Path(name).stem, [*cxx, "-Wall", "-isystem", SOURCE, TESTS / name]) for name in FAKE_SOURCES]

    def one(job):
        name, command = job
        code, _, err = linux([linux_path(c) for c in command] + ["-c", "-o", linux_path(out / (name + ".o"))])
        return err.strip()[:3000] if code != 0 else None

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        errors = [e for e in pool.map(one, jobs) if e]
    if errors:
        return "\n".join(errors)
    # zweites Exemplar der HAL-Komponente mit eigenen Variablen, für den Neustart von LinuxCNC bei laufendem Board
    names = ["halLoad", "halFind", "halCall", "halSetWriteNo"]
    renamed = [arg for n in names for arg in ("--redefine-sym", f"{n}={n}Neu", "--keep-global-symbol", f"{n}Neu")]
    code, _, err = linux(["objcopy", *renamed, linux_path(out / "hal_seite.o"), linux_path(out / "hal_seite_neu.o")])
    if code != 0:
        return "objcopy: " + err.strip()[-3000:]
    objects = [name for name, _ in jobs] + ["hal_seite_neu"]
    code, _, err = linux(["g++", *check, *[linux_path(out / (name + ".o")) for name in objects], "-o", linux_path(out / "test")])
    return err.strip()[-3000:] if code != 0 else None


def joint_tests(selected, lcnc, report):
    names = [n for n in JOINT_TESTS if selected(n)]
    if not names:
        return
    reason = hal_unavailable(lcnc)
    if not reason and linux(["bash", "-c", "command -v g++"], 120)[0] != 0:
        reason = "kein g++ in WSL" if WINDOWS else "kein g++"
    if reason and not lcnc:
        for n in names:
            report(n, SKIP, "", reason)
        return
    if not reason and linux(["test", "-f", lcnc + "/src/hal/hal.h"])[0] != 0:
        reason = f"keine LinuxCNC-Quellen unter {lcnc}"
    error = "nicht gelaufen: " + reason if reason else joint_build(lcnc)
    if error:
        for n in names:  # der Text nur einmal
            report(n, FAIL, "  " + error if n == names[0] else "")
        return

    def one(name):
        return linux(["env", "ASAN_OPTIONS=detect_leaks=0", linux_path(OUT / "gemeinsam" / "test"), name.removeprefix("gemeinsam_")])

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for name, (code, _, err) in zip(names, pool.map(one, names)):
            if code not in (0, 1):
                err += f"  abgestürzt oder abgebrochen, Exit-Code {code}"
            report(name, judge(None, code, err), err.rstrip())


# ----------------------------------------------------------------
def main():
    global OUT
    sys.stdout.reconfigure(encoding="utf-8", line_buffering=True)
    if sys.platform == "linux":
        # Feste Speicheradressen (ADDR_NO_RANDOMIZE), gilt auch für die Testprogramme. Sonst hängt die Speicherprüfung (ASan)
        # von gcc 12 (Debian 12) mit neueren Kerneln zufällig schon beim Start, auch bei einem leeren Programm
        if ctypes.CDLL(None).personality(0x0040000) == -1:
            print("Hinweis: Feste Speicheradressen nicht erlaubt (Container?). Mit gcc 12 können Testprogramme beim Start hängen.")
    all_names = [n for n, _ in FIRMWARE_TESTS] + ["test_b1_uhr", "main_quelltext", "beispiele", "build_skript", "paketformat", "test_board_meldungen"] + [n for n, _ in PRIVATE_TESTS] + ["hal_uebersetzen", "hal_C-17"] + ["hal_" + c for c, _ in HAL_TESTS] + JOINT_TESTS
    parser = argparse.ArgumentParser(description="PC-Tests, siehe docs/howto/testen.md")
    parser.add_argument("tests", nargs="*", metavar="Test", help="nur diese: " + ", ".join(all_names) + "; gemeinsam = alle gemeinsam_*")
    parser.add_argument("--linuxcnc", default=os.environ.get("LINUXCNC_SRC", ""), help="LinuxCNC-Quellen (Ordner mit src/)")
    parser.add_argument("--config", type=Path, metavar="DATEI", help="mit test_config: auch diese Konfiguration prüfen, wie es das Board beim Start tut")
    args = parser.parse_args()
    if "gemeinsam" in args.tests:
        args.tests = [t for t in args.tests if t != "gemeinsam"] + JOINT_TESTS
    unknown = set(args.tests) - set(all_names)
    if unknown:
        parser.error("unbekannt: " + ", ".join(sorted(unknown)))

    def selected(name):
        return not args.tests or name in args.tests

    if args.config and not args.config.is_file():
        parser.error(f"--config: {args.config} gibt es nicht")
    if args.config and not selected("test_config"):
        parser.error("--config braucht test_config")

    results = []

    def report(name, state, text="", reason=""):
        results.append((name, state, reason))
        print(f"== {name}: {state}")
        if text:
            print(text)

    BUILD.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=BUILD, ignore_cleanup_errors=True) as folder:
        OUT = Path(folder)
        run_all(selected, linux_path(args.linuxcnc).rstrip("/"), report, args.config)
    return summary(results, args.tests)


def run_all(selected, lcnc, report, config=None):
    firmware = [(n, known) for n, known in FIRMWARE_TESTS if selected(n)]
    if firmware:
        try:
            objects = compile_firmware()
        except BuildError as e:
            print(f"Firmware oder Attrappen nicht übersetzbar:\n{e}")
            objects = None
        for name, known in firmware:
            if objects is None:
                report(name, FAIL)
                continue
            try:
                report(name, *firmware_test(name, known, objects))
                if config and name == "test_config":
                    report("eigene Konfiguration", *config_check(config))
            except BuildError as e:
                report(name, FAIL, "  nicht übersetzbar:\n" + str(e))
    for name, test in (("test_b1_uhr", clock_test), ("main_quelltext", main_test), ("beispiele", examples_test), ("build_skript", build_script_test), ("paketformat", layout_test), ("test_board_meldungen", messages_script_test),
                       *PRIVATE_TESTS):
        if selected(name):
            try:
                report(name, *test())
            except BuildError as e:
                report(name, FAIL, "  nicht übersetzbar:\n" + str(e))
    hal_tests(selected, lcnc, report)
    joint_tests(selected, lcnc, report)


def summary(results, requested):
    known_ids = dict(FIRMWARE_TESTS) | {"hal_" + c: k for c, k in HAL_TESTS}
    print("\nÜbersicht")
    for name, state, reason in results:
        note = {KNOWN: f"Befund {known_ids.get(name)}", SKIP: reason,
                FIXED: f"Befund {known_ids.get(name)} tritt nicht mehr auf: Markierung in tests/run.py entfernen"}.get(state, "")
        print(f"  {name:<26} {state:<18} {note}".rstrip())
    # ausdrücklich verlangt, aber nicht gelaufen: das darf nicht als bestanden gelten
    bad = [name for name, state, _ in results if state in (FAIL, FIXED) or (state == SKIP and name in requested)]
    skipped = sum(1 for _, state, _ in results if state == SKIP)
    print(f"\n{'NICHT BESTANDEN: ' + ', '.join(bad) if bad else 'Bestanden'}"
          + (f", aber unvollständig: {skipped} übersprungen" if skipped else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
