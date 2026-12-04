"""Recognize and open an identified Linnet Link connection from Media Manager."""
import time
from contextlib import ExitStack


def _classic_record(connection):
    from tools.studio.classic_recovery import _scope, load
    for path in _scope(connection['serial']).glob('*/NOR.JSON'):
        try:
            record, _, _ = load(path)
            if (record['monitor_build_id'] == connection['identity']['build_id'] and
                    record.get('startup_default_format') == 1):
                return record
        except (OSError, ValueError):
            continue
    return None


def _nano_link(endpoint, identity):
    native = endpoint.get('transport') == 'nano4-native'
    if (native != (identity['target_id'] == 'nano4g-n58s') or
            bool(endpoint.get('native_storage')) != (native and identity['image_kind'] == 'os') or
            bool(endpoint.get('native_recovery')) != (native and identity['image_kind'] == 'boot')):
        raise ValueError('The Link transport does not match the selected iPod and running image')
    return native


def discover():
    from tools.link.transport import discover as endpoints, open_transport
    from tools.link.session import Session
    from tools.link.identity import decode
    from tools.studio.targets import TARGETS
    connections = []
    for port in endpoints():
        native = port.get('transport') == 'nano4-native'
        if native and not (port.get('native_storage') or port.get('native_recovery')):
            continue
        if not native and ((port['vid'], port['pid']) != (0x1209, 0x504a) or not port['serial_number']):
            continue
        session = None
        try:
            session = Session(open_transport(port['port']), timeout=2)
            identity = decode(session.hello())
            _nano_link(port, identity)
            fields = {}
            if native:
                from . import nano4_media_link
                identity, fields = nano4_media_link.inspect_connection(session, port, identity)
            connection = dict(serial=port['serial_number'], identity=identity,
                              target_name=TARGETS[identity['target_id']]['name'], **fields)
            if identity['target_id'] == 'classic6g-n25':
                from .classic_setup import product_identity
                product = product_identity(port['serial_number'])
                if product:
                    connection['product'] = {key: value for key, value in product.items() if key != 'target_id'}
                    connection['target_name'] = 'Linnet for ' + product['product_name']
            if native:
                connection['can_open_disk'] = bool(connection.get('native_installation_id'))
            else:
                connection['can_open_disk'] = bool(identity['capabilities'] & 32 or
                    identity['target_id'] == 'classic6g-n25' and identity['image_kind'] == 'boot' and
                    _classic_record(connection))
            connections.append(connection)
        except (OSError, RuntimeError, ValueError):
            continue
        finally:
            if session is not None:
                session.close()
    return connections


def _saved_name(connection):
    """Use a saved name only when its target and board USB identity both match."""
    import json
    from tools.content.guard import guarded_path
    from tools.content.host_state import media_state_root

    native = connection.get('transport') == 'nano4-native'
    serial = connection.get('disk_serial' if native else 'serial')
    if not isinstance(serial, str) or not serial.strip():
        return None
    target = connection['identity']['target_id']
    root = media_state_root()
    candidates = []
    for path in root.glob('*/session-*.json'):
        try:
            info = guarded_path(path, root)
            if info is not None and info.st_size <= 1048576:
                candidates.append((info.st_mtime_ns, path))
        except (OSError, ValueError):
            continue
    for _, path in sorted(candidates, reverse=True)[:256]:
        try:
            with path.open('rb') as reader:
                raw = reader.read(1048577)
            if len(raw) > 1048576:
                continue
            record = json.loads(raw)
            identity = record.get('identity', {})
            name = identity.get('volume_label')
            if native and (identity.get('native_target_id') != target or identity.get('disk_serial') != serial):
                continue
            if (identity.get('target_id') == target and identity.get('linnet_usb_serial') == serial and
                    isinstance(name, str) and name.strip() and len(name) <= 128 and name.isprintable()):
                return name.strip()
        except (OSError, ValueError, AttributeError, TypeError):
            continue
    return None


