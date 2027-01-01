"""Prüft die Logik von tools/remora_gui.py ohne Fenster, Netz, Schnittstelle und Programmer. Aufruf: python tests/test_remora_gui.py"""
import binascii
import hashlib
import json
import os
import re
import struct
import sys
import tempfile
import threading
import time
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

sent = []  # was das Board bekommen hätte


class FakeTftpClient:
    error = None

    def __init__(self, host, port):
        self.address = (host, port)

    def upload(self, name, path, timeout):
        if self.error:
            raise self.error
        sent.append((self.address, name, Path(path).read_bytes(), timeout))


sys.modules["tftpy"] = types.SimpleNamespace(TftpClient=FakeTftpClient)
import remora_gui as gui

CONFIG = b'{"Board": "EC500", "Modules": []}\n'
PASSED = "== test_config: OK\n== eigene Konfiguration: OK\n"
ERASED = "Erased 196608 bytes (3 sectors), programmed 190464 bytes (744 pages), skipped 0 bytes\n"


def run_job(work, replies=(), answer=True):
    """Führt einen Vorgang aus. replies: je Befehl (Exit-Code, Ausgabe) oder Funktion(Befehl). Gibt (Ergebnis, Text, Befehle, Fragen) zurück."""
    replies, commands, questions, texts = list(replies), [], [], []

    def fake_run(job, command):
        commands.append((command, job.writing))
        reply = replies.pop(0)
        if isinstance(reply, Exception):
            raise reply
        return reply(command) if callable(reply) else reply

    with mock.patch.object(gui.Job, "run", fake_run):
        job = gui.Job(work)
        while True:
            kind, *values = job.events.get(timeout=20)
            if kind == "text":
                texts.append(values[0])
            elif kind == "ask":
                questions.append(values[0])
                values[1].put(answer(values[0]) if callable(answer) else answer)
            else:
                job.thread.join()
                return values[0], "".join(texts), commands, questions


class Base(unittest.TestCase):
    def setUp(self):
        sent.clear()
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.which = self.patch(gui, "which", side_effect=lambda name: name)
        self.sleep = self.patch(gui.time, "sleep")
        gui.language = 1

    def patch(self, *args, **kwargs):
        patcher = mock.patch.object(*args, **kwargs)
        self.addCleanup(patcher.stop)
        return patcher.start()


