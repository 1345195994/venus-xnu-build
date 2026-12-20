#!/usr/bin/env python3
"""Host CLI for wireless debug/control of Xiaomi Mi 11 (venus) running iOS via venus-debugd.

Examples:
  tools/venus-ctl.py discover
  tools/venus-ctl.py ping
  tools/venus-ctl.py sysinfo
  tools/venus-ctl.py log                  # dump entire live SWEETLOG kernel console
  tools/venus-ctl.py log -f               # live tail -f kernel console over Wi-Fi
  tools/venus-ctl.py ps
  tools/venus-ctl.py ls /usr/local/lib
  tools/venus-ctl.py pull /path/on/phone ./local
  tools/venus-ctl.py push ./local /path/on/phone --mode 0755
  tools/venus-ctl.py exec /bin/launchctl list
  tools/venus-ctl.py kill backboardd
  tools/venus-ctl.py reboot
"""
import argparse
import concurrent.futures
import http.client
import ipaddress
import json
import os
import socket
import subprocess
import sys
import time
import urllib.parse

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_TOKEN_FILE = os.path.join(REPO_ROOT, "out", "venus-debugd.token")
DEFAULT_HOST_FILE = os.path.join(REPO_ROOT, "out", "venus-debugd.host")
DEFAULT_PORT = 52222


def load_token(cli_token):
    if cli_token:
        return cli_token.strip()
    env = os.environ.get("VENUS_TOKEN", "").strip()
    if env:
        return env
    if os.path.isfile(DEFAULT_TOKEN_FILE):
        return open(DEFAULT_TOKEN_FILE, "r", encoding="utf-8").read().strip()
    sys.exit(f"No token found. Pass --token, set VENUS_TOKEN, or create {DEFAULT_TOKEN_FILE}")


def load_host(cli_host):
    if cli_host:
        return cli_host.strip()
    env = os.environ.get("VENUS_HOST", "").strip()
    if env:
        return env
    if os.path.isfile(DEFAULT_HOST_FILE):
        return open(DEFAULT_HOST_FILE, "r", encoding="utf-8").read().strip()
    sys.exit("No host configured. Run 'tools/venus-ctl.py discover' or pass --host <IP>")


def request(host, port, token, method, path, body=None, extra_headers=None, timeout=20.0):
    conn = http.client.HTTPConnection(host, port, timeout=timeout)
    headers = {"X-Venus-Token": token}
    if extra_headers:
        headers.update(extra_headers)
    conn.request(method, path, body=body, headers=headers)
    resp = conn.getresponse()
    data = resp.read()
    hdrs = {k.lower(): v for k, v in resp.getheaders()}
    conn.close()
    return resp.status, hdrs, data


def local_ipv4_subnets():
    nets = []
    try:
        out = subprocess.check_output(["ifconfig"], text=True)
        for line in out.splitlines():
            line = line.strip()
            if line.startswith("inet ") and "127.0.0.1" not in line:
                parts = line.split()
                ip = parts[1]
                net = ipaddress.ip_network(f"{ip}/24", strict=False)
                if net not in nets:
                    nets.append(net)
    except Exception:
        pass
    return nets


def probe_ip(ip, port, token):
    try:
        status, _, data = request(str(ip), port, token, "GET", "/ping", timeout=0.6)
        if status == 200 and b"venus-debugd" in data:
            return str(ip), json.loads(data.decode("utf-8"))
    except Exception:
        pass
    return None


def cmd_discover(args, token):
    subnets = [ipaddress.ip_network(args.subnet, strict=False)] if args.subnet else local_ipv4_subnets()
    if not subnets:
        sys.exit("Could not detect local IPv4 subnet; pass --subnet e.g. 192.168.1.0/24")
    candidates = [str(ip) for net in subnets for ip in net.hosts()]
    print(f"Scanning {len(candidates)} LAN hosts on port {args.port}...", file=sys.stderr)
    found = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=64) as ex:
        futs = [ex.submit(probe_ip, ip, args.port, token) for ip in candidates]
        for f in concurrent.futures.as_completed(futs):
            res = f.result()
            if res:
                found.append(res)
    if not found:
        sys.exit("No venus-debugd instance found on LAN.")
    ip, info = found[0]
    os.makedirs(os.path.dirname(DEFAULT_HOST_FILE), exist_ok=True)
    with open(DEFAULT_HOST_FILE, "w", encoding="utf-8") as f:
        f.write(ip + "\n")
    print(f"Found venus-debugd at {ip}:{args.port} -> {json.dumps(info)}")
    print(f"Saved host to {DEFAULT_HOST_FILE}")


