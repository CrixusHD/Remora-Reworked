#!/usr/bin/env python3
"""Oberfläche für die Remora-Boards: Konfiguration prüfen und hochladen, Meldungen lesen, Firmware flashen und bauen.

    python3 tools/remora_gui.py

Anleitung: docs/DE/installation.md, Abschnitt "Oberfläche"
Das Fenster zeigt die Seite remora_gui.html mit pywebview an. Sie ruft die Methoden von Api auf und holt Ereignisse mit poll() ab.
Getestet in tests/test_remora_gui.py, ohne Fenster.
"""
import codecs
import hashlib
import importlib.util
import locale
import os
import queue
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from shutil import which
from typing import NamedTuple

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))
import board_meldungen

WINDOWS = os.name == "nt"
FIRMWARE = REPO / "Firmware"
BAUD = 115200  # BOARD_DEBUG_UART_BAUDRATE in Remora-RT1052-cpp/board/board.h
RESTART_WAIT_S = 10  # so lange nach einem Upload nicht ausschalten (docs/DE/installation.md, Schritt 6)
PAGE = REPO / "tools" / "remora_gui.html"
ENV = Path.home() / "remora-env"  # eigene Umgebung unter Linux, das Python des Systems bleibt unberührt
SWITCHED = "REMORA_GUI_SWITCHED"  # gesetzt nach dem Wechsel in ENV, damit es höchstens einen gibt
POLL_TEXT = 100_000  # Zeichen je Abholen, mehr auf einmal bremst die Seite

