#!/usr/bin/env python3

import binascii
import os
import sys
import math
import json
import tempfile
import tftpy


def build_packet(config, say=print):
    """Metadata, configuration and padding as the board expects them. ValueError if it is not valid JSON"""
    json.loads(config.decode("utf-8"))
    say('Valid JSON config file, uploading to board')

    # Compute length (in bytes and words)
    jsonLength = len(config)
    length = math.ceil(jsonLength / 4)
    mod = jsonLength % 4
    say('Config file length (words) =', length)
    say('Config file length (bytes) =', jsonLength)
    say('Remainder =', mod)

    # add padding at end of file to ensure length is multiple of 4 bytes (word)
    # to ensure correct CRC32 calculation
    if mod > 0:
        padding = [0 for i in range(4 - mod)]
        say('Padding added = ', padding)
        config = config + bytes(padding)

    newLength = len(config)
    say('Config file length with padding (bytes) =', newLength)

    # Compute crc32
    crc32 = binascii.crc32(config)
    say('CRC-32 =',hex(crc32))

    # Insert metadata
    metadata = [0 for i in range(512)]
    metadata[0] = crc32 & 0xff
    metadata[1] = (crc32 >> 8) & 0xff
    metadata[2] = (crc32 >> 16) & 0xff
    metadata[3] = (crc32 >> 24) & 0xff
    metadata[4] = length & 0xff
    metadata[5] = (length >> 8) & 0xff
    metadata[6] = (length >> 16) & 0xff
    metadata[7] = (length >> 24) & 0xff
    metadata[8] = jsonLength & 0xff
    metadata[9] = (jsonLength >> 8) & 0xff
    metadata[10] = (jsonLength >> 16) & 0xff
    metadata[11] = (jsonLength >> 24) & 0xff
    return bytes(metadata) + config


def send(packet, say=print):
    # Upload using TFTP. timeout = seconds per attempt (tftpy: 3 attempts per packet). Must be longer than the flash erase in
    # the board (2 sectors, max. 0.4 s each) and well below its 10 s limit without a packet, so a lost packet is repeated in time
    client = tftpy.TftpClient("10.10.10.10", 69)
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "config.txt")
        with open(path, "wb") as file:
            file.write(packet)
        client.upload("config", path, timeout=3)
    say("Configuration stored. The board restarts by itself after a few seconds: wait 10 s before you use it")


def main():
    if len(sys.argv) < 2:
        print("usage: upload_config.py <config.txt>")
        sys.exit(-1)

    # Check for a valid JSON formatted file, if ok upload to board via TFTP
    with open(sys.argv[1], "rb") as jsonFile:
        config = jsonFile.read()
    try:
        packet = build_packet(config)
    except ValueError:
        print('Incorrectly formatted JSON configuration file')
        sys.exit(-1)
    send(packet)


if __name__ == "__main__":
    main()