def read_details(connection):
    """Read live Link telemetry without mounting storage or changing boot mode."""
    from tools.link.campaign import connect
    from tools.link.identity import decode
    from tools.studio.targets import TARGETS

    native = _nano_link(connection, connection['identity'])
    fields = ('target_id', 'image_kind', 'profile', 'build_id', 'image_sha256', 'generation')

    def verify(current):
        if any(current[key] != connection['identity'][key] for key in fields):
            raise ValueError('The connected software changed. Choose Refresh before reading device details.')

    session, _, current = connect(port=connection.get('port'),serial_number=connection['serial'], deadline_seconds=10)
    try:
        verify(current)

        def reconnect_if_needed():
            nonlocal session
            if session.poisoned:
                # A failed optional read poisons the session. Continue only
                # on a fresh, verified connection.
                session.close()
                session, _, observed = connect(port=connection.get('port'),serial_number=connection['serial'], deadline_seconds=10)
                verify(observed)
            return session

        spec = TARGETS[current['target_id']]
        product = connection.get('product', {})
        family = product.get('product_name') or spec['name'].removeprefix('Linnet for ')
        saved_name = _saved_name(connection)
        name = saved_name or family
        models = product.get('model_number') or ' / '.join(spec['retail']['regulatory_models'])
        profiles = {'release': 'User', 'dev': 'Developer', 'trace': 'Trace'}
        rows = [f'Device  {family}', f'Model  {models}', 'Connection  Linnet Link',
                ('USB connection  Apple Windows driver' if native else f"USB serial  {connection['serial']}"),
                'Software  ' + ('Linnet OS' if current['image_kind'] == 'os' else 'Linnet recovery'),
                'Build  ' + profiles[current['profile']],
                'Health  ' + ('Ready' if current['healthy'] else 'Checks incomplete'),
                f"Build ID  {current['build_id']}"]
        if current['image_kind'] == 'os':
            try:
                media = session.media_info()
            except (OSError, RuntimeError, ValueError):
                rows.append('Storage details unavailable')
                reconnect_if_needed()
            else:
                rows += (['Storage  Internal flash'] if native else
                         [f"Drive  {media['model']}", f"Drive firmware  {media['firmware']}",f"Drive serial  {media['serial'].strip()}"])
                rows += [
                         f"Disk size  {media['sectors'] * media['logical_sector_bytes'] / 1_000_000_000:.1f} GB",
                         f"Logical sector  {media['logical_sector_bytes']} B",
                         f"Physical sector  {media['physical_sector_bytes']} B",
                         f"Storage power  {media['power_state_name']}"]
            if native and connection.get('native_storage'):
                from .nano4_media_link import storage_details
                rows.extend(storage_details(session, current, reconnect_if_needed))
            try:
                power = session.power_state()
            except (OSError, RuntimeError, ValueError):
                rows.append('Battery details unavailable')
                reconnect_if_needed()
            else:
                if power['flags'] & 8:
                    rows.append(f"Battery  {power['battery_percent']}% ({power['battery_mv']} mV)")
                if power['flags'] & 1:
                    rows.append('USB power  ' + ('Charging' if power['flags'] & 4 else 'Connected'))
                    if power['charge_limit_ma']:
                        rows.append(f"USB charge limit  {power['charge_limit_ma']} mA")
            if current['target_id'] == 'video5g-m25':
                try:
                    from tools.link.m25_hardware import read as read_hardware
                    hardware = read_hardware(session, current)
                except (OSError, RuntimeError, ValueError):
                    rows.append('Board and memory details unavailable')
                    reconnect_if_needed()
                else:
                    rows += [f"Board revision  {hardware['board_revision']}",
                             f"Usable RAM  {hardware['usable_ram_bytes'] // (1024 * 1024)} MiB"]
        if native and connection.get('native_recovery'):
            from .nano4_media_link import recovery_details
            rows.extend(recovery_details(session, current))
        verify(decode(session.status()))
        return dict(name=name, name_saved=bool(saved_name), rows=rows, used_percent=None, device_serial=connection.get('disk_serial'), link_connection=connection,
                    subtitle='Live details over Linnet Link.')
    finally:
        session.close()


