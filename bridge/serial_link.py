#!/usr/bin/env python3
"""Serial link bridge (PRD 6.3 Path 4): ST-LINK virtual COM port <-> MQTT broker TCP.

The board runs the MQTT client (coreMQTT). This script is only the "modem":
it carries the board's raw MQTT bytes between USART1 and the broker's TCP port,
and prints the board's diagnostic log lines (also saved to tests/results/).

Line protocol (see firmware/include/link.h):
  board -> PC : "~O" open TCP | "~C" close TCP | "~M<base64>" MQTT bytes | other = log line
  PC -> board : "~U" up | "~D" down | "~M<base64>" MQTT bytes

Usage:  python bridge/serial_link.py [--port COM7] [--broker 127.0.0.1:1883]
"""
import argparse
import base64
import datetime as dt
import socket
import sys
import threading
import time
from pathlib import Path

import serial
from serial.tools import list_ports

ROOT = Path(__file__).resolve().parents[1]
CHUNK = 512


def find_stlink_port():
    for p in list_ports.comports():
        desc = f"{p.description} {p.manufacturer or ''}".lower()
        if p.vid == 0x0483 or "stlink" in desc or "st-link" in desc or "stmicro" in desc:
            return p.device
    return None


class Bridge:
    def __init__(self, port: str, host: str, tcp_port: int, log_path: Path, quiet_link: bool):
        self.port_name, self.host, self.tcp_port = port, host, tcp_port
        self.ser = None
        self.sock = None
        self.gen = 0
        self.ser_lock = threading.Lock()
        self.sock_lock = threading.Lock()
        self.logf = open(log_path, "a", encoding="utf-8")
        self.quiet_link = quiet_link
        self.stats = {"up": 0, "down": 0, "to_broker": 0, "to_board": 0, "bad_lines": 0}

    # ---------------------------------------------------------------- output
    def note(self, text: str, board: bool = False) -> None:
        stamp = dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
        line = f"{stamp} {'BOARD' if board else 'BRIDGE'} | {text}"
        print(line, flush=True)
        self.logf.write(line + "\n")
        self.logf.flush()

    def ser_write(self, data: bytes) -> None:
        with self.ser_lock:
            if self.ser is not None:
                try:
                    self.ser.write(data)
                except serial.SerialException:
                    pass

    # ---------------------------------------------------------------- TCP side
    def open_tcp(self) -> None:
        self.close_tcp(quiet=True)
        try:
            s = socket.create_connection((self.host, self.tcp_port), timeout=3)
        except OSError as e:
            self.note(f"broker {self.host}:{self.tcp_port} unreachable ({e}) -> ~D")
            self.stats["down"] += 1
            self.ser_write(b"~D\n")
            return
        s.settimeout(None)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        with self.sock_lock:
            self.sock = s
            self.gen += 1
            gen = self.gen
        threading.Thread(target=self.tcp_reader, args=(s, gen), daemon=True).start()
        self.stats["up"] += 1
        self.note(f"TCP connected to broker {self.host}:{self.tcp_port} -> ~U")
        self.ser_write(b"~U\n")

    def close_tcp(self, quiet: bool = False) -> None:
        with self.sock_lock:
            s, self.sock = self.sock, None
        if s is not None:
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()
            if not quiet:
                self.note("TCP connection to broker closed")

    def tcp_reader(self, s: socket.socket, gen: int) -> None:
        try:
            while True:
                data = s.recv(4096)
                if not data:
                    break
                for i in range(0, len(data), CHUNK):
                    part = data[i:i + CHUNK]
                    self.stats["to_board"] += len(part)
                    self.ser_write(b"~M" + base64.b64encode(part) + b"\n")
        except OSError:
            pass
        with self.sock_lock:
            current = self.gen == gen and self.sock is s
            if current:
                self.sock = None
        if current:
            self.note("broker closed the connection -> ~D")
            self.stats["down"] += 1
            self.ser_write(b"~D\n")

    # ---------------------------------------------------------------- serial side
    def handle_line(self, raw: bytes) -> None:
        line = raw.rstrip(b"\r\n")
        if not line:
            return
        if line.startswith(b"~"):
            kind = line[1:2]
            if kind == b"O":
                if not self.quiet_link:
                    self.note("board asks to open the broker connection (~O)")
                self.open_tcp()
            elif kind == b"C":
                self.close_tcp()
            elif kind == b"M":
                try:
                    data = base64.b64decode(line[2:], validate=True)
                except ValueError:
                    self.stats["bad_lines"] += 1
                    return
                with self.sock_lock:
                    s = self.sock
                if s is None:
                    self.ser_write(b"~D\n")
                    return
                try:
                    s.sendall(data)
                    self.stats["to_broker"] += len(data)
                except OSError:
                    self.close_tcp()
                    self.ser_write(b"~D\n")
            return
        self.note(line.decode("utf-8", "replace"), board=True)

    def run(self) -> None:
        while True:
            port = self.port_name or find_stlink_port()
            if not port:
                self.note("no ST-LINK virtual COM port found; plug in the board (retry in 2 s)")
                time.sleep(2)
                continue
            try:
                ser = serial.Serial(port, 115200, timeout=0.2)
            except serial.SerialException as e:
                self.note(f"cannot open {port}: {e} (retry in 2 s)")
                time.sleep(2)
                continue
            with self.ser_lock:
                self.ser = ser
            self.note(f"serial {port} @115200 open; broker {self.host}:{self.tcp_port}")
            self.ser_write(b"~D\n")   # board: any old session is gone, reconnect
            try:
                while True:
                    raw = ser.readline()
                    if raw:
                        self.handle_line(raw)
            except serial.SerialException as e:
                self.note(f"serial port lost ({e}); closing broker connection")
            finally:
                with self.ser_lock:
                    self.ser = None
                try:
                    ser.close()
                except serial.SerialException:
                    pass
                self.close_tcp()
            time.sleep(1)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port (default: auto-detect the ST-LINK VCP)")
    ap.add_argument("--broker", default="127.0.0.1:1883", help="MQTT broker host:port")
    ap.add_argument("--quiet-link", action="store_true", help="do not log every ~O request")
    ap.add_argument("--list", action="store_true", help="list serial ports and exit")
    args = ap.parse_args()

    if args.list:
        for p in list_ports.comports():
            print(f"{p.device}: {p.description} (VID={p.vid and hex(p.vid)})")
        return 0
    host, _, port = args.broker.rpartition(":")
    results = ROOT / "tests" / "results"
    results.mkdir(parents=True, exist_ok=True)
    log_path = results / f"serial_{dt.datetime.now():%Y%m%d_%H%M%S}.log"
    print(f"logging to {log_path}")
    b = Bridge(args.port, host or "127.0.0.1", int(port or 1883), log_path, args.quiet_link)
    try:
        b.run()
    except KeyboardInterrupt:
        b.note(f"stopped; stats {b.stats}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
