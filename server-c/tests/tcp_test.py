"""Exercise framing and lifecycle through the actual TCP listener."""

import json
import http.client
import select
import sqlite3
import socket
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from datetime import datetime, timedelta, timezone
from pathlib import Path

SERVER, CLI = sys.argv[1:]


def request(identifier, **payload):
    return json.dumps(
        {"id": identifier, "action": "echo", "payload": payload},
        ensure_ascii=False,
    ).encode("utf-8")


def read(stream):
    line = stream.readline()
    assert line.endswith(b"\n"), line
    return json.loads(line)


def reply(identifier, **payload):
    return {"id": identifier, "ok": True, "data": payload}


def open_connection(port):
    return socket.create_connection(("127.0.0.1", port), timeout=5)


def check_connection(port, identifier):
    with open_connection(port) as conn, conn.makefile("rb") as stream:
        conn.sendall(request(identifier) + b"\n")
        assert read(stream) == reply(identifier)


def run(port):
    with open_connection(port) as conn, conn.makefile("rb") as stream:
        for byte in request(0, text="Đi bộ ở Hà Nội") + b"\r\n":
            conn.sendall(bytes([byte]))
        assert read(stream) == reply(0, text="Đi bộ ở Hà Nội")

        conn.sendall(b"\r\n" + request(1) + b"\n{bad\n" + request(2) + b"\n")
        assert read(stream) == reply(1)
        assert read(stream)["id"] is None
        assert read(stream) == reply(2)

        prefix, suffix = request(3, text="").split(b'""')
        text = "/" * (64 * 1024 - len(prefix) - len(suffix) - 2)
        exact_limit = prefix + b'"' + text.encode() + b'"' + suffix
        conn.sendall(exact_limit + b"\r\n" + request(4) + b"\n")
        conn.shutdown(socket.SHUT_WR)
        assert read(stream) == reply(3, text=text)
        assert read(stream) == reply(4)
        assert stream.read() == b""

    with open_connection(port) as conn, conn.makefile("rb") as stream:
        conn.sendall(b" " * (64 * 1024 + 1))
        assert read(stream)["ok"] is False
        assert stream.read() == b""

    with open_connection(port) as conn, conn.makefile("rb") as stream:
        conn.sendall(request(5))
        conn.shutdown(socket.SHUT_WR)
        assert read(stream)["ok"] is False
        assert stream.read() == b""

    with open_connection(port) as conn, conn.makefile("rb") as stream:
        conn.sendall(b" \t" + request(8) + b"\n")
        assert read(stream) == reply(8)
        conn.sendall(b" " * (64 * 1024 + 1) + b"\n")
        assert read(stream)["ok"] is False

    # A client that disconnects during output must not affect other clients.
    with open_connection(port) as conn:
        conn.sendall(exact_limit + b"\n")

    # A client that retains large responses must not stall other connections.
    with open_connection(port) as slow, ThreadPoolExecutor(max_workers=16) as pool:
        slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        slow.sendall((exact_limit + b"\n") * 12)
        list(pool.map(lambda identifier: check_connection(port, identifier), range(32)))

    cli = subprocess.run(
        [CLI, str(port)], input=b"\n" + request(6) + b"\n" + request(7),
        capture_output=True, check=True, timeout=5,
    )
    assert [json.loads(line) for line in cli.stdout.splitlines()] == [reply(6), reply(7)]


def check_startup_errors(path, tcp_port):
    def fails(command, diagnostic, **kwargs):
        process = subprocess.run(command, capture_output=True, timeout=5, **kwargs)
        assert process.returncode != 0 and diagnostic in process.stderr, process.stderr

    fails([CLI, "-1"], b"Usage:")
    fails([SERVER, "--tcp-port", "invalid"], b"Usage:")
    fails([SERVER, "--tcp-port", str(tcp_port)], b"TCP listener")
    fails([SERVER, "--tcp-port", "0", "--http-port", "0", "--db", str(path / "missing" / "db")],
          b"Could not initialize")
    fails([SERVER, "--tcp-port", "0", "--http-port", "0", "--db", str(path),
           "--public-dir", str(path / "missing")], b"Could not start Evently HTTP")
    with socket.socket() as unserved:
        unserved.bind(("127.0.0.1", 0))
        unserved_port = unserved.getsockname()[1]
    fails([CLI, str(unserved_port)], b"connect:")
    with socket.socket() as unused:
        unused.bind(("127.0.0.1", 0))
        unused.listen()
        unused.settimeout(5)
        with subprocess.Popen([CLI, str(unused.getsockname()[1])], stdin=subprocess.PIPE,
                              stderr=subprocess.PIPE) as client:
            client.stdin.write(b"{}\n")
            client.stdin.flush()
            conn, _ = unused.accept()
            with conn:
                conn.settimeout(5)
                assert conn.recv(128)
                conn.sendall(b'{"ok":true')
            _, stderr = client.communicate(timeout=5)
            assert client.returncode != 0 and b"TCP connection closed" in stderr


