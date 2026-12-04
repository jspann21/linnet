"""Automated, journaled Nano RAM qualification and installed restart cycles."""
import hashlib
import json
import time
from pathlib import Path

from tools.studio.installer import _save

FIELDS = ('target_id', 'image_kind', 'profile', 'build_id', 'generation', 'image_sha256')


def _same(left, right):
    return all(left.get(key) == right.get(key) for key in FIELDS)


def _quiet(session, identity):
    from tools.link.music import command
    state = command(session, identity, 'player-state')['state']
    if state['phase']:
        command(session, identity, 'player-stop')
    deadline = time.monotonic()+30
    while time.monotonic() < deadline:
        player = command(session, identity, 'player-state')['state']
        audio = command(session, identity, 'audio-state')['state']
        if not player['phase'] and not audio['playing'] and not audio['fault']:
            return
        time.sleep(.02)
    raise TimeoutError('Nano audio did not retire before the requested restart')


def _telemetry(session, identity):
    from tools.link.music import command
    storage = list(session.storage_state())
    library = command(session, identity, 'library-state')['state']
    audio = command(session, identity, 'audio-state')['state']
    if storage[1:3] != [6, 0] or storage[13] or library['error'] or library['phase'] != 3 or audio['fault']:
        raise RuntimeError('Nano storage, library or audio qualification failed')
    return dict(storage=storage, library=library, audio=audio, power=session.power_state())


