"""Benchmark a disposable Evently C instance over TCP and HTTP on loopback."""

import argparse
import asyncio
import json
import math
import subprocess
import sys
import tempfile
import time
from collections import Counter
from contextlib import suppress
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
PUBLIC_EVENTS = b'{"action":"public-events","payload":{}}'


async def http_read(port):
    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    try:
        request = (
            "POST /api HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
            f"Content-Type: application/json\r\nContent-Length: {len(PUBLIC_EVENTS)}\r\n\r\n"
        )
        writer.write(request.encode("ascii") + PUBLIC_EVENTS)
        await writer.drain()
        header = (await reader.readuntil(b"\r\n\r\n")).decode("ascii")
        status, *fields = header.strip().split("\r\n")
        if status.split()[1] != "200":
            raise ValueError(status)
        size = next((int(field.split(":", 1)[1]) for field in fields
                     if field.lower().startswith("content-length:")), None)
        if size is None:
            raise ValueError("HTTP response has no Content-Length")
        response = json.loads(await reader.readexactly(size))
        if not response["ok"] or not response["data"]:
            raise ValueError("HTTP public-events returned no demo events")
    finally:
        writer.close()
        with suppress(OSError):
            await writer.wait_closed()


async def tcp_echo(reader, writer, identifier):
    request = {"id": identifier, "action": "echo", "payload": {"text": "Kiểm thử tải"}}
    writer.write(json.dumps(request, ensure_ascii=False).encode("utf-8") + b"\n")
    await writer.drain()
    line = await reader.readline()
    response = json.loads(line)
    if response != {"id": identifier, "ok": True, "data": request["payload"]} or not line.endswith(b"\n"):
        raise ValueError("Unexpected TCP response or missing newline")


async def run_client(index, tcp_port, http_port, deadline, timeout, http_every, samples, errors):
    writer = None
    try:
        reader, writer = await asyncio.wait_for(asyncio.open_connection("127.0.0.1", tcp_port), timeout)
        sequence = 0
        while time.perf_counter() < deadline:
            start = time.perf_counter()
            protocol = "tcp"
            try:
                if http_every and (index + sequence) % http_every == 0:
                    protocol = "http"
                    await asyncio.wait_for(http_read(http_port), timeout)
                else:
                    await asyncio.wait_for(tcp_echo(reader, writer, f"{index}:{sequence}"), timeout)
            except (OSError, ValueError, KeyError, asyncio.IncompleteReadError, asyncio.TimeoutError) as error:
                errors[f"{protocol}:{type(error).__name__}"] += 1
                # A timed-out TCP response could still arrive later on this stream.
                if protocol == "tcp":
                    return
            else:
                samples[protocol].append((time.perf_counter() - start) * 1000)
            sequence += 1
    except (OSError, asyncio.TimeoutError) as error:
        errors[f"connect:{type(error).__name__}"] += 1
    finally:
        if writer:
            writer.close()
            with suppress(OSError):
                await writer.wait_closed()


def latency(samples):
    ordered = sorted(samples)
    if not ordered:
        return {}
    return {f"p{p}_ms": round(ordered[math.ceil(p*len(ordered)/100)-1], 3) for p in (50, 95, 99)}


async def scenario(clients, tcp_port, http_port, duration, timeout, http_every):
    samples = {"tcp": [], "http": []}
    errors = Counter()
    start = time.perf_counter()
    await asyncio.gather(*(run_client(i, tcp_port, http_port, start + duration, timeout,
                                      http_every, samples, errors) for i in range(clients)))
    elapsed = time.perf_counter() - start
    all_samples = samples["tcp"] + samples["http"]
    return {
        "clients": clients,
        "elapsed_s": round(elapsed, 3),
        "ok": len(all_samples),
        "errors": sum(errors.values()),
        "errors_by_type": dict(errors),
        "requests_per_second": round(len(all_samples)/elapsed, 2),
        **latency(all_samples),
        "per_protocol": {name: {"ok": len(values), **latency(values)} for name, values in samples.items()},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", type=Path, default=ROOT / "server-c" / "build" / "evently-server")
    parser.add_argument("--clients", nargs="+", type=int, default=[10, 50, 100])
    parser.add_argument("--duration", type=float, default=10, help="Target duration in seconds per level")
    parser.add_argument("--timeout", type=float, default=5, help="Timeout in seconds for one request")
    parser.add_argument("--http-every", type=int, default=10, help="Send one HTTP request every N operations per client, 0 disables HTTP")
    parser.add_argument("--max-p95-ms", type=float, help="Optional end-to-end p95 threshold")
    args = parser.parse_args()
    if (not all(math.isfinite(value) and value > 0 for value in (*args.clients, args.duration, args.timeout))
            or args.http_every < 0):
        parser.error("client counts, duration and timeout must be positive, and HTTP frequency nonnegative")
    if args.max_p95_ms is not None and (not math.isfinite(args.max_p95_ms) or args.max_p95_ms <= 0):
        parser.error("the p95 threshold must be positive")

    with tempfile.TemporaryDirectory(prefix="evently-load-") as directory:
        db = Path(directory) / "evently.sqlite3"
        command = [str(args.server.resolve()), "--tcp-port", "0", "--http-port", "0",
                   "--db", str(db), "--public-dir", str(ROOT / "public")]
        with subprocess.Popen(command, stdout=subprocess.PIPE, text=True) as server:
            try:
                tcp = server.stdout.readline()
                http = server.stdout.readline()
                if not tcp.startswith("Evently C TCP:") or not http.startswith("Evently C web:"):
                    raise RuntimeError("Evently C did not start")
                if args.http_every:
                    subprocess.run([sys.executable, str(ROOT / "scripts" / "seed-c-demo.py"),
                                    "--db", str(db)], check=True, stdout=subprocess.DEVNULL)
                tcp_port = int(tcp.rsplit(":", 1)[1])
                http_port = int(http.rsplit(":", 1)[1])
                scenarios = []
                for clients in args.clients:
                    row = asyncio.run(scenario(clients, tcp_port, http_port,
                                               args.duration, args.timeout, args.http_every))
                    print(json.dumps(row, ensure_ascii=False), flush=True)
                    scenarios.append(row)
                passed = all(row["ok"] and not row["errors"]
                             and (not args.max_p95_ms or row["p95_ms"] <= args.max_p95_ms)
                             for row in scenarios)
                return 0 if passed else 1
            finally:
                if server.poll() is None:
                    server.terminate()
                try:
                    server.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait()


if __name__ == "__main__":
    raise SystemExit(main())