@contextmanager
def start_server(path, *options):
    with subprocess.Popen(
        [SERVER, "--tcp-port", "0", "--http-port", "0", "--db", str(path),
         "--public-dir", str(Path(__file__).resolve().parents[2] / "public"), *options],
        stdout=subprocess.PIPE, text=True,
    ) as server:
        try:
            assert server.stdout is not None
            ready = server.stdout.readline().strip()
            assert ready.startswith("Evently C TCP: 127.0.0.1:"), ready
            web = server.stdout.readline().strip()
            assert web.startswith("Evently C web: http://127.0.0.1:"), web
            yield int(ready.rsplit(":", 1)[1]), int(web.rsplit(":", 1)[1])
        finally:
            if server.poll() is None:
                server.terminate()
            assert server.wait(timeout=5) == 0


def call(port, action, payload=None, token=None):
    message = {"id": action, "action": action, "payload": payload or {}, "token": token}
    with open_connection(port) as conn, conn.makefile("rb") as stream:
        conn.sendall(json.dumps(message, ensure_ascii=False).encode("utf-8") + b"\n")
        response = read(stream)
    assert response["id"] == action, response
    return response


def check_account_flows(port, path):
    credentials = {"email": "LE@example.test", "password": "Mật khẩu hợp lệ!"}
    registration = {"name": "  Lê Hà  ", **credentials}
    assert call(port, "me")["ok"] is False
    assert call(port, "register", {**registration, "password": "short"})["ok"] is False
    with ThreadPoolExecutor(max_workers=2) as pool:
        results = list(pool.map(lambda _: call(port, "register", registration), range(2)))
    assert sum(response["ok"] for response in results) == 1, results
    created = next(response["data"] for response in results if response["ok"])
    token = created["token"]
    user = created["user"]
    assert user == {"id": user["id"], "name": "Lê Hà", "email": "le@example.test"}
    assert len(token) == 64
    assert call(port, "me", token=token)["data"] == {**user, "bio": ""}

    assert call(port, "profile-update", {"name": " "}, token)["ok"] is False
    assert call(port, "profile-update", {"name": "Lê Hà", "bio": "ớ" * 201}, token)["ok"] is False
    updated = call(port, "profile-update", {"name": " Hà Lê ", "bio": " Xin chào "}, token)
    assert updated["data"] == {**user, "name": "Hà Lê", "bio": "Xin chào"}
    assert call(port, "login", {**credentials, "password": "wrong"})["ok"] is False
    second = call(port, "login", credentials)["data"]["token"]
    assert second != token
    assert call(port, "logout", token=token)["data"] == {"ok": True}
    assert call(port, "me", token=token)["ok"] is False
    assert call(port, "me", token=second)["data"]["name"] == "Hà Lê"

    with sqlite3.connect(path) as db:
        assert db.execute("SELECT count(*) FROM users").fetchone() == (1,)
        assert db.execute("SELECT typeof(token_digest), length(token_digest) FROM sessions").fetchall() == [
            ("blob", 32),
        ]
        db.execute("UPDATE sessions SET expires_at=0")
        assert db.execute("SELECT action FROM activity_logs ORDER BY rowid").fetchall() == [
            ("account.register",), ("auth.login",), ("auth.logout",),
        ]
        # Hash generated by Node's scryptSync with the literal salt string and key length 64.
        db.execute(
            "INSERT INTO users(id,name,email,salt,password_hash) VALUES(?,?,?,?,?)",
            (
                "legacy-user", "Legacy User", "legacy@example.test",
                "0123456789abcdef0123456789abcdef",
                "dea9197e21e94864cf5999b077f0584ed58c70d9ff9ffd8344972c843cbf0543e0b"
                "a49ac9441a8eb615ae39280102f06c783ccf885cac01fa71e09a4ff47e89e",
            ),
        )
    assert call(port, "me", token=second)["ok"] is False
    legacy = call(port, "login", {"email": "legacy@example.test", "password": "fixture-password"})
    assert legacy["data"]["user"]["id"] == "legacy-user"
    return call(port, "login", credentials)["data"]["token"], updated["data"]


