#!/usr/bin/env python3
"""Baut die Firmware (Release) in einer temporären Kopie und legt .bin, .axf und .map in build/ ab.

Anleitung: docs/EN/building-and-testing.md
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PROJECT_DIR = "Remora-RT1052-cpp"
PROJECT_NAME = "remora-rt1052-cpp"      # Projektname in .project
CONFIG = "Release"
IDE_VERSION = "25.6.136"                # andere Version = anderes Image unter demselben Namen
IDE_PLUGIN = "com.nxp.mcuxpresso.ide_25.6.0.202506131134"      # gehört zu dieser Version, liegt in ide/plugins
DEFAULT_IDE = f"C:/NXP/MCUXpressoIDE_{IDE_VERSION}"
BUILD_HEADER = "version_build.h"
BUILD_TIMEOUT_S = 900
MAX_TEMP_PATH = 80                      # längere Ordner sprengen mit den ArduinoJson-Includes die 260 Zeichen


class BuildError(Exception):
    pass


def git(*args):
    result = subprocess.run(["git", "-C", str(REPO), *args], capture_output=True, check=False)
    if result.returncode != 0:
        raise BuildError(f"git {args[0]}: {result.stderr.decode('utf-8', 'replace').strip()}")
    return result.stdout.decode("utf-8")


def read_version(project):
    text = (project / "source/version.h").read_text(encoding="utf-8")
    match = re.search(r'^#define REMORA_VERSION "([A-Za-z0-9._-]+)"\s*$', text, re.M)
    if not match:
        raise BuildError("REMORA_VERSION in source/version.h fehlt oder enthält andere Zeichen als A-Z a-z 0-9 . _ -")
    return match.group(1)


def read_hash():
    dirty = git("status", "--porcelain", "--untracked-files=all", "--", PROJECT_DIR).strip()
    return git("rev-parse", "--short=8", "HEAD").strip() + ("-dirty" if dirty else "")


def copy_project(target):
    """Kopiert versionierte und neue, nicht ignorierte Dateien im Stand des Arbeitsbaums."""
    names = git("ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", PROJECT_DIR).split("\0")
    for name in sorted(set(filter(None, names))):
        source = REPO / name
        if source.name == BUILD_HEADER:
            raise BuildError(f"{name} gehört nicht ins Repo, ein IDE-Build würde damit einen falschen Hash melden")
        if not source.is_file():        # im Arbeitsbaum gelöscht
            continue
        destination = target / Path(name).relative_to(PROJECT_DIR)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, destination)


def write_build_header(project, git_hash):
    (project / "source" / BUILD_HEADER).write_text(f'#define REMORA_GIT_HASH "{git_hash}"\n', encoding="ascii")


def check_ide(ide):
    """Nur die festgelegte IDE-Version, sonst gäbe es zu einem Namen und Commit zwei verschiedene Images."""
    found = sorted(file.stem for file in (ide / "ide/plugins").glob("com.nxp.mcuxpresso.ide_*.jar"))
    if not found:
        raise BuildError(f"In {ide} ist keine MCUXpresso IDE (Pfad mit --ide oder MCUXPRESSO_IDE angeben)")
    if found != [IDE_PLUGIN]:
        raise BuildError(f"{', '.join(found)} statt {IDE_PLUGIN} (IDE {IDE_VERSION}). Ein bewusster Wechsel: beides oben in "
                         "tools/build_firmware.py ändern und eine neue Firmware-Version vergeben")


def check_flash(project, binary):
    """Befund D-10 der Analyse: Der Linker kennt nur den ganzen Flash. Das Image darf nicht in den Bereich der Konfiguration reichen."""
    text = (project / "source/configuration.h").read_text(encoding="utf-8")
    areas = [int(value, 16) for value in re.findall(r"^#define JSON_(?:UPLOAD|STORAGE)_ADDRESS\s+(0x[0-9A-Fa-f]+)\s*(?://.*)?$", text, re.M)]
    if len(areas) != 2:
        raise BuildError("JSON_UPLOAD_ADDRESS oder JSON_STORAGE_ADDRESS in source/configuration.h nicht gefunden")
    if binary.stat().st_size > min(areas):
        raise BuildError(f"Image {binary.stat().st_size} Byte, ab {min(areas):#x} liegt die Konfiguration")


def run_ide(ide, project, workspace):
    """Startet den Headless-Build und gibt (Fehler, Warnungen) zurück. Der Exit-Code der IDE allein ist kein Beleg."""
    program = ide / "ide/mcuxpressoidec.exe"
    if not program.is_file():
        raise BuildError(f"{program} fehlt (Pfad mit --ide oder MCUXPRESSO_IDE angeben)")
    command = [str(program), "-nosplash", "--launcher.suppressErrors",
               "-application", "org.eclipse.cdt.managedbuilder.core.headlessbuild",
               "-data", str(workspace), "-import", str(project), "-cleanBuild", f"{PROJECT_NAME}/{CONFIG}"]
    log = workspace.parent / "build.log"
    with open(log, "wb") as output:
        process = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        try:
            exit_code = process.wait(timeout=BUILD_TIMEOUT_S)
        except (subprocess.TimeoutExpired, KeyboardInterrupt) as error:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], capture_output=True, check=False)
            process.wait()
            if isinstance(error, KeyboardInterrupt):
                raise
            raise BuildError(f"IDE nach {BUILD_TIMEOUT_S} s abgebrochen") from None

    text = log.read_text(encoding="utf-8", errors="replace")
    summary = re.findall(r"Build (?:Finished|Failed)\. (\d+) errors?, (\d+) warnings?", text)
    problems = [line for line in text.splitlines()
                if re.search(r"\berror:|\*\*\* \[|undefined reference|No such file", line)]
    if exit_code != 0 or len(summary) != 1 or int(summary[0][0]) != 0 or problems:
        print("\n".join(problems[:20] or text.splitlines()[-20:]))
        raise BuildError(f"Build fehlgeschlagen (Exit-Code {exit_code}, Abschlusszeile {summary or 'fehlt'})")
    return int(summary[0][0]), int(summary[0][1])


def make_binary(ide, project):
    """Erzeugt die .bin neben der .axf und gibt (axf, map, bin, Größentext) zurück."""
    axf = project / CONFIG / f"{PROJECT_NAME}.axf"
    map_file, binary = axf.with_suffix(".map"), axf.with_suffix(".bin")
    tools = ide / "ide/tools/bin"
    for file in (axf, map_file):
        if not file.is_file() or file.stat().st_size == 0:
            raise BuildError(f"Ergebnis fehlt: {file.name}")
    subprocess.run([str(tools / "arm-none-eabi-objcopy"), "-O", "binary", str(axf), str(binary)], check=True)
    size = subprocess.run([str(tools / "arm-none-eabi-size"), str(axf)], check=True, capture_output=True, text=True)
    if not binary.is_file() or binary.stat().st_size == 0:
        raise BuildError("Ergebnis fehlt: .bin")
    return axf, map_file, binary, size.stdout.splitlines()[1].split()


def remove_temp(path):
    try:
        shutil.rmtree(path)
    except OSError as error:            # z. B. Virenscanner; das Ergebnis ist trotzdem gültig
        print(f"Hinweis: {path} nicht vollständig gelöscht ({error})")


def build(ide):
    check_ide(ide)
    git_hash = read_hash()
    temp = Path(tempfile.mkdtemp(prefix="rb-")).resolve()
    try:
        if len(str(temp)) > MAX_TEMP_PATH:
            raise BuildError(f"Temp-Pfad zu lang ({temp}), TEMP auf einen kürzeren Ordner setzen")
        project = temp / "p"
        copy_project(project)
        version = read_version(project)
        if read_hash() != git_hash:
            raise BuildError("Der Arbeitsbaum hat sich während des Kopierens geändert, bitte neu starten")
        write_build_header(project, git_hash)
        print(f"Baue {version} ({git_hash}), dauert etwa eine halbe Minute ...", flush=True)
        errors, warnings = run_ide(ide, project, temp / "ws")
        axf, map_file, binary, size = make_binary(ide, project)
        check_flash(project, binary)
        if f"Version: {version} ({git_hash})".encode("ascii") not in binary.read_bytes():
            raise BuildError("Versionszeile fehlt in der .bin")

        output = REPO / "build"
        output.mkdir(exist_ok=True)
        # erst alles schreiben, dann umbenennen: nie eine halbe .bin unter dem richtigen Namen
        targets = [output / f"{version}_{git_hash}{file.suffix}" for file in (axf, map_file, binary)]
        for file, target in zip((axf, map_file, binary), targets):
            shutil.copyfile(file, f"{target}.tmp")
        for target in targets:
            os.replace(f"{target}.tmp", target)
    finally:
        remove_temp(temp)

    result = output / f"{version}_{git_hash}.bin"
    print(f"{errors} Fehler, {warnings} Warnungen")
    print(f"text {size[0]}, data {size[1]}, bss {size[2]}")
    print(f"{result}: {result.stat().st_size} Byte")
    print(f"SHA256 {hashlib.sha256(result.read_bytes()).hexdigest()}")
    if git_hash.endswith("-dirty"):
        print("Achtung: Stand nicht committet, nicht als Release verwenden")


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description="Baut die Firmware (Release) nach build/.")
    parser.add_argument("--ide", type=Path, default=Path(os.environ.get("MCUXPRESSO_IDE", DEFAULT_IDE)),
                        help=f"Ordner der MCUXpresso IDE (sonst MCUXPRESSO_IDE, sonst {DEFAULT_IDE})")
    try:
        build(parser.parse_args().ide)
    except (BuildError, OSError, subprocess.CalledProcessError) as error:
        print(f"FEHLER: {error}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
