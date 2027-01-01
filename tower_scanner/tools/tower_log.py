#!/usr/bin/env python3
"""Decode a towerlog partition dump (raw 0xE000 bytes) to CSV, sorted by sequence number.

Read the partition from the badge with esptool (COM port as on the device):

    esptool --chip esp32c3 --port COMx read-flash 0x622000 0xE000 towerlog.bin

then:

    python3 tower_log.py towerlog.bin -o towers.csv            # local time, Australia/Sydney
    python3 tower_log.py towerlog.bin --tz UTC                  # UTC only
    python3 tower_log.py towerlog.bin --sky -o starlink.log     # for tower-compare's starlink_orbits.py

Standard library only. Times come from the badge's clock, which is only right if it was set
before the scan (see the README); a record with no clock has an empty time.
"""
import argparse
import csv
import struct
import sys
from datetime import datetime, timezone

REC = 32
SECTOR = 4096
SECTORS = 14
MAGIC, VERSION = 0x54, 1
TYPES = {1: "cell", 2: "strength", 3: "network", 4: "width", 5: "5g cell", 6: "sky", 7: "phones",
         8: "test", 9: "test cell"}
VERDICTS = {0: "nothing to tell by", 1: "no sign that the radio tuned here", 2: "likely tuned here",
            3: "proven by a repeating cell", 255: "about to try"}
NETWORKS = {1: "Telstra", 2: "Optus", 3: "Vodafone", 11: "Starlink"}
CARRIERS = ["Telstra", "Optus", "Vodafone"]
NO_ID, NO_SNR, NO_BUSY = 0xFFFF, 0x7FFF, 255
FMT = "<BBBBIIIIHhhBBHH"          # 32 bytes; the last field is the CRC


