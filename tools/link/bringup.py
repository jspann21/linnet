"""Collect first-boot observations over one serial-bound Linnet Link session."""
from pathlib import Path
from uuid import uuid4

from tools.studio.targets import TARGETS
from tools.studio.native_bootstrap import save_json
from . import music, platform
from .identity import decode
from .storage_campaign import FIELDS as STORAGE_FIELDS


def collect(session, identity, serial, output):
    if identity["image_kind"] != "os":
        raise ValueError("Platform observations require a running development OS")
    keys = ("target_id", "profile", "image_kind", "build_id", "image_sha256", "generation")

    def check_identity():
        actual = decode(session.status())
        if any(actual[key] != identity[key] for key in keys):
            raise RuntimeError("Running image or boot generation changed during observation")

    check_identity()
    directory = Path(output) / uuid4().hex
    directory.mkdir(parents=True)
    receipt = directory / "observations.json"
    report = dict(serial=serial, identity=identity, complete=False)
    try:
        generation = identity["generation"]
        report["platform"] = platform.state(session, generation)
        report["input"] = session.input_state(platform_diagnostics=True)
        report["power"] = session.power_state()
        report["ata"] = session.ata_capabilities()
        report["media"] = session.media_info()
        report["storage"] = dict(zip(STORAGE_FIELDS, session.storage_state(), strict=True))
        for name in ("audio-state", "library-state"):
            report[name] = music.command(session, identity, name)["state"]
        screen, pixels = session.capture_screen(generation)
        spec = TARGETS[identity["target_id"]]
        if (screen["width"], screen["height"]) != (spec["lcd_width"], spec["lcd_height"]):
            raise ValueError("Framebuffer dimensions disagree with the running target")
        check_identity()
        (directory / "frame.png").write_bytes(platform.png(pixels, screen["width"], screen["height"]))
        report.update(frame=screen, complete=True)
    except (ValueError, RuntimeError, OSError) as exc:
        report["error"] = str(exc)
        raise RuntimeError(f"Bring-up observation stopped. Partial report at {receipt}: {exc}") from exc
    finally:
        save_json(receipt, report)
    return dict(receipt=str(receipt.resolve()), **report)
