"""Prüft tools/board_meldungen.py gegen ein nachgebildetes Board, ohne Netz. Aufruf: python tests/test_board_meldungen.py

Das Format beider Seiten vergleicht test_format mit messageServer.h; dieselben Beispielpakete stehen in test_meldungen.cpp.
"""
import contextlib
import io
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import board_meldungen as script

IP = "10.10.10.10"


class FakeBoard:
    """Socket mit dem Board dahinter. lose: Nummern der Anfragen ohne Antwort, before: Eingriff vor der n-ten Anfrage."""

    def __init__(self, start=b"", later=b"", previous=b"", boot_id=0x1234ABCD):
        self.parts = {1: start, 2: later, 3: previous}
        self.oldest = {1: 0, 2: 0, 3: 0}
        self.flags = {1: 0, 2: 0, 3: 0}
        self.boot_id = boot_id
        self.lose, self.before = set(), {}
        self.duplicate = self.silent = False
        self.noise = []
        self.requests, self.queue, self.bound = [], [], None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False

    def bind(self, address):
        self.bound = address

    def settimeout(self, _):
        pass

    def restart(self, start, boot_id, later=b"", previous=b""):
        self.parts = {1: start, 2: later, 3: previous}
        self.oldest = {1: 0, 2: 0, 3: 0}
        self.boot_id = boot_id

    def sendto(self, data, address):
        assert address == (IP, 27183) and len(data) == 12
        magic, version, part, offset = struct.unpack("<IHHI", data)
        assert (magic, version) == (0x514C4D52, 1)
        number = len(self.requests)
        self.requests.append((part, offset))
        if number in self.before:
            self.before[number](self)
        text, oldest = self.parts[part], self.oldest[part]
        if self.silent or number in self.lose or offset > len(text):
            return
        at = max(offset, oldest)
        answer = struct.pack("<IHHIIII", 0x414C4D52, part, self.flags[part], self.boot_id, oldest, at, len(text)) + text[at:at + 1024]
        self.queue += [(n, (IP, 27183)) for n in self.noise] + [(answer, ("10.10.10.99", 27183))] * bool(self.noise)
        self.queue += [(answer, (IP, 27183))] * (2 if self.duplicate else 1)

    def recvfrom(self, _):
        if not self.queue:
            raise TimeoutError
        return self.queue.pop(0)


def run(board, *args):
    """Exit-Code, stdout, stderr"""
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = script.main(list(args), board)
    return code, out.getvalue(), err.getvalue()


def lines(first, count):
    return b"".join(b"line %05d\n" % n for n in range(first, first + count))


