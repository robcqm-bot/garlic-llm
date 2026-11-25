"""Bounded cleanup of TemporaryDirectory objects created and owned by the caller."""
from contextlib import contextmanager
import os
import tempfile
import time


def cleanup_directory(directory,*,windows=None,sleeper=None):
    if windows is None:windows=os.name=='nt'
    if sleeper is None:sleeper=time.sleep
    # Retry only the owner's cleanup operation. Do not replay execution, accept
    # arbitrary paths, ignore persistent locks or suppress other I/O failures.
    for attempt in range(6):
        try:directory.cleanup();return
        except PermissionError:
            if not windows or attempt==5:raise
            sleeper(.05*2**attempt)


@contextmanager
def owned_directory(prefix='garlic-owned-'):
    directory=tempfile.TemporaryDirectory(prefix=prefix)
    try:yield directory.name
    finally:cleanup_directory(directory)