def check_event_flows(port, path, owner):
    visitor = call(port, "register", {
        "name": "Khách", "email": "guest@example.test", "password": "disposable-password",
    })["data"]["token"]
    fields = {
        "title": " Cà phê cuối tuần ", "description": " Hẹn gặp nhé ",
        "location": " Hà Nội ",
        "startsAt": (datetime.now(timezone.utc) + timedelta(days=7))
        .isoformat(timespec="milliseconds").replace("+00:00", "Z"),
        "visibility": "public", "category": "social", "area": " Tây Hồ ",
    }
    assert call(port, "event-create", fields)["ok"] is False
    assert call(port, "events")["ok"] is False
    assert call(port, "event-create", {**fields, "startsAt": "2031-02-29T08:00:00Z"}, owner)["ok"] is False
    assert call(port, "events", token=owner)["data"] == []
    public = call(port, "event-create", fields, owner)["data"]
    private = call(port, "event-create", {
        **fields, "title": "Sự kiện riêng tư", "visibility": "private",
    }, owner)["data"]
    assert public["attendees"] == [public["owner"]]
    assert public["joined"] is True
    assert public["description"] == "Hẹn gặp nhé"
    assert public["title"] == "Cà phê cuối tuần"

    guests = call(port, "public-events")["data"]
    assert len(guests) == 1
    assert guests[0] == {
        "id": public["id"], "title": "Cà phê cuối tuần", "description": "Hẹn gặp nhé",
        "location": "Hà Nội", "startsAt": fields["startsAt"], "visibility": "public",
        "category": "social", "area": "Tây Hồ", "ownerName": "Hà Lê", "attendeeCount": 1,
    }
    assert [event["id"] for event in call(port, "events", token=visitor)["data"]] == [public["id"]]
    assert {event["id"] for event in call(port, "events", token=owner)["data"]} == {
        public["id"], private["id"],
    }
    assert call(port, "join-request", {"eventId": private["id"]}, visitor)["ok"] is False
    assert call(port, "join-request", {"eventId": public["id"]}, owner)["ok"] is False
    assert call(port, "join-request", {"eventId": public["id"]})["ok"] is False
    with ThreadPoolExecutor(max_workers=2) as pool:
        submissions = list(pool.map(
            lambda _: call(port, "join-request", {"eventId": public["id"]}, visitor), range(2),
        ))
    assert sum(response["ok"] for response in submissions) == 1
    assert call(port, "join-requests", token=visitor)["data"] == []
    pending = call(port, "join-requests", token=owner)["data"]
    assert len(pending) == 1
    assert pending[0]["event"]["id"] == public["id"]
    assert pending[0]["user"]["email"] == "guest@example.test"
    decision = {"requestId": pending[0]["id"], "accept": False}
    assert call(port, "join-respond", decision, visitor)["ok"] is False
    assert call(port, "join-respond", decision, owner)["ok"] is True
    assert call(port, "events", token=visitor)["data"][0]["request"] == "declined"
    assert call(port, "join-request", {"eventId": public["id"]}, visitor)["ok"] is True
    pending = call(port, "join-requests", token=owner)["data"]
    decision = {"requestId": pending[0]["id"], "accept": True}
    with ThreadPoolExecutor(max_workers=2) as pool:
        approvals = list(pool.map(lambda _: call(port, "join-respond", decision, owner), range(2)))
    assert sum(response["ok"] for response in approvals) == 1
    assert call(port, "join-requests", token=owner)["data"] == []
    joined = call(port, "events", token=visitor)["data"][0]
    assert joined["joined"] and joined["request"] == "accepted"
    assert call(port, "public-events")["data"][0]["attendeeCount"] == 2
    past = call(port, "event-create", {**fields, "startsAt": "2000-01-01T00:00:00Z"}, owner)["data"]
    assert call(port, "join-request", {"eventId": past["id"]}, visitor)["ok"] is False
    assert call(port, "event-delete", {"id": past["id"]}, owner)["ok"] is True

    edits = {key: value for key, value in fields.items() if key not in ("category", "area")}
    edits.update(id=public["id"], title="Hẹn cà phê")
    assert call(port, "event-update", edits, visitor)["ok"] is False
    updated = call(port, "event-update", edits, owner)["data"]
    assert (updated["title"], updated["category"], updated["area"]) == (
        "Hẹn cà phê", "social", "Tây Hồ",
    )
    assert call(port, "event-delete", {"id": public["id"]}, visitor)["ok"] is False
    assert call(port, "event-delete", {"id": public["id"]}, owner)["data"] == {"ok": True}
    assert call(port, "public-events")["data"] == []
    with sqlite3.connect(path) as db:
        assert db.execute("SELECT event_id FROM event_attendees").fetchall() == [(private["id"],)]
        assert db.execute("SELECT count(*) FROM join_requests").fetchone() == (0,)
    return private["id"]


