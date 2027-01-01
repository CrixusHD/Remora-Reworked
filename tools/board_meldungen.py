#!/usr/bin/env python3
"""Liest die Meldungen des Boards über das Netz, ohne seriellen Adapter, auch lange nach dem Start.

    python3 tools/board_meldungen.py [--ip 10.10.10.10] [--teil start|spaeter|vorher|alle] [--datei PFAD]

start: alles bis zum Ende des Starts, spaeter: die letzten 2 KB danach, vorher: das Ende des vorigen Laufs (nur nach einem
Neustart ohne Stromausfall). Das Board antwortet nur, solange LinuxCNC nicht verbunden ist und kein Upload läuft.
Anleitung: docs/DE/flashen.md, Schritt 8
"""
import argparse
import re
import socket
import struct
import sys
import time
from typing import NamedTuple

# Format wie in Remora-RT1052-cpp/source/diag/messageServer.h, immer beide Seiten ändern
PORT = 27183
REQUEST_MAGIC = 0x514C4D52
REPLY_MAGIC = 0x414C4D52
VERSION = 1
TEXT_MAX = 1024
FLAG_TRUNCATED = 0x0001
REQUEST = struct.Struct("<IHHI")        # magic, version, part, offset
REPLY = struct.Struct("<IHHIIII")       # magic, part, flags, bootId, oldest, offset, end

PARTS = {"start": 1, "spaeter": 2, "vorher": 3}
ORDER = ("vorher", "start", "spaeter")  # so ist es passiert
TITLES = {"vorher": "Ende des vorigen Laufs", "start": "Start", "spaeter": "Nach dem Start"}

TIMEOUT_S = 0.5
TRIES = 5
RESTARTS = 3
NO_ANSWER = "Keine Antwort: Board aus, kein Netz, Firmware ohne diese Funktion oder LinuxCNC verbunden (auch ein laufender Upload)."


class NoAnswer(Exception):
    pass


class Restarted(Exception):
    pass


class Reply(NamedTuple):
    flags: int
    boot_id: int
    oldest: int
    offset: int
    end: int
    text: bytes


def parse(data, part, wanted):
    """Antwort auf genau diese Anfrage, sonst None (fremdes, beschädigtes oder verspätetes Paket)."""
    if len(data) < REPLY.size:
        return None
    magic, got_part, flags, boot_id, oldest, offset, end = REPLY.unpack_from(data)
    text = data[REPLY.size:]
    if magic != REPLY_MAGIC or got_part != part or offset != max(wanted, oldest) or offset > end:
        return None
    if len(text) != min(TEXT_MAX, end - offset):
        return None
    return Reply(flags, boot_id, oldest, offset, end, text)


class Board:
    def __init__(self, ip, sock):
        self.address = (ip, PORT)
        self.sock = sock
        self.boot_id = None

    def ask(self, part, offset):
        """Eine Anfrage mit Wiederholungen, None ohne Antwort."""
        for _ in range(TRIES):
            self.sock.sendto(REQUEST.pack(REQUEST_MAGIC, VERSION, part, offset), self.address)
            deadline = time.monotonic() + TIMEOUT_S
            while (left := deadline - time.monotonic()) > 0:
                self.sock.settimeout(left)
                try:
                    data, sender = self.sock.recvfrom(2048)
                except (TimeoutError, ConnectionResetError):  # Windows: dort hört niemand
                    break
                if sender == self.address and (reply := parse(data, part, offset)) is not None:
                    return reply
        return None

    def read_part(self, part):
        """Ganzer Teil als (Text, Kennzeichen, fehlende Bytes am Anfang)."""
        text, offset, lost = b"", 0, 0
        while True:
            reply = self.ask(part, offset)
            if reply is None and offset > 0:
                # nach einem Neustart ist der Teil kürzer, die alte Stelle gibt es dann nicht mehr
                reply = self.ask(part, 0)
                if reply is not None and reply.boot_id == self.boot_id:
                    reply = None
            if reply is None:
                raise NoAnswer
            if self.boot_id is None:
                self.boot_id = reply.boot_id
            elif self.boot_id != reply.boot_id:
                raise Restarted
            if reply.offset > offset:
                if text:
                    text += f"\n[{reply.offset - offset} Byte fehlen, im Board schon überschrieben]\n".encode("utf-8")
                else:
                    lost = reply.offset
            text += reply.text
            offset = reply.offset + len(reply.text)
            if offset >= reply.end:
                return text, reply.flags, lost


def readable(text):
    """Steuerzeichen könnten das Terminal verstellen."""
    return re.sub(r"[^\n\r\t\x20-\x7e\xa0-\U0010ffff]", "?", text.decode("utf-8", "replace"))


def report(name, text, flags, lost):
    lines = [f"=== {TITLES[name]} ({name}) ==="]
    if lost:
        lines.append(f"[{lost} Byte am Anfang fehlen, im Board schon überschrieben]")
    if name == "vorher" and flags & FLAG_TRUNCATED:
        lines.append("[der Anfang fehlt, das Board hebt nur das Ende auf]")
    if text:
        lines.append(readable(text).rstrip("\r\n"))
    elif name == "vorher":
        lines.append("(leer: Kaltstart, oder der vorige Lauf hat nach seinem Start nichts gemeldet)")
    else:
        lines.append("(leer)")
    if name == "start" and flags & FLAG_TRUNCATED:
        lines.append("[Startteil voll, der Rest steht unter spaeter]")
    return "\n".join(lines) + "\n"


def read_all(ip, sock, names):
    """Bericht über die Teile. Startet das Board dabei neu, beginnt der Abruf von vorn."""
    for _ in range(RESTARTS):
        board = Board(ip, sock)
        try:
            parts = [report(name, *board.read_part(PARTS[name])) for name in names]
        except Restarted:
            continue
        # 0 heißt: Zufallsgenerator ausgefallen (Sperrgrund 18). Dann fällt ein Neustart zwischen zwei Anfragen nicht auf.
        warning = "" if board.boot_id else "[Boot-Kennung 0: Ein Neustart während des Abrufs fiele nicht auf, Texte können aus verschiedenen Läufen stammen]\n"
        return f"Board {ip}, Boot-Kennung 0x{board.boot_id:08x}\n{warning}\n" + "\n".join(parts)
    raise Restarted


def main(argv=None, sock=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")
    parser = argparse.ArgumentParser(description="Meldungen des Boards über das Netz lesen")
    parser.add_argument("--ip", default="10.10.10.10")
    parser.add_argument("--teil", choices=[*PARTS, "alle"], default="alle")
    parser.add_argument("--datei", metavar="PFAD", help="zusätzlich in diese Datei schreiben")
    args = parser.parse_args(argv)
    names = ORDER if args.teil == "alle" else (args.teil,)

    # Freier Quellport vom Betriebssystem, nie 27181: der gehört der HAL-Komponente
    with sock or socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.bind(("", 0))
            text = read_all(args.ip, s, names)
        except NoAnswer:
            print(NO_ANSWER, file=sys.stderr)
            return 1
        except Restarted:
            print("Das Board startet immer wieder neu, Abruf abgebrochen.", file=sys.stderr)
            return 1
        except OSError as e:
            print(f"Netzwerkfehler: {e}", file=sys.stderr)
            return 1
    print(text, end="")
    if args.datei:
        with open(args.datei, "w", encoding="utf-8", newline="") as f:
            f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
