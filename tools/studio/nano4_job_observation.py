"""Reconnect only reads of an already accepted Nano Recovery operation."""
import time


class SavedRecoveryObserver:
    """Retain one observer; validate the same kernel before reading its nonce.

    Callers supply only their existing STATE reader. BEGIN, restart, upload,
    erase and restoration admission are deliberately outside this owner.
    """
    def __init__(self, session, port, identity, keys, *, deadline, progress):
        self.original = self.session = session
        self.port, self.identity, self.keys = port, identity, keys
        self.deadline, self.progress = deadline, progress

    def __enter__(self):
        return self

    def __exit__(self, kind, value, traceback):
        if self.session is not None and self.session is not self.original:
            self.session.close()

    def read(self, reader):
        from tools.link.campaign import connect
        from tools.link.session import AmbiguousCommand
        deadline = min(self.deadline, time.monotonic()+45)
        reported = False
        while time.monotonic() < deadline:
            if self.session is not None:
                try:
                    return reader(self.session)
                except (AmbiguousCommand, OSError):
                    self.session.close(); self.session = None
                    if not reported:
                        self.progress('Checking the Nano connection. Keep USB connected while the accepted operation finishes…')
                        reported = True
            try:
                session, _, identity = connect(port=self.port, deadline_seconds=min(2, max(.1, deadline-time.monotonic())))
            except (OSError, ValueError, RuntimeError):
                time.sleep(.25)
                continue
            if any(identity.get(k) != self.identity.get(k) for k in self.keys):
                session.close()
                raise ValueError('Nano Recovery changed; the accepted operation was not repeated')
            self.session = session
        raise TimeoutError('The accepted Nano operation could not be read. Keep USB connected and check its saved operation; no write was repeated')
