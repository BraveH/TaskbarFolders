# A stand-in for github.com and api.github.com, for testing the settings window's updates on this computer.
#
#   python -I tests\fake-github.py <port> <tag> <folder>
#
# Point the settings window at it with TBF_UPDATE_API=http://127.0.0.1:<port>/<mode> and
# TBF_UPDATE_WEB=http://127.0.0.1:<port>/<mode>; the first part of the path chooses how it answers:
#   ok          the latest release is <tag>, with GitHub's sha256 digest of each file in <folder>
#   nodigest    the same without digests: the checksum comes from SHA256SUMS.txt
#   badsum      a digest that does not match the installer
#   nosums      no digests, and no SHA256SUMS.txt
#   limited     the API is over its limit (403): the tag comes from where the web page sends one
#   missing     the release has no installer
# A release file is sent on to /files/<name> first, as github.com sends it on to its file host.
import hashlib
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT, TAG, FOLDER = int(sys.argv[1]), sys.argv[2], sys.argv[3]
REPO = "BraveH/TaskbarFolders"


def files():
    return {name: os.path.join(FOLDER, name) for name in os.listdir(FOLDER) if os.path.isfile(os.path.join(FOLDER, name))}


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        sys.stderr.write("%s %s\n" % (self.command, self.path))

    def send(self, code, body=b"", kind="application/json", headers=()):
        self.send_response(code)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        parts = self.path.split("?")[0].strip("/").split("/")
        if parts[:1] == ["files"] and len(parts) == 2:
            path = files().get(parts[1])
            if not path:
                return self.send(404, b"not found", "text/plain")
            with open(path, "rb") as f:
                return self.send(200, f.read(), "application/octet-stream")
        if not parts or parts[0] not in ("ok", "nodigest", "badsum", "nosums", "limited", "missing"):
            return self.send(404, b"no such mode", "text/plain")
        mode, rest = parts[0], "/".join(parts[1:])
        available = files()
        if mode == "missing":
            available = {n: p for n, p in available.items() if not n.endswith(".msi")}
        if mode == "nosums":
            available.pop("SHA256SUMS.txt", None)

        if rest == "repos/%s/releases/latest" % REPO:
            if mode == "limited":
                return self.send(403, b'{"message": "API rate limit exceeded"}')
            assets = []
            for name, path in sorted(available.items()):
                asset = {"name": name, "browser_download_url": "https://example.invalid/never-used/" + name}
                if mode in ("ok", "badsum", "missing"):
                    digest = sha256(path)
                    if mode == "badsum" and name.endswith(".msi"):
                        digest = "0" * 64
                    asset["digest"] = "sha256:" + digest
                assets.append(asset)
            etag = '"%s-%s"' % (mode, TAG)
            if self.headers.get("If-None-Match") == etag:  # as GitHub does: nothing changed, nothing sent
                return self.send(304, b"", headers=[("ETag", etag)])
            body = json.dumps({"tag_name": TAG, "assets": assets}).encode()
            return self.send(200, body, headers=[("ETag", etag)])
        if rest == "%s/releases/latest" % REPO:
            return self.send(302, b"", "text/plain", [("Location", "https://github.com/%s/releases/tag/%s" % (REPO, TAG))])
        prefix = "%s/releases/download/%s/" % (REPO, TAG)
        if rest.startswith(prefix):
            name = rest[len(prefix):]
            if name not in available:
                return self.send(404, b"not found", "text/plain")
            return self.send(302, b"", "text/plain", [("Location", "/files/" + name)])
        return self.send(404, b"not found", "text/plain")


ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