# ---------------------------------------------------------------- Texte (Deutsch, Englisch)
TEXTS = {
    "title": ("Remora-Board", "Remora board"),
    "task_config": ("Konfiguration", "Configuration"),
    "task_messages": ("Meldungen", "Messages"),
    "task_flash": ("Firmware flashen", "Flash firmware"),
    "task_build": ("Firmware bauen", "Build firmware"),
    "task_packages": ("Pakete", "Packages"),
    "language": ("Sprache", "Language"),
    "output": ("Ausgabe", "Output"),
    "folder": ("Ordner wählen …", "Choose folder …"),
    "no_folder": ("Noch kein Ordner gewählt", "No folder chosen yet"),
    "config_hint": ("Gelistet werden .txt-Dateien mit einem Eintrag \"Modules\". Vor jedem Hochladen prüft der PC die Datei mit dem Code "
                    "der Firmware, das dauert etwa eine Minute. Mit einem Fehler wird nichts hochgeladen.",
                    "The list shows .txt files with an entry \"Modules\". Before every upload the PC checks the file with the code of the "
                    "firmware, which takes about a minute. With an error, nothing is uploaded."),
    "check": ("Nur prüfen", "Check only"),
    "upload": ("Prüfen und hochladen", "Check and upload"),
    "messages_hint": ("LinuxCNC muss beendet sein, sonst antwortet das Board über das Netz nicht. Gelesen wird nur, am Board ändert sich "
                      "nichts.",
                      "LinuxCNC must be closed, otherwise the board does not reply over the network. This only reads, it changes nothing "
                      "on the board."),
    "read_net": ("Über das Netz lesen", "Read over the network"),
    "port": ("Serielle Schnittstelle:", "Serial port:"),
    "find_ports": ("Neu suchen", "Search again"),
    "no_ports": ("keine gefunden", "none found"),
    "read_serial": ("Seriell mitlesen", "Read from serial port"),
    "serial_hint": ("Seriell braucht einen eigenen Adapter und zeigt nur, was ab jetzt kommt. Für die Startmeldungen erst mitlesen, dann "
                    "das Board einschalten. Meist reicht das Netz.",
                    "Serial needs an adapter of its own and only shows what arrives from now on. For the startup messages, start reading "
                    "first and then switch on the board. Usually the network is enough."),
    "flash_hint": ("Nur für das EC500 mit dem Chip MIMXRT1052. NVEM und EC300 sind mit dieser Firmware ungetestet, Boards mit STM32F407 "
                   "nie flashen. Welche Datei die aktuelle ist, steht in Firmware/README.md. Die HAL-Komponente muss dazu passen.",
                   "Only for the EC500 with the chip MIMXRT1052. NVEM and EC300 are untested with this firmware, never flash boards with "
                   "an STM32F407. Firmware/README.md says which file is the current one. The HAL component must match it."),
    "no_firmware": ("Im Ordner Firmware/ liegt keine .bin-Datei.", "There is no .bin file in the folder Firmware/."),
    "col_version": ("Version", "Version"),
    "col_file": ("Datei", "File"),
    "col_sum": ("SHA-256", "SHA-256"),
    "sum_ok": ("stimmt", "correct"),
    "sum_old": ("stimmt, aber überholt: nicht mehr einspielen", "correct, but superseded: do not use it any more"),
    "sum_missing": ("nicht in der Liste", "not in the list"),
    "sum_wrong": ("weicht ab, die Datei ist vielleicht beschädigt", "differs, the file may be damaged"),
    "flash": ("Flashen …", "Flash …"),
    "build_hint": ("Nur für Änderungen am Quelltext. Braucht MCUXpresso, siehe docs/EN/building-and-testing.md. Das Ergebnis liegt danach "
                   "in build/. Zum Flashen die .bin-Datei in den Ordner Firmware/ kopieren.",
                   "Only for changes to the source code. Needs MCUXpresso, see docs/EN/building-and-testing.md. The result is then in "
                   "build/. To flash it, copy the .bin file to the folder Firmware/."),
    "build": ("Bauen", "Build"),
    "packages_hint": ("Diese Python-Pakete braucht das Programm. Installiert werden sie hier: {place}",
                      "The program needs these Python packages. They are installed here: {place}"),
    "packages_system": ("Dieses Python gehört zum System, hier wird nichts installiert. Mit den ersten beiden Befehlen im Terminal eine "
                        "eigene Umgebung anlegen. Danach das Programm neu starten, es wechselt von selbst dorthin.",
                        "This Python belongs to the system, nothing is installed here. Create an environment of its own in the terminal "
                        "with the first two commands. Then restart the program, it switches there by itself."),
    "use_tftpy": ("Konfiguration hochladen", "Uploading the configuration"),
    "use_pyserial": ("Meldungen über einen seriellen Adapter lesen", "Reading the messages with a serial adapter"),
    "use_pyocd": ("Firmware flashen", "Flashing the firmware"),
    "use_pywebview": ("Dieses Fenster", "This window"),
    "use_g++": ("Konfiguration prüfen, kein Python-Paket", "Checking the configuration, not a Python package"),
    "present": ("vorhanden", "installed"),
    "missing": ("fehlt", "missing"),
    "install": ("Fehlende installieren …", "Install missing …"),
    "terminal_hint": ("Diese Befehle führt das Programm nicht aus. Bei Bedarf selbst im Terminal eingeben:",
                      "The program does not run these commands. If needed, enter them in the terminal yourself:"),
    "command_env": ("Eigene Umgebung", "Environment of its own"),
    "command_g++": ("Konfiguration prüfen (g++)", "Checking the configuration (g++)"),
    "command_gtk": ("Fenster (GTK)", "Window (GTK)"),
    "copy": ("Kopieren", "Copy"),
    "copied": ("Kopiert", "Copied"),
    "ask_install": ("Diese Pakete aus dem Internet laden und installieren?\n\n{packages}\n\nDazu kommen die Pakete, die sie selbst "
                    "brauchen.\n\nZiel: {place}",
                    "Download these packages from the internet and install them?\n\n{packages}\n\nThe packages they depend on are "
                    "installed as well.\n\nTarget: {place}"),
    "nothing_missing": ("Es fehlt nichts.", "Nothing is missing."),
    "installed": ("Installiert. Ein Neustart ist nicht nötig.", "Installed. No restart is needed."),
    "restart": ("Installiert, aber noch nicht gefunden: {packages}. Bitte das Programm schließen und neu starten.",
                "Installed but not found yet: {packages}. Please close the program and start it again."),
    "ok": ("OK", "OK"),
    "cancel": ("Abbrechen", "Cancel"),
    "continue": ("Weiter", "Continue"),
    "close_anyway": ("Trotzdem schließen", "Close anyway"),
    "overwrite": ("{name} gibt es schon. Überschreiben?", "{name} already exists. Overwrite it?"),
    "older_output": ("[Älteres steht nur in der gespeicherten Ausgabe]", "[Older text is only in the saved output]"),
    "stop": ("Abbrechen", "Stop"),
    "save": ("Ausgabe speichern …", "Save output …"),
    "ready": ("Bereit", "Ready"),
    "running": ("Läuft …", "Running …"),
    "writing": ("Schreibt auf das Board. Nicht ausschalten!", "Writing to the board. Do not switch it off!"),
    "done": ("Fertig", "Done"),
    "stopped": ("Abgebrochen", "Stopped"),
    "failed": ("Fehlgeschlagen, siehe Ausgabe", "Failed, see the output"),
    "error": ("FEHLER: {text}", "ERROR: {text}"),
    "busy": ("Es läuft schon ein Vorgang.", "Another task is still running."),
    "choose_first": ("Erst einen Eintrag in der Liste wählen.", "Choose an entry in the list first."),
    "choose_port": ("Erst eine Schnittstelle wählen.", "Choose a serial port first."),
    "no_configs": ("In diesem Ordner liegt keine passende .txt-Datei.", "There is no matching .txt file in this folder."),
    "no_compiler": ("g++ fehlt, damit lässt sich die Konfiguration nicht prüfen. Unter Debian: sudo apt install build-essential",
                    "g++ is missing, so the configuration cannot be checked. On Debian: sudo apt install build-essential"),
    "no_tftpy": ("Das Python-Paket tftpy fehlt. Installieren lässt es sich unter \"Pakete\".",
                 "The Python package tftpy is missing. You can install it under \"Packages\"."),
    "no_pyserial": ("Das Python-Paket pyserial fehlt. Installieren lässt es sich unter \"Pakete\".",
                    "The Python package pyserial is missing. You can install it under \"Packages\"."),
    "no_pyocd": ("pyocd fehlt oder startet nicht. Siehe \"Pakete\" und docs/DE/flashen.md, Schritt 5.",
                 "pyocd is missing or does not start. See \"Packages\" and docs/EN/flashing.md, step 5."),
    "no_probe": ("Kein Programmer gefunden. Nichts geflasht. Siehe docs/DE/flashen.md, Schritt 9.",
                 "No programmer found. Nothing was flashed. See docs/EN/flashing.md, step 9."),
    "checking": ("Prüfe {name} …", "Checking {name} …"),
    "check_ok": ("Prüfung bestanden: {name}", "Check passed: {name}"),
    "check_failed": ("Prüfung nicht bestanden, nichts hochgeladen. Der Grund steht oben.",
                     "The check failed, nothing was uploaded. The reason is above."),
    "ask_upload": ("{name} hat die Prüfung bestanden.\n\n{safety}\n\nNVEM v5 mit nur 2 MB Flash: nicht hochladen, vermutlich wird die "
                   "Firmware überschrieben.\n\nJetzt auf das Board hochladen?",
                   "{name} has passed the check.\n\n{safety}\n\nNVEM v5 with only 2 MB flash: do not upload, this probably overwrites the "
                   "firmware.\n\nUpload to the board now?"),
    "safety": ("Nur weiter, wenn alles stimmt:\n- LinuxCNC ist beendet.\n- Antriebe und Spindel sind stromlos.\n- Die Z-Achse ist gegen "
               "Absacken gesichert.\n- Niemand schaltet das Board währenddessen aus.",
               "Only continue if all of this is true:\n- LinuxCNC is closed.\n- The drives and the spindle have no power.\n- The Z axis is "
               "secured against dropping.\n- Nobody switches off the board in the meantime."),
    "upload_failed": ("Hochladen fehlgeschlagen ({text}). Welche Konfiguration auf dem Board ist, ist damit unklar. Ursache beheben und "
                      "noch einmal hochladen.",
                      "The upload failed ({text}). It is not certain which configuration is on the board now. Fix the cause and upload "
                      "again."),
    "wait": ("{seconds} s warten, das Board noch nicht ausschalten …", "Waiting {seconds} s, do not switch off the board yet …"),
    "ask_flash": ("{version}\n{name}\nPrüfsumme: {state}\n\n{safety}\n\nDie Firmware auf dem Board wird überschrieben. Weiter?",
                  "{version}\n{name}\nChecksum: {state}\n\n{safety}\n\nThe firmware on the board will be overwritten. Continue?"),
    "ask_jumper": ("Diese Schritte jetzt ausführen, Einzelheiten in docs/DE/flashen.md, Schritt 4 und 7:\n\n"
                   "1. Strom aus (24 V am Board).\n"
                   "2. Programmer mit dem Board verbinden: GND, SCK, SWD. Noch kein USB.\n"
                   "3. Brücke zwischen 3V3 und BOOT_M0 setzen. Mit dem Aufdruck auf dem Board vergleichen, nie raten: "
                   "eine falsche Brücke kann das Board zerstören.\n"
                   "4. Strom ein. Das Board meldet sich jetzt nicht im Netz, das ist richtig.\n"
                   "5. Programmer an den USB des PCs stecken.\n\n"
                   "Die Brücke bleibt beim Flashen gesteckt. Alles erledigt, jetzt flashen?",
                   "Do these steps now, details in docs/EN/flashing.md, steps 4 and 7:\n\n"
                   "1. Power off (24 V at the board).\n"
                   "2. Connect the programmer to the board: GND, SCK, SWD. No USB yet.\n"
                   "3. Fit the jumper between 3V3 and BOOT_M0. Compare with the marking on the board, never guess: "
                   "a wrong jumper can destroy the board.\n"
                   "4. Power on. The board does not respond on the network now, this is correct.\n"
                   "5. Connect the programmer to the USB of the PC.\n\n"
                   "The jumper stays in place while flashing. Everything done, flash now?"),
    "flash_ok": ("Geflasht. Jetzt:\n1. Strom aus.\n2. Programmer am USB und am Board abziehen.\n3. Brücke abziehen.\n4. Strom ein.\n"
                 "5. Unter \"Meldungen\" die Version prüfen: {version}",
                 "Flashed. Now:\n1. Power off.\n2. Disconnect the programmer from USB and from the board.\n3. Remove the jumper.\n4. Power "
                 "on.\n5. Check the version under \"Messages\": {version}"),
    "flash_failed": ("pyocd meldet einen Fehler, oder die Zeile mit \"Erased\" fehlt. Die Firmware kann unvollständig sein. Weiter mit "
                     "docs/DE/flashen.md, Schritt 9.",
                     "pyocd reports an error, or the line with \"Erased\" is missing. The firmware may be incomplete. Continue with "
                     "docs/EN/flashing.md, step 9."),
    "exit_code": ("Der Befehl endete mit Fehler {code}.", "The command ended with error {code}."),
    "serial_open": ("{port}, {baud} Baud. Mitlesen läuft bis \"Abbrechen\".", "{port}, {baud} baud. Reading until \"Stop\"."),
    "close_writing": ("ACHTUNG: Es wird gerade auf das Board geschrieben!\n\nSchließt du das Fenster, läuft das Schreiben unsichtbar "
                      "weiter. Du siehst dann nicht, ob es geklappt hat und wann das Board wieder ausgeschaltet werden darf.\n\nTrotzdem "
                      "schließen?",
                      "WARNING: The board is being written to right now!\n\nIf you close the window, writing continues invisibly. You will "
                      "not see whether it worked and when the board may be switched off again.\n\nClose anyway?"),
    # ohne Fenster, im Terminal
    "no_window_windows": ("Für das Fenster fehlt das Python-Paket pywebview. Installieren und danach noch einmal starten:\n\n    {command}",
                          "The window needs the Python package pywebview. Install it and then start again:\n\n    {command}"),
    "no_window": ("Für das Fenster fehlt das Python-Paket pywebview (Version 6). Es kommt in eine eigene Umgebung, das Python des Systems "
                  "bleibt, wie es ist.\nDiese Befehle würden jetzt laufen, der zweite lädt aus dem Internet:\n\n{commands}\n\nDazu braucht "
                  "es diese Pakete von Debian. Fehlt etwas davon, erst in einem anderen Terminal installieren:\n\n    {apt}\n",
                  "The window needs the Python package pywebview (version 6). It goes into an environment of its own, the Python of the "
                  "system stays as it is.\nThese commands would run now, the second one downloads from the internet:\n\n{commands}\n\nThis "
                  "needs the following packages from Debian. If one is missing, install it in another terminal first:\n\n    {apt}\n"),
    "ask_env": ("Jetzt ausführen? [j/N] ", "Run them now? [y/N] "),
    "env_failed": ("Ohne pywebview lässt sich das Fenster nicht öffnen. Die Befehle stehen oben, oder in docs/DE/installation.md, "
                   "Abschnitt \"Oberfläche statt Befehle\".",
                   "The window cannot be opened without pywebview. The commands are above, or in docs/EN/installation.md, section "
                   "\"Graphical interface instead of commands\"."),
    "no_gtk": ("Das Fenster lässt sich nicht öffnen: {text}\n\nUnter Debian meist mit diesen Befehlen zu beheben:\n\n    {apt}\n    {env}",
               "The window cannot be opened: {text}\n\nOn Debian these commands usually fix it:\n\n    {apt}\n    {env}"),
}
LANGUAGES = ("Deutsch", "English")
language = 1


