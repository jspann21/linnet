"""Locate inbox Windows dependencies without development or user PATH entries."""
import ctypes
from ctypes import wintypes
from functools import lru_cache
import os
from pathlib import Path


@lru_cache(maxsize=1)
def powershell_executable():
    """Use the Windows system installation, independent of Python/compiler PATH."""
    if os.name != 'nt':
        raise RuntimeError('Windows device discovery requires Windows')
    api = ctypes.WinDLL('kernel32', use_last_error=True)
    api.GetSystemDirectoryW.argtypes = [wintypes.LPWSTR, wintypes.UINT]
    api.GetSystemDirectoryW.restype = wintypes.UINT
    directory = ctypes.create_unicode_buffer(32768)
    length = api.GetSystemDirectoryW(directory, len(directory))
    if not 0 < length < len(directory):
        raise OSError('The Windows system directory is unavailable')
    executable = Path(directory.value) / 'WindowsPowerShell/v1.0/powershell.exe'
    if not executable.is_file():
        raise OSError('Windows PowerShell is unavailable for device discovery')
    return str(executable)
