# Konfigurationsreferenz Remora für das EC500

Firmware v11, dazu die HAL-Komponente `remora-eth-3.0` aus demselben Stand.

Diese Referenz beschreibt, was in der JSON-Konfiguration des Boards stehen darf und welche HAL-Pins LinuxCNC davon sieht. Sie setzt voraus, dass du LinuxCNC kennst.

- Installation von LinuxCNC-Seite und Netzwerk: [installation.md](installation.md)
- Firmware auf das Board bringen: [flashen.md](flashen.md)

## 1. Stand und Geltung

> **Warnung:** Diese Firmware bewegt eine echte Maschine. Der Test an der Hardware ist nicht abgeschlossen. Diese Referenz ist keine Freigabe: Bearbeite kein Werkstück, solange der Hardwaretest nicht vollständig bestanden ist. Teste jede neue Konfiguration zuerst mit stromlosen Antrieben und stromloser Spindel. Ein Notaus, der nur über das Board und LinuxCNC läuft, ersetzt keinen elektrischen Notaus.

| Board | Stand |
|---|---|
| EC500 v5 mit NXP RT1052 | Darauf bezieht sich diese Referenz. Das einzige Board, auf dem v11 lief |
| EC300 mit RT1052 | nicht getestet |
| NVEM mit RT1052 | nicht getestet |

> **Warnung zum NVEM v5 mit 2 MB Flash:** Lade dort keine Konfiguration hoch. Die Firmware speichert sie ab der Flash-Adresse `0x200000`, also direkt hinter 2 MB. Ein kleinerer Baustein kann diese Adresse auf den Anfang abbilden, dann überschreibt der Upload die Firmware. Das ist aus dem Code gerechnet und nicht am Board geprüft.

### Woher die Angaben stammen

| Kennzeichen | Bedeutung |
|---|---|
| Code | Im Quelltext von Firmware oder HAL-Komponente nachgelesen. Gilt, wenn nichts anderes dabeisteht |
| PC | Zusätzlich mit den Tests am PC gegen nachgebildete Hardware geprüft |
| Hardware | An einem echten EC500 v5 geprüft |
| Handbuch | Aus dem englischen Handbuch des Herstellers zum EC500 (hier nicht enthalten) |

Mit v11 wurden an einer Maschine mit drei Achsen (X, Y, Z, `DMAstepgen`) bisher geprüft: Start und Freigabe, sofortiger Stopp bei „Maschine aus“ während einer Handfahrt und ein Teil der Eingänge. Alles andere ist nicht oder nicht vollständig an der Hardware geprüft. Dazu gehören Encoder, Spindelausgang, Software-Stepgen, die Achsen A bis C und das serielle NVMPG-Handrad.

## 2. Aufbau der JSON-Datei

### 2.1 Oberste Ebene

| Schlüssel | Pflicht | Inhalt |
|---|---|---|
| `Board` | nein | Text. Für das EC500 `"EC500"` eintragen. Nötig für einen `QDC`-Encoder an `P4_00` (Klemme IN11). Sonst wird der Text nur als Meldung ausgegeben |
| `Threads` | nein | Liste mit Frequenzen, siehe Abschnitt 3 |
| `Modules` | ja | Liste aller Module, siehe Abschnitt 4. Darf nicht leer sein |
| `Comment` | nein | Freier Text ohne Wirkung |

Andere Schlüssel sind auf dieser Ebene nicht erlaubt.

### 2.2 Regeln

- Groß- und Kleinschreibung und Leerzeichen in Schlüsseln und Texten zählen. `"Joint Number"` ist richtig, `"joint number"` nicht.
- Zahlen stehen ohne Anführungszeichen und sind ganze Zahlen: `"Data Bit": 5`.
- `"Invert"` ist ein Text: `"True"` oder `"False"`, nicht `true` oder `false`.
- Ein Schlüssel darf in einem Eintrag nur einmal vorkommen.
- Unbekannte Schlüssel sperren das Board. So fällt ein Tippfehler auf.
- JSON kennt keine Kommentare mit `//` oder `#`. Benutze `"Comment"`.
- Hinter der letzten schließenden Klammer darf kein weiterer Text stehen.
- Jeder Pin, jedes Joint, jedes Data Bit und jeder Platz `SP[i]` und `PV[i]` darf nur einmal vergeben sein. Ein- und Ausgänge zählen ihre Data Bits getrennt: Eingang 0 und Ausgang 0 dürfen beide vorkommen.

### 2.3 Größe

Die Datei darf höchstens **7677 Byte** groß sein. Zählt alles, auch Leerzeichen und Kommentare. Wird sie zu groß, schreibe je Modul nur eine Zeile. Die Meldung des Boards nennt gerundet „8 kB“.

Zusätzlich hat das Board 12500 Byte Speicher zum Einlesen. Reicht er nicht, sperrt es mit Grund 2.

### 2.4 Vollständiges Beispiel

Drei Achsen, drei Eingänge, ein Ausgang, Spindel. Die Schrittzeiten musst du an deine Endstufen anpassen.

```json
{
  "Board": "EC500",
  "Comment": "Drei Achsen, Beispiel",
  "Threads": [
    {
      "Thread": "Base",
      "Frequency": 40000
    },
    {
      "Thread": "Servo",
      "Frequency": 1000
    }
  ],
  "Modules": [
    {
      "Thread": "DMA",
      "Type": "DMAstepgen",
      "Comment": "X",
      "Joint Number": 0,
      "Step Pin": "P1_22",
      "Direction Pin": "P1_17",
      "Step Length": 5,
      "Step Space": 5,
      "Dir Setup": 10,
      "Dir Hold": 10
    },
    {
      "Thread": "DMA",
      "Type": "DMAstepgen",
      "Comment": "Y",
      "Joint Number": 1,
      "Step Pin": "P1_24",
      "Direction Pin": "P1_31",
      "Step Length": 5,
      "Step Space": 5,
      "Dir Setup": 10,
      "Dir Hold": 10
    },
    {
      "Thread": "DMA",
      "Type": "DMAstepgen",
      "Comment": "Z",
      "Joint Number": 2,
      "Step Pin": "P1_18",
      "Direction Pin": "P1_25",
      "Step Length": 5,
      "Step Space": 5,
      "Dir Setup": 10,
      "Dir Hold": 10
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "IN14",
      "Pin": "P4_15",
      "Mode": "Input",
      "Data Bit": 17,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "IN15",
      "Pin": "P4_25",
      "Mode": "Input",
      "Data Bit": 18,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "IN16",
      "Pin": "P4_09",
      "Mode": "Input",
      "Data Bit": 19,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "OT01",
      "Pin": "P3_12",
      "Mode": "Output",
      "Data Bit": 0
    },
    {
      "Thread": "Servo",
      "Type": "Spindle PWM",
      "Comment": "VSO",
      "SP[i]": 0
    }
  ]
}
```

Die Beispiele sind zum Lesen umbrochen. In deiner Datei darf jedes Modul auch in einer Zeile stehen, das spart Platz (Abschnitt 2.3).

Eine Vorlage mit allen Klemmen des EC500 ist [ec500-rt1052-DMA.txt](../../LinuxCNC/remora-ec500/ec500-rt1052-DMA.txt).

### 2.5 Prüfen und hochladen

Prüfe die Datei vorher am PC. Der Test liest sie mit demselben Code wie das Board:

```text
python tests/run.py test_config --config meine-datei.txt
```

Voraussetzungen dafür stehen in [building-and-testing.md](../EN/building-and-testing.md) (englisch). Wie du die Datei hochlädst, steht in [installation.md](installation.md).

> **Warnung:** Beende vor dem Upload LinuxCNC und mache Antriebe und Spindel stromlos. Sichere eine hängende Achse gegen Absacken. Das Board startet nach dem Upload neu.

Das Board prüft in zwei Schritten:

| Wann | Was wird geprüft | Bei einem Fehler |
|---|---|---|
| beim Upload | Länge, Prüfsumme, lesbares JSON, oberste Ebene, `Threads` | Die alte Konfiguration bleibt gespeichert, das Upload-Skript meldet den Fehler, das Board startet neu |
| nach dem Neustart | jeder Eintrag in `Modules` | Die neue Konfiguration ist gespeichert, aber das Board ist gesperrt. Grund und Modul stehen in `remora.lock-reason` und `remora.lock-module` |

Gehen am Ende alle Bestätigungen des Boards verloren, meldet das Skript einen Fehler, obwohl die neue Konfiguration schon gespeichert ist. Lies nach einem Fehler deshalb ohne LinuxCNC die Startmeldungen des Boards: `python3 tools/board_meldungen.py --teil start`. `Restart: cause 5` heißt, der letzte Neustart kam nach einem gespeicherten Upload. Das kann auch ein früherer gewesen sein. Im Zweifel noch einmal hochladen.

Ein gesperrtes Board nimmt weiter Uploads an. Du kannst eine fehlerhafte Datei also ersetzen, ohne neu zu flashen.

## 3. Threads

Ein Thread ist eine Aufgabe, die das Board in festem Takt ausführt. Jedes Modul gehört zu genau einem Thread.

| Thread | Aufgabe | `Frequency` | Vorgabe |
|---|---|---|---|
| `Base` | schnelle Software-Module | 1000 bis 100000 Hz | 40000 |
| `Servo` | Ein- und Ausgänge, Spindel, Überwachung | 250 bis 4000 Hz | 1000 |
| `DMA` | Schritte per DMA | Der Eintrag darf fehlen. Eine angegebene Frequenz wird nicht benutzt | fest |

Schlüssel in einem Eintrag von `Threads`:

| Schlüssel | Pflicht | Bedeutung |
|---|---|---|
| `Thread` | ja | `"Base"`, `"Servo"` oder `"DMA"` |
| `Frequency` | bei `Base` und `Servo` ja | Frequenz in Hz |
| `Comment` | nein | ohne Wirkung |

- Fehlt `Threads` oder ein Eintrag darin, gelten die Vorgaben.
- Ein falscher Eintrag sperrt mit Grund 5, ein doppelter Thread mit Grund 9. Beim Upload fällt beides schon vorher auf.
- `Base` läuft nur, wenn mindestens ein Modul ihn benutzt. `Servo` läuft immer.
- Die DMA-Schrittausgabe arbeitet fest mit einem Raster von 1 µs und Puffern von 1 ms.

**Empfehlung:** Lass `Servo` auf 1000 und stelle in LinuxCNC `SERVO_PERIOD = 1000000` ein. Darauf sind der DMA-Puffer und die Zeiten der Encoder-Indexpulse ausgelegt. Andere Werte nimmt die Firmware an, sie wurden aber nicht an der Hardware geprüft.

## 4. Module

### 4.1 Übersicht

| `Type` | `Thread` | Aufgabe | HAL |
|---|---|---|---|
| `DMAstepgen` | `DMA` | Schritt und Richtung, bis 500 kHz | `remora.joint.N.*` |
| `Stepgen` | `Base` | **nicht mehr benutzen,** Schritt und Richtung per Software | `remora.joint.N.*` |
| `Digital Pin` | `Servo` | ein Eingang oder ein Ausgang | `remora.input.NN`, `remora.output.NN` |
| `Spindle PWM` | `Servo` | Spindeldrehzahl | `remora.SP.i` |
| `Encoder` | `Base` | Encoder per Software | `remora.PV.i` |
| `QDC` | `Base` | Encoder per Hardware-Zähler | `remora.PV.i` |
| `NVMPG` | `Servo` | serielles NVMPG-Handrad | `remora.NVMPGinput.n` |

Diese drei Schlüssel gibt es bei jedem Modul. Sie stehen in den Tabellen unten nicht noch einmal:

| Schlüssel | Pflicht | Bedeutung |
|---|---|---|
| `Thread` | ja | muss zur Tabelle oben passen, sonst Sperre mit Grund 6 |
| `Type` | ja | muss zur Tabelle oben passen, sonst Sperre mit Grund 6 |
| `Comment` | nein | Text, erscheint nur in den Startmeldungen |

### 4.2 Verhalten bei Fehlern

Ein fehlerhaftes Modul wird nicht übersprungen. Das **ganze Board sperrt**, bis eine richtige Konfiguration geladen und das Board neu gestartet ist (Code, PC).

| Fehler | Grund |
|---|---|
| `Thread` oder `Type` fehlt, ist unbekannt oder passt nicht zusammen | 6 |
| Pflichtschlüssel fehlt, Schlüssel unbekannt oder doppelt, Wert außerhalb des Bereichs, falsche Art (Text statt Zahl) | 7 |
| Pin ist für einen `QDC`-Encoder nicht möglich | 8 |
| Pin, Joint, Data Bit, `SP[i]`, `PV[i]` oder `ENC No` doppelt, zweites `NVMPG`, oder Pin reserviert | 9 |

`remora.lock-module` nennt das erste fehlerhafte Modul. Gezählt wird die Position in der Liste `Modules`, beginnend mit 1.

### 4.3 Pinnamen

Pins heißen `Px_y`, zum Beispiel `P1_22` oder `P4_09`. `P4_9` ist auch erlaubt. Port ist 1 bis 4, Pin 0 bis 31, bei Port 3 nur 0 bis 27.

Diese Pins braucht das Board selbst. Wer sie benutzt, bekommt Sperrgrund 9:

| Pins | Wofür |
|---|---|
| `P1_4` bis `P1_9`, `P1_11` | Start und Programmieranschluss |
| `P2_16`, `P2_17` | serielle Schnittstelle |
| `P2_20` bis `P2_31` | Netzwerk und serielle Schnittstelle |
| `P3_0` | Verbindungs-LED |
| `P3_5` bis `P3_11` | Flash-Speicher |

Welche Klemme an welchem Pin liegt, steht in Abschnitt 5.

### 4.4 DMAstepgen

Der Schrittgenerator für alle Achsen. Ein Modul je Achse.

| Schlüssel | Pflicht | Werte | Vorgabe | Wirkung |
|---|---|---|---|---|
| `Joint Number` | ja | 0 bis 5 | – | Nummer des Joints in LinuxCNC |
| `Step Pin` | ja | nur Port 1 (`P1_x`) | – | Schrittausgang |
| `Direction Pin` | ja | nur Port 1, anders als `Step Pin` | – | Richtungsausgang |
| `Step Length` | ja | 0 bis 255 µs | – | Dauer des Schrittpulses |
| `Step Space` | ja | 0 bis 255 µs | – | Mindestpause bis zum nächsten Puls |
| `Dir Setup` | nein | 0 bis 255 µs | 5 µs | Zeit vom Richtungswechsel bis zum nächsten Schritt |
| `Dir Hold` | nein | 0 bis 255 µs | 5 µs | Zeit vom letzten Schritt bis zum Richtungswechsel |

- Der Wert 0 bedeutet bei allen vier Zeiten 1 µs.
- Fehlt `Dir Setup` oder `Dir Hold`, meldet das Board die Vorgabe von 5 µs beim Start. Trage die Werte aus dem Datenblatt deiner Endstufe ein.
- Höchste Schrittfrequenz in Hz = 1 000 000 / (`Step Length` + `Step Space`). Für 0 rechne mit 1.

| `Step Length` / `Step Space` | Höchste Frequenz |
|---|---|
| 1 / 1 µs | 500 kHz |
| 2 / 3 µs | 200 kHz |
| 5 / 5 µs | 100 kHz |