def system_language():
    """0 Deutsch, 1 Englisch"""
    name = next(filter(None, map(os.environ.get, ("LC_ALL", "LC_MESSAGES", "LANG"))), None) or locale.getlocale()[0] or ""
    return 0 if name.lower().startswith(("de", "german")) else 1


def tr(key, **values):
    return TEXTS[key][language].format(**values)


# ---------------------------------------------------------------- Vorgänge im Hintergrund
class Problem(Exception):
    """Fehler mit fertigem Text für den Anwender."""


class Stopped(Exception):
    pass


class Job:
    """Ein Vorgang in einem eigenen Thread. events: ("text", str), ("ask", str, antwort), zuletzt ("end", "done" | "stopped" | "failed")."""

    def __init__(self, work):
        self.events = queue.Queue()
        self.stopped = threading.Event()
        self.lock = threading.Lock()
        self.writing = False  # ab hier nicht mehr abbrechen
        self.finished = False
        self.process = None
        # kein daemon: Schließt der Anwender das Fenster, wird ein laufender Schreibvorgang noch zu Ende gebracht
        self.thread = threading.Thread(target=self._run, args=(work,))
        self.thread.start()

    def _run(self, work):
        result = "failed"
        try:
            work(self)
            result = "done"
        except Stopped:
            result = "stopped"
        except Problem as error:
            self.say(tr("error", text=error))
        except Exception as error:  # alles andere muss auch im Fenster ankommen
            self.say(tr("error", text=f"{type(error).__name__}: {error}"))
        finally:
            self.finished = True
            self.events.put(("end", result))

    def text(self, text):
        """Ausgabe ohne Zeilenende. Steuerzeichen könnten die Anzeige stören."""
        self.events.put(("text", board_meldungen.readable(text.replace("\r", "").encode("utf-8", "replace"))))

    def say(self, *parts):
        self.text(" ".join(map(str, parts)) + "\n")

    def confirm(self, text):
        """Fragt den Anwender. Ohne Zustimmung endet der Vorgang hier."""
        answer = queue.Queue()
        self.events.put(("ask", text, answer))
        while not self.stopped.is_set():
            try:
                if answer.get(timeout=0.1):
                    return
                break
            except queue.Empty:
                pass
        raise Stopped

    def begin_writing(self):
        with self.lock:
            if self.stopped.is_set():
                raise Stopped
            self.writing = True

    def stop(self):
        """False, wenn gerade geschrieben wird."""
        with self.lock:
            if self.writing:
                return False
            self.stopped.set()
            if self.process and self.process.poll() is None:  # samt Unterprozessen, zum Beispiel Compiler
                if WINDOWS:
                    subprocess.run(["taskkill", "/T", "/F", "/PID", str(self.process.pid)], capture_output=True,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
                else:
                    os.killpg(self.process.pid, signal.SIGTERM)
            return True

    def run(self, command):
        """Startet einen Befehl, zeigt seine Ausgabe laufend an und gibt (Exit-Code, Ausgabe) zurück."""
        system = {"creationflags": subprocess.CREATE_NO_WINDOW} if WINDOWS else {"start_new_session": True}
        with self.lock:
            if self.stopped.is_set():
                raise Stopped
            self.process = subprocess.Popen(command, cwd=REPO, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                            env=os.environ | {"PYTHONUNBUFFERED": "1", "PYTHONIOENCODING": "utf-8"}, **system)
        output, decoder = "", codecs.getincrementaldecoder("utf-8")("replace")
        with self.process.stdout as pipe:
            while chunk := pipe.read1(4096):
                text = decoder.decode(chunk)
                output += text
                self.text(text)
        code = self.process.wait()
        if self.stopped.is_set():
            raise Stopped
        return code, output


class Jobs:
    """Lässt nur einen Vorgang zur Zeit zu."""

    def __init__(self):
        self.current = None

    @property
    def busy(self):
        return self.current is not None and not self.current.finished

    def start(self, work):
        if self.busy:
            raise Problem(tr("busy"))
        self.current = Job(work)
        return self.current


def run_tool(job, *command):
    code, _ = job.run([sys.executable, *map(str, command)])
    if code != 0:
        raise Problem(tr("exit_code", code=code))


# ---------------------------------------------------------------- Konfiguration
def config_files(folder):
    """Dateien, die eine Konfiguration des Boards sein können. Auch fehlerhafte, den Fehler nennt dann die Prüfung."""
    found = []
    for path in sorted(Path(folder).glob("*.txt")):
        try:
            if b'"Modules"' in path.read_bytes():
                found.append(path)
        except OSError:
            pass
    return found


def config_work(path, upload):
    """Prüft eine Konfiguration und lädt auf Wunsch genau die geprüften Bytes hoch."""
    def work(job):
        if upload:
            try:
                import upload_config
            except ImportError:
                raise Problem(tr("no_tftpy")) from None
        if not which("g++"):
            raise Problem(tr("no_compiler"))
        config = path.read_bytes()  # das einzige Lesen: geprüft und gesendet wird dieser Stand
        job.say(tr("checking", name=path.name))
        with tempfile.TemporaryDirectory() as folder:
            copy = Path(folder) / path.name
            copy.write_bytes(config)
            code, output = job.run([sys.executable, str(REPO / "tests" / "run.py"), "test_config", "--config", str(copy)])
        if code != 0 or "== eigene Konfiguration: OK" not in output.splitlines():
            raise Problem(tr("check_failed"))
        job.say(tr("check_ok", name=path.name))
        if not upload:
            return
        packet = upload_config.build_packet(config, job.say)
        job.confirm(tr("ask_upload", name=path, safety=tr("safety")))
        job.begin_writing()
        try:
            upload_config.send(packet, job.say)
        except Exception as error:  # tftpy hat eigene Fehlerklassen, dazu kommen Netzwerkfehler
            raise Problem(tr("upload_failed", text=f"{type(error).__name__}: {error}")) from error
        finally:
            job.say(tr("wait", seconds=RESTART_WAIT_S))
            time.sleep(RESTART_WAIT_S)
    return work


# ---------------------------------------------------------------- Meldungen
def network_work(job):
    run_tool(job, REPO / "tools" / "board_meldungen.py")


def serial_ports():
    try:
        from serial.tools import list_ports
    except ImportError:
        raise Problem(tr("no_pyserial")) from None
    return sorted(port.device for port in list_ports.comports())


def serial_work(port):
    """Liest mit, bis der Anwender abbricht. Sendet nichts."""
    def work(job):
        try:
            import serial
        except ImportError:
            raise Problem(tr("no_pyserial")) from None
        device = serial.Serial(baudrate=BAUD, timeout=0.2)
        device.port = port
        device.dtr = device.rts = False  # vor dem Öffnen, sonst setzt pyserial beide
        device.open()
        try:
            job.say(tr("serial_open", port=port, baud=BAUD))
            decoder = codecs.getincrementaldecoder("utf-8")("replace")
            while not job.stopped.is_set():
                if chunk := device.read(device.in_waiting or 1):
                    job.text(decoder.decode(chunk))
        finally:
            device.close()
        raise Stopped
    return work


# ---------------------------------------------------------------- Firmware
class Firmware(NamedTuple):
    path: Path
    version: str   # aus der Datei, sonst ihr Name
    sha256: str
    state: str     # sum_ok, sum_old, sum_missing oder sum_wrong. Nur ein Hinweis, gesperrt wird nichts


def read_sums(folder):
    """Firmware/SHA256SUMS im Format von sha256sum: Dateiname -> Prüfsumme"""
    try:
        text = (folder / "SHA256SUMS").read_text(encoding="utf-8")
    except FileNotFoundError:
        return {}
    return {name: value.lower() for value, name in re.findall(r"^([0-9a-fA-F]{64}) [ *](.+?)\s*$", text, re.M)}


def superseded(folder):
    """Dateinamen aus den Zeilen „# superseded: Name“ in Firmware/SHA256SUMS. sha256sum übergeht sie als Kommentar."""
    try:
        text = (folder / "SHA256SUMS").read_text(encoding="utf-8")
    except FileNotFoundError:
        return []
    return re.findall(r"^# superseded: (.+?)\s*$", text, re.M)


def inspect(path, data):
    version = re.search(rb"Version: ([\x20-\x7e]{1,80})", data)
    sha256 = hashlib.sha256(data).hexdigest()
    expected = read_sums(path.parent).get(path.name)
    state = "sum_missing" if expected is None else "sum_ok" if expected == sha256 else "sum_wrong"
    if state == "sum_ok" and path.name in superseded(path.parent):
        state = "sum_old"
    return Firmware(path, version.group(1).decode("ascii").strip() if version else path.name, sha256, state)


def firmware_files(folder=FIRMWARE):
    def by_number(path):  # v9 vor v10
        return [int(part) if part.isdigit() else part for part in re.split(r"(\d+)", path.name.lower())]
    return [inspect(path, path.read_bytes()) for path in sorted(folder.glob("*.bin"), key=by_number)]


def pyocd():
    """Aufruf wie in docs/DE/flashen.md, Schritt 5, oder aus dem laufenden Python, wenn es dort installiert ist"""
    own = Path.home() / "pyocd-env" / "bin" / "pyocd"
    if not WINDOWS and own.is_file():
        return [str(own)]
    if has_module("pyocd"):
        return [sys.executable, "-m", "pyocd"]
    return ["py", "-m", "pyocd"] if WINDOWS else ["pyocd"]


def flash_command(path):
    """Befehl aus docs/DE/flashen.md, Schritt 7. Löscht nur die nötigen Sektoren, die Konfiguration bleibt."""
    return [*pyocd(), "flash", str(path), "--target", "mimxrt1050_quadspi", "-e", "sector", *([] if WINDOWS else ["--no-reset"]), "-v"]


def flash_work(path):
    def work(job):
        data = path.read_bytes()  # das einzige Lesen: angezeigt und geflasht wird dieser Stand
        firmware = inspect(path, data)
        job.say(f"{firmware.version}\n{path.name}\nSHA-256 {firmware.sha256}: {tr(firmware.state)}")
        job.confirm(tr("ask_flash", version=firmware.version, name=path.name, state=tr(firmware.state), safety=tr("safety")))
        job.confirm(tr("ask_jumper"))
        try:
            code, output = job.run([*pyocd(), "list"])
        except OSError:
            code, output = 1, ""
        if code != 0:
            raise Problem(tr("no_pyocd"))
        if "No available debug probes" in output:  # sonst würde pyocd flash ohne Ende warten
            raise Problem(tr("no_probe"))
        with tempfile.TemporaryDirectory() as folder:
            copy = Path(folder) / path.name
            copy.write_bytes(data)
            command = flash_command(copy)
            job.begin_writing()
            job.say(subprocess.list2cmdline(command))
            code, output = job.run(command)
        # Fehlerzeilen von pyocd sehen so aus: "0001234 E Text". Harmlos ist laut flashen.md nur diese eine
        error = re.search(r"^\d+ [EC] (?!Error during board uninit)", output, re.M)
        if code != 0 or error or not re.search(r"Erased \d+ bytes", output):
            raise Problem(tr("flash_failed"))
        job.say("\n" + tr("flash_ok", version=firmware.version))
    return work


def build_work(job):
    run_tool(job, REPO / "tools" / "build_firmware.py")


# ---------------------------------------------------------------- Pakete
class Package(NamedTuple):
    name: str
    module: str
    spec: str  # für pip


PACKAGES = (Package("tftpy", "tftpy", "tftpy"), Package("pyserial", "serial", "pyserial"),
            Package("pyocd", "pyocd", "pyocd==0.47.0"),  # Version aus docs/DE/flashen.md, Schritt 5
            Package("pywebview", "webview", "pywebview==6.2.1"))
WEBVIEW = PACKAGES[-1].spec
APT_COMPILER = "sudo apt install build-essential"
APT_WINDOW = "sudo apt install python3-venv python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-webkit2-4.1"
ENV_COMMAND = "python3 -m venv --system-site-packages ~/remora-env"  # die GTK-Pakete kommen aus apt


def has_module(name):
    return importlib.util.find_spec(name) is not None


def missing_packages():
    def found(package):  # pyocd liegt unter Linux oft in einer eigenen Umgebung
        return has_module(package.module) or package.name == "pyocd" and not WINDOWS and which(pyocd()[0])
    return [package for package in PACKAGES if not found(package)]


def pip_command(specs, python=None):
    return [str(python or sys.executable), "-m", "pip", "install", *specs]


def in_environment():
    return sys.prefix != sys.base_prefix


def can_install():
    """Nie in das Python eines Linux-Systems"""
    return WINDOWS or in_environment()


def install_work(job):
    if not can_install():
        raise Problem(tr("packages_system"))
    specs = [package.spec for package in missing_packages()]
    if not specs:
        job.say(tr("nothing_missing"))
        return
    command = pip_command(specs)
    job.confirm(tr("ask_install", packages="\n".join(specs), place=sys.prefix))
    job.say(subprocess.list2cmdline(command))
    code, _ = job.run(command)
    if code != 0:
        raise Problem(tr("exit_code", code=code))
    importlib.invalidate_caches()  # sonst findet das laufende Programm die neuen Pakete nicht
    missing = ", ".join(package.name for package in missing_packages())
    job.say("\n" + (tr("restart", packages=missing) if missing else tr("installed")))


# ---------------------------------------------------------------- Fenster
class Api:
    """Alles, was die Seite aufruft. Jeder Aufruf läuft in einem eigenen Thread. {"error": Text} zeigt die Seite als Meldung an."""

    def __init__(self, dialogs):
        self._dialogs = dialogs  # webview.FileDialog
        self._window = None
        self._jobs = Jobs()
        self._folder = None
        self._output = []
        self._question = (0, None)  # Nummer, queue für die Antwort
        self._close_asked = None  # Zeitpunkt, bis die Seite nachfragt
        self._close_anyway = False

    # ---- Anzeige
    def state(self):
        return {"language": language, "languages": LANGUAGES, "texts": {key: texts[language] for key, texts in TEXTS.items()}}

    def set_language(self, index):
        global language
        language = int(index)
        self._window.set_title(tr("title"))
        return self.state()

    def choose_folder(self):
        if chosen := self._window.create_file_dialog(self._dialogs.FOLDER, directory=str(self._folder or Path.home())):
            self._folder = Path(chosen if isinstance(chosen, str) else chosen[0])
        return self.configs()

    def configs(self):
        names = [path.name for path in config_files(self._folder)] if self._folder else []
        note = tr("no_configs") if self._folder and not names else ""
        return {"folder": str(self._folder or tr("no_folder")), "names": names, "note": note}

    def ports(self):
        try:
            return {"ports": serial_ports(), "note": ""}
        except Problem as error:
            return {"ports": [], "note": str(error)}

    def firmware(self):
        return [{"name": entry.path.name, "version": entry.version, "sum": f"{entry.sha256[:16]}…  {tr(entry.state)}", "state": entry.state}
                for entry in firmware_files()]

    def packages(self):
        missing = {package.name for package in missing_packages()}
        rows = [{"name": package.name, "use": tr(f"use_{package.name}"), "present": package.name not in missing} for package in PACKAGES]
        rows.append({"name": "g++", "use": tr("use_g++"), "present": bool(which("g++"))})
        commands = []
        if not can_install():
            specs = [package.spec for package in PACKAGES if package.name in missing or package.spec == WEBVIEW]
            commands += [(tr("command_env"), ENV_COMMAND),
                         (tr("command_env"), subprocess.list2cmdline(pip_command(specs, "~/remora-env/bin/python")))]
        if not WINDOWS:
            commands += [(tr("command_g++"), APT_COMPILER), (tr("command_gtk"), APT_WINDOW)]
        return {"rows": rows, "commands": commands, "can_install": can_install() and bool(missing),
                "note": tr("packages_hint", place=sys.prefix) if can_install() else tr("packages_system")}

    # ---- Vorgänge
    def _start(self, work):
        try:
            self._jobs.start(work)
        except Problem as error:
            return {"error": str(error)}
        self._output = []
        return {}

    def start_config(self, name, upload):
        """Nur Dateien, die in der Liste stehen"""
        for path in config_files(self._folder) if self._folder else []:
            if path.name == name:
                return self._start(config_work(path, upload is True))
        return {"error": tr("choose_first")}

    def start_flash(self, name):
        for entry in firmware_files():
            if entry.path.name == name:
                return self._start(flash_work(entry.path))
        return {"error": tr("choose_first")}

    def start_network(self):
        return self._start(network_work)

    def start_serial(self, port):
        return self._start(serial_work(port)) if port else {"error": tr("choose_port")}

    def start_build(self):
        return self._start(build_work)

    def start_install(self):
        return self._start(install_work)

    def poll(self):
        """Was der Vorgang seit dem letzten Aufruf gemeldet hat. ask und end kommen höchstens einmal, text gehört davor."""
        job, text, ask, end = self._jobs.current, "", None, None
        while job and not ask and not end and len(text) < POLL_TEXT:
            try:
                kind, *values = job.events.get_nowait()
            except queue.Empty:
                break
            if kind == "text":
                text += values[0]
            elif kind == "ask":
                self._question = (self._question[0] + 1, values[1])
                ask = {"id": self._question[0], "text": values[0]}
            else:
                end = values[0]
        self._output.append(text)
        close, self._close_asked = self._close_asked is not None, None
        return {"text": text, "ask": ask, "end": end, "writing": bool(job and job.writing), "close": close}

    def answer(self, number, yes):
        """Antwort auf eine Frage aus poll(). Eine alte Nummer bewirkt nichts."""
        if number == self._question[0] and self._question[1]:
            self._question[1].put(yes is True)
            self._question = (number, None)

    def stop(self):
        if self._jobs.busy:
            self._jobs.current.stop()

    def save(self):
        chosen = self._window.create_file_dialog(self._dialogs.SAVE, save_filename="remora.txt", file_types=("Text (*.txt)",))
        if not chosen:
            return {}
        path = Path(chosen if isinstance(chosen, str) else chosen[0])
        if path.exists() and not WINDOWS:  # Windows hat schon gefragt, GTK fragt nicht
            return {"exists": str(path), "ask": tr("overwrite", name=path.name)}
        return self.save_to(str(path))

    def save_to(self, path):
        try:
            Path(path).write_text("".join(self._output), encoding="utf-8")
        except OSError as error:
            return {"error": str(error)}
        return {}

    # ---- Schließen
    def _closing(self):
        """Läuft im Thread des Fensters, darf die Seite also nicht aufrufen. False hält das Fenster offen, die Seite fragt dann nach."""
        # stop() sagt Nein, sobald geschrieben wird. Der Vorgang läuft dann auch ohne Fenster zu Ende
        if self._close_anyway or not self._jobs.busy or self._jobs.current.stop():
            return True
        if self._close_asked and time.monotonic() - self._close_asked > 5:  # die Seite antwortet nicht mehr
            return True
        self._close_asked = self._close_asked or time.monotonic()
        return False

    def close(self):
        self._close_anyway = True
        self._window.destroy()


# ---------------------------------------------------------------- Start
def load_webview():
    """Das Modul oder None. Debian 12 liefert Version 3, die hat FileDialog noch nicht."""
    try:
        import webview
        webview.FileDialog
        return webview
    except (ImportError, AttributeError):
        return None


def env_python():
    return ENV / "bin" / "python"


def env_ready():
    """Hat ~/remora-env ein brauchbares pywebview?"""
    command = [str(env_python()), "-c", "import webview; webview.FileDialog"]
    return env_python().is_file() and subprocess.run(command, capture_output=True).returncode == 0


def create_env():
    """Legt nach Rückfrage im Terminal ~/remora-env mit pywebview an. Ein vorhandener Ordner behält seine Pakete."""
    commands = [[sys.executable, "-m", "venv", "--system-site-packages", str(ENV)], pip_command([WEBVIEW], env_python())]
    print(tr("no_window", commands="\n".join("    " + " ".join(command) for command in commands), apt=APT_WINDOW))
    try:
        answer = input(tr("ask_env"))
    except (EOFError, KeyboardInterrupt):  # auch: ohne Terminal gestartet
        return False
    if answer.strip().lower() not in ("j", "ja", "y", "yes"):
        return False
    return all(subprocess.run(command).returncode == 0 for command in commands) and env_ready()


def switch_to_env():
    """Ersetzt dieses Programm durch dasselbe aus ~/remora-env."""
    sys.stdout.flush()
    os.execve(env_python(), [str(env_python()), str(Path(__file__).resolve()), *sys.argv[1:]], os.environ | {SWITCHED: "1"})


def find_webview():
    """Das Modul webview. Unter Linux wechselt das Programm dafür höchstens einmal nach ~/remora-env."""
    webview = load_webview()
    if WINDOWS:
        return webview or sys.exit(tr("no_window_windows", command=subprocess.list2cmdline(pip_command([WEBVIEW]))))
    if not (webview and in_environment()) and SWITCHED not in os.environ:
        if env_ready() or not webview and create_env():
            switch_to_env()
    return webview or sys.exit(tr("env_failed"))


def main():
    global language
    language = system_language()
    webview = find_webview()
    api = Api(webview.FileDialog)
    api._window = webview.create_window(tr("title"), html=PAGE.read_text(encoding="utf-8"), js_api=api, width=1100, height=800,
                                        min_size=(900, 600), background_color="#262624", text_select=True)
    api._window.events.closing += api._closing
    try:
        webview.start()
    except webview.WebViewException as error:
        sys.exit(f"{error}" if WINDOWS else tr("no_gtk", text=error, apt=APT_WINDOW, env=ENV_COMMAND))
    if api._jobs.current:
        api._jobs.current.thread.join()  # ein Schreibvorgang läuft noch zu Ende
    # pywebview kann an einem Aufruf hängen bleiben, dessen Antwort die geschlossene Seite nicht mehr abholt
    sys.stdout.flush()
    os._exit(0)


if __name__ == "__main__":
    main()
