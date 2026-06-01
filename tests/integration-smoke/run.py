#!/usr/bin/env python3
"""Run the compose-backed Squall RF MEL smoke test."""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import time
import tomllib
from pathlib import Path
from typing import Mapping, Sequence
from urllib.error import URLError
from urllib.parse import urlparse
from urllib.request import urlopen


class SmokeError(RuntimeError):
    """Raised when a smoke test boundary check fails."""


class Runner:
    """Runs commands with captured output and categorized failures."""

    def __init__(self, cwd: Path, env: Mapping[str, str]) -> None:
        self.cwd = cwd
        self.env = dict(os.environ) | dict(env)

    def run(self, command: Sequence[str], *, capture_output: bool = True) -> subprocess.CompletedProcess[str]:
        completed = subprocess.run(
            list(command),
            cwd=self.cwd,
            env=self.env,
            text=True,
            capture_output=capture_output,
            check=False,
        )
        if completed.returncode != 0:
            raise SmokeError(
                f"command failed ({completed.returncode}): {' '.join(command)}\n"
                f"stdout:\n{completed.stdout}\nstderr:\n{completed.stderr}"
            )
        return completed


def env_value(name: str) -> str | None:
    """Return a non-empty environment value when one is present."""

    value = os.environ.get(name)
    if value is None:
        return None
    if value == "":
        raise SmokeError(f"environment variable must not be empty: {name}")
    return value


def env_int(name: str) -> int | None:
    """Return a positive integer environment value when one is present."""

    value = env_value(name)
    if value is None:
        return None
    try:
        parsed = int(value)
    except ValueError as error:
        raise SmokeError(f"environment variable must be an integer port: {name}") from error
    if parsed <= 0 or parsed > 65535:
        raise SmokeError(f"environment variable must be a TCP port in 1..65535: {name}")
    return parsed


def split_host_port(address: str, field_name: str) -> tuple[str, int]:
    """Split a host:port value from configuration."""

    host, separator, port_text = address.rpartition(":")
    if not host or not separator or not port_text:
        raise SmokeError(f"{field_name} must be host:port")
    try:
        port = int(port_text)
    except ValueError as error:
        raise SmokeError(f"{field_name} port must be an integer") from error
    if port <= 0 or port > 65535:
        raise SmokeError(f"{field_name} port must be in 1..65535")
    return host, port


def http_host(host: str) -> str:
    """Return a connectable host for a service bound to the given address."""

    return "127.0.0.1" if host in {"0.0.0.0", "::"} else host


def resolve_owp_listen(owp_uri: str) -> str:
    """Return the fixture listen address from the runtime OWP URI."""

    parsed = urlparse(owp_uri)
    if parsed.scheme != "ws" or not parsed.hostname or parsed.port is None:
        raise SmokeError("owp_uri must be ws://<host>:<port>[/path]")
    return f"{parsed.hostname}:{parsed.port}"


def owp_uri_with_port(owp_uri: str, port: int) -> str:
    """Return an OWP URI with the port replaced and other URI parts preserved."""

    parsed = urlparse(owp_uri)
    if parsed.scheme != "ws" or not parsed.hostname or parsed.port is None:
        raise SmokeError("owp_uri must be ws://<host>:<port>[/path]")
    netloc = f"{parsed.hostname}:{port}"
    return parsed._replace(netloc=netloc).geturl()


def smoke_settings(script_dir: Path) -> tuple[dict[str, str], str, str]:
    """Resolve environment-over-config settings without rewriting config files."""

    rf_config = tomllib.loads((script_dir / "config" / "rf-backend.toml").read_text())
    couloir_config = tomllib.loads((script_dir / "config" / "couloir.toml").read_text())
    runtime_config = json.loads((script_dir / "config" / "rf-fm-demod.json").read_text())

    rf_health_config = rf_config.get("health")
    if not isinstance(rf_health_config, dict):
        raise SmokeError("Squall RF config must contain a [health] table")
    rf_host = str(rf_health_config.get("address", ""))
    rf_config_port = int(rf_health_config.get("port", 0))
    if not rf_host or rf_config_port <= 0 or rf_config_port > 65535:
        raise SmokeError("Squall RF health config must include address and port")
    ctrl_host, couloir_config_port = split_host_port(str(couloir_config["tcp_addr"]), "tcp_addr")
    provider_config_source = json.loads((script_dir.parents[1] / "config" / "provider.json").read_text())
    _ctrl_host, runtime_ctrl_config_port = split_host_port(
        str(provider_config_source["control_address"]), "control_address"
    )

    rf_health_port = env_int("SQUALL_RF_HEALTH_PORT") or rf_config_port
    rf_metrics_port = env_int("SQUALL_RF_METRICS_PORT") or int(rf_config["metrics_port"])
    couloir_metrics_port = env_int("SQUALL_COULOIR_METRICS_PORT") or int(couloir_config["metrics_port"])
    couloir_grpc_port = env_int("SQUALL_COULOIR_GRPC_PORT") or couloir_config_port
    ctrl_addr = f"{_ctrl_host}:{couloir_grpc_port or runtime_ctrl_config_port}"
    owp_uri = env_value("RF_FM_SKILL_OWP_URI") or str(runtime_config["owp_uri"])
    if owp_port := env_int("RF_FM_SKILL_OWP_PORT"):
        owp_uri = owp_uri_with_port(owp_uri, owp_port)

    resolved_owp = urlparse(owp_uri)
    if resolved_owp.port is None:
        raise SmokeError("owp_uri must include a port")

    env = {
        "RF_FM_SKILL_OWP_FIXTURE_LISTEN": resolve_owp_listen(owp_uri),
        "RF_FM_SKILL_OWP_URI": owp_uri,
        "RF_FM_SKILL_OWP_PORT": str(resolved_owp.port),
        "SQUALL_RF_HEALTH_PORT": str(rf_health_port),
        "SQUALL_RF_METRICS_PORT": str(rf_metrics_port),
        "SQUALL_COULOIR_GRPC_PORT": str(couloir_grpc_port),
        "SQUALL_COULOIR_METRICS_PORT": str(couloir_metrics_port),
    }
    return (
        env,
        f"http://{http_host(rf_host)}:{rf_health_port}/health",
        f"http://{http_host(ctrl_host)}:{couloir_metrics_port}/ready",
        ctrl_addr,
    )