- Verlangt LinuxCNC mehr, begrenzt das Board auf diese Frequenz. Die Achse bleibt dann hinter der Sollposition zurück. LinuxCNC stoppt nur, wenn `FERROR` und `MIN_FERROR` in der INI passend gesetzt sind. Ein Befehl über 1 MHz, egal in welche Richtung, gilt als unsinnig und wird wie 0 behandelt.
- Passe auch `PRU_base_freq` an, siehe Abschnitt 6.1. Ohne diesen Parameter begrenzt LinuxCNC auf 40 kHz.
- Wird ein Joint gesperrt, kommen keine neuen Schritte mehr. Nach etwa 4 ms gehen seine beiden Pins auf low.
- Füllt das Board einen Puffer zu spät, stoppt es alle Schritte und startet neu (Neustart-Ursache 3).

### 4.5 Stepgen

> **Nicht mehr benutzen, nimm `DMAstepgen`.** Den Schrittgenerator per Software gibt es nur noch, damit alte Konfigurationen laufen. Mit den Vorgaben schafft er höchstens 20 kHz je Achse, `DMAstepgen` mit 5 / 5 µs schafft 100 kHz. Seine Schrittzeiten lassen sich nicht einstellen. Am EC500 gehen alle Schritt- und Richtungspins mit `DMAstepgen`.

Eine alte Konfiguration umstellen: Zuerst prüfen, ob alle Schritt- und Richtungspins auf Port 1 liegen (`P1_x`), sonst sperrt das Board. Dann `Thread` auf `DMA` und `Type` auf `DMAstepgen` setzen, dazu `Step Length`, `Step Space`, `Dir Setup` und `Dir Hold` aus dem Datenblatt deiner Endstufe eintragen, in ganzen µs und aufgerundet. Zum Schluss `PRU_base_freq` und `maxvel` anpassen, siehe Abschnitt 6.1. Mit stromlosen Antrieben testen.

| Schlüssel | Pflicht | Werte | Wirkung |
|---|---|---|---|
| `Joint Number` | ja | 0 bis 5 | Nummer des Joints in LinuxCNC |
| `Step Pin` | ja | nicht reservierter Pin | Schrittausgang |
| `Direction Pin` | ja | nicht reservierter Pin, anders als `Step Pin` | Richtungsausgang |

- Höchste Schrittfrequenz = halbe Frequenz des Threads `Base`. Bei 40 kHz sind das 20 kHz.
- Der Puls und die Vorlaufzeit der Richtung dauern mindestens eine Periode von `Base`, bei 40 kHz also 25 µs. Schrittzeiten sind nicht einstellbar. `Step Length` und die anderen Zeiten sind hier unbekannte Schlüssel und sperren das Board.
- Dasselbe Joint darf nicht gleichzeitig in `DMAstepgen` und `Stepgen` stehen.

### 4.6 Digital Pin

Ein Modul je Klemme.

| Schlüssel | Pflicht | Werte | Vorgabe | Wirkung |
|---|---|---|---|---|
| `Pin` | ja | nicht reservierter Pin | – | Pin der Klemme |
| `Mode` | ja | `"Input"`, `"Output"` | – | Eingang oder Ausgang |
| `Data Bit` | ja | 0 bis 31 | – | Nummer in HAL: `remora.input.NN` oder `remora.output.NN` |
| `Invert` | nein | `"True"`, `"False"` | `"False"` | kehrt das Signal um |
| `Modifier` | nein | `"Open Drain"`, `"Pull Up"`, `"Pull Down"`, `"Pull None"` | – | **ohne Wirkung** |

- **`Modifier` wird nur auf richtige Schreibweise geprüft.** Pull-ups und Pull-downs schaltet die Firmware nicht um. Lass den Schlüssel weg.
- **Ausgänge nur mit Data Bit 0 bis 15.** Die Firmware nimmt bis 31 an, aber HAL hat nur `remora.output.00` bis `.15`. Ein Ausgang mit Bit 16 bis 31 lässt sich nie schalten, und es kommt keine Fehlermeldung.
- Data Bits müssen nicht der Klemmennummer entsprechen. Übernimm am besten die Nummern aus Abschnitt 5.
- Die Vorlage invertiert alle Eingänge des EC500. Dann ist `remora.input.NN` = 1, solange die Klemme mit `COM-` verbunden ist.

> **Warnung zu invertierten Ausgängen:** Ohne Freigabe setzt das Board alle Ausgänge logisch auf 0. Bei `"Invert": "True"` ist der Pin dann elektrisch **ein**, sobald er eingerichtet ist, auch bei gesperrtem Board und bei Verbindungsverlust. Benutze `"Invert": "True"` nie für Spindel, Bremse, Ventil oder andere Verbraucher, die im Fehlerfall aus sein müssen. (Code)

> **Warnung zum Neustart:** Nach jedem Neustart ist der Pegel aller Ausgänge undefiniert, bis das Board die Konfiguration geladen hat. Das gilt auch für den Spindelausgang. Ausgänge ohne gültiges Modul richtet das Board gar nicht ein, zum Beispiel ohne gespeicherte Konfiguration oder im sicheren Modus. Verbraucher, die nie von selbst anlaufen dürfen, brauchen eine eigene Absicherung außerhalb des Boards. (Code, Pegel an der Hardware nicht geprüft)

### 4.7 Spindle PWM

| Schlüssel | Pflicht | Werte | Wirkung |
|---|---|---|---|
| `SP[i]` | ja | 0 bis 3 | Welcher HAL-Pin die Drehzahl vorgibt: `remora.SP.0` bis `remora.SP.3` |
| `Max RPM` | nein | beliebig | **ohne Wirkung** |

- Der Schlüssel heißt wörtlich `SP[i]`. Das `i` wird nicht ersetzt: `"SP[i]": 0`.
- `remora.SP.i` erwartet **Prozent von 0 bis 100**, keine Umdrehungen. Die Umrechnung machst du in HAL, siehe Abschnitt 6.7.
- Werte unter 0 oder über 100 begrenzt das Board. Ein ungültiger Wert (NaN) gilt als 0.
- Der Pin ist fest: `P2_00`, am EC500 die Klemme `VSO`. Die PWM läuft mit 100 Hz. Laut Handbuch gibt `VSO` 0 bis 10 V aus.
- Es ist nur ein Modul `Spindle PWM` möglich.
- Ohne Freigabe geht der Ausgang auf 0 %. Manche Umrichter laufen schon an, wenn nur die Drehzahlspannung anliegt. Ob das bei deinem so ist, steht in seinem Handbuch. Gib den Sollwert deshalb nur bei eingeschalteter Spindel weiter, wie in Abschnitt 6.7. Einschalten und Drehrichtung brauchen eigene Ausgänge, zum Beispiel OT01 und OT02.

### 4.8 Encoder

Zählt einen Encoder per Software im Thread `Base`.

| Schlüssel | Pflicht | Werte | Wirkung |
|---|---|---|---|
| `PV[i]` | ja | 0 bis 3 | HAL-Pin mit dem Zählerstand: `remora.PV.0` bis `.3` |
| `ChA Pin` | ja | nicht reservierter Pin | Kanal A |
| `ChB Pin` | ja | nicht reservierter Pin | Kanal B |
| `Index Pin` | nein | nicht reservierter Pin | Indexsignal |
| `Data Bit` | wenn `Index Pin` angegeben ist | 0 bis 31 | Eingangsbit, das den Index meldet |

