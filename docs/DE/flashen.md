# EC500 mit Remora flashen

**Benutzung auf eigene Gefahr.** Beim Flashen kann dein Board dauerhaft unbrauchbar werden. Keine Gewährleistung und, soweit gesetzlich zulässig, keine Haftung für Schäden, siehe [README](../../README.md#use-at-your-own-risk).

„Flashen“ heißt: Die Firmware, also das Programm auf dem Board, wird durch eine andere ersetzt. Danach versteht das EC500 kein Mach3 mehr, dafür LinuxCNC mit Remora.
Diese Anleitung führt von „Board liegt auf dem Tisch“ bis „Board meldet seine neue Version“. Danach geht es mit [Remora mit LinuxCNC installieren](installation.md) weiter.

**Für wen:** Du hast ein EC500, kannst ein Terminal bedienen und hast noch nie einen Mikrocontroller geflasht.

> **Stand der Firmware**
> - Der Hardwaretest ist **nicht abgeschlossen**. Die aktuelle Version `reworked-v11` ist **nicht zum Fräsen freigegeben**.
> - Geflasht und betrieben wurde bisher nur der Vorgänger `ki-update-v11`, auf einem einzigen Board, einem EC500 v5. Der Programmcode ist derselbe, nur der Versionstext ist anders. Alles, was hier als erprobt steht, stammt von dort.

**So sicher ist jede Angabe:**

| Zeichen | Bedeutung |
|---|---|
| **[erprobt]** | so an unserem EC500 v5 gemacht |
| **[belegt]** | steht im Quellcode oder in der verlinkten Doku, am Board nicht eigens geprüft |
| **[Forum]** | Bericht aus dem [LinuxCNC-Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board), von uns nicht nachgeprüft |
| **[ungetestet]** | abgeleitet, noch nicht ausprobiert |

## 1. Welchen Chip hast du?

Unter dem Namen EC500 gibt es Boards mit verschiedenen Prozessoren. Von außen steht das nicht unbedingt dran. Mach das Board stromlos, zieh alle Stecker ab, öffne das Gehäuse und lies den Aufdruck auf dem quadratischen Prozessor, Nummer 1 im Bild unten.

| Aufdruck beginnt mit | Prozessor | Passt diese Firmware? |
|---|---|---|
| `MIMXRT1052` | NXP i.MX RT1052 | ja, erprobt auf einem EC500 v5 |
| `STM32F407` | ST STM32F407 | **nein, nicht flashen.** Was wir über dieses Board wissen: [Remora-STM32F407-cpp](../../Remora-STM32F407-cpp/README.md) (englisch) |
| etwas anderes | unbekannt | nein, nicht flashen |

![EC500 von oben, Netzwerkbuchse oben, vier Teile gelb umrahmt](../images/ec500-board.jpg)

Unser Board, Aufdruck `IMXR_EC500`, 2023-05-18:

| Nummer im Bild | Teil |
|---|---|
| 1 | Prozessor, hier `MIMXRT1052CVL5B` |
| 2 | Flash-Speicher, hier Winbond `25Q32JVSIQ` mit 4 MB |
| 3 | Programmierstecker `P1` |
| 4 | Netzwerkbuchse |

Sieht dein Board anders aus, gilt diese Anleitung nicht ohne Weiteres.

**Andere Boards mit RT1052:** Im Code stehen auch NVEM und EC300. Sie sind mit dieser Firmware **ungetestet**, die Anleitung gilt nicht für sie.
Beim NVEM v5 gibt es ein eigenes Risiko: Hat das Board nur 2 MB Flash-Speicher, überschreibt das Hochladen der Konfiguration vermutlich die Firmware (aus dem Code gerechnet, nicht ausprobiert). Unser EC500 v5 hat 4 MB.

## 2. Was du brauchst

| Teil | Hinweis |
|---|---|
| EC500 mit RT1052 | siehe Schritt 1 |
| Programmer | Kleines USB-Gerät, das den Flash-Speicher beschreibt. Bei uns einer der Art **CMSIS-DAP/DAPLink**, USB-Kennung `0d28:0204` **[erprobt]** |
| Kabel vom Programmer zum Board | für `SWDIO` (Daten), `SWCLK` (Takt) und `GND` (Masse). Kurz halten |
| Eine Brücke | Steckbrücke oder kurzes Kabel für zwei Pins, siehe Schritt 4 |
| 24-V-Netzteil | Das Handbuch verlangt mindestens 50 W und beide Anschlüsse: `GND`/`24V` und `COM-`/`COM+` |
| PC mit Windows oder Linux | dazu Python und das Programm `pyocd`, siehe Schritt 5 |
| Netzwerkkabel | für die Prüfung in Schritt 8 |

**Unser Programmer:** ein kleiner USB-Stick, im Handel als „CMSIS DAP/DAPLink Emulator“ ([Beispiel bei AliExpress](https://de.aliexpress.com/item/1005003082135696.html)). Die Namen seiner Pins laut Produktfoto:

| Aufdruck am Programmer | Signal | Verwendung |
|---|---|---|
| `TCK/CK` | `SWCLK` (Takt) | zum Board |
| `TMS/IO` | `SWDIO` (Daten) | zum Board |
| `GND` | Masse | zum Board |
| `3V3`, `5V` | Spannung vom Programmer | nicht anschließen, das Board hat ein eigenes Netzteil |

Die Pins auf der anderen Seite (`TDO`, `nRST`, `U_TX`, `U_RX`) braucht man für SWD normalerweise nicht. Andere Ausführungen können anders belegt sein: Es gilt der Aufdruck auf deinem Gerät.

**Andere Programmer [Forum]:** Mehrere Nutzer haben Boards dieser Familie mit einem ST-Link V2 geflasht, teils umgebaut auf CMSIS-DAP, teils unverändert. Andere bekamen mit gekauften CMSIS-DAP-Geräten keine Verbindung.

## 3. Sicherheit

> **Vor dem Anfang**
> - **Antriebe und Spindel stromlos machen**, am besten das Board ausbauen und auf dem Tisch flashen. Solange keine Firmware mit gültiger Konfiguration läuft, ist der Zustand der Ausgänge nicht festgelegt.
> - Eine Z-Achse, die ohne Strom absacken kann, vorher abstützen.
> - Ein Not-Aus-Knopf, der nur am Board hängt, ist keine Abschaltung.
> - Kabel und Brücke nur anstecken oder abziehen, wenn das Board **stromlos** ist.

**Die Hersteller-Firmware wird überschrieben.** Danach läuft das Board nicht mehr mit Mach3. Eine Datei, um sie wiederherzustellen, haben wir nicht.

**Vorher sichern?** Das haben wir nicht geschafft, rechne also nicht damit:
- Mit gesetzter Brücke lieferte das einfache Auslesen (`savemem` in `pyocd`) bei uns nur ein Muster statt des echten Inhalts. Es kam **keine Fehlermeldung**. **[erprobt]**
- Ein Besitzer eines EC300 nennt einen Befehl zum Sichern, ohne gesetzte Brücke. ([Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370)) Ob das beim EC500 geht und ob sich so eine Sicherung zurückspielen lässt, ist nicht erprobt.

## 4. Anschluss und Boot-Brücke

**Wozu die Brücke?** Der Prozessor schaut beim Einschalten auf bestimmte Pins. Ist die Brücke gesetzt, startet er nicht die Firmware aus dem Flash-Speicher, sondern wartet in seinem fest eingebauten Startprogramm. So kommt der Programmer an ihn heran.

**Was gebrückt wird:** `3V3` mit `BOOT_M0`. Das sind zwei benachbarte Pins am Programmierstecker `P1`. **[erprobt]**

> **Vor dem Brücken nachmessen:** Programmer und Brücke ab, Board einschalten, mit dem Multimeter (Gleichspannung) von `GND` nach `3V3` messen. Es müssen rund 3,3 V sein, bei uns waren es 3,31 V. **[erprobt]** Weicht dein Wert deutlich ab, nicht brücken. Rutsch mit der Messspitze nicht auf einen Nachbarpin. Danach das Board wieder stromlos machen.

**Wo der Stecker sitzt:** neben der Netzwerkbuchse. Ab Werk kommt man von außen nicht heran, das Gehäuse muss also auf. Wir haben ein Loch in den Deckel geschnitten, damit der Stecker erreichbar bleibt.

> **Wenn du auch ein Loch schneidest:** Nimm vorher das Board heraus. Metallspäne auf dem Board machen Kurzschlüsse. Entgrate den Rand und prüfe, dass kein Pin ihn berührt.

**Die Pins** sind auf dem Board beschriftet, in dieser Reihenfolge:

```text
Netzwerkbuchse |  GND   SCK   SWD   PRO_B   3V3   BOOT_M0  | Befestigungsloch
                                             └── Brücke ──┘
```

Von der Netzwerkbuchse zur Ecke des Boards:

| Aufdruck | Bedeutung | Wohin |
|---|---|---|
| `GND` | Masse | `GND` am Programmer |
| `SCK` | Takt | `SWCLK` am Programmer, bei unserem `TCK/CK` |
| `SWD` | Daten | `SWDIO` am Programmer, bei unserem `TMS/IO` |
| `PRO_B` | Zweck nicht geklärt | frei lassen |
| `3V3` | 3,3 V | Brücke zu `BOOT_M0`, nur zum Flashen |
| `BOOT_M0` | Boot-Pin, ganz außen neben dem Befestigungsloch | Brücke zu `3V3`, nur zum Flashen |

`P1` ist der Name des Steckers, keine Markierung für den ersten Pin. Geh deshalb nach den Namen, nicht nach Nummern. Steht an deinem Board etwas anderes, hör hier auf.

> **Warnung: Pins nie raten.**
> - Eine Brücke zwischen 3,3 V und Masse ist ein Kurzschluss. Sie kann das Board zerstören.
> - Übernimm keine Belegung von einem anderen Board. Ein Besitzer eines EC300 berichtet von einer 4-poligen Leiste **ohne** 3,3 V, die anders belegt war als erwartet. ([Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370))
> - Auch der Programmer hat eine eigene Belegung. Verbinde nach Namen, wie in der Tabelle oben (`SWD` am Board mit `SWDIO` am Programmer), nie nach der Nummer des Pins.

**Stromversorgung:** Das Board läuft mit dem eigenen 24-V-Netzteil. Vom Programmer gehen nur drei Leitungen ans Board: `SWDIO`, `SWCLK` und `GND`. Seine Spannung (`3V3`, `5V`) bleibt frei. **[erprobt]**

**Der ganze Ablauf in Kurzform. [erprobt]** Die genauen Schritte stehen in Schritt 7:

1. Strom aus
2. Brücke setzen
3. Strom ein
4. flashen, die Brücke bleibt dabei gesteckt
5. Strom aus
6. Brücke abziehen
7. Strom ein

**Im Forum steht es teils anders:** Dort wird die Brücke gleich nach dem Einschalten wieder abgezogen, vor dem Flashen (EC500: [Beitrag vom 21.06.2026](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2360), EC300: [Beitrag vom 23.12.2026](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370)).
Wir haben die Brücke bei jedem Flashen gesetzt und gesteckt gelassen. Ob es beim EC500 auch ohne geht, haben wir nicht probiert. Lass sie beim Flashen stecken: Eine Brücke am eingeschalteten Board abzuziehen, kann bei einem Abrutschen einen Kurzschluss machen.

## 5. pyocd installieren

`pyocd` ist ein kostenloses Programm, das über den Programmer mit dem Prozessor spricht. Erprobt ist Version 0.47.0, sie braucht Python ab 3.9.

### Windows

1. Python von [python.org](https://www.python.org/downloads/) installieren, falls es fehlt. Prüfen, in der PowerShell:
   ```powershell
   py --version
   ```
   Du siehst zum Beispiel `Python 3.13.1`.
2. `pyocd` installieren:
   ```powershell
   py -m pip install pyocd==0.47.0
   ```
   Am Ende steht `Successfully installed …`, darunter `pyocd-0.47.0`.
3. Prüfen:
   ```powershell
   py -m pyocd --version
   ```
   Du siehst `0.47.0`.

Unter Windows funktioniert `py -m pyocd …` auch dann, wenn der Befehl `pyocd` allein nicht gefunden wird.

### Linux

Die Befehle gelten für Debian 12 und 13. Dort gehört Python-Zubehör in eine eigene Umgebung, ein direktes `pip install` lehnt das System ab. Auf unserem Linux-Rechner liegt `pyocd` ebenfalls in so einer Umgebung, die Befehle hier sind **[ungetestet]**.

1. Installieren:
   ```bash
   sudo apt install python3-venv
   python3 -m venv ~/pyocd-env
   ~/pyocd-env/bin/pip install pyocd==0.47.0
   ~/pyocd-env/bin/pyocd --version
   ```
   Am Ende steht `0.47.0`.
2. **Zugriff auf den Programmer erlauben.** Ohne diese Regel darf nur `root` an das USB-Gerät. Bei uns war sie nötig. **[erprobt]**
   ```bash
   sudo tee /etc/udev/rules.d/60-daplink.rules > /dev/null <<'ENDE'
   SUBSYSTEM=="usb", ATTR{idVendor}=="0d28", ATTR{idProduct}=="0204", MODE="0660", GROUP="dialout"
   SUBSYSTEM=="hidraw", ATTRS{idVendor}=="0d28", ATTRS{idProduct}=="0204", MODE="0660", GROUP="dialout"
   ENDE
   sudo udevadm control --reload-rules
   ```
   Für einen anderen Programmer die Kennung mit `lsusb` nachsehen (`ID 0d28:0204`) und in beiden Zeilen ersetzen. Fertige Regeln für viele Geräte gibt es bei [pyocd](https://github.com/pyocd/pyOCD/tree/main/udev).
3. Dein Benutzer muss in der Gruppe `dialout` sein:
   ```bash
   id -nG
   ```
   Fehlt `dialout` in der Ausgabe: `sudo usermod -aG dialout "$USER"`, dann abmelden und neu anmelden.
4. Den Programmer vom USB abziehen und neu anstecken.

### Findet pyocd den Programmer?

Nur den Programmer an den PC stecken, das Board braucht es dafür nicht:

| System | Befehl |
|---|---|
| Windows | `py -m pyocd list` |
| Linux | `~/pyocd-env/bin/pyocd list` |

Du siehst eine Tabelle mit den Spalten `#`, `Probe/Board`, `Unique ID` und `Target` und darin deinen Programmer. Steht da `No available debug probes are connected`, weiter mit der Tabelle in Schritt 9.

## 6. Die richtige Datei

Die Firmware liegt im Ordner `Firmware/` dieses Repositorys. Welche Datei gilt, steht in [Firmware/README.md](../../Firmware/README.md), zusammen mit ihrer Prüfsumme (`SHA256`). Beim Schreiben dieser Anleitung war es `remora-reworked-rt1052-v11.bin`.

- Nimm keine ältere Datei und keine mit `-dirty` im Namen (das ist ein Zwischenstand).
- Firmware und HAL-Komponente, also der Treiber in LinuxCNC, gehören zusammen. Wer die Firmware wechselt, wechselt auch die Komponente: [installation.md](installation.md).

**Prüfsumme vergleichen.** So erkennst du eine beschädigte Datei. Im Ordner des Repositorys:

Windows, PowerShell:
```powershell
Get-FileHash Firmware\remora-reworked-rt1052-v11.bin -Algorithm SHA256
```
Linux:
```bash
sha256sum Firmware/remora-reworked-rt1052-v11.bin
```
Die lange Zahl muss Zeichen für Zeichen mit `Firmware/README.md` übereinstimmen. Groß- und Kleinschreibung ist egal. Stimmt sie nicht: neu herunterladen, nicht flashen.

## 7. Flashen

Lies den Abschnitt einmal ganz, bevor du anfängst. Der Ablauf mit der Brücke ist **[erprobt]**. Wann genau der Programmer an- und abgesteckt wird, ist unser Vorschlag.

1. **Strom aus:** 24 V am Board abschalten. Antriebe und Spindel sind stromlos, die Maschine ist gesichert (Schritt 3).
2. **Programmer mit dem Board verbinden,** wie in Schritt 4. Noch kein USB.
3. **Brücke setzen,** wie in Schritt 4. Beide Pins noch einmal mit dem Aufdruck auf dem Board vergleichen.
4. **Strom ein:** 24 V am Board einschalten. Das Board meldet sich jetzt nicht im Netzwerk. Das ist richtig so, die Firmware läuft mit Brücke nicht.
5. **Programmer an den USB des PCs stecken.**
6. **Flashen,** im Ordner des Repositorys.

   Windows, erprobt in der kürzeren Form `pyocd flash … --target mimxrt1050_quadspi`. Hier steht `-e sector` dabei, damit sicher nur die nötigen Bereiche gelöscht werden und die gespeicherte Konfiguration bleibt:
   ```powershell
   py -m pyocd flash Firmware\remora-reworked-rt1052-v11.bin --target mimxrt1050_quadspi -e sector -v
   ```
   Linux **[erprobt]**:
   ```bash
   ~/pyocd-env/bin/pyocd flash Firmware/remora-reworked-rt1052-v11.bin --target mimxrt1050_quadspi -e sector --no-reset -v
   ```
   Du siehst einen Fortschrittsbalken und am Ende eine Zeile, in der `Erased … bytes` steht. Bei v11 waren es `3 sectors` und `744 pages`.
   Bei uns kam danach noch `Error during board uninit`. Der Inhalt auf dem Board war trotzdem richtig, wir haben ihn zurückgelesen. **[erprobt]** Fehlt die Zeile mit `Erased` oder steht davor ein anderer Fehler: weiter mit Schritt 9.
7. **Strom aus.**
8. **Programmer abziehen,** am USB und am Board.
9. **Brücke abziehen.**
10. **Strom ein.** Jetzt startet die neue Firmware. Ob sie läuft, zeigt Schritt 8 dieser Anleitung.

**Was die Schalter bedeuten:**

| Teil des Befehls | Bedeutung |
|---|---|
| `--target mimxrt1050_quadspi` | Prozessor und Art des Flash-Speichers. **Der Zusatz `_quadspi` ist nötig:** Ohne ihn nimmt `pyocd` eine andere Speicherart an (HyperFlash), und die sitzt nicht auf dem EC500 **[belegt]** |
| `-e sector` | löscht nur die Bereiche, die neu beschrieben werden. Das ist auch die Vorgabe |
| `--no-reset` | startet den Prozessor danach nicht neu. Das erledigt das Aus- und Einschalten |
| `-v` | zeigt mehr Meldungen. Ohne `-v` fehlt in Version 0.47.0 die Zeile mit `Erased` **[belegt]** |

> **Nicht den ganzen Speicher löschen.** `pyocd erase --chip` und `pyocd flash -e chip` (auch `--erase chip`) löschen die gespeicherte Konfiguration mit. Im Forum stehen solche Befehle.
> Der normale Befehl oben lässt sie in Ruhe: Firmware und Konfiguration liegen in getrennten Bereichen. **[erprobt]**

**Warum den Programmer abziehen und das Board stromlos machen?**
- Nach dem Flashen bleibt der Prozessor in einer Betriebsart für Entwickler, bis der Strom einmal weg war.
- Ein Programmer, der angesteckt bleibt, ist an der Maschine ein Weg für Störungen von Umrichter und Motoren in den Prozessor.

## 8. Prüfen, ob es geklappt hat

Das Board hat immer die feste Adresse `10.10.10.10`. Zum Prüfen reicht der PC, mit dem du geflasht hast. LinuxCNC darf dabei nicht laufen.

1. Board und PC direkt mit einem Netzwerkkabel verbinden, ohne Router oder Switch.
2. Der Netzwerkkarte am PC eine feste Adresse geben: `10.10.10.1`, Maske `255.255.255.0`, kein Gateway. Für Linux stehen die Befehle in [installation.md, Schritt 2](installation.md). Unter Windows geht es in den Einstellungen bei „Netzwerk und Internet“, „Ethernet“, „IP-Zuweisung“.
3. Board anpingen. Unter Windows `ping 10.10.10.10`, unter Linux:
   ```bash
   ping -c 4 10.10.10.10
   ```
   Es kommen Antworten von `10.10.10.10`.
4. **Meldungen des Boards lesen,** im Ordner des Repositorys. Das Skript fragt nur ab, es ändert nichts am Board.

   Windows:
   ```powershell
   py tools\board_meldungen.py
   ```
   Linux **[erprobt]**:
   ```bash
   python3 tools/board_meldungen.py
   ```

Suche im Teil `=== Start (start) ===` diese Zeilen:

| Zeile | Bedeutung |
|---|---|
| `Version: reworked-v11 (…)` | Version, in der Klammer der Commit. Welcher es sein muss, steht in [Firmware/README.md](../../Firmware/README.md). So meldet sich die Datei `remora-reworked-rt1052-v11.bin`. **Daran erkennst du, dass es geklappt hat** |
| `Watchdog: started, timeout 10 ms …` | Die Überwachung, die das Board bei einem Hänger neu startet, läuft |
| `No valid configuration in Flash` | Auf dem Board ist noch keine Konfiguration gespeichert |
| `!! E-STOP: reason 3 …` | Das Board sperrt sich deshalb selbst |

War vorher schon dieselbe Version auf dem Board, sagt die Zeile `Version` nichts aus. Einen einfachen Nachweis haben wir für diesen Fall nicht. Ein gutes Zeichen ist, wenn `pyocd` ohne Fehler bis zur Zeile mit `Erased` kam und das Board danach normal startet.

**Die letzten beiden Zeilen der Tabelle sind beim ersten Mal kein Fehler.** Ohne Konfiguration bewegt das Board nichts, das ist Absicht. Lag im Speicher noch etwas anderes, kann statt `3` eine andere Nummer stehen. Die Sperre ist weg, sobald du eine Konfiguration hochgeladen hast: [installation.md](installation.md). Alle Nummern stehen in der [Konfigurationsreferenz](konfigurationsreferenz.md).

War vorher schon Remora auf dem Board, lädt es die alte Konfiguration weiter. Dann vor dem Einschalten der Antriebe prüfen, ob sie noch passt: [installation.md, „Von einer älteren Version aktualisieren“](installation.md).

## 9. Wenn es scheitert

Immer zuerst: Strom aus, dann erst Kabel und Brücke prüfen. „Selbst erlebt“ heißt, an unserem EC500 v5. Alles aus dem Forum haben wir nicht nachgeprüft, teils geht es dort um NVEM oder EC300.

| Was du siehst | Wahrscheinliche Ursache | Was hilft | Woher |
|---|---|---|---|
| Linux: `pyocd list` findet den Programmer nicht | Zugriff auf das USB-Gerät fehlt | udev-Regel aus Schritt 5, dann neu anstecken | selbst erlebt |
| `Error during board uninit` am Ende, davor aber die Zeile mit `Erased` | unbekannt | Weitermachen und die Version prüfen (Schritt 8) | selbst erlebt, auch im [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=1930) |
| Auslesen mit `savemem` liefert nur ein sich wiederholendes Muster | Der Prozessor wartet mit Brücke in seinem Startprogramm, der Flash-Speicher ist nicht eingeschaltet | Kein Zeichen für einen Fehler beim Flashen. Version prüfen (Schritt 8) | selbst erlebt |
| `pyocd` wartet mit `Waiting for a debug probe to be connected...` | kein Programmer gefunden | USB-Kabel, anderer Anschluss, unter Linux die udev-Regel | Quellcode von `pyocd` |
| Ein CMSIS-DAP-Gerät der Marke WCH-Link wird nicht erkannt | steht in einer falschen Betriebsart | mit dem Programm „WCH-LinkUtility“ umstellen | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=1930), NVEM v5 |
| `No ACK`, `Unexpected ACK '0'` oder `Get IDCODE error` | Kabel falsch, zu lang oder lose; eventuell die gesteckte Brücke | Belegung prüfen, kurze Kabel, sichere Masse. Langsamer flashen: `-f 500k` oder `-f 100k` an den Befehl hängen | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370), EC500 v5 (Fehler) und EC300 (Abhilfe) |
| Mit gesteckter Brücke kommt gar keine Verbindung zustande | nicht geklärt | Strom aus, Kabel und Brücke mit dem Aufdruck auf dem Board vergleichen, von vorn beginnen. Im Forum ziehen Nutzer die Brücke nach dem Einschalten ab. Davon raten wir ab: Abrutschen am eingeschalteten Board kann es zerstören | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2360), EC500 |
| Das Board wirkt nach einem Versuch tot | Firmware unvollständig | Mit der Brücke noch einmal von vorn, notfalls mehrmals. Ein Nutzer hat mit einem ähnlichen Ablauf zwei Boards wiederbelebt | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2360), EC500 |
| Kein Programmer kommt an das Board | Das Board kann defekt sein, bei einem Nutzer war es so | Zweiten Programmer probieren, dann beim Händler reklamieren | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=1930) |
| Flashen ging, aber kein `ping` | Brücke steckt noch, Board war nicht stromlos, falsche Adresse am PC oder falsches Kabel | Schritt 7 ab Punkt 7 wiederholen, Schritt 8 Punkt 1 und 2 prüfen | abgeleitet |
| `ping` geht, aber `Keine Antwort: Board aus, kein Netz, Firmware ohne diese Funktion oder LinuxCNC verbunden …` | Meist läuft noch eine ältere Firmware oder LinuxCNC ist offen | LinuxCNC beenden. Sonst neu flashen | Quellcode des Skripts |

**Hilft nichts davon:** Schreib im [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board), welches Board (Aufdruck auf dem Chip), welchen Programmer, welchen Befehl du benutzt hast und die ganze Ausgabe von `pyocd`.

**Geklappt?** Weiter mit [Remora mit LinuxCNC installieren](installation.md).
