#!/usr/bin/env python3
"""Provision a flashed CYD via a trusted USB cable. No secrets are written to disk."""
import argparse
import getpass
import ipaddress
import json
import re
import time
import urllib.request
import serial

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("serial_port", help="COM5 on Windows, /dev/ttyUSB0 on Linux")
    p.add_argument("--agent-port", type=int, default=8765, help="local PhoneBox settings port")
    p.add_argument("--clear", action="store_true", help="erase saved CYD connection")
    args = p.parse_args()
    if args.clear:
        payload = {"clear": True}
    else:
        with urllib.request.urlopen(f"http://127.0.0.1:{args.agent_port}/api/lan", timeout=5) as response:
            lan = json.load(response)
        if not lan.get("active") or not re.fullmatch(r"[0-9a-fA-F]{64}", lan.get("fingerprint") or ""):
            raise SystemExit("Enable Wi-Fi in PhoneBox and restart the agent first.")
        hosts = lan.get("hosts", [])
        print("Agent addresses:", ", ".join(hosts))
        host = input("PC IPv4 address" + (f" [{hosts[0]}]" if hosts else "") + ": ").strip() or (hosts[0] if hosts else "")
        ipaddress.IPv4Address(host)
        if host not in hosts:
            raise SystemExit("Choose a listed agent address.")
        ssid = input("Wi-Fi SSID: ")
        password = getpass.getpass("Wi-Fi password: ")
        print("PhoneBox > Settings > General > Wi-Fi & Tailscale > Browser panel > Add a browser")
        code = getpass.getpass("One-time browser pairing code: ").strip()
        payload = dict(ssid=ssid, password=password, host=host, port=lan["port"],
                       fingerprint=lan["fingerprint"], code=code)
    with serial.Serial(args.serial_port, 115200, timeout=1, write_timeout=5) as port:
        time.sleep(3)  # many USB bridges reset ESP32 when the port opens
        port.reset_input_buffer()
        port.write((json.dumps(payload, ensure_ascii=True) + "\n").encode("ascii"))
        port.flush()
        until = time.monotonic() + 60
        while time.monotonic() < until:
            msg = port.readline().decode("utf-8", "replace").strip()
            if msg.startswith("PB: "):
                print(msg)
                if msg not in ("PB: PAIRED", "PB: CLEARED"):
                    raise SystemExit(1)
                return
        raise SystemExit("No setup response. Check the USB port and firmware.")
if __name__ == "__main__":
    main()
