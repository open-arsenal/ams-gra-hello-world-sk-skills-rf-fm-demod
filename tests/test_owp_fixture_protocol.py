#!/usr/bin/env python3
"""Validate the smoke OWP fixture protocol checks."""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import socket
import struct
import subprocess
import tempfile
import time
from pathlib import Path


WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def wait_for_file(path: Path, timeout_seconds: float = 5.0) -> None:
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        if path.exists() and path.stat().st_size > 0:
            return
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for {path}")


def recv_exact(sock: socket.socket, count: int) -> bytes:
    chunks = bytearray()
    while len(chunks) < count:
        chunk = sock.recv(count - len(chunks))
        if not chunk:
            raise AssertionError("connection closed while reading WebSocket frame")
        chunks.extend(chunk)
    return bytes(chunks)


def connect_websocket(port: int) -> socket.socket:
    sock = socket.create_connection(("127.0.0.1", port), timeout=3.0)
    key = base64.b64encode(os.urandom(16)).decode()
    request = (
        f"GET / HTTP/1.1\r\n"
        f"Host: 127.0.0.1:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "Sec-WebSocket-Protocol: owp\r\n"
        "\r\n"
    )
    sock.sendall(request.encode())
    response = b""
    while b"\r\n\r\n" not in response:
        response += sock.recv(4096)
    expected_accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()
    response_text = response.decode(errors="replace")
    assert "101 Switching Protocols" in response_text
    assert f"Sec-WebSocket-Accept: {expected_accept}" in response_text
    assert "Sec-WebSocket-Protocol: owp" in response_text
    return sock


def send_text(sock: socket.socket, text: str) -> None:
    payload = text.encode()
    mask = os.urandom(4)
    header = bytearray([0x81])
    if len(payload) < 126:
        header.append(0x80 | len(payload))
    elif len(payload) <= 65535:
        header.append(0x80 | 126)
        header.extend(struct.pack("!H", len(payload)))
    else:
        header.append(0x80 | 127)
        header.extend(struct.pack("!Q", len(payload)))
    masked = bytes(value ^ mask[index % 4] for index, value in enumerate(payload))
    sock.sendall(bytes(header) + mask + masked)


def recv_text(sock: socket.socket) -> str:
    first, second = recv_exact(sock, 2)
    opcode = first & 0x0F
    assert opcode == 0x1, f"expected text frame, got opcode {opcode}"
    masked = bool(second & 0x80)
    length = second & 0x7F
    if length == 126:
        length = struct.unpack("!H", recv_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", recv_exact(sock, 8))[0]
    mask = recv_exact(sock, 4) if masked else b""
    payload = recv_exact(sock, length)
    if masked:
        payload = bytes(value ^ mask[index % 4] for index, value in enumerate(payload))
    return payload.decode()


def init_frame(service_id: str = "rf-fm-demod-skill") -> str:
    payload = {
        "versions": ["1.0"],
        "schema": "002.5.0",
        "verbose": True,
        "service_id": service_id,
    }
    return "INIT " + json.dumps(payload, separators=(",", ":"))


def test_invalid_init_rejected(port: int) -> None:
    with connect_websocket(port) as sock:
        send_text(sock, init_frame(service_id="wrong-service"))
        assert recv_text(sock).startswith("-ERR unexpected INIT payload")


def test_smoke_contract_enforced(port: int) -> None:
    with connect_websocket(port) as sock:
        send_text(sock, init_frame())
        assert recv_text(sock) == "+OK"
        assert recv_text(sock).startswith("INFO ")

        send_text(sock, "SUB pos1 WrongReport mission.position-report")
        assert recv_text(sock).startswith("-ERR unexpected SUB frame")

        send_text(sock, "SUB pos1 PositionReport mission.position-report")
        assert recv_text(sock) == "+OK"
        assert recv_text(sock).startswith("MSG pos1 ")

        send_text(sock, 'PUB mission.signal-report {"ServiceStatus":{}}')
        assert recv_text(sock).startswith("-ERR unexpected PUB topic or payload root")

        send_text(sock, 'PUB mission.service-status {"ServiceStatus":{}}')
        assert recv_text(sock) == "+OK"

        send_text(sock, 'PUB mission.signal-report {"SignalReport":{}}')
        assert recv_text(sock) == "+OK"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--fixture", required=True)
    args = parser.parse_args()

    port = free_port()
    with tempfile.TemporaryDirectory() as temp_dir:
        temp_path = Path(temp_dir)
        ready_path = temp_path / "ready"
        capture_path = temp_path / "owp.jsonl"
        process = subprocess.Popen(
            [
                args.fixture,
                "--listen",
                f"127.0.0.1:{port}",
                "--capture",
                str(capture_path),
                "--ready-file",
                str(ready_path),
            ],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            wait_for_file(ready_path)
            test_invalid_init_rejected(port)
            test_smoke_contract_enforced(port)
        finally:
            process.terminate()
            try:
                process.wait(timeout=5.0)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5.0)

        return 0


if __name__ == "__main__":
    raise SystemExit(main())