- Der Schlüssel heißt wörtlich `PV[i]`: `"PV[i]": 0`.
- Gezählt werden alle vier Flanken. Ein Encoder mit 100 Strichen ergibt 400 Zähler je Umdrehung.
- Jeder Kanal wird einmal je Periode von `Base` abgetastet. Schnelle Encoder verlieren Zähler. Dann ist `QDC` die bessere Wahl.
- `remora.PV.i` ist eine Fließkommazahl. Bis etwa 16,7 Millionen Zähler ist sie auf einen Zähler genau.
- Nach jedem Neustart des Boards beginnt der Zähler wieder bei 0.
- Beim Index setzt das Board `remora.input.NN` für 121 Perioden von `Base` auf 1. In dieser Zeit bleibt `remora.PV.i` auf dem Stand beim Index stehen. Bei 40 kHz sind das 3 ms, bei 100 kHz nur 1,2 ms. LinuxCNC sieht den Puls sicher nur, wenn er länger dauert als seine Servo-Periode.
- Bleibt das Indexsignal länger als dieser Puls auf 1, löst der Software-Encoder erneut aus. `QDC` reagiert dagegen nur auf die Flanke.
- **Der Index muss am Pin im Ruhezustand low und beim Index high sein.** Ein `Invert` gibt es bei `Encoder` und `QDC` nicht. Die Klemmen IN01 bis IN16 arbeiten umgekehrt: Der Pin ist in Ruhe high und wird low, wenn die Klemme an `COM-` liegt. Ein Index-Ausgang, der beim Index nach `COM-` schaltet, löst dort beim Software-Encoder im Ruhezustand dauernd aus. Bei `QDC` löst er am Ende des Indexpulses aus statt am Anfang. Passend ist ein Ausgang, der in Ruhe nach `COM-` schaltet und beim Index öffnet. (Code und Vorlage, nicht an der Hardware geprüft)
- `Data Bit` ohne `Index Pin` wird geprüft, hat aber keine Wirkung.
- Ein Pin, der hier steht, darf nicht zusätzlich als `Digital Pin` vorkommen. Entferne seine Zeile aus der Vorlage. Dasselbe gilt für das Data Bit des Index.

### 4.9 QDC

Zählt einen Encoder mit einem Hardware-Zähler des Prozessors. Der Zählerstand kommt wie bei `Encoder` in `remora.PV.i`, die Hinweise dort gelten auch hier. An der Hardware nicht geprüft.

| Schlüssel | Pflicht | Werte | Vorgabe | Wirkung |
|---|---|---|---|---|
| `PV[i]` | ja | 0 bis 3 | – | HAL-Pin mit dem Zählerstand |
| `ENC No` | ja | 1 bis 4 | – | welcher Hardware-Zähler, je Encoder ein anderer |
| `ChA Pin` | ja | Tabelle unten | – | Kanal A |
| `ChB Pin` | ja | Tabelle unten | – | Kanal B |
| `Index Pin` | nein | nur Port 3 oder 4 | – | Indexsignal |
| `Data Bit` | wenn `Index Pin` angegeben ist | 0 bis 31 | – | Eingangsbit, das den Index meldet |
| `Filter PER` | nein | 0 bis 255 | 0 | Abtastabstand des Eingangsfilters, 0 = Filter aus |
| `Filter CNT` | nein | 0 bis 7 | 0 | Eine Flanke gilt nach `Filter CNT` + 3 gleichen Abtastungen |

Nur diese Pins eignen sich für `ChA Pin` und `ChB Pin`. Ein anderer Pin sperrt mit Grund 8:

| Pin | Klemme am EC500 | Hinweis |
|---|---|---|
| `P4_13` | IN02 | |
| `P4_14` | IN03 | |
| `P3_21` | IN08 | |
| `P4_00` | IN11 | nur mit `"Board": "EC500"` |
| `P3_23` | IN12 | |
| `P4_15` | IN14 | |
| `P3_16` | WHA | siehe Warnung |
| `P3_17` | WHB | siehe Warnung |
| `P3_22` | SRO | siehe Warnung |
| `P4_16` | – | nur mit `"Board": "EC300"`, am EC500 nicht möglich |

> **Warnung:** Für `P3_16`, `P3_17` und `P3_22` meldet die Firmware beim Start, dass diese Eingänge nur 5 V vertragen. Das Handbuch nennt für `SRO` keine Spannung. Lege dort keine 24 V an.

Beispiel mit Index an IN13. Beachte den Hinweis zum Pegel des Index in Abschnitt 4.8. Die Pins stehen dann nicht zusätzlich als `Digital Pin` in der Datei:

```json
{
  "Board": "EC500",
  "Modules": [
    {
      "Thread": "Base",
      "Type": "QDC",
      "Comment": "Encoder an IN02, IN03, Index IN13",
      "PV[i]": 0,
      "ENC No": 1,
      "ChA Pin": "P4_13",
      "ChB Pin": "P4_14",
      "Index Pin": "P4_28",
      "Data Bit": 16,
      "Filter PER": 0,
      "Filter CNT": 0
    }
  ]
}
```

### 4.10 NVMPG

Liest das serielle NVMPG-Handrad. Außer `Thread`, `Type` und `Comment` gibt es keinen Schlüssel. Das Modul darf nur einmal vorkommen.

```json
{
  "Board": "EC500",
  "Modules": [
    {
      "Thread": "Servo",
      "Type": "NVMPG",
      "Comment": "serielles Handrad"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "WHA",
      "Pin": "P3_16",
      "Mode": "Input",
      "Data Bit": 20,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "WHB",
      "Pin": "P3_17",
      "Mode": "Input",
      "Data Bit": 21,
      "Invert": "True"
    }
  ]
}
```

- Der Schalter neben der Buchse `MPG` muss auf `NV` stehen (Handbuch).
- Die Tasten kommen in `remora.NVMPGinput.0` bis `.9` an. Die Firmware kennt 14 Tasten, HAL hat nur zehn Pins. Die übrigen vier sind nicht erreichbar.
- Das Drehrad selbst liegt auf den normalen Eingängen WHA und WHB.
- Für Anzeige und Tastenlogik gibt es eine eigene HAL-Komponente: [nvmpg.c](../../LinuxCNC/components/NVMPG/nvmpg.c). Ein Verdrahtungsbeispiel ist [remora-nv-mpg.hal](../../LinuxCNC/remora-ec500/remora-nv-mpg.hal).
- Erkennt das Board einen Übertragungsfehler oder Überlauf, gelten alle Tasten als losgelassen. Ein verfälschtes Byte ohne erkennbaren Fehler kann aber wie eine andere Taste aussehen, oder ein Loslassen geht verloren. Verlass dich bei sicherheitswichtigen Funktionen nicht auf diese Tasten.

Ein **einfaches Handrad** mit Achswahl- und Stufenschalter braucht dieses Modul nicht. Dort steht der Schalter auf `STD`, und alle Signale sind normale Eingänge (Data Bit 20 bis 30 in Abschnitt 5.2).

### 4.11 Was gelesen wird, aber nichts bewirkt

| Schlüssel | Wo | Was passiert |
|---|---|---|
| `Modifier` | `Digital Pin` | falsche Schreibweise sperrt, richtige ändert nichts |
| `Max RPM` | `Spindle PWM` | jeder Wert wird angenommen und nicht benutzt |
| `Frequency` | Thread `DMA` | wird nicht benutzt |
| `Data Bit` | `Encoder`, `QDC` ohne `Index Pin` | wird geprüft und nicht benutzt |
| `Comment` | überall | reine Beschreibung |

## 5. Klemmen des EC500

Die Zuordnung von Klemme zu Pin stammt aus der Vorlage [ec500-rt1052-DMA.txt](../../LinuxCNC/remora-ec500/ec500-rt1052-DMA.txt), die auf das Original-Projekt zurückgeht. Sie ist nicht Klemme für Klemme am Board nachgemessen. Prüfe jede benutzte Klemme einzeln, bevor du Antriebe einschaltest.

Die Data Bits sind eine Vereinbarung der Vorlage. Du darfst andere vergeben, musst dann aber deine HAL-Datei anpassen.

### 5.1 Achsen

| Achse am Gehäuse | Joint | `Step Pin` | `Direction Pin` |
|---|---|---|---|
| X | 0 | `P1_22` | `P1_17` |
| Y | 1 | `P1_24` | `P1_31` |
| Z | 2 | `P1_18` | `P1_25` |
| A | 3 | `P1_27` | `P1_21` |
| B | 4 | `P1_16` | `P1_23` |
| C | 5 | `P1_20` | `P1_19` |

