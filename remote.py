#!/usr/bin/env python3
"""Drives the PICA200 KATs on a console through its network server (source/net.c), which network=1 in pica200-kats.cfg
turns on.

  remote.py CONSOLE status | ls | stop | restart
  remote.py CONSOLE put FILE [NAME] | get NAME [-o FILE] | rm NAME
  remote.py CONSOLE update [FILE]                 replaces the 3dsx, waits for the new one
  remote.py CONSOLE run [CFG] [--out FOLDER]      runs CFG, waits for the end and pulls pica200-kats.txt and
                                                  pica200-kats.bin. The pica200-kats.cfg of the console is
                                                  put back

CONSOLE is the address of the console, shown by the tool while the server is on. network=1 is added to CFG and
automate is removed from it.
"""
import argparse, os, re, socket, sys, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = 5010


class Remote:
    def __init__(self, host):
        self.host = host

    def ask(self, line, data=b"", timeout=60):
        """The text after OK and everything that follows the first line."""
        with socket.create_connection((self.host, PORT), timeout=5) as s:
            s.settimeout(max(timeout, len(data) / 10000))
            try:
                s.sendall(line.encode() + b"\n" + data)
            except (BrokenPipeError, ConnectionResetError):
                pass  # it may have answered with an error before the end
            got = bytearray()
            while part := s.recv(65536):
                got += part
        head, _, rest = bytes(got).partition(b"\n")
        head = head.decode(errors="replace")
        if not head.startswith("OK"):
            raise RuntimeError(head or "no answer")
        return head[3:], rest

    def status(self):
        text = self.ask("STATUS", timeout=10)[0]
        text, _, last = text.partition(" last=")
        return dict(re.findall(r"(\w+)=(\S+)", text)) | {"last": last}

    def put(self, name, data):
        return self.ask(f"PUT {name} {len(data)} {zlib.crc32(data):08x}", data)[0]

    def get(self, name):
        size, data = self.ask(f"GET {name}")
        if len(data) != int(size):
            raise RuntimeError(f"{name}: {len(data)} bytes of {size}")
        return data

    def wait(self, ready, limit, show=False):
        """Polls until ready(status). A console that does not answer for limit seconds is given up."""
        last = time.time()
        shown = 0
        while True:
            try:
                st = self.status()
                last = time.time()
                if ready(st):
                    return st
                if show and time.time() - shown > 15:
                    shown = time.time()
                    print(f"{st['done']}/{st['total']} timeouts={st['timeouts']} unexpected={st['unexpected']} {st['at']}", flush=True)
            except (OSError, RuntimeError):
                if time.time() - last > limit:
                    raise RuntimeError(f"no answer for {limit} s")
            time.sleep(1)


def config(path):
    lines = [l for l in open(path).read().splitlines() if not re.match(r"(network|automate)=", l)]
    return ("\n".join(lines + ["network=1"]) + "\n").encode()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("console")
    p.add_argument("command", choices=["status", "ls", "stop", "restart", "put", "get", "rm", "update", "run"])
    p.add_argument("args", nargs="*")
    p.add_argument("-o", "--out")
    a = p.parse_args()
    r = Remote(a.console)
    arg = lambda i, default=None: a.args[i] if len(a.args) > i else default
    if a.command == "status":
        for k, v in r.status().items():
            print(f"{k}={v}")
    elif a.command == "ls":
        print(r.ask("LIST")[1].decode(), end="")
    elif a.command in ("stop", "restart"):
        print(r.ask(a.command.upper())[0])
    elif a.command == "put":
        name = arg(1, os.path.basename(arg(0)))
        print(r.put(name, config(arg(0)) if name == "pica200-kats.cfg" else open(arg(0), "rb").read()))
    elif a.command == "get":
        data = r.get(arg(0))
        open(a.out or arg(0), "wb").write(data)
        print(len(data), "bytes")
    elif a.command == "rm":
        r.ask(f"DELETE {arg(0)}")
    elif a.command == "update":
        path = arg(0, os.path.join(HERE, "pica200-kats.3dsx"))
        old = r.status()["build"]
        answer = r.put("pica200-kats.3dsx", open(path, "rb").read())
        print(answer or "replaced, but the tool does not know its own path, start it again by hand")
        if answer != "restarting":
            return
        time.sleep(3)
        print("build", old, "->", r.wait(lambda st: True, 60)["build"])
    elif a.command == "run":
        before = None
        if arg(0):
            if any(line.split()[0] == b"pica200-kats.cfg" for line in r.ask("LIST")[1].splitlines()):
                before = r.get("pica200-kats.cfg")
            r.put("pica200-kats.cfg", config(arg(0)))
        runs = int(r.status()["runs"])
        r.ask("RUN")
        st = r.wait(lambda st: st["state"] == "menu" and int(st["runs"]) > runs, 90, show=True)
        print(st["last"])
        if before is not None:
            r.put("pica200-kats.cfg", before)
        elif arg(0):
            r.ask("DELETE pica200-kats.cfg")
        if a.out:
            os.makedirs(a.out, exist_ok=True)
            for name in ("pica200-kats.txt", "pica200-kats.bin"):
                open(os.path.join(a.out, name), "wb").write(r.get(name))


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as e:
        sys.exit(f"remote.py: {e}")
