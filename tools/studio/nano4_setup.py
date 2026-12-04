"""Identify and wait for the selected stock Nano volume during setup."""
import re
import time


class Cancelled(RuntimeError):
    pass


class AppleStoragePending(RuntimeError):
    pass


def _apple_location(instance):
    from tools.link.nano4_dfu import _query
    if not re.fullmatch(r'USB\\VID_05AC&PID_1263\\[^\\]+', instance, re.I):
        raise ValueError('The selected Nano has no unambiguous live Apple USB identity')
    quoted = "'" + instance.replace("'", "''") + "'"
    locations = _query('ConvertTo-Json -Compress -InputObject @((Get-PnpDeviceProperty '
        '-InstanceId ' + quoted + ' -KeyName DEVPKEY_Device_LocationPaths).Data)')
    if not isinstance(locations, list) or not locations or not all(isinstance(x, str) and x for x in locations):
        raise ValueError('Physical Nano USB location is unavailable')
    return sorted(x.upper() for x in locations)


def _wait_apple_media(location, *, wait_seconds=120):
    """Wait for freshly verified storage, separately from Apple USB enumeration."""
    from tools.content.media_volume import discover, refresh
    deadline = time.monotonic() + wait_seconds
    while time.monotonic() < deadline:
        try:
            matches = []
            for item in discover(detailed=True)['devices']:
                if (item.get('target_id') == 'nano4g-n58s' and item.get('usb_vid_pid') == '05AC:1263' and
                        _apple_location(item.get('usb_pnp_id', '')) == location):
                    matches.append(item)
            if len(matches) > 1:
                raise ValueError('Apple storage identity is ambiguous at the selected Nano USB port')
            if matches:
                return refresh(matches[0])
        except (OSError, RuntimeError):
            pass
        time.sleep(.5)
    raise AppleStoragePending('Apple startup was restored and verified, but Windows storage has not returned. '
                              'Keep USB connected and choose Find iPod when the volume appears.')