def detect_provider() -> tuple[tuple[str, ...], tuple[str, ...]]:
    """Return compose and container runtime commands."""

    if shutil.which("podman-compose") is not None and shutil.which("podman") is not None:
        return ("podman-compose",), ("podman",)
    if shutil.which("podman") is not None:
        probe = subprocess.run(["podman", "compose", "version"], text=True, capture_output=True, check=False)
        if probe.returncode == 0:
            return ("podman", "compose"), ("podman",)
    if shutil.which("docker") is not None:
        probe = subprocess.run(["docker", "compose", "version"], text=True, capture_output=True, check=False)
        if probe.returncode == 0:
            return ("docker", "compose"), ("docker",)
    raise SmokeError("compose provider unavailable: install podman-compose, podman compose, or docker compose")


def require_image(runtime: tuple[str, ...], image: str) -> None:
    """Fail if a required local container image is not staged."""

    if runtime[0] == "podman":
        command = (*runtime, "image", "exists", image)
    else:
        command = (*runtime, "image", "inspect", image)
    completed = subprocess.run(list(command), text=True, capture_output=True, check=False)
    if completed.returncode != 0:
        raise SmokeError(f"artifact staging failure: required local image is missing: {image}")


def require_dev_binary(runtime: tuple[str, ...], image: str, workspace: Path, build_volume: str, binary: str) -> None:
    """Fail if the dev build volume does not contain one expected binary."""

    completed = subprocess.run(
        [
            *runtime,
            "run",
            "--rm",
            "-v",
            f"{workspace}:/workspace:z",
            "-v",
            f"{build_volume}:/workspace/build",
            "-w",
            "/workspace",
            image,
            "test",
            "-x",
            f"/workspace/build/{binary}",
        ],
        text=True,
        capture_output=True,
        check=False,
    )
    if completed.returncode != 0:
        raise SmokeError(
            f"artifact staging failure: dev build output is missing /workspace/build/{binary}; run make dev-build"
        )


def wait_for_file(path: Path, timeout_seconds: float) -> None:
    """Wait until a file exists and contains at least one byte."""

    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        if path.exists() and path.stat().st_size > 0:
            return
        time.sleep(0.2)
    raise SmokeError(f"OWP assertion failure: timed out waiting for {path}")


def wait_for_http_status(url: str, expected_status: int, timeout_seconds: float, category: str) -> None:
    """Wait until one HTTP endpoint returns the expected status."""

    deadline = time.monotonic() + timeout_seconds
    last_error = "endpoint did not respond"
    while time.monotonic() < deadline:
        try:
            with urlopen(url, timeout=1.0) as response:  # noqa: S310 - local smoke endpoints only
                body = response.read().decode()
                if response.status == expected_status:
                    return
                last_error = f"expected HTTP {expected_status}, got {response.status}: {body}"
        except URLError as error:
            last_error = str(error)
        time.sleep(0.2)
    raise SmokeError(f"{category}: {last_error}")


def pub_payloads(capture_path: Path) -> list[Mapping[str, object]]:
    """Return parsed OWP PUB payloads captured by the fixture."""

    payloads: list[Mapping[str, object]] = []
    if not capture_path.exists():
        return payloads
    for line in capture_path.read_text().splitlines():
        if not line.strip():
            continue
        record = json.loads(line)
        frame = str(record.get("frame", ""))
        if not frame.startswith("PUB "):
            continue
        _op, _space, rest = frame.partition(" ")
        _topic, _space, payload_text = rest.partition(" ")
        if payload_text:
            payload = json.loads(payload_text)
            if isinstance(payload, dict):
                payloads.append(payload)
    return payloads


