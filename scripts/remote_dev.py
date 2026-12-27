#!/usr/bin/env python3
"""Host-side SSH helper for inspecting, deploying, and restarting Tome on Kobo Libra Colour."""

from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys


def ssh_cmd(host: str, port: int, remote: str, user: str = "root") -> int:
    return subprocess.call([
        "ssh", "-p", str(port),
        "-o", "StrictHostKeyChecking=accept-new",
        f"{user}@{host}",
        remote,
    ])


def main() -> int:
    parser = argparse.ArgumentParser(description="Remote SSH dev tool for Tome on Kobo Libra Colour.")
    parser.add_argument("--host", required=True, help="Kobo IP address (shown in Settings -> SSH Daemon)")
    parser.add_argument("--port", type=int, default=2222, help="SSH port (default: 2222)")
    parser.add_argument("--user", default="root", help="SSH user (default: root)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    sub.add_parser("status", help="Show Tome process, SSH, Wi-Fi IP, and uptime")
    logs_p = sub.add_parser("logs", help="Tail tome.log")
    logs_p.add_argument("-n", "--lines", type=int, default=120)

    deploy_p = sub.add_parser("deploy", help="Upload new ARMv7 tome binary over SSH and restart Tome")
    deploy_p.add_argument("binary", type=Path, nargs="?", default=Path("build-arm/tome"))
    deploy_p.add_argument("--no-restart", action="store_true")

    sub.add_parser("restart", help="Restart Tome on device")
    sub.add_parser("reboot", help="Reboot the Kobo Libra Colour")

    args = parser.parse_args()
    ctl = "/mnt/onboard/.adds/tome/tome-ctl.sh"

    if args.cmd == "status":
        return ssh_cmd(args.host, args.port, f"{ctl} status", args.user)
    if args.cmd == "logs":
        return ssh_cmd(args.host, args.port, f"{ctl} logs {args.lines}", args.user)
    if args.cmd == "restart":
        return ssh_cmd(args.host, args.port, f"{ctl} restart", args.user)
    if args.cmd == "reboot":
        return ssh_cmd(args.host, args.port, f"{ctl} reboot", args.user)
    if args.cmd == "deploy":
        bin_path: Path = args.binary
        if not bin_path.is_file():
            print(f"Error: binary not found: {bin_path}", file=sys.stderr)
            return 1
        rc = subprocess.call([
            "scp", "-P", str(args.port),
            "-o", "StrictHostKeyChecking=accept-new",
            str(bin_path),
            f"{args.user}@{args.host}:/mnt/onboard/.adds/tome/bin/tome.new",
        ])
        if rc != 0:
            return rc
        remote = (
            "chmod +x /mnt/onboard/.adds/tome/bin/tome.new && "
            "mv -f /mnt/onboard/.adds/tome/bin/tome.new /mnt/onboard/.adds/tome/bin/tome && "
            "sync"
        )
        if not args.no_restart:
            remote += f" && {ctl} restart"
        return ssh_cmd(args.host, args.port, remote, args.user)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
