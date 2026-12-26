"""A small FTP server for the tests of tools/deploy.py, on this computer only. It behaves like those of Xbox dashboards, in several ways."""
import socket
import threading
from pathlib import Path


class SmallFtp:
    """`root` holds the drives as folders: root/E/Apps. `listing` is "unix" or "dos". `drives` is how it writes one: "/E" or "/E:"."""

    def __init__(self, root, user="xbox", password="xbox", listing="unix", drives="/E", size=True):
        self.root, self.user, self.password, self.listing, self.size = Path(root), user, password, listing, size
        self.colon = drives.endswith(":")
        self.commands = []        # (verb, argument)
        self.drop_after = []      # for each next transfer: bytes until the connection breaks, or None
        self.short = []           # for each next upload: keep only so many bytes, and say that all went well
        self.closing = False
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.sockets, self.threads = [], []
        self.start(self.accept)

    def start(self, work, *arguments):
        thread = threading.Thread(target=work, args=arguments, daemon=True)
        self.threads.append(thread)
        thread.start()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.closing = True
        try:  # wakes accept(), also where closing doesn't
            socket.create_connection(("127.0.0.1", self.port), 1).close()
        except OSError:
            pass
        self.listener.close()
        for one in self.sockets:
            try:
                one.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            one.close()
        for thread in self.threads:
            thread.join(5)
            assert not thread.is_alive(), "the server's thread goes on"

    def accept(self):
        while not self.closing:
            try:
                client, _ = self.listener.accept()
            except OSError:
                return
            if self.closing:
                client.close()
                return
            self.sockets.append(client)
            self.start(self.serve, client)

    def verbs(self):
        return {verb for verb, _ in self.commands}

    def place(self, here, text):
        """(the path as the client sees it, the file here), like FATX without regard to case."""
        parts = [] if text.startswith("/") else [p for p in here.split("/") if p]
        for part in text.split("/"):
            if part == "..":
                parts = parts[:-1]
            elif part and part != ".":
                parts.append(part)
        real = self.root
        for number, part in enumerate(parts):
            if number == 0:
                if part.endswith(":") != self.colon:
                    real = real / "no such drive"
                    continue
                part = part.rstrip(":")
            match = [p for p in real.iterdir() if p.name.lower() == part.lower()] if real.is_dir() else []
            real = match[0] if match else real / part
        return "/" + "/".join(parts), real

    def rows(self, folder):
        for path in sorted(folder.iterdir()):
            size = path.stat().st_size if path.is_file() else 0
            if self.listing == "unix":
                yield f"{'-' if path.is_file() else 'd'}rwxrwxrwx   1 xbox xbox {size:12} Jan  1 12:34 {path.name}"
            else:
                yield f"01-01-26  12:34PM  {size if path.is_file() else '<DIR>':>20} {path.name}"

    def serve(self, client):
        try:
            self.talk(client)
        except (OSError, ValueError):
            pass
        finally:
            client.close()

    def talk(self, client):
        reader = client.makefile("r", encoding="latin-1", newline="\r\n")

        def answer(text):
            client.sendall((text + "\r\n").encode("latin-1"))

        answer("220 small")
        here, name, inside, data = "/", "", False, None
        for row in reader:
            verb, _, rest = row.rstrip("\r\n").partition(" ")
            verb = verb.upper()
            self.commands.append((verb, "***" if verb == "PASS" else rest))
            if verb == "USER":
                name = rest
                answer("331 password")
            elif verb == "PASS":
                inside = (name, rest) == (self.user, self.password)
                answer("230 in" if inside else "530 no")
            elif verb == "QUIT":
                answer("221 bye")
                return
            elif not inside:
                answer("530 log in first")
            elif verb == "TYPE":
                answer("200 ok")
            elif verb in ("PASV", "EPSV"):
                if data:
                    data.close()
                data = socket.create_server(("127.0.0.1", 0))
                data.settimeout(5)
                port = data.getsockname()[1]
                answer(f"227 ok (127,0,0,1,{port >> 8},{port & 255})" if verb == "PASV" else f"229 ok (|||{port}|)")
            elif verb == "CWD":
                seen, real = self.place(here, rest)
                here = seen if real.is_dir() else here
                answer("250 ok" if real.is_dir() else "550 no such folder")
            elif verb == "MKD":
                seen, real = self.place(here, rest)
                try:
                    real.mkdir()
                    answer(f'257 "{seen}"')
                except OSError:
                    answer("550 can't")
            elif verb == "SIZE":
                real = self.place(here, rest)[1]
                answer("502 not here" if not self.size else f"213 {real.stat().st_size}" if real.is_file() else "550 no such file")
            elif verb in ("LIST", "RETR", "STOR"):
                seen, real = self.place(here, rest)
                if verb == "RETR" and not real.is_file() or verb == "STOR" and not real.parent.is_dir():
                    answer("550 no such file")
                    continue
                answer("150 here it comes")
                wire = data.accept()[0]
                data.close()
                data = None
                drop = self.drop_after.pop(0) if verb != "LIST" and self.drop_after else None
                if verb == "STOR":
                    got = b""
                    while block := wire.recv(65536):
                        got += block
                        if drop is not None and len(got) >= drop:
                            break
                    if self.short:
                        got = got[:self.short.pop(0)]
                    real.write_bytes(got if drop is None else got[:drop])
                else:
                    whole = real.read_bytes() if verb == "RETR" else "".join(r + "\r\n" for r in self.rows(real if rest else self.place(here, ".")[1])).encode("latin-1")
                    wire.sendall(whole if drop is None else whole[:drop])
                wire.close()
                if drop is not None:
                    return
                answer("226 done")
            else:
                answer("502 not here")