Je Achse gibt es vier Klemmen: Puls + und −, Richtung + und −. Sie sind für Endstufen mit Differenzeingang gedacht (Handbuch). Eine Spannung nennt das Handbuch nicht.

### 5.2 Eingänge

| Klemme | Pin | Data Bit | Hinweis |
|---|---|---|---|
| FHA | `P3_26` | 0 | |
| FHB | `P4_30` | 1 | |
| SRO | `P3_22` | 2 | |
| SJR | `P4_24` | 3 | in der Vorlage „SRJ“ geschrieben |
| IN01 | `P3_25` | 4 | |
| IN02 | `P4_13` | 5 | |
| IN03 | `P4_14` | 6 | |
| IN04 | `P3_24` | 7 | |
| IN05 | `P3_18` | 8 | |
| IN06 | `P4_31` | 9 | |
| IN07 | `P4_27` | 10 | |
| IN08 | `P3_21` | 11 | |
| IN09 | `P3_19` | 12 | |
| IN10 | `P3_20` | 13 | |
| IN11 | `P4_00` | 14 | |
| IN12 | `P3_23` | 15 | |
| IN13 | `P4_28` | 16 | |
| IN14 | `P4_15` | 17 | |
| IN15 | `P4_25` | 18 | |
| IN16 | `P4_09` | 19 | |
| WHA | `P3_16` | 20 | Handrad, Kanal A |
| WHB | `P3_17` | 21 | Handrad, Kanal B |
| TX/BIN | `P4_26` | 22 | Handrad, Achswahl B |
| RX/CIN | `P4_23` | 23 | Handrad, Achswahl C |
| XIN | `P4_22` | 24 | Handrad, Achswahl X |
| YIN | `P4_21` | 25 | Handrad, Achswahl Y |
| ZIN | `P4_20` | 26 | Handrad, Achswahl Z |
| AIN | `P4_19` | 27 | Handrad, Achswahl A |
| X100IN | `P4_18` | 28 | Handrad, Stufe ×100 |
| X10IN | `P4_17` | 29 | Handrad, Stufe ×10 |
| EP | `P4_16` | 30 | Handrad, Notaus-Taster |
| INDEX | `P3_27` | 31 | Klemme an der Spindel |

- IN01 bis IN16 sind aktiv, wenn die Klemme mit `COM-` verbunden ist. Es fließen rund 6 mA (Handbuch, Strom gerechnet). Passend sind Schalter nach `COM-` und NPN-Sensoren.
- Dreiadriger NPN-Sensor: Braun an `COM+`, Schwarz an den Eingang, Blau an `COM-`. Foto und Schaltplan im Handbuch widersprechen sich hier. Diese Angabe folgt dem Schaltplan.
- FHA, FHB, SRO, SJR und INDEX schalten ebenfalls nach `COM-`. Spannung und Strom nennt das Handbuch nicht.

> **Warnung:** Der Notaus-Taster am Handrad (EP) ist nur ein normaler Eingang. Er läuft über Board, Netzwerk und LinuxCNC. Ist das Handrad abgesteckt, wirkt er nicht. Er ersetzt keinen elektrischen Notaus.

### 5.3 Ausgänge

| Klemme | Pin | Data Bit | Anschluss |
|---|---|---|---|
| OT01 | `P3_12` | 0 | Spindelklemme |
| OT02 | `P3_13` | 1 | Spindelklemme |
| OT03 | `P4_07` | 2 | Spindelklemme |
| OT04 | `P4_08` | 3 | Spindelklemme |
| OT05 | `P4_06` | 4 | Spindelklemme |
| OT06 | `P3_15` | 5 | Buchse `OUTPUT`, Pin 2 |
| OT07 | `P4_05` | 6 | Buchse `OUTPUT`, Pin 10 |
| OT08 | `P3_14` | 7 | Buchse `OUTPUT`, Pin 3 |
| OT09 | `P4_12` | 8 | Buchse `OUTPUT`, Pin 11 |
| OT10 | `P4_03` | 9 | Buchse `OUTPUT`, Pin 4 |
| OT11 | `P4_11` | 10 | Buchse `OUTPUT`, Pin 12 |
| OT12 | `P4_02` | 11 | Buchse `OUTPUT`, Pin 13 |
| OT13 | `P4_10` | 12 | Buchse `OUTPUT`, Pin 6 |
| OT14 | `P4_01` | 13 | Buchse `OUTPUT`, Pin 14 |
| OT15 | `P4_04` | 14 | Buchse `OUTPUT`, Pin 7 |
| OT16 | `P4_29` | 15 | Buchse `OUTPUT`, Pin 15 |

- Die Pins der Buchse `OUTPUT` sind aus Bild 2-7 im Handbuch (S. 11) abgelesen. Dort sind nur Pin 1 und 9 beziffert, der Rest ist gezählt. `COM+` liegt auf Pin 1 und 9, `COM-` auf Pin 5 und 8. Miss vor dem Anschließen nach.
- Die Ausgänge schalten nur nach Masse und liefern selbst keine Spannung. Ein älteres Handbuch nennt höchstens 100 mA je Ausgang. Am Board ist das nicht geprüft.

> **Warnung:** Die Buchse `OUTPUT` sieht aus wie die Handrad-Buchse `MPG`, führt aber 24 V an Pin 1 und 9. Stecke dort nie ein Handrad an.

### 5.4 Spindel und Versorgung

| Klemme | Bedeutung |
|---|---|
| `VSO` | Drehzahl 0 bis 10 V, Modul `Spindle PWM`, Pin `P2_00` |
| `GND` / `24V` | Versorgung des Boards |
| `COM-` / `COM+` | Versorgung der Ein- und Ausgänge |

- Reihenfolge der Spindelklemme von links: `VSO`, `INDEX`, `COM-`, `OT1` bis `OT5`. **Neben `VSO` liegt `INDEX`, nicht die Masse.**
- Beide Versorgungen sind nötig. Ein gemeinsames 24-V-Netzteil mit mindestens 50 W ist erlaubt (Handbuch).

## 6. HAL-Komponente

Quelle: [remora-eth-3.0.c](../../LinuxCNC/components/Remora-eth/remora-eth-3.0.c). Firmware und Komponente müssen aus demselben Stand sein. Haben sie ein unterschiedliches Protokoll, wird die Maschine nicht freigegeben. Verschiedene Stände mit gleichem Protokoll erkennt die Komponente nicht. Bei unterschiedlichem Protokoll wird meist `remora.version-error` 1. Bei sehr alter Firmware erkennt die Komponente die Antwort nicht. Dann bleibt der Pin 0, und sie meldet „no reply from the board“.

### 6.1 Laden

```text
loadrt remora-eth-3.0 PRU_base_freq=100000
```

| Parameter | Werte | Vorgabe | Bedeutung |
|---|---|---|---|
| `ctrl_type` | je Joint `p` oder `v` | `p` | Lage- oder Geschwindigkeitsvorgabe, zum Beispiel `ctrl_type=p,p,v` |
| `PRU_base_freq` | 40000 bis 500000 | 40000 | höchste Schrittfrequenz in Hz, die LinuxCNC verlangt |
| `ip_addr` | IP-Adresse | `10.10.10.10` | Adresse des Boards. Die Firmware benutzt fest diese Adresse |
| `reply_timeout_us` | 50 bis 2000 | 250 | Wartezeit auf eine Antwort in µs. Die Komponente begrenzt sie auf die halbe Servo-Periode und meldet das |

- `PRU_base_freq` ändert nichts am Board. Setze den Wert auf die höchste Frequenz deiner schnellsten Achse, bei `Step Length` 5 und `Step Space` 5 also 100000.
- Der Wert gilt für alle Achsen zusammen. Eine Achse mit niedrigerer Grenze braucht ein eigenes `maxvel`: höchstens ihre Schrittfrequenz geteilt durch ihr `scale`, immer als positive Zahl, auch bei negativem `scale`. `MAX_VELOCITY` in der INI muss darunter liegen.
- Schafft selbst die schnellste Achse weniger als 40 kHz, zum Beispiel bei 20 / 20 µs oder mit dem alten Software-`Stepgen`, lass den Wert auf 40000 und begrenze jede Achse über `maxvel`.
- `reply_timeout_us` sollte höchstens ein Viertel der Servo-Periode sein.
- `PRU_base_freq` oder `reply_timeout_us` außerhalb des Bereichs, oder ein falscher `ctrl_type`: Die Komponente lädt nicht.

