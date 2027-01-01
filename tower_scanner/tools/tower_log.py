#!/usr/bin/env python3
"""Decode a towerlog partition dump (raw 0xE000 bytes) to CSV, sorted by sequence number.

Read the partition from the badge with esptool (COM port as on the device):

    esptool --chip esp32c3 --port COMx read-flash 0x622000 0xE000 towerlog.bin

then:

    python3 tower_log.py towerlog.bin -o towers.csv            # local time, Australia/Sydney
    python3 tower_log.py towerlog.bin --tz UTC                  # UTC only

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
TYPES = {1: "cell", 2: "strength"}
CARRIERS = ["Telstra", "Optus", "Vodafone"]
CITIES = ["Hobart", "Syd/Melb", "Brisbane", "Perth", "Adelaide", "Canberra", "Darwin"]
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


def to_row(rec, tz):
    carrier = CARRIERS[rec["carrier"]] if rec["carrier"] < len(CARRIERS) else str(rec["carrier"])
    city = CITIES[rec["city"]] if rec["city"] < len(CITIES) else str(rec["city"])
    if rec["unix"]:
        when = datetime.fromtimestamp(rec["unix"], tz=timezone.utc)
        local = when.astimezone(tz).strftime("%Y-%m-%d %H:%M:%S %Z")
        utc = when.strftime("%Y-%m-%d %H:%M:%S UTC")
    else:
        local = utc = ""
    snr = "" if rec["snr_x10"] == NO_SNR else f"{rec['snr_x10'] / 10:.1f}"
    busy = "" if rec["busy"] == NO_BUSY else str(rec["busy"])
    cell = "" if rec["cell_id"] == NO_ID else str(rec["cell_id"])
    return [rec["seq"], local, utc, TYPES.get(rec["type"], str(rec["type"])), city, carrier,
            f"{rec['khz'] / 1000:.3f}", cell, snr, f"{rec['level_x10'] / 10:.1f}", busy,
            rec["hits"], rec["uptime_s"]]


HEADER = ["seq", "local_time", "utc_time", "type", "city", "carrier", "mhz", "cell_id", "snr_db",
          "level_db", "busy_pct", "hits", "uptime_s"]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dump", help="raw towerlog partition, from read-flash")
    ap.add_argument("-o", "--output", help="CSV file (default: standard output)")
    ap.add_argument("--tz", default="Australia/Sydney", help="time zone for local_time (default Australia/Sydney)")
    args = ap.parse_args(argv)
    with open(args.dump, "rb") as f:
        data = f.read()
    tz = zone_for(args.tz)
    rows = [to_row(r, tz) for r in read_ring(data)]
    out = open(args.output, "w", newline="", encoding="utf-8") if args.output else sys.stdout
    try:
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
