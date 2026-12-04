"""One volatile MSC RAM upload for the installed Nano's normal OS updater."""
import hashlib
import secrets
import struct
import time
import zlib

from tools.link import nano4_bulk as wire
from tools.link.protocol import Command
from tools.link.session import AmbiguousCommand

FORMAT = 'linnet-n58-bulk-ram-upload-v1'


def _same(identity, observed, *, ready=True):
    keys = ('target_id', 'profile', 'image_kind', 'build_id', 'image_sha256', 'generation')
    if (ready and not observed.get('healthy')) or any(identity[k] != observed[k] for k in keys):
        raise ValueError('Nano software changed during RAM upload')


def _storage(before, observed):
    keys = ('installation_id', 'root_sha256', 'root_generation', 'source_epoch',
            'boot_generation', 'running_generation')
    if any(before[k] != observed[k] for k in keys):
        raise ValueError('Nano storage context changed during RAM upload')
    if observed.get('error') or observed.get('unsafe'):
        raise ValueError('Nano storage is not ready for RAM upload')


def stage(session, identity, before, connection, image, *,
          progress=lambda message: None, transferred=lambda sent, total: None,
          record=lambda phase, **values: None):
    """Stage the image in RAM and return the verified receipt and reconnected session."""
    from tools.link.campaign import connect
    from tools.link.nano4_link import storage_state, native_update_state
    from tools.content.media_volume import refresh
    from tools.content.publish import _exclusive
    from tools.studio.media_link import open_disk
    from tools.studio.nano4_native_msc import VolumeOwner

    client = session
    started = time.monotonic()
    try:
        context, initial = wire.probe(client, identity, before)
        nonce = secrets.token_bytes(16)
        expected_sha = hashlib.sha256(image).hexdigest()
        expected_crc = zlib.crc32(image)
        record('available', context=context.hex(), status=initial, nonce=nonce.hex())
        client.close(); client = None
        record('disk-open-attempted')
        selected = dict(connection, identity=identity,
                        native_installation_id=before['installation_id'])
        opened = open_disk(selected, progress=progress)
        volume = refresh(opened['reconnected_identity'])
        record('disk-open', volume=volume)
        receive_started = None
        send_seconds = query_seconds = 0.0
        with _exclusive(volume):
            with VolumeOwner(volume, locked=True) as owner:
                current = owner.media_state()
                _storage(before, current)
                if current['build_id'] != identity['build_id'] or not current['ready'] or not current['budget_valid']:
                    raise ValueError('Select the same confirmed Nano storage owner')
                record('dismount-attempted')
                owner.dismount()
                record('dismounted')
                current = wire.status(owner.exchange(wire.cdb(0xca), 256), context)
                if current['phase'] != 0 or not current['ready']:
                    raise ValueError('Inspect the existing Nano RAM upload')
                manifest = wire.begin(image, context, nonce)
                record('begin-attempted', pending_bytes=len(image))
                owner.exchange(wire.cdb(0xc8), 256, payload=manifest)
                current = wire.status(owner.exchange(wire.cdb(0xca), 256), context)
                if (current['phase'] != 1 or current['received'] or
                        current['nonce'] != nonce.hex() or current['sha256'] != expected_sha or
                        current['size'] != len(image) or not current['ready'] or not current['current']):
                    raise RuntimeError('RAM upload manifest was not independently observed')
                record('receiving', status=current, acknowledged_bytes=0, volatile=True,
                       durable_media_prefix=False)
                receive_started = time.monotonic()
                prefix_crc = 0
                for offset in range(0, len(image), wire.DATA):
                    packet = wire.packet(image, offset, nonce)
                    end = min(offset + wire.DATA, len(image))
                    record('chunk-attempted', pending_offset=offset, pending_bytes=end-offset)
                    tick = time.monotonic()
                    owner.exchange(wire.cdb(0xc9, zlib.crc32(packet)), 65536, payload=packet)
                    send_seconds += time.monotonic()-tick
                    tick = time.monotonic()
                    current = wire.status(owner.exchange(wire.cdb(0xca), 256), context)
                    query_seconds += time.monotonic()-tick
                    prefix_crc = zlib.crc32(image[offset:end], prefix_crc)
                    if (current['phase'] != (2 if end == len(image) else 1) or
                            current['received'] != end or current['nonce'] != nonce.hex() or
                            current['sha256'] != expected_sha or current['size'] != len(image) or
                            current['crc32'] != prefix_crc or current['expected_crc32'] != expected_crc or
                            not current['ready'] or not current['current']):
                        raise RuntimeError('Nano RAM prefix or upload context differs')
                    transferred(end, len(image))
                    record('prefix-verified', acknowledged_bytes=end, status=current,
                           pending_offset=None, pending_bytes=0, volatile=True,
                           durable_media_prefix=False)
                receive_seconds = time.monotonic()-receive_started
                record('receive-complete', receive_seconds=receive_seconds,
                       chunk_send_seconds=send_seconds, status_query_seconds=query_seconds)
                # Same locked dismounted handle, one normal eject; no About write.
                record('disk-eject-attempted')
                owner.eject()
                record('disk-ejected')

        progress('Checking the Nano RAM upload after reconnect. Keep USB connected…')
        client, _, observed = connect(port=connection['port'], deadline_seconds=30)
        # Disk return can expose Link before its library/settings reads retire.
        # UPLOAD is deliberately disabled while the RAM owner lives; the
        # existing normal-restart capability8 proves ordinary quiescence.
        from tools.link.identity import decode
        idle_deadline = time.monotonic()+180
        waiting = False
        _same(identity, observed, ready=False)
        while not observed.get('healthy') or not observed['capabilities'] & 8:
            if time.monotonic() >= idle_deadline:
                raise TimeoutError('Nano disk return did not become idle; inspect the retained RAM upload')
            if not waiting:
                record('waiting-for-disk-return-idle', identity=observed)
                progress('Waiting for the Nano to finish returning from Disk Mode…')
                waiting = True
            current_storage = storage_state(client, observed)
            _storage(before, current_storage)
            time.sleep(.1)
            observed = decode(client.status())
            _same(identity, observed, ready=False)
        _same(identity, observed)
        current_storage = storage_state(client, observed)
        _storage(before, current_storage)
        if (current_storage['state'] != 1 or not current_storage['startup_confirmed'] or
                native_update_state(client, observed)['state']):
            raise ValueError('Nano startup or update state changed after RAM upload')
        current = wire.status(client.request(Command.NANO4_BULK_STATE), context)
        if (current['phase'] != 2 or not current['ready'] or not current['current'] or
                current['received'] != len(image) or current['nonce'] != nonce.hex() or
                current['sha256'] != expected_sha or current['crc32'] != expected_crc):
            raise RuntimeError('Complete RAM receipt did not survive the normal disk return')
        payload = struct.pack('<II', identity['generation'], len(image)) + nonce + bytes.fromhex(expected_sha)
        record('loader-import-attempted', status=current)
        reply = client.request(Command.NANO4_BULK_IMPORT, payload, timeout=120)
        if reply != payload:
            client.poisoned = True
            raise AmbiguousCommand('Nano RAM import acknowledgement differs; inspect without replay')
        receipt = dict(format=FORMAT, phase='loader-verified', volatile=True,
                       durable_media_prefix=False, bytes=len(image), sha256=expected_sha,
                       installation_id=before['installation_id'], root_sha256=before['root_sha256'],
                       source_epoch=before['source_epoch'], generation=identity['generation'],
                       nonce=nonce.hex(), receive_seconds=receive_seconds,
                       chunk_send_seconds=send_seconds, status_query_seconds=query_seconds,
                       elapsed_seconds=time.monotonic()-started,
                       NAND_update_submitted=False, RAM_boot_enabled=False)
        record('loader-verified', receipt=receipt)
        return client, receipt
    except BaseException:
        if client is not None:
            client.close()
        raise