class Test(unittest.TestCase):
    def test_alles(self):
        board = FakeBoard(lines(0, 500), b"later\n", b"New configuration stored, reset\n")
        code, out, err = run(board)
        self.assertEqual((code, err), (0, ""))
        self.assertIn("Boot-Kennung 0x1234abcd", out)
        self.assertIn(lines(0, 500).decode(), out)
        self.assertLess(out.index("New configuration stored"), out.index("line 00000"))
        self.assertLess(out.index("line 00499"), out.index("later"))
        self.assertEqual(board.bound, ("", 0))           # freier Quellport, nie 27181

    def test_verlust(self):
        """Verlorene Anfragen und Antworten: gleicher Text, nichts doppelt."""
        board = FakeBoard(lines(0, 500))
        board.lose = {0, 2, 3, 5}
        code, out, _ = run(board, "--teil", "start")
        self.assertEqual(code, 0)
        self.assertEqual(out.split("===\n", 1)[1], lines(0, 500).decode())
        self.assertEqual(len(board.requests), 6 + 4)

    def test_wiederholung(self):
        """Doppelte Antworten, Müll und Pakete eines anderen Absenders ändern nichts."""
        board = FakeBoard(lines(0, 500))
        board.duplicate = True
        good = struct.pack("<IHHIIII", 0x414C4D52, 1, 0, 0x1234ABCD, 0, 0, 5000)
        board.noise = [b"", b"x" * 23, b"x" * 1048, good + b"short", good[:4] + b"\x02" + good[5:] + b"y" * 1024]
        code, out, _ = run(board, "--teil", "start")
        self.assertEqual(code, 0)
        self.assertEqual(out.split("===\n", 1)[1], lines(0, 500).decode())

    def test_ring_ueberschrieben(self):
        """Der Ring läuft während des Abrufs weiter: Die Lücke steht im Text."""
        board = FakeBoard(later=lines(0, 400))            # 4400 Byte
        board.oldest[2] = 4400 - 2048

        def more(b):
            b.parts[2] = lines(0, 800)
            b.oldest[2] = 8800 - 2048
        board.before = {1: more}
        code, out, _ = run(board, "--teil", "spaeter")
        self.assertEqual(code, 0)
        self.assertIn("[2352 Byte am Anfang fehlen", out)
        self.assertIn(f"[{6752 - (2352 + 1024)} Byte fehlen", out)
        self.assertTrue(out.endswith(lines(0, 800)[6752:].decode()))

    def test_neustart(self):
        """Neue Boot-Kennung mitten im Abruf: von vorn, kein Text des alten Laufs."""
        for new in (b"new\n", b"new\n" * 2000):           # kürzer (alte Stelle fehlt) und länger als der alte
            with self.subTest(len(new)):
                board = FakeBoard(lines(0, 500))
                board.before = {2: lambda b: b.restart(new, 0x5555AAAA)}
                code, out, _ = run(board, "--teil", "start")
                self.assertEqual(code, 0)
                self.assertIn("Boot-Kennung 0x5555aaaa", out)
                self.assertEqual(out.split("===\n", 1)[1], new.decode())

    def test_neustart_zwischen_teilen(self):
        board = FakeBoard(b"old\n", b"old later\n", b"")
        board.before = {2: lambda b: b.restart(b"new\n", 7, previous=b"old later\n")}
        code, out, _ = run(board)
        self.assertEqual(code, 0)
        self.assertNotIn("old\n", out)
        self.assertLess(out.index("old later"), out.index("new"))

    def test_neustart_immer_wieder(self):
        board = FakeBoard(lines(0, 500))
        board.before = {n: lambda b: b.restart(lines(0, 500), b.boot_id + 1) for n in range(1, 100, 2)}
        code, out, err = run(board, "--teil", "start")
        self.assertEqual((code, out), (1, ""))
        self.assertIn("immer wieder neu", err)

    def test_keine_antwort(self):
        board = FakeBoard(b"text\n")
        board.silent = True
        code, out, err = run(board)
        self.assertEqual((code, out), (1, ""))
        for reason in ("Board aus", "kein Netz", "Firmware ohne diese Funktion", "LinuxCNC verbunden"):
            self.assertIn(reason, err)
        self.assertEqual(len(board.requests), script.TRIES)

        # mitten im Abruf: kein halber Text als Ergebnis
        board = FakeBoard(lines(0, 500))
        board.before = {1: lambda b: setattr(b, "silent", True)}
        code, out, _ = run(board, "--teil", "start")
        self.assertEqual((code, out), (1, ""))

    def test_hinweise(self):
        board = FakeBoard(b"start\n", b"", b"tail\n")
        board.flags = {1: 1, 2: 0, 3: 1}
        _, out, _ = run(board)
        self.assertIn("Startteil voll", out)
        self.assertIn("der Anfang fehlt", out)
        _, out, _ = run(FakeBoard(b"start\n"), "--teil", "vorher")
        self.assertIn("leer: Kaltstart", out)
        self.assertNotIn("Boot-Kennung 0:", out)
        _, out, _ = run(FakeBoard(b"start\n", boot_id=0))
        self.assertIn("Boot-Kennung 0:", out)

    def test_datei_und_steuerzeichen(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "meldungen.txt"
            code, out, _ = run(FakeBoard("Fräse\x1b[2J\r\n\tEnde\n".encode()), "--teil", "start", "--datei", str(path))
            self.assertEqual(code, 0)
            self.assertIn("Fräse?[2J\r\n\tEnde\n", out)
            self.assertEqual(path.read_bytes().decode("utf-8"), out)

    def test_format(self):
        """Konstanten und Felder wie in messageServer.h, Beispielpakete wie in test_meldungen.cpp"""
        header = (ROOT / "Remora-RT1052-cpp" / "source" / "diag" / "messageServer.h").read_text(encoding="utf-8")
        log = (ROOT / "Remora-RT1052-cpp" / "source" / "diag" / "messageLog.h").read_text(encoding="utf-8")
        constants = {name: int(value, 0) for name, value in re.findall(r"#define (MESSAGE_\w+)\s+(0x[0-9A-Fa-f]+|\d+)U?\b", header)}
        self.assertEqual(constants, {"MESSAGE_PORT": script.PORT, "MESSAGE_REQUEST_MAGIC": script.REQUEST_MAGIC,
                                     "MESSAGE_REPLY_MAGIC": script.REPLY_MAGIC, "MESSAGE_VERSION": script.VERSION,
                                     "MESSAGE_TEXT_MAX": script.TEXT_MAX, "MESSAGE_FLAG_TRUNCATED": script.FLAG_TRUNCATED})
        parts = {name: int(value) for name, value in re.findall(r"MESSAGE_PART_(\w+)\s*=\s*(\d+)", log)}
        self.assertEqual(parts, {"START": script.PARTS["start"], "LATER": script.PARTS["spaeter"], "PREVIOUS": script.PARTS["vorher"]})
        for name, layout in (("messageRequest_t", script.REQUEST), ("messageReply_t", script.REPLY)):
            body = re.search(r"typedef struct\s*\{([^{}]*)\}\s*" + name, header).group(1)
            kinds = re.findall(r"^\s*(uint32_t|uint16_t)\s+\w+;", body, re.M)
            self.assertEqual("<" + "".join({"uint32_t": "I", "uint16_t": "H"}[k] for k in kinds), layout.format, name)
        self.assertEqual(script.REQUEST.pack(script.REQUEST_MAGIC, script.VERSION, 2, 0x01020304).hex(), "524d4c510100020004030201")
        example = bytes.fromhex("524d4c4101000000011d07b0000000000000000006000000") + b"hello\n"
        self.assertEqual(script.parse(example, 1, 0), script.Reply(0, 0xB0071D01, 0, 0, 6, b"hello\n"))


if __name__ == "__main__":
    unittest.main()