class ConfigTest(Base):
    def setUp(self):
        super().setUp()
        self.path = self.folder / "meine.txt"
        self.path.write_bytes(CONFIG)

    def test_uploads_after_check_and_confirmation(self):
        result, text, commands, questions = run_job(gui.config_work(self.path, True), [(0, PASSED)])
        self.assertEqual(result, "done", text)
        command = commands[0][0]
        self.assertEqual(command[1:4], [str(ROOT / "tests" / "run.py"), "test_config", "--config"])
        self.assertEqual(len(questions), 1)
        self.assertIn("NVEM v5 with only 2 MB flash: do not upload", questions[0])
        (address, name, packet, timeout), = sent
        self.assertEqual((address, name, timeout), (("10.10.10.10", 69), "config", 3))
        padded = CONFIG + bytes(-len(CONFIG) % 4)
        self.assertEqual(packet[512:], padded)
        self.assertEqual(struct.unpack_from("<III", packet), (binascii.crc32(padded), len(padded) // 4, len(CONFIG)))
        self.sleep.assert_called_once_with(10)

    def test_failed_check_never_uploads(self):
        for reply in ((1, PASSED), (1, "== eigene Konfiguration: FEHLER\n"), (0, "== test_config: OK\n")):
            with self.subTest(reply=reply):
                result, text, _, questions = run_job(gui.config_work(self.path, True), [reply])
                self.assertEqual((result, questions, sent), ("failed", [], []))
                self.assertIn("nothing was uploaded", text)

    def test_missing_compiler(self):
        self.which.side_effect = lambda name: None
        result, text, commands, _ = run_job(gui.config_work(self.path, True))
        self.assertEqual((result, commands, sent), ("failed", [], []))
        self.assertIn("g++ is missing", text)

    def test_missing_tftpy(self):
        with mock.patch.dict(sys.modules, {"tftpy": None}):
            sys.modules.pop("upload_config", None)
            result, text, commands, _ = run_job(gui.config_work(self.path, True))
            sys.modules.pop("upload_config", None)
        self.assertEqual((result, commands, sent), ("failed", [], []))
        self.assertIn("tftpy is missing", text)

    def test_sends_checked_bytes_when_file_changes(self):
        checked = []

        def check(command):
            checked.append(Path(command[-1]).read_bytes())
            self.path.write_bytes(b"changed")
            return 0, PASSED

        result, _, _, _ = run_job(gui.config_work(self.path, True), [check])
        self.assertEqual((result, checked), ("done", [CONFIG]))
        self.assertEqual(sent[0][2][512:512 + len(CONFIG)], CONFIG)

    def test_no_upload_without_confirmation(self):
        self.assertEqual(run_job(gui.config_work(self.path, True), [(0, PASSED)], answer=False)[0], "stopped")
        self.assertEqual(sent, [])

    def test_check_only(self):
        result, _, _, questions = run_job(gui.config_work(self.path, False), [(0, PASSED)])
        self.assertEqual((result, questions, sent), ("done", [], []))

    def test_upload_error_is_reported(self):
        with mock.patch.object(FakeTftpClient, "error", RuntimeError("Timed-out")):
            result, text, _, _ = run_job(gui.config_work(self.path, True), [(0, PASSED)])
        self.assertEqual(result, "failed")
        self.assertIn("Timed-out", text)
        self.assertNotIn("Configuration stored", text)
        self.sleep.assert_called_once_with(10)

    def test_list(self):
        (self.folder / "notiz.txt").write_text("nur Text")
        (self.folder / "kaputt.txt").write_text('{"Modules": [')
        self.assertEqual([p.name for p in gui.config_files(self.folder)], ["kaputt.txt", "meine.txt"])


class FlashTest(Base):
    DATA = b"\0\1Version: test-v1 (1234abcd)\n\0rest"

    def setUp(self):
        super().setUp()
        self.path = self.folder / "test-v1.bin"
        self.path.write_bytes(self.DATA)
        self.write_sums(hashlib.sha256(self.DATA).hexdigest())

    def write_sums(self, value, name="test-v1.bin"):
        (self.folder / "SHA256SUMS").write_text(f"{value}  {name}\n")

    def test_flashes_checked_bytes(self):
        flashed = []

        def flash(command):
            flashed.append(Path(command[command.index("flash") + 1]).read_bytes())
            return 0, ERASED

        def answer(_):
            self.path.write_bytes(b"changed")
            return True

        result, text, commands, questions = run_job(gui.flash_work(self.path), [(0, "probe"), flash], answer)
        self.assertEqual((result, flashed), ("done", [self.DATA]), text)
        self.assertEqual([writing for _, writing in commands], [False, True])
        self.assertEqual(len(questions), 2)
        self.assertIn("LinuxCNC is closed", questions[0])
        self.assertIn("BOOT_M0", questions[1])
        self.assertIn("test-v1 (1234abcd)", text)

    def test_checksum_is_only_a_hint(self):
        """Falsch, nicht in der Liste, ganz ohne Liste: alles lässt sich flashen, die Rückfrage nennt es. Kein zusätzlicher Dialog."""
        for value, name, state, text in (("0" * 64, "test-v1.bin", "sum_wrong", "differs, the file may be damaged"),
                                         ("0" * 64, "other.bin", "sum_missing", "not in the list"),
                                         ("", "", "sum_missing", "not in the list"),
                                         (None, "", "sum_missing", "not in the list"),
                                         (hashlib.sha256(self.DATA).hexdigest(), "test-v1.bin", "sum_ok", "correct")):
            with self.subTest(state=state, name=name):
                if value is None:
                    (self.folder / "SHA256SUMS").unlink()
                else:
                    self.write_sums(value, name)
                self.assertEqual(gui.firmware_files(self.folder)[0].state, state)
                result, _, commands, questions = run_job(gui.flash_work(self.path), [(0, "probe"), (0, ERASED)])
                self.assertEqual((result, len(commands), len(questions)), ("done", 2, 2))
                self.assertIn("Checksum: " + text, questions[0])

    def test_changed_after_listing(self):
        """Die Rückfrage gilt für die Bytes, die auch geflasht werden, nicht für den Stand der Liste."""
        self.assertEqual(gui.firmware_files(self.folder)[0].state, "sum_ok")
        self.path.write_bytes(self.DATA + b"x")
        flashed = []

        def flash(command):
            flashed.append(Path(command[command.index("flash") + 1]).read_bytes())
            return 0, ERASED

        result, _, _, questions = run_job(gui.flash_work(self.path), [(0, "probe"), flash])
        self.assertEqual((result, flashed), ("done", [self.DATA + b"x"]))
        self.assertIn("differs", questions[0])

    def test_every_question_can_stop(self):
        for stop_at in ("LinuxCNC is closed", "BOOT_M0"):
            result, _, commands, _ = run_job(gui.flash_work(self.path), answer=lambda text: stop_at not in text)
            self.assertEqual((result, commands), ("stopped", []))

    def test_no_programmer_or_pyocd(self):
        for reply, expected in (((0, "No available debug probes are connected\n"), "No programmer found"), ((1, "No module named pyocd"), "pyocd is missing"),
                                (FileNotFoundError("pyocd"), "pyocd is missing")):
            result, text, commands, _ = run_job(gui.flash_work(self.path), [reply])
            self.assertEqual((result, len(commands)), ("failed", 1))
            self.assertIn(expected, text)

    def test_flash_failure(self):
        for reply in ((1, ERASED), (0, "no probe"), (0, "0001234 E Flash verify failed [flash]\n0001300 I " + ERASED),
                      (0, "0001300 I " + ERASED + "0001400 E Probe lost [session]\n")):
            result, text, _, _ = run_job(gui.flash_work(self.path), [(0, "probe"), reply])
            self.assertEqual(result, "failed")
            self.assertIn("may be incomplete", text)

    def test_error_after_flashing_is_harmless(self):
        output = "0001300 I " + ERASED + "0001400 E Error during board uninit: [session]\n"
        self.assertEqual(run_job(gui.flash_work(self.path), [(0, "probe"), (0, output)])[0], "done")

    def test_command_matches_guide(self):
        """Befehl je System wie in flashen.md und flashing.md, nur der Ort der Datei und des Programms ist ein anderer."""
        self.patch(gui.Path, "home", return_value=self.folder)
        self.patch(gui, "has_module", return_value=False)
        with mock.patch.object(gui, "WINDOWS", True):
            windows = gui.flash_command("FILE")
        with mock.patch.object(gui, "WINDOWS", False):
            self.assertEqual(gui.flash_command("FILE")[0], "pyocd")
            own = self.folder / "pyocd-env" / "bin" / "pyocd"
            own.parent.mkdir(parents=True)
            own.touch()
            linux = gui.flash_command("FILE")
        self.assertEqual(windows, "py -m pyocd flash FILE --target mimxrt1050_quadspi -e sector -v".split())
        self.assertEqual(linux, [str(own), *"flash FILE --target mimxrt1050_quadspi -e sector --no-reset -v".split()])
        for guide in ("DE/flashen.md", "EN/flashing.md"):
            text = (ROOT / "docs" / guide).read_text(encoding="utf-8")
            commands = [line.split() for line in re.findall(r"^ *((?:py -m|~/pyocd-env/bin/)\s*pyocd flash .*)$", text, re.M)]
            self.assertEqual([c[c.index("flash") + 2:] for c in commands], [windows[5:], linux[3:]], guide)

    def test_pyocd_of_running_python(self):
        """Frisch über die Seite "Pakete" installiert, ohne Neustart. ~/pyocd-env geht unter Linux vor."""
        self.patch(gui.Path, "home", return_value=self.folder)
        self.patch(gui, "has_module", return_value=True)
        for windows in (True, False):
            with mock.patch.object(gui, "WINDOWS", windows):
                self.assertEqual(gui.pyocd(), [sys.executable, "-m", "pyocd"])
        own = self.folder / "pyocd-env" / "bin" / "pyocd"
        own.parent.mkdir(parents=True)
        own.touch()
        with mock.patch.object(gui, "WINDOWS", False):
            self.assertEqual(gui.pyocd(), [str(own)])

    def test_enclosed_files(self):
        """Firmware/SHA256SUMS passt zu den beiliegenden Dateien, im öffentlichen Repo zu der einen."""
        files = gui.firmware_files()
        self.assertEqual([f.path.name for f in files if f.state not in ("sum_ok", "sum_old")], [])
        versions = {f.path.name: f.version for f in files}
        self.assertEqual(versions["remora-reworked-rt1052-v11.bin"], "reworked-v11 (5637bad4)")
        self.assertEqual(set(gui.read_sums(gui.FIRMWARE)), set(versions))
        public = ROOT / "oeffentlich" / "Firmware"
        if public.is_dir():
            entry, = gui.read_sums(public).items()
            self.assertEqual(entry, (entry[0], gui.read_sums(gui.FIRMWARE)[entry[0]]))

    def test_superseded_is_only_a_note(self):
        data = b"Version: v5"
        (self.folder / "v5.bin").write_bytes(data)
        (self.folder / "SHA256SUMS").write_text(f"# superseded: v5.bin\n{hashlib.sha256(data).hexdigest()}  v5.bin\n", encoding="utf-8")
        entry = gui.firmware_files(self.folder)[-1]
        self.assertEqual(entry.state, "sum_old")
        self.assertEqual(list(gui.read_sums(self.folder)), ["v5.bin"])

    def test_version_without_text_is_file_name(self):
        self.assertEqual(gui.inspect(self.folder / "alt.bin", b"nothing").version, "alt.bin")


class SerialTest(Base):
    def test_only_reads(self):
        log = []

        class FakeSerial:
            in_waiting = 0

            def __init__(self, port=None, baudrate=None, timeout=None):
                log.append(("new", port, baudrate))
                self.chunks = [b"Version: \xc3", b"\xbc\r\n\x1b[2J"]

            def __setattr__(self, name, value):
                if name in ("dtr", "rts", "port"):
                    log.append((name, value))
                object.__setattr__(self, name, value)

            def open(self):
                log.append(("open",))

            def read(self, _):
                if self.chunks:
                    return self.chunks.pop(0)
                jobs.current.stop()
                return b""

            def close(self):
                log.append(("close",))

        with mock.patch.dict(sys.modules, {"serial": types.SimpleNamespace(Serial=FakeSerial)}):
            jobs = gui.Jobs()
            ready = threading.Event()
            work = gui.serial_work("PORT")
            job = jobs.start(lambda job: (ready.wait(), work(job)))
            ready.set()
            job.thread.join(20)
        text = "".join(event[1] for event in iter(job.events.get_nowait, ("end", "stopped")))
        self.assertIn("Version: ü\n?[2J", text)
        # ohne Port angelegt, also geschlossen, und erst nach dem Abschalten von DTR und RTS geöffnet. write() gibt es nicht
        self.assertEqual(log[0], ("new", None, 115200))
        self.assertEqual(set(log[1:4]), {("port", "PORT"), ("dtr", False), ("rts", False)})
        self.assertEqual(log[4:], [("open",), ("close",)])

    def test_baud_rate_of_firmware(self):
        header = (ROOT / "Remora-RT1052-cpp" / "board" / "board.h").read_text(encoding="utf-8")
        self.assertEqual(re.findall(r"#define BOARD_DEBUG_UART_BAUDRATE \((\d+)U\)", header), [str(gui.BAUD)])


class JobTest(Base):
    def test_one_at_a_time(self):
        release, jobs = threading.Event(), gui.Jobs()
        job = jobs.start(lambda job: release.wait(20))
        second = mock.Mock()
        try:
            with self.assertRaises(gui.Problem):
                jobs.start(second)
        finally:
            release.set()
            job.thread.join()
        second.assert_not_called()
        jobs.start(second).thread.join()
        second.assert_called_once()

    def test_output_and_exit_code(self):
        results = []
        job = gui.Job(lambda job: results.append(job.run([sys.executable, "-c", "import sys; print('ä'); print('b', file=sys.stderr); sys.exit(3)"])))
        job.thread.join(20)
        code, output = results[0]
        self.assertEqual((code, output.split()), (3, ["ä", "b"]))

    def test_stop_ends_process(self):
        job = gui.Job(lambda job: job.run([sys.executable, "-c", "import time; print('x'); time.sleep(60)"]))
        self.assertEqual(job.events.get(timeout=20)[0], "text")
        self.assertTrue(job.stop())
        job.thread.join(20)
        self.assertFalse(job.thread.is_alive())
        self.assertEqual({event[0] for event in iter(job.events.get_nowait, ("end", "stopped"))} - {"text"}, set())

    def test_writing_cannot_be_stopped(self):
        writing, release = threading.Event(), threading.Event()

        def work(job):
            job.begin_writing()
            writing.set()
            release.wait(20)

        job = gui.Job(work)
        writing.wait(20)
        self.assertFalse(job.stop())
        self.assertFalse(job.stopped.is_set())
        release.set()
        job.thread.join()
        self.assertEqual(job.events.get(), ("end", "done"))

    def test_stop_while_asking(self):
        job = gui.Job(lambda job: (job.confirm("?"), job.begin_writing()))
        self.assertEqual(job.events.get(timeout=20)[0], "ask")
        job.stop()
        job.thread.join(20)
        self.assertEqual((job.events.get(timeout=1), job.writing), (("end", "stopped"), False))

    def test_unexpected_error_is_shown(self):
        job = gui.Job(lambda job: 1 / 0)
        job.thread.join()
        self.assertIn("ZeroDivisionError", job.events.get()[1])
        self.assertEqual(job.events.get(), ("end", "failed"))


class PackagesTest(Base):
    def setUp(self):
        super().setUp()
        self.present = {"serial", "webview"}
        self.patch(gui, "has_module", side_effect=lambda name: name in self.present)
        self.patch(gui.Path, "home", return_value=self.folder)
        self.which.side_effect = lambda name: name if Path(name).is_file() else None
        self.patch(gui, "can_install", return_value=True)

    def test_installs_only_missing(self):
        """Der Befehl nennt genau die fehlenden Pakete. Danach findet das laufende Programm sie."""
        def install(command):
            self.present |= {"tftpy", "pyocd"}
            return 0, ""

        invalidate = self.patch(gui.importlib, "invalidate_caches")
        result, text, commands, questions = run_job(gui.install_work, [install])
        self.assertEqual(result, "done")
        self.assertEqual(commands, [([sys.executable, "-m", "pip", "install", "tftpy", "pyocd==0.47.0"], False)])
        self.assertEqual(len(questions), 1)
        for expected in ("tftpy", "pyocd==0.47.0", sys.prefix):
            self.assertIn(expected, questions[0])
        self.assertIn("No restart is needed", text)
        invalidate.assert_called_once()

    def test_all_packages(self):
        self.present.clear()
        self.assertEqual([package.spec for package in gui.missing_packages()], ["tftpy", "pyserial", "pyocd==0.47.0", "pywebview==6.2.1"])
        for guide in ("DE/flashen.md", "EN/flashing.md"):
            self.assertIn("pip install pyocd==0.47.0", (ROOT / "docs" / guide).read_text(encoding="utf-8"))

    def test_hint_if_restart_is_needed(self):
        _, text, _, _ = run_job(gui.install_work, [(0, "")])
        self.assertIn("not found yet: tftpy, pyocd", text)
        self.assertNotIn("No restart", text)

    def test_no_install_without_confirmation_or_need(self):
        self.assertEqual(run_job(gui.install_work, answer=False)[::2], ("stopped", []))
        self.present |= {"tftpy", "pyocd"}
        result, text, commands, questions = run_job(gui.install_work)
        self.assertEqual((result, commands, questions), ("done", [], []))
        self.assertIn("Nothing is missing", text)

    def test_failed_install(self):
        result, text, _, _ = run_job(gui.install_work, [(1, "")])
        self.assertEqual(result, "failed")
        self.assertIn("error 1", text)

    def test_pyocd_in_own_environment(self):
        own = self.folder / "pyocd-env" / "bin" / "pyocd"
        own.parent.mkdir(parents=True)
        own.touch()
        for windows, missing in ((False, ["tftpy"]), (True, ["tftpy", "pyocd"])):
            with mock.patch.object(gui, "WINDOWS", windows):
                self.assertEqual([package.name for package in gui.missing_packages()], missing)


class SystemPythonTest(Base):
    def test_never_into_system_python(self):
        """Außerhalb einer Umgebung installiert das Programm unter Linux nichts und zeigt nur Befehle."""
        self.patch(gui, "has_module", return_value=False)
        self.which.side_effect = lambda name: None
        self.patch(sys, "base_prefix", "/usr")
        for windows, prefix, allowed in ((False, "/usr", False), (False, "/home/x/remora-env", True), (True, "/usr", True)):
            with mock.patch.object(gui, "WINDOWS", windows), mock.patch.object(sys, "prefix", prefix):
                self.assertEqual(gui.can_install(), allowed)
                shown = gui.Api(None).packages()
                self.assertEqual(shown["can_install"], allowed)
                self.assertEqual([command for _, command in shown["commands"]], [] if windows else [
                    *([] if allowed else ["python3 -m venv --system-site-packages ~/remora-env",
                                          "~/remora-env/bin/python -m pip install tftpy pyserial pyocd==0.47.0 pywebview==6.2.1"]),
                    "sudo apt install build-essential",
                    "sudo apt install python3-venv python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-webkit2-4.1"])
                result, text, commands, questions = run_job(gui.install_work, [(0, "")])
                self.assertEqual((result, len(commands), len(questions)), ("done", 1, 1) if allowed else ("failed", 0, 0))
                if not allowed:
                    self.assertIn("belongs to the system", text)

    def test_old_webview_does_not_count(self):
        """Debian 12 hat Version 3, ohne FileDialog."""
        for module, expected in ((types.SimpleNamespace(), False), (types.SimpleNamespace(FileDialog=1), True), (None, False)):
            with mock.patch.dict(sys.modules, {"webview": module}):
                self.assertEqual(gui.load_webview() is not None, expected)

    def test_forbidden_commands(self):
        """Der Code ruft sudo nie auf, apt steht nur in den Befehlen zum Kopieren."""
        source = Path(gui.__file__).read_text(encoding="utf-8")
        self.assertNotIn("break-system-packages", source)
        self.assertEqual(re.findall(r".*[\"']sudo.*", source), [f'APT_COMPILER = "{gui.APT_COMPILER}"', f'APT_WINDOW = "{gui.APT_WINDOW}"'])


class Switched(Exception):
    """Statt os.execve, das nicht zurückkommt."""


class EnvironmentTest(Base):
    """Start ohne pywebview. Nachgestellt ist Linux, installiert wird nichts."""
    WEBVIEW = object()

    def setUp(self):
        super().setUp()
        self.patch(gui, "WINDOWS", False)
        self.patch(gui, "ENV", self.folder / "remora-env")
        self.python = self.folder / "remora-env" / "bin" / "python"
        self.ready = False
        self.commands, self.failing = [], None
        self.load = self.patch(gui, "load_webview", return_value=None)
        self.inside = self.patch(gui, "in_environment", return_value=False)
        self.execve = self.patch(gui.os, "execve", side_effect=Switched)
        self.input = self.patch(gui, "input", create=True, return_value="n")
        self.printed = self.patch(gui, "print", create=True)
        self.patch(gui.subprocess, "run", side_effect=self.fake_run)
        environment = mock.patch.dict(os.environ)
        environment.start()
        self.addCleanup(environment.stop)
        os.environ.pop(gui.SWITCHED, None)

    def create(self, ready):
        self.python.parent.mkdir(parents=True, exist_ok=True)
        self.python.touch()
        self.ready = ready

    def fake_run(self, command, **_):
        if "-c" in command:
            return mock.Mock(returncode=0 if self.ready else 1)
        self.commands.append(command)
        if command[2] == self.failing:
            return mock.Mock(returncode=1)
        self.create(command[2] == "pip")
        return mock.Mock(returncode=0)

    def test_switches_to_existing_environment(self):
        self.create(True)
        for webview in (None, self.WEBVIEW):  # im Python des Systems immer, dort lässt sich nichts nachinstallieren
            self.load.return_value = webview
            with self.assertRaises(Switched):
                gui.find_webview()
            path, arguments, environment = self.execve.call_args.args
            self.assertEqual(path, self.python)
            self.assertEqual(arguments[:2], [str(self.python), str(Path(gui.__file__).resolve())])
            self.assertEqual(environment[gui.SWITCHED], "1")
        self.input.assert_not_called()
        self.assertEqual(self.commands, [])

    def test_no_endless_loop(self):
        """Findet das Programm nach dem Wechsel trotzdem kein pywebview, endet es mit einer Erklärung."""
        self.create(True)
        os.environ[gui.SWITCHED] = "1"
        with self.assertRaises(SystemExit) as caught:
            gui.find_webview()
        self.assertIn("without pywebview", str(caught.exception))
        self.execve.assert_not_called()
        self.input.assert_not_called()

    def test_stays_where_everything_is(self):
        """In irgendeiner eigenen Umgebung mit pywebview, und im System, wenn ~/remora-env nichts nützt."""
        self.load.return_value = self.WEBVIEW
        self.assertIs(gui.find_webview(), self.WEBVIEW)
        self.create(False)
        self.assertIs(gui.find_webview(), self.WEBVIEW)
        self.create(True)
        self.inside.return_value = True
        self.assertIs(gui.find_webview(), self.WEBVIEW)
        self.execve.assert_not_called()

    def test_creates_environment_after_question(self):
        self.input.return_value = "y"
        self.create(False)  # zum Beispiel nur mit tftpy angelegt, ohne Zugriff auf die Pakete des Systems
        with self.assertRaises(Switched):
            gui.find_webview()
        self.assertEqual(self.commands, [[sys.executable, "-m", "venv", "--system-site-packages", str(self.folder / "remora-env")],
                                         [str(self.python), "-m", "pip", "install", "pywebview==6.2.1"]])
        self.assertIn("gir1.2-webkit2-4.1", self.printed.call_args.args[0])

    def test_nothing_without_consent(self):
        for answer in ("", "n", EOFError()):
            self.input.side_effect = [answer]
            with self.assertRaises(SystemExit):
                gui.find_webview()
        self.assertEqual(self.commands, [])
        self.execve.assert_not_called()

    def test_failed_command(self):
        for self.failing, count in (("venv", 1), ("pip", 2)):
            self.commands.clear()
            self.input.return_value = "j"
            with self.assertRaises(SystemExit):
                gui.find_webview()
            self.assertEqual(len(self.commands), count)
        self.execve.assert_not_called()

    def test_windows_only_names_command(self):
        with mock.patch.object(gui, "WINDOWS", True), self.assertRaises(SystemExit) as caught:
            gui.find_webview()
        self.assertIn("-m pip install pywebview==6.2.1", str(caught.exception))
        self.assertEqual(self.commands, [])


class FakeWindow:
    """Die Dialoge des Systems geben chosen zurück."""
    def __init__(self):
        self.chosen, self.asked, self.title, self.destroyed = None, [], None, False

    def create_file_dialog(self, kind, **options):
        self.asked.append((kind, options))
        return self.chosen

    def set_title(self, title):
        self.title = title

    def destroy(self):
        self.destroyed = True


class ApiTest(Base):
    """Alles, was die Seite aufruft, mit denselben Namen."""
    def setUp(self):
        super().setUp()
        self.api = gui.Api(types.SimpleNamespace(FOLDER="folder", SAVE="save"))
        self.window = self.api._window = FakeWindow()
        self.page = gui.PAGE.read_text(encoding="utf-8")

    def follow(self, answer=True):
        """Wie follow() in der Seite. Gibt (Ergebnis, Text, Fragen) zurück."""
        text, questions, deadline = "", [], time.monotonic() + 20
        while time.monotonic() < deadline:
            news = self.api.poll()
            text += news["text"]
            if news["ask"]:
                questions.append(news["ask"]["text"])
                self.api.answer(news["ask"]["id"], answer)
            if news["end"]:
                return news["end"], text, questions
            threading.Event().wait(0.01)
        self.fail("kein Ende")

    def test_page_and_api_fit(self):
        """Die Seite ruft nur auf, was es gibt, und umgekehrt. Alles geht als JSON hinaus."""
        called = set(re.findall(r"(?:call|run)\('(\w+)'", self.page)) | set(re.findall(r"pywebview\.api\.(\w+)\(", self.page))
        self.assertEqual(called, {name for name in dir(self.api) if not name.startswith("_")})
        state = json.loads(json.dumps(self.api.state()))
        self.assertEqual((state["language"], state["languages"]), (1, ["Deutsch", "English"]))
        used = set(re.findall(r'data-text="(\w+)"', self.page)) | set(re.findall(r"\btexts\.(\w+)", self.page))
        used |= {"task_config", "col_version", "col_file", "col_sum", "ready", "running", "writing", "done", "stopped", "failed"}
        self.assertEqual(used - set(state["texts"]), set())
        ids = re.findall(r'\bid="([\w-]+)"', self.page)
        self.assertEqual(len(ids), len(set(ids)))
        self.assertEqual(set(re.findall(r"\$\('([\w-]+)'\)", self.page)) - set(ids), set())

    def test_page_is_local_and_safe(self):
        """Nichts aus dem Internet, kein HTML aus Texten."""
        forbidden = r"https?:|//\w+\.|@import|url\(|<link|src=|innerHTML|outerHTML|insertAdjacentHTML|document\.write|eval\("
        self.assertEqual(re.findall(forbidden, self.page), [])
        self.assertLessEqual(max(map(len, self.page.splitlines())), 140)

    def test_language(self):
        self.assertEqual(self.api.set_language(0)["texts"]["upload"], "Prüfen und hochladen")
        self.assertEqual((gui.language, self.window.title), (0, "Remora-Board"))

    def test_config(self):
        self.assertEqual(self.api.configs()["names"], [])
        self.assertEqual(self.api.choose_folder()["folder"], "No folder chosen yet")  # Dialog abgebrochen
        (self.folder / "meine.txt").write_bytes(CONFIG)
        self.window.chosen = (str(self.folder),)
        self.assertEqual(self.api.choose_folder(), {"folder": str(self.folder), "names": ["meine.txt"], "note": ""})
        self.assertEqual(self.window.asked[-1][0], "folder")
        self.assertEqual(self.api.start_config("", True), {"error": "Choose an entry in the list first."})
        self.assertIn("error", self.api.start_config("../meine.txt", True))
        for upload, questions in ((False, 0), (True, 1)):
            with mock.patch.object(gui.Job, "run", return_value=(0, PASSED)):
                self.assertEqual(self.api.start_config("meine.txt", upload), {})
                result, _, asked = self.follow()
            self.assertEqual((result, len(asked), len(sent)), ("done", questions, questions))

    def test_empty_folder_is_explained(self):
        self.api._folder = self.folder
        self.assertIn("no matching .txt", self.api.configs()["note"])

    def test_refused_question_writes_nothing(self):
        (self.folder / "meine.txt").write_bytes(CONFIG)
        self.api._folder = self.folder
        with mock.patch.object(gui.Job, "run", return_value=(0, PASSED)):
            self.api.start_config("meine.txt", True)
            self.assertEqual(self.follow(answer="false")[0], "stopped")  # nur ein echtes true zählt
        self.assertEqual(sent, [])

    def test_firmware(self):
        self.patch(gui, "firmware_files", return_value=[gui.Firmware(self.folder / "a.bin", "v1", "ab" * 32, "sum_wrong")])
        self.assertEqual(self.api.firmware(), [{"name": "a.bin", "version": "v1", "state": "sum_wrong",
                                                "sum": "abababababababab…  differs, the file may be damaged"}])
        self.assertIn("error", self.api.start_flash(""))
        (self.folder / "a.bin").write_bytes(b"x")
        self.assertEqual(self.api.start_flash("a.bin"), {})
        result, _, questions = self.follow(answer=False)
        self.assertEqual((result, len(questions)), ("stopped", 1))

    def test_ports(self):
        with mock.patch.object(gui, "serial_ports", return_value=["COM1"]):
            self.assertEqual(self.api.ports(), {"ports": ["COM1"], "note": ""})
        with mock.patch.dict(sys.modules, {"serial": None, "serial.tools": None}):
            self.assertIn("pyserial is missing", self.api.ports()["note"])
        self.assertEqual(self.api.start_serial(""), {"error": "Choose a serial port first."})

    def test_other_tasks(self):
        for start, name, arguments in ((self.api.start_network, "network_work", ()), (self.api.start_build, "build_work", ()),
                                       (self.api.start_install, "install_work", ()), (self.api.start_serial, "serial_work", ("COM1",))):
            work = lambda job: job.say("ran", name)
            with mock.patch.object(gui, name, mock.Mock(return_value=work) if arguments else work):
                self.assertEqual(start(*arguments), {})
            self.assertEqual(self.follow()[:2], ("done", f"ran {name}\n"))

    def test_one_at_a_time_and_stop(self):
        self.api._start(lambda job: job.stopped.wait(20) and job.confirm("?"))
        self.assertEqual(self.api.start_build(), {"error": "Another task is still running."})
        self.api.stop()
        self.assertEqual(self.follow()[0], "stopped")

    def test_old_answer_does_nothing(self):
        self.api._start(lambda job: (job.confirm("1"), job.confirm("2")))
        while not (first := self.api.poll()["ask"]):
            pass
        self.api.answer(first["id"], True)
        self.api.answer(first["id"], True)  # Doppelklick
        while not (second := self.api.poll()["ask"]):
            pass
        self.api.answer(first["id"], True)
        threading.Event().wait(0.3)
        self.assertTrue(self.api._jobs.busy)
        self.api.answer(second["id"], True)
        self.assertEqual(self.follow()[0], "done")

    def test_much_output_comes_in_parts(self):
        self.api._start(lambda job: [job.say("x" * 999) for _ in range(1000)])
        self.api._jobs.current.thread.join()
        self.assertLess(len(self.api.poll()["text"]), gui.POLL_TEXT + 1001)
        self.follow()
        self.window.chosen = str(self.folder / "ausgabe.txt")  # gespeichert wird alles
        self.assertEqual(self.api.save(), {})
        self.assertEqual(len((self.folder / "ausgabe.txt").read_text(encoding="utf-8")), 1_000_000)

    def test_save(self):
        self.assertEqual(self.api.save(), {})
        path = self.folder / "ausgabe.txt"
        path.write_text("alt")
        self.window.chosen = (str(path),)
        self.api._output = ["neu ä\n"]
        with mock.patch.object(gui, "WINDOWS", False):  # GTK fragt nicht selbst
            result = self.api.save()
        self.assertEqual((path.read_text(), result["exists"]), ("alt", str(path)))
        self.assertIn("already exists", result["ask"])
        self.assertEqual(self.api.save_to(result["exists"]), {})
        self.assertEqual(path.read_text(encoding="utf-8"), "neu ä\n")
        self.assertIn("error", self.api.save_to(str(self.folder / "fehlt" / "x.txt")))

    def test_close(self):
        self.assertTrue(self.api._closing())  # nichts läuft
        self.api._start(lambda job: job.stopped.wait(20))
        self.assertTrue(self.api._closing())  # läuft, wird abgebrochen
        self.follow()

        writing, release = threading.Event(), threading.Event()
        self.addCleanup(release.set)
        self.api._start(lambda job: (job.begin_writing(), writing.set(), release.wait(20)))
        writing.wait(20)
        self.assertFalse(self.api._closing())
        self.assertFalse(self.api._closing())
        news = self.api.poll()
        self.assertEqual((news["close"], news["writing"]), (True, True))
        self.assertFalse(self.api.poll()["close"])  # nur einmal fragen
        self.assertFalse(self.api._closing())
        with mock.patch.object(gui.time, "monotonic", return_value=time.monotonic() + 6):  # die Seite holt nichts mehr ab
            self.assertTrue(self.api._closing())
        self.api.close()
        self.assertTrue(self.window.destroyed and self.api._closing())


class TextTest(Base):
    def test_both_languages(self):
        for key, texts in gui.TEXTS.items():
            german, english = (sorted(set(re.findall(r"\{\w+\}", text))) for text in texts)
            self.assertEqual(german, english, key)
        source = Path(gui.__file__).read_text(encoding="utf-8")
        self.assertEqual(set(re.findall(r'\btr\("(\w+)"', source)) - set(gui.TEXTS), set())

    def test_system_language(self):
        for name, expected in (("de_AT.UTF-8", 0), ("en_US.UTF-8", 1), ("fr_FR", 1), ("C", 1)):
            with mock.patch.dict(os.environ, {"LC_ALL": name}):
                self.assertEqual(gui.system_language(), expected, name)
        with mock.patch.dict(os.environ, {"LC_ALL": "", "LC_MESSAGES": "", "LANG": ""}):
            for name, expected in (("de_DE", 0), ("German_Germany", 0), (None, 1)):
                with mock.patch.object(gui.locale, "getlocale", return_value=(name, None)):
                    self.assertEqual(gui.system_language(), expected, name)


if __name__ == "__main__":
    unittest.main()
