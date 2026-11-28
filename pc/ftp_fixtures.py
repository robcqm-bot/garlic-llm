"""Bounded adapter-fixture staging with collision refusal and partial-write rollback.

FTP has no exclusive STOR here: operate with one console writer. The directory
precheck is not a claim of race-free replacement against concurrent operators.
"""
from __future__ import annotations
import contextlib
import ftplib
import hashlib
import os
from pathlib import Path
import re
import stat


@contextlib.contextmanager
def connection(host: str, port: int):
    ftp = ftplib.FTP()
    try:
        ftp.connect(host, port, timeout=15)
        ftp.login()
        yield ftp
    finally:
        # QUIT acknowledgement is not ownership of the verified remote files.
        # A disconnect error must not turn a completed stage into an unowned pair.
        try:
            ftp.quit()
        except Exception:
            try:
                ftp.close()
            except Exception:
                pass


class StagingError(RuntimeError):
    def __init__(self, attempted_paths, cleanup_errors):
        self.attempted_paths = tuple(attempted_paths)
        self.cleanup_errors = tuple(cleanup_errors)
        super().__init__("adapter staging failed; " + ("rollback incomplete" if cleanup_errors else "rollback complete"))


def validate_name(name: str) -> None:
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]{0,62}", name) or ".." in name:
        raise ValueError("invalid adapter fixture name")


def _listing(ftp):
    return {item.rsplit("/", 1)[-1] for item in ftp.nlst("/data")}


def stage_pair(ftp, directory: Path, name: str) -> dict[str, int]:
    validate_name(name)
    attempted, uploaded = [], {}
    with contextlib.ExitStack() as stack:
        sources = []
        # Open and validate the entire local pair before any console mutation.
        for ext, limit in (("bin", 64 << 20), ("json", 65536)):
            local = directory / f"{name}.lora.{ext}"
            info = local.stat()
            if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= limit:
                raise ValueError("fixture size/type exceeds native adapter bounds")
            stream = stack.enter_context(local.open("rb"))
            opened = os.fstat(stream.fileno())
            if (info.st_size, info.st_mtime_ns, info.st_ino) != (opened.st_size, opened.st_mtime_ns, opened.st_ino):
                raise ValueError("fixture changed while opening")
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
            stream.seek(0)
            sources.append((f"/data/{name}.lora.{ext}", stream, opened, digest))
        existing = _listing(ftp)
        if any(remote.rsplit("/", 1)[-1] in existing for remote, *_ in sources):
            raise FileExistsError("refusing to overwrite an existing adapter fixture")
        try:
            for remote, stream, initial, expected_digest in sources:
                attempted.append(remote)  # STOR can fail after writing an arbitrary prefix.
                ftp.storbinary("STOR " + remote, stream, blocksize=256 * 1024)
                final = os.fstat(stream.fileno())
                if (initial.st_size, initial.st_mtime_ns) != (final.st_size, final.st_mtime_ns):
                    raise ValueError("fixture changed during upload")
                if ftp.size(remote) != initial.st_size:
                    raise ValueError("fixture upload size mismatch")
                received, digest = 0, hashlib.sha256()
                def receive(chunk):
                    nonlocal received
                    received += len(chunk)
                    if received > initial.st_size:
                        raise ValueError("fixture readback exceeded expected size")
                    digest.update(chunk)
                ftp.retrbinary("RETR " + remote, receive, blocksize=256 * 1024)
                if received != initial.st_size or digest.hexdigest() != expected_digest:
                    raise ValueError("fixture readback hash mismatch")
                uploaded[remote] = received
        except Exception as error:
            cleanup_errors = []
            try:
                existing = _listing(ftp)
                for remote in attempted:
                    if remote.rsplit("/", 1)[-1] not in existing:
                        continue
                    try:
                        ftp.delete(remote)
                    except Exception:
                        cleanup_errors.append("delete failed: " + remote)
                remaining = _listing(ftp)
                for remote in attempted:
                    if remote.rsplit("/", 1)[-1] in remaining:
                        cleanup_errors.append("fixture remains: " + remote)
            except Exception:
                cleanup_errors.append("rollback could not verify remote directory")
            raise StagingError(attempted, cleanup_errors) from error
    return uploaded