def ram_cycle(build_report, connection, output, *, installed_preparation, keep_link_running=True,
              progress=lambda message: None):
    """Upload once, boot once, qualify, and return to the exact installed build.

    Only a read-only development OS is eligible. A failed/uncertain transfer is
    journaled and never automatically replayed. Every reboot is observed through
    a new Link session; saved phases alone cannot establish successful startup.
    """
    from tools.inspect.image import inspect
    from tools.link.campaign import connect, wait_ready
    from tools.link.identity import decode
    from tools.link.platform import send_input, ui_state, png
    from tools.link.session import AmbiguousCommand
    from tools.studio.nano4_setup_cache import _read, _guard
    report = json.loads(_read(build_report, 8*1024*1024))
    if (report.get('target_id') != 'nano4g-n58s' or report.get('profile') != 'release' or
            report.get('kind') != 'os' or report.get('bringup_only') is not True or
            report.get('native_link_candidate') is not True or report.get('native_audio_candidate') is not True or
            report.get('native_storage_candidate') is not False or report.get('native_recovery_candidate') is not False or
            any(key in report for key in ('native_boot_settings_binding', 'native_root_preparation'))):
        raise ValueError('Select an explicit read-only Nano Link/audio development OS')
    path = Path(report['artifacts']['los'])
    image = _read(path, 0x400000)
    info = inspect(image)
    if report['build_id'] != info['build_id'] or report['native_link_image_sha256'] != info['sha256']:
        raise ValueError('Nano build receipt differs from its complete image')
    if (connection.get('transport') != 'nano4-native' or connection.get('native_storage') or
            connection.get('native_recovery') or not connection.get('port')):
        raise ValueError('Select the existing read-only Nano development OS')
    from tools.studio import nano4_setup_cache as cache
    from tools.link import nano4_native_os, nano4_monitor
    installed_observation = Path(cache.observation_report(installed_preparation))
    installed_report, installed_code, installed_extent = nano4_native_os._image(installed_observation)
    installed_source = Path(installed_preparation).parent/'artifacts/loader'
    source_report, source_code = nano4_monitor._artifacts(installed_source)
    root = Path(output).resolve()
    _guard(root)
    root.mkdir(parents=True, exist_ok=False)
    journal = root/'cycle.json'
    state = dict(format='linnet-n58-Link-RAM-cycle-v1', phase='selected', passed=False,
        device_NAND_writes=False, automatic_mutation_replay=False, build_report=str(Path(build_report).resolve()),
        candidate=info, previous_running_identity=connection['identity'],
        installed_build_id=installed_report['build_id'], installed_preparation=str(installed_preparation))
    def save(phase, **values):
        state.update(phase=phase, **values)
        _save(journal, state, durable=True)
    save('selected')
    session = None
    try:
        session, _, before = connect(port=connection['port'], deadline_seconds=10)
        if not _same(before, connection['identity']) or not before['healthy'] or not before['capabilities'] & 2:
            raise ValueError('Selected Nano software changed or cannot accept a RAM cycle')
        # A RAM build can differ from the installed image. Bind the preserved
        # source to the selected, validated installation before any transfer.
        import struct, zlib
        certificate=session.transport.device.control(0xc0,0xaa,length=64)
        words=struct.unpack_from('<14I',certificate,8)
        expected=(0x31524e4c,0x22000050,len(source_code),zlib.crc32(source_code),zlib.crc32(source_code))
        if tuple(words[:5])!=expected or words[5:7]!=(0,0) or words[13]:
            raise ValueError('Running Nano source differs from the selected installed package')
        progress('Checking the running baseline and retiring playback...')
        _quiet(session, before)
        baseline = _telemetry(session, before)
        save('baseline-verified', baseline=baseline)
        save('upload-attempted')
        progress('Uploading the complete candidate through Linnet Link...')
        reported = -1
        def uploaded(offset, total):
            nonlocal reported
            step=offset*10//total
            if step!=reported:
                reported=step
                progress(f'RAM transfer: {offset}/{total} bytes ({offset*100//total}%)')
        transfer = session.upload(image, image_path=path, progress=uploaded)
        save('verify-attempted', transfer=transfer)
        if session.verify() != hashlib.sha256(image).digest():
            raise RuntimeError('Nano verified different staged RAM image bytes')
        save('RAM-boot-attempted', transfer=transfer)
        progress('Starting the candidate in RAM...')
        try:
            session.boot_ram()
        except AmbiguousCommand as error:
            save('RAM-boot-ack-uncertain', detail=str(error))
        session.close(); session = None
        ready = wait_ready(port=connection['port'], expected=info, generation=before['generation']+1,
            library=True, timeout=600)
        save('candidate-ready', ready=ready)
        session, _, current = connect(port=connection['port'], deadline_seconds=10)
        if not _same(current, ready['identity']):
            raise ValueError('Candidate changed before its checks')
        progress('Checking live storage, audio, input, screen and library...')
        telemetry = _telemetry(session, current)
        if any(telemetry['library'][key] != baseline['library'][key] for key in ('tracks', 'library_sha256')):
            raise RuntimeError('The original media library differs in the RAM build')
        start = ui_state(session, current['generation'])
        selected = send_input(session, current, [(2,16),(2,0)])
        returned = send_input(session, current, [(2,1),(2,0)])
        if selected['ui']['scene'] == start['scene'] or returned['ui']['scene'] != start['scene']:
            raise RuntimeError('Select/Menu navigation did not complete and return')
        descriptor, pixels = session.capture_screen(current['generation'])
        (root/'candidate.png').write_bytes(png(pixels, descriptor['width'], descriptor['height']))
        _quiet(session, current)
        refreshed = decode(session.status())
        if not _same(current, refreshed) or not refreshed['capabilities'] & 8:
            raise RuntimeError('Candidate cannot perform the required controlled installed restart')
        save('candidate-verified', telemetry=telemetry, input=dict(start=start,selected=selected,returned=returned),
            screen=descriptor)
        save('installed-restart-attempted')
        progress('Restarting the exact installed firmware through Link...')
        try:
            session.reboot('normal')
        except AmbiguousCommand as error:
            save('installed-restart-ack-uncertain', detail=str(error))
        session.close(); session = None
        progress('Verifying the exact installed image and native storage...')
        execution = nano4_native_os.observe(installed_report, installed_code, installed_extent,
            wait_seconds=300, monitor=(source_report,source_code))
        if not execution['first_frame']:
            raise RuntimeError('Installed image has not presented its first frame')
        observations=execution['native_observations'][-1]['snapshots']
        storage=observations.get('storage',[])
        if len(storage)<14 or storage[1:3]!=[6,0] or storage[13]:
            raise RuntimeError('Installed image storage did not recover after reset')
        save('installed-startup-verified', installed_execution=execution)
        if keep_link_running:
            progress('Returning through the verified source and restoring the current Link candidate...')
            nano4_native_os.return_to_monitor(installed_source,installed_observation,root/'installed-return.json')
            native=nano4_native_os.launch(installed_source,build_report,root/'Link-restored.json')
            session,_,current=connect(port=connection['port'],deadline_seconds=30)
            if current['build_id']!=info['build_id'] or current['target_id']!='nano4g-n58s':
                raise RuntimeError('The current Link candidate did not return after installed verification')
            if current['image_sha256'] not in ('0'*64,info['sha256']):
                raise RuntimeError('Restored Link identity names different candidate bytes')
            expected_Link=dict(target_id='nano4g-n58s',profile='release',build_id=info['build_id'],
                sha256=current['image_sha256'])
            restored_generation=current['generation'];session.close();session=None
            wait_ready(port=connection['port'],expected=expected_Link,generation=restored_generation,
                library=True,timeout=600)
            session,_,current=connect(port=connection['port'],deadline_seconds=10)
            final=_telemetry(session,current)
            if any(final['library'][key]!=baseline['library'][key] for key in ('tracks','library_sha256')):
                raise RuntimeError('Media library changed across the complete reset/recovery cycle')
            save('complete',passed=True,restored_Link_identity=current,final_telemetry=final,native_return=native)
        else:
            save('complete',passed=True)
        return state
    except Exception as error:
        save('inspection-required', failed_phase=state['phase'], error=str(error))
        raise
    finally:
        if session is not None:
            session.close()