def open_disk(connection, *, progress=lambda _message: None):
    from tools.content.publish import _exclusive
    native = _nano_link(connection, connection['identity'])
    with ExitStack() as locks:
        if connection['identity']['target_id'] == 'classic6g-n25':
            locks.enter_context(_exclusive(dict(volume_unique_id='classic-setup:'+connection['serial'])))
        elif native and connection.get('native_installation_id'):
            locks.enter_context(_exclusive(dict(volume_unique_id='nano4-native-media:'+connection['native_installation_id'])))
        return _open_disk(connection, progress=progress)


def open_setup(connection, *, section, progress=lambda _message: None):
    """Connect storage and read setup for the user's selected task."""
    if section not in ('startup', 'build', 'remove'):
        raise ValueError('Unknown iPod setup section')
    from tools.studio.installer import assess
    result = open_disk(connection, progress=progress)
    identity = result['reconnected_identity']
    progress('Reading installed builds and startup choices…')
    # Retain the mounted identity if assessment fails: storage has already
    # changed mode and the old Link connection is no longer usable.
    try:
        from tools.content.publish import pending_publications
        groups = pending_publications(identity)
        if groups:
            return dict(result, section=section, publication_recovery_pending=True,
                        identity=identity, groups=groups)
        review = assess(identity)
    except (OSError, RuntimeError, ValueError) as error:
        return dict(result, section=section, review=None, setup_error=str(error))
    return dict(result, section=section, review=review)


def _open_disk(connection, *, progress):
    from tools.link.campaign import connect
    from tools.content.media_manager import discover as disks
    session, _, current = connect(port=connection.get('port'),serial_number=connection['serial'])
    native_handoff=None
    try:
        if any(current[key] != connection['identity'][key] for key in
               ('target_id', 'image_kind', 'build_id', 'generation')):
            raise ValueError('The connected software changed. Choose Refresh before opening Disk Mode.')
        native = _nano_link(connection, current)
        expected_disk_serial = connection.get('disk_serial') if native else connection['serial']
        if native:
            from .nano4_media_link import prepare_disk
            current, native_handoff = prepare_disk(session, current, connection, progress)
        progress('Opening Disk Mode automatically. Keep your iPod connected…')
        if current['capabilities'] & 32:
            from tools.link.session import AmbiguousCommand
            try:session.reboot('disk')
            except AmbiguousCommand as error:
                if native_handoff is None:raise
                from tools.studio.nano4_native_media import acknowledgement_uncertain
                acknowledgement_uncertain(native_handoff,error)
                progress('Waiting for Disk Mode to reconnect…')
        elif current['target_id'] == 'classic6g-n25' and current['image_kind'] == 'boot' and _classic_record(connection):
            from tools.link.classic_nor import _operation
            _operation(session, 67, 0x52454254, size=0)
        else:
            if current['target_id'] == 'classic6g-n25':
                raise ValueError('Resume Classic installation to finish setting up this iPod.')
            raise ValueError('Disk Mode is unavailable on this Link connection.')
    finally:
        session.close()
    deadline = time.monotonic() + 90
    last_error = ''
    while time.monotonic() < deadline:
        try:
            result = disks(detailed=True)
        except (OSError, RuntimeError, ValueError) as error:
            last_error = str(error)
            time.sleep(.5)
            continue
        last_error = '; '.join(result['errors'])
        matches = [item for item in result['devices'] if item.get('linnet_usb_serial') == expected_disk_serial and
                   item.get('native_target_id') == current['target_id']]
        if len(matches) > 1:
            raise ValueError('More than one mounted iPod matches this Link connection.')
        if matches:
            mounted=matches[0]
            if native_handoff is not None:
                from tools.studio.nano4_native_media import bind
                mounted=bind(native_handoff,mounted)
            return dict(passed=True, reconnected_identity=mounted, summary='Your iPod is ready for media management.')
        time.sleep(.5)
    raise TimeoutError('Disk Mode has not reconnected. Keep USB connected and choose Refresh.' +
                       (' '+last_error if last_error else ''))