### 6.2 Funktionen

| Funktion | Aufgabe |
|---|---|
| `remora.read` | liest Positionen, Eingänge und Zustand vom Board |
| `remora.update-freq` | berechnet die Schrittfrequenzen |
| `remora.write` | sendet Frequenzen, Ausgänge und Freigaben |

Reihenfolge im Servo-Thread:

```text
addf remora.read                servo-thread
addf motion-command-handler     servo-thread
addf motion-controller          servo-thread
addf remora.update-freq         servo-thread
addf remora.write               servo-thread
```

### 6.3 Allgemeine Pins

| Pin | Typ | Richtung | Bedeutung |
|---|---|---|---|
| `remora.enable` | bit | IN | 1 = Verbindung erwünscht |
| `remora.reset` | bit | IN | Wechsel von 0 auf 1 startet die Verbindung |
| `remora.motion-enabled` | bit | IN | muss an `motion.motion-enabled` hängen. Vorgabe 0 |
| `remora.status` | bit | OUT | 1 = verbunden und freigegeben |
| `remora.unhome` | bit | OUT | Puls, der die Referenz löscht |
| `remora.position-lost` | bit | OUT | 1 = Position nicht mehr verlässlich, neu referenzieren |
| `remora.config-error` | bit | OUT | 1 = Fehler in der Konfiguration, Sperrgrund 1 bis 9 |
| `remora.version-error` | bit | OUT | 1 = Board antwortet mit einer anderen Protokollversion |
| `remora.board-locked` | bit | OUT | 1 = Board ist gesperrt |
| `remora.board-state` | u32 | OUT | Zustand des Boards, Abschnitt 7.1 |
| `remora.lock-reason` | u32 | OUT | Sperrgrund, Abschnitt 7.2 |
| `remora.lock-module` | u32 | OUT | fehlerhaftes Modul, ab 1 gezählt, 0 = kein Modul |
| `remora.reset-cause` | u32 | OUT | Ursache des letzten Neustarts, Abschnitt 7.3 |
| `remora.late-fills` | u32 | OUT | zu spät gefüllte DMA-Puffer seit dem Einschalten, höchstens 255 |

### 6.4 Pins und Parameter je Joint

`N` ist 0 bis 5. Alle sechs Joints sind immer vorhanden, auch wenn du nur drei benutzt.

| Name | Typ | Richtung | Bedeutung |
|---|---|---|---|
| `remora.joint.N.enable` | bit | IN | Achse freigeben |
| `remora.joint.N.homed` | bit | IN | Achse ist referenziert. Vorgabe 1 |
| `remora.joint.N.pos-cmd` | float | IN | Sollposition |
| `remora.joint.N.vel-cmd` | float | IN | Sollgeschwindigkeit, nur bei `ctrl_type` `v` vorhanden |
| `remora.joint.N.pgain` | float | IN | Verstärkung der Lagekorrektur, Vorgabe 1,0 |
| `remora.joint.N.ff1gain` | float | IN | Vorsteuerung der Geschwindigkeit, Vorgabe 1,0 |
| `remora.joint.N.deadband` | float | IN | Abweichung, die nicht korrigiert wird. Vorgabe 0 = ein Schritt |
| `remora.joint.N.freq-cmd` | float | OUT | berechnete Schrittfrequenz in Hz |
| `remora.joint.N.pos-fb` | float | OUT | Istposition aus den ausgegebenen Schritten |
| `remora.joint.N.counts` | s32 | OUT | Schrittzähler |
| `remora.joint.N.scale` | float | Parameter RW | Schritte je Maschineneinheit, Vorgabe 1,0. Aus 0 wird 1,0 |
| `remora.joint.N.maxaccel` | float | Parameter RW | Beschleunigung in Einheiten/s², Vorgabe 1,0, 0 = unbegrenzt |
| `remora.joint.N.maxvel` | float | Parameter RW | Geschwindigkeit in Einheiten/s, 0 = nur durch `PRU_base_freq` begrenzt |

- **`maxaccel` immer setzen.** Die Vorgabe 1,0 ist sehr langsam. Wähle den Wert etwas über `MAX_ACCELERATION` aus der INI, die Beispiele nehmen 10 % mehr.
- `pgain` = 0 schaltet die Lagekorrektur ab. Die Beispiele benutzen 10.
- `pos-fb` ist kein Messwert von der Achse. Es zählt nur, was das Board ausgegeben hat. Verlorene Schritte des Motors sieht LinuxCNC nicht.

### 6.5 Ein- und Ausgänge, Spindel, Encoder

| Pin | Typ | Richtung | Bedeutung |
|---|---|---|---|
| `remora.input.00` bis `remora.input.31` | bit | OUT | Eingänge nach Data Bit |
| `remora.input.00.not` bis `remora.input.31.not` | bit | OUT | dieselben Eingänge umgekehrt |
| `remora.output.00` bis `remora.output.15` | bit | IN | Ausgänge nach Data Bit |
| `remora.SP.0` bis `remora.SP.3` | float | IN | Vorgabewerte, bei `Spindle PWM` 0 bis 100 % |
| `remora.PV.0` bis `remora.PV.3` | float | OUT | Zählerstände der Encoder |
| `remora.NVMPGinput.0` bis `remora.NVMPGinput.9` | bit | OUT | Tasten des NVMPG-Handrads |

> **Warnung:** Ohne Verbindung und bei gesperrtem Board behalten die Eingänge ihren letzten Wert. Werte sie nur aus, solange `remora.status` 1 ist. Ein Schalter, der bei Verbindungsverlust gedrückt wird, bleibt unbemerkt.

**Diagnosewerte in `remora.PV`:** Plätze ohne Encoder benutzt die Firmware für eigene Werte. Sie füllt die freien Plätze von `remora.PV.3` abwärts in dieser Reihenfolge:

| Reihenfolge | Wert | Ohne Encoder in |
|---|---|---|
| 1 | zu spät gefüllte DMA-Puffer | `remora.PV.3` |
| 2 | längste Füllzeit eines DMA-Puffers in µs | `remora.PV.2` |
| 3 | längste Bearbeitungszeit im Netzwerkteil in µs | `remora.PV.1` |
| 4 | Zahl der Korrekturen an Schritt- und Richtungspins | `remora.PV.0` |

Belegt ein Encoder einen Platz, rutschen die Werte nach. Mit einem Encoder auf `PV[i]` 3 steht der erste Wert in `remora.PV.2`.

Für zu spät gefüllte Puffer ist `remora.late-fills` besser. Der Pin ist immer derselbe, und der Wert bleibt über einen Neustart erhalten.

### 6.6 Diese Verbindungen sind Pflicht

| Von | Nach | Warum |
|---|---|---|
| `iocontrol.0.user-enable-out` | `remora.enable` | Verbindung einschalten |
| `iocontrol.0.user-request-enable` | `remora.reset` | Verbindung starten |
| `remora.status` | `iocontrol.0.emc-enable-in` | LinuxCNC geht in den Notaus, wenn das Board nicht freigibt |
| `motion.motion-enabled` | `remora.motion-enabled` | Ohne diese Leitung beendet die Komponente die Freigabe, sobald eine Achse freigegeben wird |
| `joint.N.amp-enable-out` | `remora.joint.N.enable` | Achse freigeben. **Nie mit `setp` fest auf 1 setzen** |
| `joint.N.motor-pos-cmd` | `remora.joint.N.pos-cmd` | Sollposition |
| `remora.joint.N.pos-fb` | `joint.N.motor-pos-fb` | Istposition |
| `joint.N.homed` | `remora.joint.N.homed` | Damit die Komponente weiß, ob noch referenziert ist |
| `remora.unhome` | `halui.joint.N.unhome` | Löscht die Referenz nach Positionsverlust |