def check_social_flows(port, owner, profile, private_event):
    def register(name):
        return call(port, "register", {
            "name": name, "email": f"{name}@example.test", "password": "disposable-password",
        })["data"]

    friend, outsider = register("friend"), register("outsider")
    friend_token, friend_id = friend["token"], friend["user"]["id"]
    outsider_token, outsider_id = outsider["token"], outsider["user"]["id"]
    assert call(port, "users")["ok"] is False
    assert call(port, "friend-request", {"userId": profile["id"]}, owner)["ok"] is False
    assert call(port, "friend-request", {"userId": outsider_id}, owner)["ok"] is True
    [declined_request] = call(port, "friend-requests", token=outsider_token)["data"]
    assert call(port, "friend-respond", {
        "requestId": declined_request["id"], "accept": False,
    }, outsider_token)["ok"] is True
    assert call(port, "friends", token=outsider_token)["data"] == []

    def connect(peer, peer_id):
        direction = [(owner, peer_id), (peer, profile["id"])]
        with ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(
                lambda item: call(port, "friend-request", {"userId": item[1]}, item[0]), direction,
            ))
        assert sum(response["ok"] for response in results) == 1
        sender, recipient = (owner, peer) if results[0]["ok"] else (peer, owner)
        incoming = call(port, "friend-requests", token=recipient)["data"]
        assert len(incoming) == 1 and incoming[0]["user"]["id"] == incoming[0]["from"]
        assert call(port, "inbox", token=recipient)["data"]["friendRequests"] == 1
        payload = {"requestId": incoming[0]["id"], "accept": True}
        assert call(port, "friend-respond", payload, sender)["ok"] is False
        assert call(port, "friend-respond", payload, recipient)["ok"] is True
        assert call(port, "friend-respond", payload, recipient)["ok"] is False
        assert call(port, "inbox", token=recipient)["data"]["friendRequests"] == 0
        assert any(user["id"] == peer_id and user["friendship"] == "friends"
                   for user in call(port, "users", token=owner)["data"])

    def can_view(token):
        return any(event["id"] == private_event
                   for event in call(port, "events", token=token)["data"])

    def send_invite(user_id, token=owner):
        return call(port, "invite", {"eventId": private_event, "userId": user_id}, token)

    connect(friend_token, friend_id)
    assert not can_view(friend_token)
    assert not can_view(outsider_token)
    assert send_invite(outsider_id)["ok"] is False
    assert send_invite(friend_id, outsider_token)["ok"] is False
    assert send_invite(friend_id)["ok"] is True
    assert send_invite(friend_id)["ok"] is False
    assert can_view(friend_token) and not can_view(outsider_token)
    [invitation] = call(port, "inbox", token=friend_token)["data"]["invitations"]
    assert invitation["from"]["id"] == profile["id"]
    assert invitation["event"]["id"] == private_event
    response = {"invitationId": invitation["id"], "accept": True}
    assert call(port, "invitation-respond", response, outsider_token)["ok"] is False
    with ThreadPoolExecutor(max_workers=2) as pool:
        answers = list(pool.map(
            lambda _: call(port, "invitation-respond", response, friend_token), range(2),
        ))
    assert sum(answer["ok"] for answer in answers) == 1
    assert call(port, "inbox", token=friend_token)["data"]["invitations"] == []
    accepted = next(event for event in call(port, "events", token=friend_token)["data"]
                    if event["id"] == private_event)
    assert accepted["joined"] and accepted["invitation"] == "accepted"
    assert accepted["attendeeCount"] == 2

    connect(outsider_token, outsider_id)
    assert send_invite(outsider_id)["ok"] is True
    [invite_to_decline] = call(port, "inbox", token=outsider_token)["data"]["invitations"]
    assert call(port, "invitation-respond", {
        "invitationId": invite_to_decline["id"], "accept": False,
    }, outsider_token)["ok"] is True
    assert not can_view(outsider_token)
    assert call(port, "friend-remove", {"userId": friend_id}, owner)["ok"] is True
    assert call(port, "friends", token=friend_token)["data"] == []
    assert can_view(friend_token)

    activity = call(port, "activity", token=owner)["data"]
    assert all(entry["actor"] == profile["id"] for entry in activity)
    assert activity[0]["action"] == "friend.remove" and activity[0]["detail"] == {"userId": friend_id}
    assert any(entry["action"] == "event.invite" and entry["detail"]["eventId"] == private_event
               for entry in activity)


