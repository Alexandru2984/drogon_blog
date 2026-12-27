#!/usr/bin/env python3
"""Save the serving Blog executable without elevating the deploy worker."""

import os
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path


def service_state():
    result = subprocess.check_output(
        ["systemctl", "show", "drogon-blog.service", "-p", "MainPID", "-p", "InvocationID", "-p", "ExecStart"],
        text=True,
    )
    values = dict(line.split("=", 1) for line in result.splitlines())
    executable = values["ExecStart"].removeprefix("{ path=").split(" ;", 1)[0]
    return int(values["MainPID"]), values["InvocationID"], executable


def service_start_usec():
    result = subprocess.check_output(
        [
            "busctl", "get-property", "org.freedesktop.systemd1",
            "/org/freedesktop/systemd1/unit/drogon_2dblog_2eservice",
            "org.freedesktop.systemd1.Service", "ExecMainStartTimestamp",
        ],
        text=True,
    )
    kind, value = result.split()
    if kind != "t" or int(value) <= 0:
        raise RuntimeError("could not establish the running service's start time")
    return int(value)


def fingerprint(info):
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


def save_running_binary(binary, previous):
    binary = Path(binary).absolute()
    previous = Path(previous).absolute()
    state = service_state()
    pid, _, executable = state
    source = None
    from_disk = True

    if pid:
        try:
            source = open(f"/proc/{pid}/exe", "rb")
            from_disk = False
        except (PermissionError, FileNotFoundError):
            # The dedicated runtime UID makes this link unreadable to the worker.
            # Only trust the configured on-disk executable if its inode has not
            # changed since systemd started the current invocation.
            if executable != str(binary):
                raise RuntimeError("the running service uses a different executable")

    if source is None:
        source = os.fdopen(os.open(binary, os.O_RDONLY | os.O_NOFOLLOW), "rb")

    temporary = None
    try:
        with source:
            before = os.fstat(source.fileno())
            if not stat.S_ISREG(before.st_mode):
                raise RuntimeError("rollback source is not a regular file")
            if from_disk and pid and before.st_ctime_ns >= service_start_usec() * 1000:
                raise RuntimeError("on-disk executable changed since service start; refusing an uncertain rollback")

            with tempfile.NamedTemporaryFile(dir=previous.parent, prefix=".blog-prev-", delete=False) as out:
                temporary = Path(out.name)
                shutil.copyfileobj(source, out)
                os.fchmod(out.fileno(), 0o755)
                out.flush()
                os.fsync(out.fileno())

            if fingerprint(os.fstat(source.fileno())) != fingerprint(before):
                raise RuntimeError("rollback source changed during the copy")
            if from_disk and fingerprint(binary.stat(follow_symlinks=False)) != fingerprint(before):
                raise RuntimeError("on-disk executable was replaced during the copy")
            if service_state() != state:
                raise RuntimeError("service invocation changed during the copy")

        os.replace(temporary, previous)
        print("Saved verified on-disk executable" if from_disk else "Saved running process executable")
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: save_running_binary.py BINARY PREVIOUS")
    try:
        save_running_binary(sys.argv[1], sys.argv[2])
    except (OSError, RuntimeError, subprocess.CalledProcessError, ValueError, KeyError) as error:
        raise SystemExit(f"Could not save rollback executable: {error}") from error