Dazu `scale` und `maxaccel` je benutztem Joint.

In der INI müssen `HALUI = halui` unter `[HAL]` und `NO_FORCE_HOMING = 0` unter `[TRAJ]` stehen. Sonst laufen Programme auch ohne neue Referenzfahrt.

Beispiel für eine Achse. Die Werte aus der INI-Datei heißen wie im Beispiel [remora-ec500.hal](../../LinuxCNC/remora-ec500/remora-ec500.hal), dort ist es für drei Achsen ausgeführt:

```text
loadrt [KINS]KINEMATICS
loadrt [EMCMOT]EMCMOT servo_period_nsec=[EMCMOT]SERVO_PERIOD num_joints=[KINS]JOINTS
loadrt remora-eth-3.0 PRU_base_freq=100000
loadrt not names=remora-not-ok

addf remora.read                servo-thread
addf remora-not-ok              servo-thread
addf motion-command-handler     servo-thread
addf motion-controller          servo-thread
addf remora.update-freq         servo-thread
addf remora.write               servo-thread

net user-enable-out      iocontrol.0.user-enable-out     => remora.enable
net user-request-enable  iocontrol.0.user-request-enable => remora.reset
net remora-status        remora.status => iocontrol.0.emc-enable-in remora-not-ok.in
net remora-fault         remora-not-ok.out => joint.0.amp-fault-in
net motion-enabled       motion.motion-enabled => remora.motion-enabled

setp remora.joint.0.scale     [JOINT_0]SCALE
setp remora.joint.0.maxaccel  [JOINT_0]STEPGEN_MAXACCEL
setp remora.joint.0.maxvel    [JOINT_0]STEPGEN_MAXVEL
setp remora.joint.0.pgain     [JOINT_0]PGAIN

net j0pos-cmd  joint.0.motor-pos-cmd  => remora.joint.0.pos-cmd
net j0pos-fb   remora.joint.0.pos-fb  => joint.0.motor-pos-fb
net j0enable   joint.0.amp-enable-out => remora.joint.0.enable
net j0homed    joint.0.homed          => remora.joint.0.homed
net unhome     remora.unhome          => halui.joint.0.unhome
```

Die Verbindung über `remora-not-ok` nach `joint.N.amp-fault-in` ist nicht zwingend, aber empfohlen. LinuxCNC stoppt dann schon im Servo-Thread und nicht erst über `iocontrol`.

### 6.7 Beispiele für Ein- und Ausgänge

Referenzschalter an IN14, Spindel mit höchstens 24000 1/min an `VSO`, Rechtslauf über OT01:

```text
net x-home  remora.input.17 => joint.0.home-sw-in

loadrt mux2 names=spindle-select
loadrt scale names=spindle-percent
addf spindle-select servo-thread
addf spindle-percent servo-thread
setp spindle-select.in0 0
setp spindle-percent.gain 0.0041666667
net spindle-on    spindle.0.on            => spindle-select.sel
net spindle-rpm   spindle.0.speed-out-abs => spindle-select.in1
net spindle-set   spindle-select.out      => spindle-percent.in
net spindle-duty  spindle-percent.out     => remora.SP.0
net spindle-cw    spindle.0.forward       => remora.output.00
```

`gain` ist 100 geteilt durch die höchste Drehzahl. `mux2` hält den Sollwert auf 0, solange die Spindel aus ist. Ohne ihn kann schon ein S-Wort vor M3 Spannung an den Umrichter legen. OT01 schaltet hier den Eingang „Rechtslauf“ (oft `FWD`) am Umrichter. Braucht dein Umrichter zusätzlich ein Startsignal oder Linkslauf, belege dafür eigene Ausgänge mit `spindle.0.on` und `spindle.0.reverse`. Dieses Beispiel ist aus den Pinbeschreibungen zusammengestellt und wurde nicht ausgeführt.

### 6.8 Verhalten bei Freigabe und Fehlern

Am Code belegt und am PC simuliert. An der Hardware sind nur Freigabe und Stopp bei „Maschine aus“ geprüft.

| Ereignis | Was passiert |
|---|---|
| Notaus lösen, Board antwortet nicht | Die Komponente gibt nach 50 Durchläufen auf, `remora.status` bleibt 0. Notaus erneut lösen |
| `joint.N.enable` oder `motion-enabled` ist schon 1, bevor `status` 1 ist | Die Verbindung wird abgelehnt |
| `joint.N.enable` ist 1, während `motion-enabled` 0 ist | Die Freigabe endet für alle Achsen |
| Eine Achse wird in Fahrt gesperrt | Die Freigabe endet für alle Achsen. Stopp ohne Rampe, Position gilt als verloren. Schritte im DMA-Puffer laufen noch rund 2 ms nach |
| Drei Leseantworten oder drei Schreibbestätigungen in Folge fehlen | `remora.status` geht auf 0, LinuxCNC in den Notaus |
| Das Board bekommt keine gültigen Befehle mehr | Nach dem Zeitlimit aus Abschnitt 8.2 beendet es die Freigabe selbst: Ausgänge logisch 0, Spindel 0 %, keine neuen Schritte. Schritte, die schon im DMA-Puffer stehen, werden noch ausgegeben, höchstens rund 2 ms lang |
| Board startet neu | Position gilt als verloren |

**Position verloren:** `remora.position-lost` wird 1. Die Komponente schickt Pulse an `remora.unhome`, bis die benutzten Joints nicht mehr referenziert sind. Warte, bis die Referenzen gelöscht sind. Löse dann den Notaus in LinuxCNC noch einmal, schalte die Maschine ein und referenziere neu. Ist `joint.N.homed` nicht verbunden, bleibt `position-lost` stehen, bis LinuxCNC neu startet.

## 7. Zustände, Sperrgründe und Neustart-Ursachen

Der ausführliche Text steht in den Meldungen des Boards. LinuxCNC muss dafür beendet sein:

```text
python3 tools/board_meldungen.py
```

### 7.1 Zustand: `remora.board-state`

| Nummer | Bedeutung |
|---|---|
| 0 | startet, oder noch keine Verbindung |
| 1 | wartet auf LinuxCNC |
| 2 | bereit |
| 3 | freigegeben |
| 4 | gesperrt, siehe `remora.lock-reason` |

### 7.2 Sperrgründe: `remora.lock-reason`

Eine Sperre endet erst mit einem Neustart. Bis dahin gibt es keine Schritte, und LinuxCNC bekommt keine Freigabe.

| Nummer | Bedeutung | Abhilfe |
|---|---|---|
| 0 | nicht gesperrt | – |
| 1 | JSON nicht lesbar | Klammern, Kommas und Anführungszeichen prüfen. Kein Text hinter der letzten Klammer |
| 2 | JSON zu groß für den Speicher | Kommentare und Module kürzen |
| 3 | keine brauchbare Konfiguration: nichts gespeichert, unbekannter oder doppelter Schlüssel auf der obersten Ebene, `Board` kein Text, `Modules` fehlt oder ist leer | Konfiguration hochladen oder oberste Ebene berichtigen. Nach dem ersten Flashen normal |
| 4 | sicherer Modus nach drei Abstürzen in Folge | Meldungen lesen, richtige Konfiguration hochladen oder Strom aus und ein |
| 5 | falscher Eintrag in `Threads` | Abschnitt 3 |
| 6 | Modul ohne oder mit falschem `Thread` oder `Type` | Abschnitt 4.1, Modul laut `remora.lock-module` |
| 7 | falscher Wert, fehlender oder unbekannter Schlüssel in einem Modul | Tabelle des Moduls, Modul laut `remora.lock-module` |
| 8 | Pin für `QDC` nicht möglich | Pin aus Abschnitt 4.9 nehmen, `Board` prüfen |
| 9 | etwas doppelt vergeben oder Pin reserviert | doppelten Pin, Joint, Data Bit, Platz oder Thread suchen, Abschnitt 4.3 |
| 16 | Watchdog startet nicht | Strom aus und ein. Bleibt es, ist Board oder Firmware fehlerhaft |
| 17 | Upload der Konfiguration läuft, ersetzt jeden anderen Grund | warten, das Board startet danach neu |
| 18 | keine Kennung für diesen Start erzeugt | Strom aus und ein. Bleibt es, ist Board oder Firmware fehlerhaft |
| 19 | DMA-Schrittausgabe lässt sich nicht anhalten | **Antriebe stromlos machen**, dann Strom aus und ein und Meldungen lesen |