def web_call(port, method, path, body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        conn.request(method, path, body=body, headers=headers or {})
        response = conn.getresponse()
        return response.status, dict(response.getheaders()), response.read()
    finally:
        conn.close()


def check_http_edges(port):
    assert web_call(port, "OPTIONS", "/api")[0] == 204
    assert web_call(port, "POST", "/")[0] == 405
    assert web_call(port, "GET", "/static-does-not-exist")[0] == 404
    assert web_call(port, "GET", "/assets")[0] == 404
    assert web_call(port, "GET", "/assets//meadow-loop.mp4")[0] == 404
    assert web_call(port, "GET", "/%61pp%2Ejs")[0] == 200
    assert web_call(port, "GET", "/%")[0] == 400
    assert web_call(port, "GET", "/%XX")[0] == 400
    assert web_call(port, "GET", "/%00")[0] == 400
    assert web_call(port, "POST", "/api", body=b'{"action":"unknown"}')[0] == 404
    assert web_call(port, "POST", "/api", body=b'{"action":"me"}',
                    headers={"Authorization": "Invalid"})[0] == 401

    movie = "/assets/meadow-loop.mp4"
    total = int(web_call(port, "HEAD", movie)[1]["Content-Length"])
    for value, start, end in (("bytes=-16", total-16, total-1),
                              (f"bytes={total-8}-", total-8, total-1),
                              (f"bytes={total-4}-{total+2}", total-4, total-1)):
        status, headers, body = web_call(port, "GET", movie, headers={"Range": value})
        assert status == 206 and headers["Content-Range"] == f"bytes {start}-{end}/{total}"
        assert len(body) == end-start+1
    for value in ("rows=0-1", "bytes=1", "bytes=9-1", "bytes=x-9", "bytes=999999999999999999999-"):
        assert web_call(port, "HEAD", movie, headers={"Range": value})[0] == 416, value

    def read_raw(request, status, short_write=False):
        with open_connection(port) as conn:
            conn.sendall(request)
            if short_write:
                conn.shutdown(socket.SHUT_WR)
            response = http.client.HTTPResponse(conn)
            response.begin()
            assert response.status == status, (status, response.status)
            response.read()

    prefix = b"POST /api HTTP/1.1\r\nHost: localhost\r\n"
    read_raw(prefix + b"Expect: 100-continue\r\nContent-Length: 2\r\n\r\n", 417)
    read_raw(prefix + b"Content-Length: 65537\r\n\r\n", 413)
    read_raw(prefix + b"Content-Length: 8\r\n\r\n{}", 400, short_write=True)
    read_raw(prefix + b"Authorization: Bearer a\r\nAuthorization: Bearer b\r\n\r\n", 400)
    read_raw(prefix + b"Authorization: " + b"a" * 161 + b"\r\n\r\n", 431)
    read_raw(prefix + b"X-Test: " + b"x" * 8192 + b"\r\n\r\n", 431)
    read_raw(prefix + (b"X-Test: " + b"x" * 6000 + b"\r\n") * 3 + b"\r\n", 431)


def check_shared_web(tcp_port, web_port):
    def api(action, payload=None, token=None):
        headers = {"Content-Type": "application/json"}
        if token:
            headers["Authorization"] = f"Bearer {token}"
        status, _, data = web_call(web_port, "POST", "/api",
                                   json.dumps({"action": action, "payload": payload or {}}), headers)
        return status, json.loads(data)

    status, headers, html = web_call(web_port, "GET", "/")
    assert status == 200 and "text/html" in headers["Content-Type"] and b"/app.js" in html
    assert web_call(web_port, "GET", "/app.js?dev=1")[0] == 200
    status, headers, data = web_call(web_port, "HEAD", "/assets/meadow-loop.mp4")
    assert status == 200 and headers["Content-Type"] == "video/mp4"
    assert int(headers["Content-Length"]) > 16 and data == b""
    status, headers, data = web_call(web_port, "GET", "/assets/meadow-loop.mp4",
                                     headers={"Range": "bytes=0-15"})
    assert status == 206 and len(data) == 16 and headers["Content-Range"].startswith("bytes 0-15/")
    assert web_call(web_port, "GET", "/assets/meadow-loop.mp4", headers={"Range": "bytes=-0"})[0] == 416
    assert web_call(web_port, "GET", "/api")[0] == 405
    assert api("me")[0] == 401

    details = {"name": "Web TCP Demo", "email": "webtcp@example.test", "password": "disposable-password"}
    status, registered = api("register", details)
    assert status == 200 and "id" not in registered
    token = registered["data"]["token"]
    assert call(tcp_port, "me", token=token)["data"]["name"] == details["name"]
    status, created = api("event-create", {
        "title": "Gửi từ web", "location": "Hà Nội",
        "startsAt": (datetime.now(timezone.utc) + timedelta(days=3)).isoformat(timespec="milliseconds")
        .replace("+00:00", "Z"),
    }, token)
    assert status == 200, created
    event = created["data"]
    listed = call(tcp_port, "public-events")["data"]
    assert any(item["id"] == event["id"] and item["title"] == "Gửi từ web" for item in listed)
    assert call(tcp_port, "event-update", {**event, "title": "Sửa qua TCP"}, token)["ok"]
    assert any(item["id"] == event["id"] and item["title"] == "Sửa qua TCP"
               for item in api("public-events")[1]["data"])
    visitor = call(tcp_port, "register", {
        "name": "TCP Visitor", "email": "tcpvisitor@example.test", "password": "disposable-password",
    })["data"]["token"]
    assert call(tcp_port, "join-request", {"eventId": event["id"]}, visitor)["ok"]
    [pending] = api("join-requests", token=token)[1]["data"]
    assert pending["eventId"] == event["id"]
    status, decided = api("join-respond", {"requestId": pending["id"], "accept": True}, token)
    assert status == 200 and decided["data"]["eventId"] == event["id"]
    assert set(decided["data"]["attendees"]) == {registered["data"]["user"]["id"],
                                               call(tcp_port, "me", token=visitor)["data"]["id"]}
    joined = next(item for item in call(tcp_port, "events", token=visitor)["data"]
                  if item["id"] == event["id"])
    assert joined["joined"] and joined["request"] == "accepted"
    assert call(tcp_port, "logout", token=token)["ok"]
    assert api("me", token=token)[0] == 401

    body = b'{"action":"public-events","payload":{}}'
    with open_connection(web_port) as conn:
        conn.sendall(b"POST /api HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                     + f"Content-Length: {len(body)}\r\n\r\n".encode())
        for byte in body:
            conn.sendall(bytes([byte]))
        response = http.client.HTTPResponse(conn)
        response.begin()
        assert response.status == 200 and json.loads(response.read())["ok"]
    return event["id"]


def check_admin(tcp_port, web_port, database):
    def api(action, payload=None, token=None):
        headers = {"Content-Type": "application/json"}
        if token:
            headers["Authorization"] = f"Bearer {token}"
        status, _, raw = web_call(web_port, "POST", "/api", json.dumps({
            "action": action, "payload": payload or {},
        }), headers)
        return status, json.loads(raw)

    admin = call(tcp_port, "register", {
        "name": "Test Admin", "email": "admin@example.test", "password": "disposable-password",
    })["data"]
    token = admin["token"]
    assert api("admin-summary")[0] == 401
    assert api("admin-summary", token=token)[0] == 403
    assert api("admin-reset-test", token=token)[0] == 403
    with sqlite3.connect(database) as db:
        db.execute("INSERT INTO admin_accounts(user_id) VALUES(?)", (admin["user"]["id"],))

    assert call(tcp_port, "me", token=token)["data"]["isAdmin"] is True
    status, summary = api("admin-summary", token=token)
    assert status == 200 and summary["data"]["users"] > 0 and "testAccount" not in summary["data"]
    assert api("admin-reset-test", token=token)[0] == 404
    payload = {"name": "Before reset", "email": "test@gmail.com", "password": "disposable-test-account"}
    target = call(tcp_port, "register", payload)["data"]
    target_token = target["token"]
    peers = {
        name: call(tcp_port, "register", {
            "name": name, "email": f"{name}@demo.evently.test", "password": "disposable-test-account",
        })["data"]
        for name in ("linh", "an", "mai", "vy", "ha", "tung")
    }
    assert api("admin-reset-test", token=target_token)[0] == 403
    event = call(tcp_port, "event-create", {
        "title": "Created during testing", "location": "Hà Nội", "startsAt": "2099-01-01T08:00:00Z",
    }, target_token)["data"]
    unrelated = call(tcp_port, "event-create", {
        "title": "An independent event", "location": "Hà Nội", "startsAt": "2099-01-01T08:00:00Z",
    }, peers["an"]["token"])["data"]
    assert call(tcp_port, "profile-update", {"name": "Changed", "bio": "before reset"}, target_token)["ok"]
    status, result = api("admin-reset-test", {"userId": admin["user"]["id"]}, token)
    assert status == 200 and result["data"]["revokedSessions"] == 1
    assert result["data"]["testAccount"] == {
        "email": "test@gmail.com", "name": "Minh An Kiểm Thử", "bio": "", "activeSessions": 0,
    }
    assert api("me", token=target_token)[0] == 401
    fresh = call(tcp_port, "login", payload)["data"]
    user_id = fresh["user"]["id"]
    assert user_id == target["user"]["id"]
    token_for_test = fresh["token"]

    def check_fixture():
        events = call(tcp_port, "events", token=token_for_test)["data"]
        owned = {item["title"]: item["id"] for item in events if item["owner"] == user_id}
        assert set(owned) == {
            "Rubric · Duyệt yêu cầu tham gia", "Rubric · Bữa tối riêng", "Rubric · Sự kiện để sửa hoặc xóa",
        }
        assert event["id"] not in {item["id"] for item in events}
        assert unrelated["id"] in {item["id"] for item in events}
        friends = call(tcp_port, "friends", token=token_for_test)["data"]
        assert {item["id"] for item in friends} == {peers[name]["user"]["id"] for name in ("linh", "an", "mai")}
        incoming = call(tcp_port, "friend-requests", token=token_for_test)["data"]
        assert len(incoming) == 2
        assert len(call(tcp_port, "friend-requests", token=peers["tung"]["token"])["data"]) == 1
        pending = call(tcp_port, "join-requests", token=token_for_test)["data"]
        assert len(pending) == 2 and all(item["eventId"] == owned["Rubric · Duyệt yêu cầu tham gia"] for item in pending)
        with sqlite3.connect(database) as db:
            assert db.execute("SELECT status FROM invitations WHERE user_id=?", (user_id,)).fetchall() == [("pending",)]
            assert {row[0] for row in db.execute("SELECT status FROM join_requests WHERE user_id=?", (user_id,))} == {
                "pending", "accepted", "declined",
            }
        return owned, incoming, pending

    owned, incoming, pending = check_fixture()
    assert call(tcp_port, "event-delete", {"id": owned["Rubric · Sự kiện để sửa hoặc xóa"]}, token_for_test)["ok"]
    assert call(tcp_port, "friend-respond", {"requestId": incoming[0]["id"], "accept": True}, token_for_test)["ok"]
    assert call(tcp_port, "join-respond", {"requestId": pending[0]["id"], "accept": True}, token_for_test)["ok"]
    [invitation] = call(tcp_port, "inbox", token=token_for_test)["data"]["invitations"]
    assert call(tcp_port, "invitation-respond", {"invitationId": invitation["id"], "accept": True}, token_for_test)["ok"]
    assert api("admin-reset-test", token=token)[0] == 200
    token_for_test = call(tcp_port, "login", payload)["data"]["token"]
    assert check_fixture()[0] == owned
    assert any(item["action"] == "admin.reset-test" for item in call(tcp_port, "activity", token=token)["data"])


def check_web_watch(tcp_port, web_port):
    with subprocess.Popen([CLI, str(tcp_port), "--watch"], stdout=subprocess.PIPE, bufsize=0) as watch:
        def trace_line():
            assert select.select([watch.stdout], [], [], 5)[0], "watch output timed out"
            return watch.stdout.readline().decode("utf-8")

        try:
            assert "Đang xem" in trace_line()
            with open_connection(tcp_port) as conn, conn.makefile("rb") as raw:
                conn.sendall(b'{"action":"watch-web"}\n')
                assert read(raw) == {"type": "watch-ready"}
                assert web_call(web_port, "GET", "/")[0] == 200
                assert not select.select([watch.stdout, raw], [], [], .15)[0]
                status, _, body = web_call(web_port, "POST", "/api", json.dumps({
                    "action": "login", "payload": {"email": "demo@example.test", "password": "never-in-trace"},
                }), {"Authorization": "Bearer never-in-trace"})
                assert status == 401 and not json.loads(body)["ok"]
                request, response = trace_line(), trace_line()
                assert "CLIENT → SERVER" in request and '"action":"login"' in request
                assert "SERVER → CLIENT" in response and '"status":401' in response
                assert "never-in-trace" not in request + response and trace_line() == "\n"
                exchange = read(raw)
                assert exchange["request"] == {"method": "POST", "path": "/api", "action": "login"}
                assert exchange["response"] == {"status": 401, "ok": False, "sent": True}
                assert web_call(web_port, "POST", "/api", '{"action":"public-events"}')[0] == 200
                assert read(raw)["request"]["action"] == "public-events"
                assert '"action":"public-events"' in trace_line()
                assert '"status":200' in trace_line()
                assert trace_line() == "\n"
                for body in ('{"action":"never-in-trace"}', '{"action":null}', '{'):
                    status, _, _ = web_call(web_port, "POST", "/api", body)
                    exchange = read(raw)
                    assert exchange["request"]["action"] == "unknown"
                    assert exchange["response"]["status"] == status
                    assert '"action":"unknown"' in trace_line()
                    assert f'"status":{status}' in trace_line()
                    assert trace_line() == "\n"
        finally:
            watch.terminate()
            watch.wait(timeout=5)


def check_exchange_log(tcp_port, web_port, database):
    credentials = {"name": "Trace Demo", "email": "trace@example.test", "password": "only-in-request"}
    status, _, body = web_call(web_port, "POST", "/api", json.dumps({
        "action": "register", "payload": credentials,
    }))
    assert status == 200
    data = json.loads(body)["data"]
    token, actor = data["token"], data["user"]["id"]
    with open_connection(tcp_port) as conn, conn.makefile("rb") as replies:
        client_port = conn.getsockname()[1]
        for message in (
            {"id": 1, "action": "me", "token": token},
            {"id": "only-in-request", "action": "echo", "payload": {"text": "only-in-request"}},
            {"id": 3, "action": "logout", "token": token},
        ):
            conn.sendall(json.dumps(message).encode() + b"\n")
            assert read(replies)["ok"]

    status, _, _ = web_call(web_port, "POST", "/api", '{"action":"me"}',
                            {"Authorization": f"Bearer {token}"})
    assert status == 401
    status, _, body = web_call(web_port, "POST", "/api", '{"action":"public-events"}')
    assert status == 200
    event_count = len(json.loads(body)["data"])

    with sqlite3.connect(database) as db:
        db.row_factory = sqlite3.Row
        for _ in range(100):
            rows = [dict(row) for row in db.execute("SELECT * FROM client_exchanges ORDER BY id")]
            if any(row["action"] == "public-events" and row["response_items"] == event_count
                   for row in rows):
                break
            time.sleep(.02)
        else:
            raise AssertionError("HTTP response did not reach exchange log")

    http = [row for row in rows if row["protocol"] == "HTTP"]
    registered = next(row for row in http if row["action"] == "register")
    assert registered["actor_id"] == actor and registered["ok"] == 1
    assert registered["http_status"] == 200 and registered["response_stage"] == "sent"
    lost = next(row for row in http if row["action"] == "me")
    assert lost["http_status"] == 401 and lost["ok"] == 0 and lost["actor_id"] is None

    tcp = [row for row in rows if row["protocol"] == "TCP" and row["client_port"] == client_port]
    assert [row["request_number"] for row in tcp] == [1, 2, 3]
    assert [row["action"] for row in tcp] == ["me", "echo", "logout"]
    assert [row["actor_id"] for row in tcp] == [actor, None, actor]
    assert len({row["connection_id"] for row in tcp}) == 1 and len(tcp[0]["connection_id"]) == 36
    assert all(row["http_status"] is None and row["response_stage"] == "prepared" for row in tcp)
    assert all(row["client_address"] == "127.0.0.1" and row["duration_ms"] >= 0 for row in rows)
    dump = json.dumps(rows)
    assert all(value not in dump for value in (credentials["password"], credentials["email"], token))


with tempfile.TemporaryDirectory(prefix="evently-c-") as directory:
    database = Path(directory) / "evently.sqlite3"
    with start_server(database) as (port, web):
        run(port)
        disabled = subprocess.run([CLI, str(port), "--watch"], capture_output=True, timeout=5)
        assert disabled.returncode != 0 and b"--trace-web" in disabled.stderr
        check_startup_errors(database, port)
        check_http_edges(web)
        session, profile = check_account_flows(port, database)
        private_event = check_event_flows(port, database, session)
        check_social_flows(port, session, profile, private_event)
        shared_event = check_shared_web(port, web)
    with sqlite3.connect(database) as db:
        assert db.execute("SELECT count(*) FROM client_exchanges").fetchone() == (0,)
    with start_server(database, "--trace-web", "--log-exchanges") as (port, web):
        check_exchange_log(port, web, database)
        check_web_watch(port, web)
        assert call(port, "me", token=session)["data"] == profile
        relogin = call(port, "login", {
            "email": profile["email"], "password": "Mật khẩu hợp lệ!",
        })["data"]
        assert call(port, "me", token=relogin["token"])["data"] == profile
        assert {event["id"] for event in call(port, "events", token=session)["data"]} == {
            private_event, shared_event,
        }
        check_admin(port, web, database)
    with sqlite3.connect(database) as db:
        assert db.execute("SELECT count(*) FROM client_exchanges").fetchone()[0] >= 6