def wait_for_publications(capture_path: Path, timeout_seconds: float) -> dict[str, int]:
    """Wait for service status and RF signal publications."""

    deadline = time.monotonic() + timeout_seconds
    last_counts = {"ServiceStatus": 0, "SignalReport": 0}
    while time.monotonic() < deadline:
        payloads = pub_payloads(capture_path)
        counts = {
            "ServiceStatus": sum(1 for payload in payloads if "ServiceStatus" in payload),
            "SignalReport": sum(1 for payload in payloads if "SignalReport" in payload),
        }
        if counts["ServiceStatus"] > 0 and counts["SignalReport"] > 0:
            return counts
        last_counts = counts
        time.sleep(0.2)
    raise SmokeError(f"OWP assertion failure: timed out waiting for publications: {last_counts}")


def main() -> int:
    script_dir = Path(__file__).resolve().parent
    project_root = script_dir.parents[1]
    artifacts_dir = Path(os.environ.get("ARTIFACTS_DIR", project_root / "build" / "integration-smoke")).resolve()
    capture_path = artifacts_dir / "owp.jsonl"
    ready_path = artifacts_dir / "owp-ready"

    provider_library = Path(os.environ.get("RF_FM_SKILL_RF_MEL_LIBRARY", "vendor/libs/librf_mel.so"))
    if not provider_library.is_absolute():
        provider_library = project_root / provider_library
    if not provider_library.is_file() or provider_library.stat().st_size == 0:
        print(f"artifact staging failure: missing Squall RF MEL library at {provider_library}", file=sys.stderr)
        return 1

    workspace_dir = Path(os.environ.get("WORKSPACE_DIR", project_root)).resolve()
    build_volume = os.environ.get("BUILD_VOL", "rf-fm-demod-build")

    required_env = [
        "RF_FM_SKILL_DEV_IMAGE",
        "SQUALL_RF_IMAGE",
        "SQUALL_COULOIR_IMAGE",
    ]
    missing = [name for name in required_env if not os.environ.get(name)]
    if missing:
        print(f"artifact staging failure: missing environment variables: {', '.join(missing)}", file=sys.stderr)
        return 1

    try:
        compose_cmd, runtime_cmd = detect_provider()
        for image_var in required_env:
            require_image(runtime_cmd, os.environ[image_var])
        require_dev_binary(
            runtime_cmd,
            os.environ["RF_FM_SKILL_DEV_IMAGE"],
            workspace_dir,
            build_volume,
            "rf-fm-demod",
        )
        require_dev_binary(
            runtime_cmd,
            os.environ["RF_FM_SKILL_DEV_IMAGE"],
            workspace_dir,
            build_volume,
            "rf-fm-demod-owp-fixture",
        )
        settings_env, rf_health_url, couloir_ready_url, ctrl_addr = smoke_settings(script_dir)
    except SmokeError as error:
        print(str(error), file=sys.stderr)
        return 1

    artifacts_dir.mkdir(parents=True, exist_ok=True)
    artifacts_dir.chmod(0o777)
    for path in (capture_path, ready_path):
        if path.exists():
            path.unlink()

    provider_config_path = artifacts_dir / "provider.json"
    provider_config_source = json.loads((workspace_dir / "config" / "provider.json").read_text())
    provider_config_out = dict(provider_config_source)
    provider_config_out["control_address"] = ctrl_addr
    provider_config_path.write_text(json.dumps(provider_config_out, indent=2))

    env = {
        "ARTIFACTS_DIR": str(artifacts_dir),
        "WORKSPACE_DIR": str(workspace_dir),
        "BUILD_VOL": build_volume,
        "RF_FM_SKILL_DEV_IMAGE": os.environ["RF_FM_SKILL_DEV_IMAGE"],
        "SQUALL_RF_IMAGE": os.environ["SQUALL_RF_IMAGE"],
        "SQUALL_COULOIR_IMAGE": os.environ["SQUALL_COULOIR_IMAGE"],
        "RF_FM_SKILL_RF_MEL_LIBRARY": str(provider_library),
    } | settings_env
    runner = Runner(script_dir, env)
    project_name = "rf-fm-demod-integration-smoke"
    compose = (*compose_cmd, "-p", project_name, "-f", str(script_dir / "compose.yaml"))

    try:
        runner.run((*compose, "up", "-d", "owp-fixture", "rf-backend"))
        wait_for_file(ready_path, 20.0)
        wait_for_http_status(rf_health_url, 200, 30.0, "Squall RF reachability failure")

        runner.run((*compose, "up", "-d", "couloir"))
        wait_for_http_status(couloir_ready_url, 200, 30.0, "Couloir reachability failure")

        runner.run((*compose, "up", "-d", "rf-fm-demod"))
        counts = wait_for_publications(capture_path, 60.0)
        print(json.dumps({"capture": str(capture_path), "publications": counts}, indent=2, sort_keys=True))
        return 0
    except SmokeError as error:
        print(str(error), file=sys.stderr)
        print("\n--- compose logs ---", file=sys.stderr)
        try:
            print(runner.run((*compose, "logs")).stdout, file=sys.stderr)
        except SmokeError as log_error:
            print(str(log_error), file=sys.stderr)
        return 1
    finally:
        subprocess.run(list((*compose, "down", "--remove-orphans", "-t", "5")), cwd=script_dir, env=runner.env, check=False)


if __name__ == "__main__":
    raise SystemExit(main())