def cmd_log(args, host, token):
    pos = args.pos
    out = open(args.output, "wb") if args.output else sys.stdout.buffer
    try:
        while True:
            # A busy boot ring can take longer than the normal 20-second API
            # timeout to copy one 64 KiB window through debug.sweetlog_read.
            status, hdrs, data = request(host, args.port, token, "GET",
                                         f"/log?pos={pos}&max=65536", timeout=180.0)
            if status != 200:
                sys.exit(f"HTTP {status}: {data.decode('utf-8', 'replace')}")
            if data:
                out.write(data)
                out.flush()
            nxt = int(hdrs.get("x-log-next", str(pos)))
            tot = int(hdrs.get("x-log-total", str(nxt)))
            pos = nxt
            if pos < tot:
                continue
            if not args.follow:
                break
            time.sleep(0.25)
    except KeyboardInterrupt:
        pass
    finally:
        if args.output:
            out.close()


def main():
    p = argparse.ArgumentParser(description="Wireless debug/control CLI for venus-debugd")
    p.add_argument("--host", help="Phone IP (default: cached out/venus-debugd.host or VENUS_HOST)")
    p.add_argument("--port", type=int, default=DEFAULT_PORT)
    p.add_argument("--token", help="Auth token (default: out/venus-debugd.token or VENUS_TOKEN)")
    sub = p.add_subparsers(dest="cmd", required=True)

    sp = sub.add_parser("discover", help="Scan LAN for venus-debugd")
    sp.add_argument("--subnet", help="Optional CIDR e.g. 192.168.1.0/24")

    sub.add_parser("ping")
    sub.add_parser("sysinfo")
    sub.add_parser("ps")

    sp = sub.add_parser("log", help="Read live kernel console log")
    sp.add_argument("-f", "--follow", action="store_true", help="Stream live updates")
    sp.add_argument("--pos", type=int, default=0, help="Starting byte offset")
    sp.add_argument("-o", "--output", help="Write log to file instead of stdout")

    sp = sub.add_parser("ls")
    sp.add_argument("path", nargs="?", default="/")

    sp = sub.add_parser("pull", help="Download file from phone")
    sp.add_argument("remote")
    sp.add_argument("local")

    sp = sub.add_parser("push", help="Upload file to phone")
    sp.add_argument("local")
    sp.add_argument("remote")
    sp.add_argument("--mode", default="0644")

    sp = sub.add_parser("rm", help="Delete a file on phone")
    sp.add_argument("remote")

    sp = sub.add_parser("exec", help="Execute program with args on phone")
    sp.add_argument("--timeout", type=int, default=30)
    sp.add_argument("argv", nargs=argparse.REMAINDER)

    sp = sub.add_parser("kill", help="Send signal to process by PID or name")
    sp.add_argument("target", help="PID or process name (e.g. backboardd)")
    sp.add_argument("-s", "--sig", type=int, default=15)

    sp = sub.add_parser("screenshot", help="Capture live screen via /usr/local/bin/venus-snap to PNG/PPM")
    sp.add_argument("output", help="Local output file (.png or .ppm)")
    sp.add_argument("--scale", type=int, default=2, help="Downsample factor (1=1440x3200, 2=720x1600)")
    sp.add_argument("--id", type=int, default=0, help="Optional IOSurface ID override")

    sp = sub.add_parser("tap", help="Inject touch tap at 1440x3200 coords via /usr/local/bin/venus-tap")
    sp.add_argument("x", type=int)
    sp.add_argument("y", type=int)
    sp.add_argument("--ms", type=int, default=80)

    sp = sub.add_parser("swipe", help="Inject touch swipe at 1440x3200 coords")
    sp.add_argument("x1", type=int)
    sp.add_argument("y1", type=int)
    sp.add_argument("x2", type=int)
    sp.add_argument("y2", type=int)
    sp.add_argument("--ms", type=int, default=250)

    sub.add_parser("home", help="Inject bottom-edge Home swipe gesture")

    sub.add_parser("reboot", help="Cleanly reboot phone")

    args = p.parse_args()
    token = load_token(args.token)

    if args.cmd == "discover":
        cmd_discover(args, token)
        return

    host = load_host(args.host)

    if args.cmd in ("ping", "sysinfo", "ps"):
        status, _, data = request(host, args.port, token, "GET", f"/{args.cmd}")
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 else 1)

    if args.cmd == "log":
        cmd_log(args, host, token)
        return

    if args.cmd == "ls":
        q = urllib.parse.urlencode({"path": args.path})
        status, _, data = request(host, args.port, token, "GET", f"/ls?{q}")
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 else 1)

    if args.cmd == "pull":
        q = urllib.parse.urlencode({"path": args.remote})
        status, _, data = request(host, args.port, token, "GET", f"/file?{q}", timeout=60.0)
        if status != 200:
            sys.exit(f"HTTP {status}: {data.decode('utf-8', 'replace')}")
        with open(args.local, "wb") as f:
            f.write(data)
        print(f"Pulled {len(data)} bytes -> {args.local}")
        return

    if args.cmd == "push":
        raw = open(args.local, "rb").read()
        q = urllib.parse.urlencode({"path": args.remote, "mode": args.mode})
        status, _, data = request(host, args.port, token, "PUT", f"/file?{q}", body=raw, timeout=60.0)
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 else 1)

    if args.cmd == "rm":
        q = urllib.parse.urlencode({"path": args.remote})
        status, _, data = request(host, args.port, token, "DELETE", f"/file?{q}")
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 else 1)

    if args.cmd == "exec":
        argv = args.argv
        if argv and argv[0] == "--":
            argv = argv[1:]
        if not argv:
            sys.exit("exec requires a command path")
        body = ("\n".join(argv) + "\n").encode("utf-8")
        status, hdrs, data = request(
            host, args.port, token, "POST", "/exec", body=body,
            extra_headers={"X-Timeout": str(args.timeout)}, timeout=args.timeout + 10,
        )
        sys.stdout.buffer.write(data)
        if status != 200:
            sys.exit(1)
        sys.exit(int(hdrs.get("x-exit-code", "0")))

    if args.cmd == "kill":
        param = {"pid": args.target} if args.target.isdigit() else {"name": args.target}
        param["sig"] = str(args.sig)
        q = urllib.parse.urlencode(param)
        status, _, data = request(host, args.port, token, "POST", f"/kill?{q}")
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 else 1)

    if args.cmd == "screenshot":
        want_png = args.output.lower().endswith(".png")
        remote_tmp = "/tmp/venus-screen.png" if want_png else "/tmp/venus-screen.ppm"
        argv = ["/usr/local/bin/venus-snap", "--scale", str(args.scale)]
        if args.id > 0:
            argv += ["--id", str(args.id)]
        argv.append(remote_tmp)
        body = ("\n".join(argv) + "\n").encode("utf-8")
        status, hdrs, data = request(host, args.port, token, "POST", "/exec", body=body, timeout=30.0)
        if status != 200 or int(hdrs.get("x-exit-code", "1")) != 0:
            sys.exit(f"venus-snap failed (HTTP {status}): {data.decode('utf-8', 'replace')}")
        sys.stdout.buffer.write(data)
        q = urllib.parse.urlencode({"path": remote_tmp})
        status, _, raw = request(host, args.port, token, "GET", f"/file?{q}", timeout=60.0)
        if status != 200:
            sys.exit(f"pull failed (HTTP {status}): {raw.decode('utf-8', 'replace')}")
        with open(args.output, "wb") as f:
            f.write(raw)
        print(f"Saved screenshot ({len(raw)} bytes) -> {args.output}")
        return

    if args.cmd in ("tap", "swipe", "home"):
        if args.cmd == "home":
            argv = ["/usr/local/bin/venus-tap", "--home"]
        elif args.cmd == "tap":
            argv = ["/usr/local/bin/venus-tap", str(args.x), str(args.y), str(args.ms)]
        else:
            argv = ["/usr/local/bin/venus-tap", "--swipe", str(args.x1), str(args.y1), str(args.x2), str(args.y2), str(args.ms)]
        body = ("\n".join(argv) + "\n").encode("utf-8")
        status, hdrs, data = request(host, args.port, token, "POST", "/exec", body=body, timeout=15.0)
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 and int(hdrs.get("x-exit-code", "1")) == 0 else 1)

    if args.cmd == "reboot":
        status, _, data = request(host, args.port, token, "POST", "/reboot")
        sys.stdout.buffer.write(data)
        sys.exit(0 if status == 200 else 1)


if __name__ == "__main__":
    main()