Die Nummern 10 bis 15 gibt es nicht. `remora.config-error` ist 1 bei den Gründen 1 bis 9.

### 7.3 Neustart-Ursachen: `remora.reset-cause`

| Nummer | Bedeutung | Abhilfe |
|---|---|---|
| 0 | unbekannt | Meldungen lesen |
| 1 | eingeschaltet oder Reset-Pin | normal. In Betrieb: Versorgung prüfen |
| 2 | Watchdog, die Firmware hing | Meldungen lesen (`--teil vorher`) und melden |
| 3 | Schutz der DMA-Schrittausgabe: Puffer zu spät gefüllt | `remora.late-fills` beobachten, Meldungen lesen und melden |
| 4 | Software: Absturz, interner Fehler oder Debug-Probe | Meldungen lesen und melden |
| 5 | neue Konfiguration gespeichert | normal |
| 6 | Upload abgebrochen, alte Konfiguration bleibt | Fehlermeldung des Upload-Skripts beachten, neu hochladen |
| 7 | Zeitlimit beim Upload | Kabel und Netzwerk prüfen, neu hochladen |
| 8 | andere: Temperatur, JTAG oder ein anderer Watchdog des Prozessors | Kühlung und angeschlossene Debug-Probe prüfen |

Nach jedem Neustart im laufenden Betrieb: neu referenzieren und erst die Ursache klären.

## 8. Feste Werte

Diese Werte stehen fest in der Firmware. Die JSON-Datei kann sie nicht ändern.

### 8.1 Netzwerk

| Was | Wert |
|---|---|
| IP-Adresse des Boards | `10.10.10.10` |
| Netzmaske | `255.255.255.0` |
| Gateway | `10.10.10.1` |
| UDP 27181 | Daten zwischen LinuxCNC und Board, der PC sendet ebenfalls von 27181 |
| UDP 27182 | Anzeige des NVMPG-Handrads |
| UDP 27183 | Meldungen des Boards, nur ohne LinuxCNC-Verbindung und ohne Upload |
| UDP 69 | Upload der Konfiguration (TFTP) |

> **Warnung:** Das Board hat keinen Zugriffsschutz. Jeder Rechner im selben Netz kann es ansprechen. Verbinde es direkt mit einer eigenen Netzwerkbuchse des CNC-Rechners. Zwei Boards im selben Netz stören sich, weil beide dieselbe Adresse haben.

Solange eine Freigabe besteht, nimmt das Board Befehle nur von dem Rechner an, der sie begonnen hat.

### 8.2 Zeiten

| Was | Wert |
|---|---|
| Verbindung gilt als verloren | 5 ms, aufgerundet auf ganze Servo-Perioden, danach mit der nächsten Periode ohne gültigen Befehl. Bei 1 kHz ist das die sechste, bei 250 Hz die dritte |
| Watchdog für DMA und Servo-Thread | 10 ms, beim Upload 1500 ms. Geht diese Umstellung nicht, ist er während des Uploads aus |
| Überwachung der Hauptschleife | 500 ms |
| Zeitlimit beim Upload | 10 s ohne neues Paket |
| Neustart nach dem Upload | 3,5 s nach der letzten Bestätigung. Wiederholt der PC das letzte Paket, verlängert sich das, höchstens auf 10 s nach dem Speichern |
| Sicherer Modus | nach drei Abstürzen in Folge, wenn kein Lauf 5 s erreicht |
| Netzwerkchip antwortet nicht | nach 10 s Neustart, höchstens dreimal in Folge |

### 8.3 Speicher

| Was | Wert |
|---|---|
| Speicherort der Konfiguration | Flash ab `0x200000` |
| Speicherplätze | zwei. Bricht ein Upload vor dem Speichern ab, bleibt die vorige Konfiguration erhalten |
| Größe der JSON | höchstens 7677 Byte |

## 9. Geändert gegenüber dem Original

Verglichen mit dem Stand `8d44d17` des Original-Projekts. Aus dem Code abgeleitet. Die Fehlerbehebungen stehen in [CHANGES.md](../../CHANGES.md) (englisch).

### 9.1 Vor dem Umstieg prüfen

- Firmware und HAL-Komponente immer zusammen wechseln.
- In die eigene HAL-Datei gehören neu: `remora.motion-enabled`, `remora.joint.N.homed` und `remora.unhome`, siehe Abschnitt 6.6.
- Die eigene JSON-Datei mit dem Test aus Abschnitt 2.5 prüfen. Was früher stillschweigend übergangen wurde, sperrt jetzt.
- `Dir Setup` und `Dir Hold` ausdrücklich angeben.
- `PGAIN` in der INI prüfen: Eine 0 wirkt jetzt als 0.

### 9.2 Konfiguration

| Thema | Original | v11 |
|---|---|---|
| Falscher, unbekannter oder doppelter Schlüssel | wurde übergangen | sperrt das Board |
| Pin, Joint oder Data Bit doppelt vergeben | wurde angenommen | sperrt das Board |
| `Index Pin` ohne `Data Bit` | wurde angenommen | sperrt das Board |
| Keine Konfiguration gespeichert | fuhr mit einer Vorgabe für drei Achsen | bleibt gesperrt |
| Größe der JSON | nur eine grobe Prüfung der Längenangabe | höchstens 7677 Byte |
| Frequenzen der Threads | frei | Grenzen aus Abschnitt 3 |
| Upload | jederzeit | nur ohne LinuxCNC-Verbindung, danach Neustart |

### 9.3 Bewegung

| Thema | Original | v11 |
|---|---|---|
| Software-`Stepgen` | bis zur Frequenz von `Base` | höchstens die Hälfte |
| Gesperrte Achse, `DMAstepgen` | Pins sofort low | Pins nach etwa 4 ms low |
| DMA-Puffer zu spät gefüllt | lief weiter | Stopp und Neustart |
| Absturz der Firmware | blieb stehen | hält die Schrittausgabe an und startet neu |
| Neustart des Boards oder Stopp der Freigabe in Fahrt | Referenz blieb gültig | Referenz wird gelöscht |
| `joint.N.enable` vor „Maschine ein“ schon 1 | wurde angenommen | keine Verbindung |

### 9.4 HAL und Netzwerk

| Thema | Original | v11 |
|---|---|---|
| `pgain` oder `ff1gain` = 0 | wurde zu 1,0 | gilt als 0 |
| Wartezeit auf eine Antwort | bis 200 ms | 250 µs, einstellbar |
| Was die Verbindung hält | Lesen und Schreiben | nur Schreiben |
| Absender von Befehlen | jeder | nur einer je Freigabe |
| Freie `remora.PV.i` | 0 | Diagnosewerte |
| Meldungen des Boards | nur seriell | auch über das Netzwerk |

Neue Parameter beim Laden: `ip_addr` und `reply_timeout_us`.

Neue Pins: `motion-enabled`, `unhome`, `position-lost`, `config-error`, `version-error`, `board-locked`, `board-state`, `lock-reason`, `lock-module`, `reset-cause`, `late-fills` und je Joint `homed`. Neuer Parameter je Joint: `maxvel`.
