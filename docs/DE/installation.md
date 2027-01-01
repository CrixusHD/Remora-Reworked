# Remora mit LinuxCNC installieren

**Benutzung auf eigene Gefahr.** Keine Gewährleistung und, soweit gesetzlich zulässig, keine Haftung für Schäden, siehe [README](../../README.md#use-at-your-own-risk).

Diese Anleitung verbindet ein EC500, auf dem schon Remora läuft, mit LinuxCNC: vom Netzwerkkabel bis zum ersten Start **ohne** Antriebe und Spindel.

**Für wen:** Du hast das Board nach [EC500 mit Remora flashen](flashen.md) geflasht und kannst ein Terminal bedienen. LinuxCNC ist installiert, aber noch nicht mit dem Board verbunden.

> **Stand**
> - Der Hardwaretest ist **nicht abgeschlossen**. Die aktuelle Firmware `reworked-v11` ist **nicht zum Fräsen freigegeben**.
> - Benutzt wurde bisher nur der Vorgänger `ki-update-v11` mit demselben Programmcode, auf einem einzigen Board, einem EC500 v5. NVEM und EC300 sind ungetestet.
> - Die Beispiele im Ordner `LinuxCNC/` sind nur am PC geprüft, **nie an einer Maschine**. Sie sind ein Startpunkt, keine fertige Konfiguration.

> **Sicherheit**
> - Bis zum Ende dieser Anleitung bleiben **Antriebe und Spindel stromlos**. Nur das Board hat Strom.
> - Eine Z-Achse, die ohne Strom absacken kann, vorher abstützen.
> - Der Not-Aus in LinuxCNC und ein Knopf, der am Board hängt, laufen über Software. Sie ersetzen **keinen Not-Aus, der die Antriebe elektrisch abschaltet**.

**So sicher ist jede Angabe:**

| Zeichen | Bedeutung |
|---|---|
| **[in Betrieb]** | läuft so bei uns mit einem EC500 v5 |
| **[belegt]** | steht im Quellcode oder in der verlinkten Doku, nicht eigens am Board geprüft |
| **[ungetestet]** | abgeleitet, in dieser Form noch nicht ausprobiert |
| **OFFEN** | fehlt noch |

## Wie die Teile zusammenhängen

```text
PC mit LinuxCNC                                  EC500
+--------------------------------+               +------------------------+
| LinuxCNC (plant die Bewegung)  |               | Firmware Remora        |
|        |                       |   Netzwerk-   |   |                    |
| HAL-Datei (verdrahtet Signale) |    kabel      |   +-- Schritte ------> Antriebe
|        |                       |               |   +-- 0-10 V --------> Spindel
| Komponente remora-eth-3.0 <--- 10.10.10.x <--> 10.10.10.10 <---------- Schalter
+--------------------------------+               +------------------------+
        INI: Maße, Tempo                          JSON: welcher Pin macht was
```

- **Firmware:** das Programm auf dem Board. Sie erzeugt die Schrittimpulse und liest die Eingänge.
- **HAL-Komponente `remora-eth-3.0`:** der Treiber in LinuxCNC. Er tauscht jede Millisekunde Daten mit dem Board aus.
- **HAL-Datei** (`.hal`): verbindet die Signale des Treibers mit LinuxCNC.
- **INI-Datei** (`.ini`): Maße und Geschwindigkeiten deiner Maschine.
- **Konfiguration des Boards** (`.txt`, Format JSON): sagt der Firmware, welcher Pin welche Aufgabe hat. Sie wird einmal hochgeladen und bleibt im Board gespeichert.

## 1. Voraussetzungen

- **LinuxCNC 2.9** in der Ausführung `uspace` mit Echtzeit-Kernel. Bei uns: Debian 12, LinuxCNC 2.9.10. **[in Betrieb]**
- **Eine eigene Netzwerkkarte nur für das Board.** Das Internet kommt über eine zweite Karte oder WLAN.
- Ein Netzwerkkabel, das PC und Board direkt verbindet.
- Das EC500 mit der aktuellen Firmware ([flashen.md](flashen.md)).
- Dieses Repository auf dem LinuxCNC-PC. Alle Befehle unten laufen in seinem Hauptordner, außer es steht anders da.

**Echtzeit-Kernel prüfen:**
```bash
uname -v
```
In der Ausgabe muss `PREEMPT_RT` stehen.

**Zusätzliche Pakete installieren:**
```bash
sudo apt install linuxcnc-uspace-dev build-essential python3-venv git
```
`linuxcnc-uspace-dev` enthält `halcompile`, das den Treiber übersetzt ([LinuxCNC-Doku](https://linuxcnc.org/docs/2.9/html/hal/comp.html)). **[belegt]**

## 2. Netzwerk einrichten

Das Board hat immer die Adresse `10.10.10.10`. Sie lässt sich nicht einstellen. Der PC braucht eine andere Adresse im selben Netz, hier `10.10.10.1`.

> - Board und PC **direkt** verbinden, ohne Switch und Router. Das Board hat keinen Zugriffsschutz: Solange LinuxCNC nicht verbunden ist, kann jeder PC im selben Netz es steuern oder umkonfigurieren.
> - **Nie zwei Boards im selben Netz.** Beide haben dieselbe Adresse, LinuxCNC könnte die falsche Maschine bewegen.
> - Benutzt dein Heimnetz selbst Adressen mit `10.10.10.`, muss es vorher auf einen anderen Bereich umgestellt werden.

1. Board einschalten, Kabel anstecken. Name der Netzwerkkarte finden:
   ```bash
   ip -br address
   ```
   Du siehst eine Liste, die Namen vorn sehen zum Beispiel so aus: `enp3s0`, `eno1`. Welche die richtige ist, zeigt sich beim Aus- und Einstecken des Kabels: Dort wechselt `UP` und `DOWN`.
2. Feste Adresse vergeben. `NAME` durch den gefundenen Namen ersetzen **[ungetestet]**:
   ```bash
   sudo nmcli connection add type ethernet con-name remora ifname NAME ipv4.method manual ipv4.addresses 10.10.10.1/24 ipv6.method disabled
   sudo nmcli connection up remora
   ```
   Der zweite Befehl meldet, dass die Verbindung aktiviert wurde. Ein Gateway gehört hier nicht hinein, sonst sucht der PC das Internet beim Board.
   Verwaltet dein System die Karte nicht mit dem NetworkManager, trage dieselbe Adresse dort ein, wo du sonst Netzwerke einstellst.
3. Prüfen:
   ```bash
   ping -c 4 10.10.10.10
   ```
   Erwartet: vier Antworten und `0% packet loss`. Kommt nichts, hilft die Tabelle „Häufige Fehler“ unten.

## 3. Treiber installieren

**Firmware und HAL-Komponente müssen aus demselben Stand sein.** Bei einem anderen Protokoll verweigert LinuxCNC die Verbindung und nichts bewegt sich. Nicht jede falsche Mischung wird aber erkannt.

1. Nimm Firmware und Komponente aus **demselben Download** dieses Repositorys. Die Komponente in `LinuxCNC/components` gehört immer zu der Firmware-Datei, die in [Firmware/README.md](../../Firmware/README.md) als aktuell steht.
2. LinuxCNC beenden.
3. Übersetzen und installieren **[in Betrieb]**:
   ```bash
   ( cd LinuxCNC/components/Remora-eth && sudo halcompile --install remora-eth-3.0.c )
   ```
   Der Befehl endet ohne Fehlermeldung. Meldet er `error`, LinuxCNC nicht starten.
4. Prüfen, ob die Datei neu ist:
   ```bash
   ls -l /usr/lib/linuxcnc/modules/remora-eth-3.0.so
   ```
   Datum und Uhrzeit müssen von eben sein.

**Handrad:** Erst einrichten, wenn alles andere läuft. Ein Handrad mit eigener Anzeige (NVMPG) braucht eine zweite Komponente aus `LinuxCNC/components/NVMPG`, eine weitere HAL-Datei und eine größere Konfiguration des Boards. Hinweise dazu stehen in [LinuxCNC/README.md](../../LinuxCNC/README.md) (englisch).

## 4. Beispiel kopieren und anpassen

Als Startpunkt dient `LinuxCNC/remora-ec500/`: EC500, drei Achsen X, Y und Z, Oberfläche AXIS. Für EC300 und NVEM gibt es nur die Konfiguration des Boards, siehe [LinuxCNC/README.md](../../LinuxCNC/README.md) (englisch).

1. Kopieren, damit das Original erhalten bleibt:
   ```bash
   mkdir -p ~/linuxcnc/configs
   mkdir ~/linuxcnc/configs/remora-ec500 && cp -r LinuxCNC/remora-ec500/. ~/linuxcnc/configs/remora-ec500/
   ls ~/linuxcnc/configs/remora-ec500
   ```
   Meldet der zweite Befehl, dass der Ordner schon existiert, hat er nichts kopiert. Dann überall einen anderen Namen nehmen.
   Du siehst unter anderem diese drei Dateien:

   | Datei | Inhalt |
   |---|---|
   | `remora-ec500.ini` | Maße und Geschwindigkeiten |
   | `remora-ec500.hal` | Verbindungen zwischen LinuxCNC und dem Treiber |
   | `ec500-rt1052-DMA.txt` | Konfiguration des Boards |

2. In `remora-ec500.ini` für jede Achse anpassen, jeweils in `[JOINT_…]` und dem passenden `[AXIS_…]`:

   | Eintrag | Bedeutung |
   |---|---|
   | `SCALE` | Schritte je Millimeter = Schritte je Motorumdrehung geteilt durch die Spindelsteigung. Beispiel: 1600 Schritte, 5 mm Steigung, also 320 |
   | `MAX_VELOCITY` | höchste Geschwindigkeit in mm/s. Zum Anfang niedrig wählen |
   | `STEPGEN_MAXVEL` | etwa 10 % mehr als `MAX_VELOCITY` |
   | `MAX_ACCELERATION`, `STEPGEN_MAXACCEL` | Beschleunigung in mm/s², die zweite etwa 10 % höher |
   | `MIN_LIMIT`, `MAX_LIMIT` | Fahrweg deiner Maschine in mm |

3. In `ec500-rt1052-DMA.txt` die Zeiten der Schrittimpulse prüfen: `Step Length`, `Step Space`, `Dir Setup`, `Dir Hold`. Im Beispiel sind es 5, 5, 10 und 10 Mikrosekunden. Das Datenblatt deiner Endstufen nennt die Mindestwerte, kürzer darfst du nicht werden.
4. Nachrechnen, ob das Board schnell genug ist:
   ```text
   höchste Schrittzahl je Sekunde = 1000000 / (Step Length + Step Space)      Beispiel: 100000
   nötige Schrittzahl je Sekunde  = MAX_VELOCITY x |SCALE|                    Beispiel: 30 x 3000 = 90000
   ```
   `|SCALE|` heißt: ohne Vorzeichen, auch wenn dein `SCALE` negativ ist. Die nötige Zahl muss kleiner sein. Sonst bleibt die Achse zurück, bis LinuxCNC mit einem Schleppfehler anhält.
   Die Beispiel-HAL begrenzt den Treiber außerdem auf 100000 (`PRU_base_freq=100000`). Wer kürzere Zeiten einträgt und schneller fahren will, muss auch diesen Wert anpassen.

**Was dem Beispiel fehlt:**
- **Keine Schalter.** Referenz- und Endschalter und ein Not-Aus-Knopf sind in der HAL-Datei nicht verbunden.
- **Keine echte Referenzfahrt.** „Referenzieren“ setzt nur die jetzige Position auf 0.
- **Ein- und Ausgänge und Spindel sind nicht verbunden.** Die Konfiguration des Boards enthält alle Klemmen des EC500, die HAL-Datei benutzt davon nur die drei Achsen. Was du brauchst, verbindest du selbst. Alle Eingänge stehen auf `"Invert": "True"`, damit ein Eingang TRUE meldet, wenn seine Klemme mit `COM-` verbunden ist.

Alle Schlüssel der Konfiguration, die Klemmen des EC500 und alle HAL-Pins erklärt die [Konfigurationsreferenz](konfigurationsreferenz.md).

## Oberfläche statt Befehle

Die Schritte 5 bis 7 gehen auch mit einem Fenster statt mit Befehlen. Es prüft jede Konfiguration, bevor es sie hochlädt, und liest die Meldungen des Boards. Firmware flashen kann es auch, mit denselben Schritten wie in [flashen.md](flashen.md). An einem Board ist die Oberfläche noch **[ungetestet]**.

1. Einmalig die Pakete von Debian installieren. Sie liefern die eigene Python-Umgebung und den Browser-Baustein für das Fenster:
   ```bash
   sudo apt install python3-venv python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-webkit2-4.1
   ```
2. Starten, im Hauptordner des Repositorys:
   ```bash
   python3 tools/remora_gui.py
   ```
   Beim ersten Mal fehlt das Python-Paket `pywebview`. Das Programm zeigt im Terminal, was es dafür tun würde, und legt nach deinem `j` die Umgebung `~/remora-env` an. Gibt es sie schon, bleiben ihre Pakete erhalten. Danach geht das Fenster auf, später sofort.
   Von Hand geht es auch:
   ```bash
   python3 -m venv --system-site-packages ~/remora-env
   ~/remora-env/bin/python -m pip install pywebview==6.2.1
   ```
3. Links „Pakete“ wählen. Dort steht, was noch fehlt. „Fehlende installieren“ lädt es aus dem Internet: `tftpy` zum Hochladen, `pyserial` für einen seriellen Adapter, `pyocd` zum Flashen. Zum Prüfen einer Konfiguration brauchst du außerdem `g++` (`sudo apt install build-essential`).
4. Links die Aufgabe wählen. Bei „Konfiguration“ den Ordner mit deiner `.txt`-Datei öffnen, hier `~/linuxcnc/configs/remora-ec500`.

Die Warnungen in Schritt 6 gelten genauso. Was die Meldungen des Boards bedeuten, steht in Schritt 7.

## 5. Konfiguration am PC prüfen

Das Board sperrt sich, wenn in der Konfiguration ein Wert fehlt oder falsch geschrieben ist. Fehler findest du vorher am PC, ohne das Board. **[belegt]**

```bash
python3 tests/run.py test_config --config ~/linuxcnc/configs/remora-ec500/ec500-rt1052-DMA.txt
```
Das dauert beim ersten Mal etwas, weil der Code der Firmware übersetzt wird. In der Übersicht am Ende steht:
```text
  eigene Konfiguration       OK
```
Steht dort `FEHLER`, nicht hochladen. Weiter oben in der Ausgabe steht, welches Modul und welcher Wert falsch ist.

Die Prüfung findet falsche Schlüssel, falsche Pins und doppelt vergebene Pins. Sie weiß nicht, was an deinen Klemmen wirklich angeschlossen ist.

## 6. Konfiguration hochladen

> **Vor jedem Hochladen**
> - **LinuxCNC beenden.** Der Not-Aus in LinuxCNC reicht nicht.
> - **Antriebe und Spindel stromlos machen,** die Z-Achse gegen Absacken sichern. Das Board setzt beim Hochladen seine Ausgänge auf 0 und startet danach neu. Ausgänge mit `"Invert": "True"` können dabei eingeschaltet sein.
> - **NVEM v5 mit nur 2 MB Flash: nicht hochladen.** Vermutlich wird dabei die Firmware überschrieben (aus dem Code gerechnet, nicht ausprobiert).
> - **Das Board währenddessen und bis 10 Sekunden danach nicht ausschalten.**

1. Einmalig: Das Skript braucht das Python-Paket `tftpy`. Bei Debian kommt es in eine eigene Umgebung **[ungetestet]**:
   ```bash
   python3 -m venv ~/remora-env
   ~/remora-env/bin/pip install tftpy
   ```
   Am Ende steht `Successfully installed …`.
2. Hochladen, im Hauptordner des Repositorys. Das Skript läuft nur unter Linux:
   ```bash
   ~/remora-env/bin/python tools/upload_config.py ~/linuxcnc/configs/remora-ec500/ec500-rt1052-DMA.txt
   ```
   Zuerst steht dort `Valid JSON config file, uploading to board`.
   Am Ende muss stehen:
   ```text
   Configuration stored. The board restarts by itself after a few seconds: wait 10 s before you use it
   ```
3. **10 Sekunden warten.** Das Board startet erst rund 3,5 Sekunden nach dem Hochladen neu und ist bis dahin gesperrt.

**Endet das Skript mit einem Fehler,** 10 Sekunden warten, die Ursache in der Tabelle „Häufige Fehler“ suchen, beheben und noch einmal hochladen. Erst weitermachen, wenn es ohne Fehler durchläuft: Ohne die Erfolgsmeldung weißt du nicht, welche Konfiguration auf dem Board ist.

## 7. Meldungen des Boards lesen

Das Board merkt sich seine Startmeldungen. Du kannst sie über das Netzwerk lesen, auch lange nach dem Start. LinuxCNC muss beendet sein, sonst antwortet das Board nicht. Das Skript ändert nichts am Board. Im Hauptordner des Repositorys **[in Betrieb]**:
```bash
python3 tools/board_meldungen.py
```
Mit `--datei meldungen.txt` wird die Ausgabe zusätzlich gespeichert.

| Teil der Ausgabe | Inhalt |
|---|---|
| `Ende des vorigen Laufs (vorher)` | Meldungen vor dem letzten Neustart, zum Beispiel vom Hochladen. Nach dem Ausschalten leer |
| `Start (start)` | Version, Ursache des Neustarts, geladene Konfiguration, Sperren |
| `Nach dem Start (spaeter)` | was danach kam, zum Beispiel der Zustand der Netzwerkverbindung |

**Das muss im Teil `Start` stehen:**

| Zeile | Bedeutung |
|---|---|
| `Version: reworked-v11 (…)` | die Firmware, die du geflasht hast |
| `Restart: cause 5 …` | Neustart nach einer neuen Konfiguration. Nach dem Einschalten steht dort `cause 1` |
| `Configuration slot …, CRC ok` | eine gespeicherte Konfiguration wurde geladen |
| `Watchdog: started, timeout 10 ms …` | die Überwachung läuft |

**Es darf nicht dastehen:** `!! E-STOP: reason …`. Dann hat sich das Board gesperrt. Die Nummer hinter `reason` erklärt die [Konfigurationsreferenz](konfigurationsreferenz.md), die Zeilen davor nennen meist den falschen Eintrag.

## 8. Erster Start ohne Antriebe

> Antriebe und Spindel sind weiter **stromlos**. LinuxCNC zeigt trotzdem Bewegungen an, denn es liest die Schritte zurück, die das Board gezählt hat.

Die Schritte sind aus dem Quellcode und der LinuxCNC-Doku abgeleitet, mit diesem Beispiel an einem Board aber noch **[ungetestet]**.

1. LinuxCNC im Terminal starten, damit du seine Meldungen siehst:
   ```bash
   linuxcnc ~/linuxcnc/configs/remora-ec500/remora-ec500.ini
   ```
   Die Oberfläche AXIS öffnet sich, der Not-Aus ist noch aktiv.
2. In einem **zweiten** Terminal den Zustand der Verbindung ansehen:
   ```bash
   halcmd show pin remora.status
   ```
   Der Wert ist `FALSE`. Vor dem Lösen des Not-Aus ist das richtig.
3. **Not-Aus lösen,** in AXIS mit der Taste `F1`. Den Befehl aus Punkt 2 wiederholen: Jetzt steht dort `TRUE`. LinuxCNC und das Board sind verbunden.
   Springt der Not-Aus zurück, steht der Grund im ersten Terminal in einer Zeile, die mit `remora-eth-3.0:` beginnt. Siehe „Häufige Fehler“.
4. **Maschine einschalten,** Taste `F2`. Sie bleibt an, `remora.status` bleibt `TRUE`.
5. **Alle Achsen referenzieren** (Knopf „Home All“). Die Anzeige springt auf 0, es fährt nichts. Nach jedem „Maschine aus“ (`F2`) und jedem Neustart des Boards ist das wieder nötig, das ist Absicht.
6. **Jede Achse in AXIS langsam mit den Knöpfen `+` und `-` verfahren.** Am Motor bewegt sich nichts, nur die Zahl in der Anzeige läuft mit. Nach dem Loslassen bleibt sie stehen. Es kommt kein Schleppfehler.
7. **Verbindungsabbruch ausprobieren:** Während alles steht, das Netzwerkkabel am Board abziehen. LinuxCNC muss sofort in den Not-Aus gehen, im Terminal steht `connection lost`. Kabel wieder anstecken, Not-Aus lösen (`F1`), Maschine einschalten (`F2`), neu referenzieren.
8. LinuxCNC beenden.

**Erst wenn alles davon stimmt,** kommen die nächsten Schritte: Not-Aus der Maschine und Schalter anschließen und prüfen, Drehrichtung und Weg jeder Achse prüfen, beides ohne Werkzeug und Werkstück und mit der Hand am elektrischen Not-Aus. Diese Anleitung deckt das nicht ab.

## 9. Echtzeit einrichten

LinuxCNC erwartet die Antwort des Boards jede Millisekunde. Holt der PC sie zu spät ab, bricht die Verbindung ab, mitten in der Fahrt. **Vor dem ersten Betrieb mit Antrieben** deshalb den PC für Echtzeit einrichten und die Latenz messen. Eine eigene Anleitung dazu folgt, sobald sie an der Maschine durchgespielt ist. Bis dahin hilft die [LinuxCNC-Doku zur Latenz](https://linuxcnc.org/docs/2.9/html/install/latency-test.html). Dieser Test misst aber nur den PC, nicht, ob die Antworten des Boards unter Last rechtzeitig ankommen. Ein guter Wert dort reicht also nicht als Nachweis.

## Häufige Fehler

Meldungen des Treibers stehen im Terminal, in dem LinuxCNC gestartet wurde. Sie beginnen mit `remora-eth-3.0:`. Die Texte sind aus dem Quellcode. **[belegt]**

**Netzwerk und Hochladen**

| Was du siehst | Ursache | Was hilft |
|---|---|---|
| `ping` bekommt keine Antwort | Board ohne Strom, falsches Kabel, falsche Karte oder Adresse am PC | Schritt 2 wiederholen. Nach dem Flashen: War das Board stromlos und ist die Brücke ab? Siehe [flashen.md](flashen.md) |
| `ModuleNotFoundError: No module named 'tftpy'` | falsches Python benutzt | Aufruf mit `~/remora-env/bin/python`, siehe Schritt 6 |
| `Incorrectly formatted JSON configuration file` | Schreibfehler in der Datei, oft ein Komma oder eine Klammer | Datei berichtigen, Schritt 5 wiederholen |
| Hochladen endet mit einem Fehler, darin steht `Access violation` | Das Board lehnt ab: LinuxCNC ist noch verbunden, oder ein Upload läuft schon | LinuxCNC beenden, 10 Sekunden warten, wiederholen |
| Hochladen endet mit einem anderen Fehler mit `ERR` | Meistens ist die Konfiguration ungültig oder ließ sich nicht speichern. Die alte bleibt dann auf dem Board | 10 Sekunden warten, den Grund lesen: `python3 tools/board_meldungen.py --teil vorher`. Dann Schritt 5 wiederholen |
| Hochladen endet mit `Timeout` | Verbindung gestört. Die neue Konfiguration **kann trotzdem gespeichert sein** | Kabel prüfen, 10 Sekunden warten, noch einmal hochladen |
| `Keine Antwort: Board aus, kein Netz …` | LinuxCNC läuft noch, das Hochladen ist keine 10 Sekunden her oder die Firmware ist zu alt | LinuxCNC beenden, warten, wiederholen |

**Start von LinuxCNC**

| Meldung | Ursache | Was hilft |
|---|---|---|
| `not connected, no reply from the board (power, cable, IP address or a firmware that is too old)` | Board nicht erreichbar oder alte Firmware | `ping` prüfen, dann die Version (Schritt 7) |
| `firmware too old` oder `firmware too new` | Firmware und Treiber sind nicht aus demselben Stand | beide zusammen erneuern, siehe Schritt 3 |
| `board locked until restart: …` | Das Board hat sich gesperrt, der Grund steht dahinter | Meistens die Konfiguration: berichtigen, prüfen, neu hochladen |
| `the board is used by someone else` | Ein anderes LinuxCNC ist verbunden | dort beenden. Nur ein PC gehört an das Board |
| `joint … enabled, but the machine is off, all joints stopped. Add the HAL line …` | In einer eigenen, älteren HAL-Datei fehlt eine Zeile | Zeile aus der Meldung eintragen, siehe unten |
| `connection lost, 3 read requests without reply` oder `connection lost, 3 commands without acknowledge` | Kabel lose, Board ohne Strom oder der PC war zu spät dran | Kabel prüfen, dann Schritt 9 (Echtzeit) |
| `board has restarted: …` | Das Board hat neu gestartet, der Grund steht dahinter | Stromversorgung prüfen, Meldungen lesen (Schritt 7), neu referenzieren |

## Von einer älteren Version aktualisieren

Firmware, Treiber und HAL-Datei gehören zusammen und werden **in einem Zug** gewechselt. Nicht mischen: Bei einem anderen Protokoll bleibt die Maschine im Not-Aus, bei gleichem Protokoll fällt ein alter Treiber aber nicht auf. Dann können Sicherheitsfunktionen fehlen, zum Beispiel der Stopp bei „Maschine aus“.
Betreut wird nur die neueste Version. Einen geprüften Weg zurück zur Original-Firmware gibt es nicht.

1. **Sichern:** den ganzen Ordner deiner LinuxCNC-Konfiguration und den bisherigen Treiber kopieren.
   ```bash
   cp -r ~/linuxcnc/configs/DEIN_ORDNER ~/linuxcnc/configs/DEIN_ORDNER_alt
   cp -p /usr/lib/linuxcnc/modules/remora-eth-3.0.so ~/remora-eth-3.0.so.alt
   ```
2. **Deine Konfiguration des Boards prüfen,** wie in Schritt 5. Die neue Firmware ist strenger: Fehlende und falsch geschriebene Werte, die früher stillschweigend durchgingen, sperren das Board jetzt.
3. **HAL- und INI-Datei ergänzen.** Am besten neben `LinuxCNC/remora-ec500/` legen und vergleichen. Diese Verbindungen sind neu, hier für drei Achsen:
   ```text
   net motion-enabled  motion.motion-enabled => remora.motion-enabled

   net j0homed         joint.0.homed => remora.joint.0.homed
   net j1homed         joint.1.homed => remora.joint.1.homed
   net j2homed         joint.2.homed => remora.joint.2.homed
   net remora-unhome   remora.unhome => halui.joint.0.unhome halui.joint.1.unhome halui.joint.2.unhome
   ```
   - Dazu je Achse `setp remora.joint.0.maxvel [JOINT_0]STEPGEN_MAXVEL` mit dem Wert in der INI.
   - In der INI: `HALUI = halui` unter `[HAL]`, `NO_FORCE_HOMING = 0` unter `[TRAJ]` und `VOLATILE_HOME = 1` in jedem `[JOINT_…]`.
   - Gehört `motion.motion-enabled` bei dir schon zu einem Signal, hänge dort nur `=> remora.motion-enabled` an.
   - Der Block `remora-not-ok` im Beispiel hält die Achsen sofort an, wenn das Board die Freigabe beendet. Übernimm auch ihn, samt seiner Zeile mit `addf`.
4. **LinuxCNC beenden, Antriebe und Spindel stromlos machen.**
5. **Firmware flashen:** [flashen.md](flashen.md). Die gespeicherte Konfiguration bleibt dabei erhalten.
6. **Treiber installieren:** Schritt 3.
7. **Konfiguration hochladen,** auch wenn du nichts geändert hast (Schritt 6). Dann ist sicher, was auf dem Board ist. Das `tools/upload_config.py` aus dem neuen Stand benutzen, seine Wartezeiten passen zur neuen Firmware. Dann Meldungen lesen (Schritt 7).
8. **Erster Start ohne Antriebe,** Schritt 8 ganz durchgehen. Danach jeden Schalter von Hand auslösen und in LinuxCNC nachsehen, ob der richtige Eingang reagiert.

Was sich gegenüber dem Original noch geändert hat, steht in der [Konfigurationsreferenz](konfigurationsreferenz.md).
