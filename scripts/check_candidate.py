#!/usr/bin/env python3
"""Exercise the candidate on loopback with synthetic config and an unreachable DB."""
import json
import os
from pathlib import Path
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

if len(sys.argv) != 2:
    raise SystemExit("usage: check_candidate.py CANDIDATE")
binary = Path(sys.argv[1]).resolve(strict=True)
if not binary.is_file() or not os.access(binary, os.X_OK):
    raise SystemExit("Candidate is not executable.")
with tempfile.TemporaryDirectory(prefix="webhook-blog-runtime-") as scratch:
    root = Path(scratch)
    (root / "public").mkdir()
    (root / "uploads").mkdir()
    # Keep the fake DB port reserved and non-listening for the entire test.
    with socket.socket() as db_socket, socket.socket() as http_socket:
        db_socket.bind(("127.0.0.1", 0))
        db_port = db_socket.getsockname()[1]
        http_socket.bind(("127.0.0.1", 0))
        http_port = http_socket.getsockname()[1]
        cfg = {
            "listeners": [{"address": "127.0.0.1", "port": http_port, "https": False}],
            "db_clients": [{
                "name": "default", "rdbms": "postgresql", "host": "127.0.0.1",
                "port": db_port, "dbname": "webhook_runtime_test_db",
                "user": "runtime_probe", "passwd": secrets.token_hex(16),
                "is_fast": False, "number_of_connections": 1, "timeout": 1.0,
            }],
            "app": {
                "number_of_threads": 2, "enable_session": True,
                "session_cookie_key": "runtime_probe", "session_timeout": 60,
                "document_root": str(root / "public"),
                "upload_path": str(root / "uploads"),
                "log": {"log_level": "ERROR"},
            },
        }
        (root / "config.json").write_text(json.dumps(cfg))
        env = {
            "PATH": "/usr/sbin:/usr/bin:/sbin:/bin",
            "DB_HOST": "127.0.0.1", "DB_PORT": str(db_port),
            "DB_NAME": "webhook_runtime_test_db", "DB_USER": "runtime_probe",
            "DB_PASSWORD": secrets.token_hex(16),
            "BLOG_TOTP_KEY": secrets.token_hex(32), "BLOG_REDIS_URL": "",
            "BLOG_SENTRY_DSN": "", "BLOG_SECURE_COOKIES": "0",
            "BLOG_SITE_ORIGIN": "http://127.0.0.1:" + str(http_port),
            "SMTP_SERVER": "",
        }
        # An empty local env file prevents loading any application credentials.
        (root / ".env").write_text("")
        http_socket.close()
        with (root / "runtime.log").open("w+") as log:
            process = subprocess.Popen(
                [str(binary)], cwd=root, env=env, stdout=log,
                stderr=subprocess.STDOUT, start_new_session=True,
            )
            try:
                url = "http://127.0.0.1:" + str(http_port) + "/healthz"
                deadline = time.monotonic() + 10
                passed = 0
                while time.monotonic() < deadline and passed < 12:
                    if process.poll() is not None:
                        raise RuntimeError("Candidate exited during its runtime probe.")
                    try:
                        with urllib.request.urlopen(url, timeout=0.5) as response:
                            body = json.load(response)
                            if response.status != 200 or body != {"status": "ok"}:
                                raise RuntimeError("Unexpected candidate health response.")
                        passed += 1
                    except (OSError, ValueError):
                        if passed:
                            raise RuntimeError("Candidate stopped answering its runtime probe.")
                        time.sleep(0.1)
                if passed != 12:
                    raise RuntimeError("Candidate did not pass twelve loopback health requests.")
                print("Candidate runtime probe passed: 12 HTTP responses; synthetic config; no production database.")
            except Exception:
                log.flush()
                log.seek(0)
                detail = log.read()[-2500:]
                print(detail, file=sys.stderr)
                raise
            finally:
                if process.poll() is None:
                    os.killpg(process.pid, signal.SIGTERM)
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        os.killpg(process.pid, signal.SIGKILL)
                        process.wait()