def crc16(data):
    """CRC-16/CCITT-FALSE, as towerlog_crc16 in main/towerlog.c."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def decode_record(raw):
    """The record as a dict, or None for a blank, torn or foreign slot."""
    if len(raw) != REC or raw[0] != MAGIC or raw[1] != VERSION:
        return None
    (magic, version, rtype, city, seq, unix_s, uptime_s, khz, cell_id, snr, level,
     carrier, busy, hits, crc) = struct.unpack(FMT, raw)
    if crc != crc16(raw[:30]):
        return None
    return {"seq": seq, "type": rtype, "city": city, "unix": unix_s, "uptime_s": uptime_s,
            "khz": khz, "cell_id": cell_id, "snr_x10": snr, "level_x10": level,
            "carrier": carrier, "busy": busy, "hits": hits}


def read_ring(data):
    """Every valid record in the dump, sorted by sequence number."""
    records = []
    for off in range(0, min(len(data), SECTOR * SECTORS) - REC + 1, REC):
        rec = decode_record(data[off:off + REC])
        if rec is not None:
            records.append(rec)
    return sorted(records, key=lambda r: r["seq"])


def zone_for(name):
    """The named zone, or UTC with a message if there is no zone data (e.g. Windows without tzdata)."""
    if name.upper() == "UTC":
        return timezone.utc
    try:
        from zoneinfo import ZoneInfo, ZoneInfoNotFoundError
    except ImportError:
        print("zoneinfo is not available in this Python; times are UTC", file=sys.stderr)
        return timezone.utc
    try:
        return ZoneInfo(name)
    except (ZoneInfoNotFoundError, ValueError):
        print(f"no time zone data for '{name}' (on Windows, pip install tzdata may help); "
              "times are UTC", file=sys.stderr)
        return timezone.utc


def network(number):
    return f"505-{number:02d}" + (f" {NETWORKS[number]}" if number in NETWORKS else "")


def details(rec):
    """What a record says beyond the common columns, and the columns it uses for something else."""
    kind, hits = rec["type"], rec["hits"]
    if kind == 3:
        cell = (rec["level_x10"] & 0xFFFF) << 16 | (rec["snr_x10"] & 0xFFFF)
        name = network(rec["busy"]) if rec["busy"] != NO_BUSY else "not an Australian network"
        return f"{name}, area {hits}, tower {cell >> 8}, sector {cell & 255}", {"snr", "level", "busy", "hits"}
    if kind == 4:
        return f"{rec['level_x10'] / 10:g} MHz wide, antennas {hits}", {"level", "busy", "hits"}
    if kind == 6:
        name = ", " + network(rec["busy"]) if rec["busy"] != NO_BUSY else ""
        return f"shift {rec['snr_x10'] * 10} Hz{name}", {"snr", "busy"}
    if kind == 7:
        return f"phones at once: at least {hits}", {"hits"}
    if kind == 8:
        return f"{VERDICTS.get(rec['busy'], rec['busy'])}, cells {hits}", {"busy", "hits"}
    return "", set()


def to_row(rec, tz):
    carrier = CARRIERS[rec["carrier"]] if rec["carrier"] < len(CARRIERS) else "" if rec["carrier"] == 255 else str(rec["carrier"])
    if rec["unix"]:
        when = datetime.fromtimestamp(rec["unix"], tz=timezone.utc)
        local = when.astimezone(tz).strftime("%Y-%m-%d %H:%M:%S %Z")
        utc = when.strftime("%Y-%m-%d %H:%M:%S UTC")
    else:
        local = utc = ""
    text, taken = details(rec)
    snr = "" if rec["snr_x10"] == NO_SNR or "snr" in taken else f"{rec['snr_x10'] / 10:.1f}"
    level = "" if "level" in taken else f"{rec['level_x10'] / 10:.1f}"
    busy = "" if rec["busy"] == NO_BUSY or "busy" in taken else str(rec["busy"])
    cell = "" if rec["cell_id"] == NO_ID else str(rec["cell_id"])
    return [rec["seq"], local, utc, TYPES.get(rec["type"], str(rec["type"])), carrier,
            f"{rec['khz'] / 1000:.3f}", cell, snr, level, busy,
            "" if "hits" in taken else rec["hits"], rec["uptime_s"], text]


def sky_lines(records):
    """Starlink's readings as tower-compare writes them, for its tools/starlink_orbits.py."""
    for rec in records:
        if not rec["unix"]:
            continue
        when = datetime.fromtimestamp(rec["unix"], tz=timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.000+00:00")
        mhz = f"{rec['khz'] / 1000:.1f}"
        if rec["type"] == 6:
            yield f"{when} sky: {mhz} MHz cell {rec['cell_id']}, shift {rec['snr_x10'] * 10} Hz, crystal 0.00 ppm known, {rec['level_x10'] / 10:.1f} dB"
        elif rec["type"] == 3 and rec["khz"] in (2622500, 2627500) and rec["busy"] != NO_BUSY:
            cell = (rec["level_x10"] & 0xFFFF) << 16 | (rec["snr_x10"] & 0xFFFF)
            yield (f"{when} {mhz} MHz cell {rec['cell_id']} is 505-{rec['busy']:02d}, area {rec['hits']}, "
                   f"tower {cell >> 8} sector {cell & 255}")


HEADER = ["seq", "local_time", "utc_time", "type", "carrier", "mhz", "cell_id", "snr_db",
          "level_db", "busy_pct", "hits", "uptime_s", "details"]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dump", help="raw towerlog partition, from read-flash")
    ap.add_argument("-o", "--output", help="CSV file (default: standard output)")
    ap.add_argument("--tz", default="Australia/Sydney", help="time zone for local_time (default Australia/Sydney)")
    ap.add_argument("--sky", action="store_true", help="only Starlink readings, as text for starlink_orbits.py")
    args = ap.parse_args(argv)
    with open(args.dump, "rb") as f:
        data = f.read()
    tz = zone_for(args.tz)
    rows = [to_row(r, tz) for r in read_ring(data)]
    out = open(args.output, "w", newline="", encoding="utf-8") if args.output else sys.stdout
    try:
        if args.sky:
            lines = list(sky_lines(read_ring(data)))
            out.writelines(line + "\n" for line in lines)
            print(f"{len(lines)} lines", file=sys.stderr)
            return 0
        writer = csv.writer(out)
        writer.writerow(HEADER)
        writer.writerows(rows)
    finally:
        if args.output:
            out.close()
    print(f"{len(rows)} records", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
