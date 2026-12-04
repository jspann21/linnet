"""Observe one installed native startup and recover its exact failed attempt.

No reset, upload or install is submitted here. Selection only latches the
dedicated kernel; its native owner performs and verifies the RESET journal.
"""
import time


def progress_message(identity, native):
    """Describe the phase already reported by the installed owner; no I/O."""
    phases = {
        1: 'Finding the Nano startup records…',
        2: 'Verifying the Nano recovery records…',
        3: 'Verifying the recovery map and storage context…',
        4: 'Checking the native storage journal and data…',
        6: 'Checking Apple storage. Keep USB connected…',
        36: 'Preparing the storage lease for startup…',
        38: 'Reclaiming storage journal space…',
        39: 'Checking available media storage…',
        43: 'Verifying the installed system files…',
        45: 'Reading and verifying the installed Linnet image…',
        46: 'Recording the verified Linnet startup attempt…',
        47: 'Verifying the installed recovery image…',
        48: 'Confirming persistent Linnet startup…',
        49: 'Copying and verifying storage data…',
        50: 'Publishing verified storage data…',
        51: 'Reclaiming startup record space…',
        52: 'Rebuilding verified startup records…',
        53: 'Checking native storage maintenance…',
        54: 'Checking storage before the Apple handoff…',
        55: 'Verifying the Apple storage handoff…',
        56: 'Preparing the verified Apple storage handoff…',
        57: 'Saving the verified Apple storage handoff…',
        58: 'Reclaiming space for Linnet startup…',
        59: 'Restoring verified startup records…',
        60: 'Checking interrupted startup records…',
    }
    if native.get('phase') in phases:
        return phases[native['phase']]
    if native.get('startup_confirmed'):
        return 'Verifying startup confirmation…'
    return ('The installed bootloader is checking storage…' if identity.get('image_kind') == 'boot'
            else 'The installed OS is checking storage…')


class NativeStartupRecovered(RuntimeError):
    def __init__(self, diagnostics):
        self.diagnostics=diagnostics
        super().__init__('The new Nano OS did not confirm startup. Its failed attempt was recovered; keep USB connected for repair.')


def wait_ready(*,port,expected,generation,installation_id,recovery_build_id,
               recovery_sha256,timeout=1800,progress=lambda message:None,
               cancelled=None,observation=None,save=lambda:None):
    """Require fresh exact identity and native recovery, preserving one-shot state.

    ``observation`` belongs to the caller's durable transaction. ``save`` must
    persist it before selection; saved phases never establish device success.
    """
    from tools.studio.nano4_native_update import OS_PROFILES
    from . import campaign
    from .nano4_link import recovery_job_state, recovery_media_failure_diagnostics, select_recovery
    from .nano4_native_os import NativeStartupFault
    from .session import AmbiguousCommand
    def digest(value):
        return (isinstance(value,str) and len(value)==64 and
                all(c in '0123456789abcdef' for c in value) and value not in ('0'*64,'f'*64))
    if (not isinstance(port,str) or not port.startswith('apple:') or
            expected.get('target_id')!='nano4g-n58s' or expected.get('profile') not in OS_PROFILES or
            not all(digest(v) for v in (installation_id,recovery_build_id,recovery_sha256,expected.get('build_id'),expected.get('sha256'))) or
            type(generation) is not int or not 0<generation<0xffffffff or not 0<timeout<=1800):
        raise ValueError('Native startup requires exact installation, image, recovery and attempt bindings')
    journal=observation if observation is not None else {}
    deadline=time.monotonic()+timeout
    last_observation=None;last_message=None
    def record(phase,**values):
        journal.update(phase=phase,**values);save()
    def observed(value):
        nonlocal last_observation,last_message
        identity=value['identity'];native=value.get('native_storage') or value.get('native_recovery') or {}
        signature=(identity.get('image_kind'),identity.get('generation'),identity.get('healthy'),
            native.get('state'),native.get('phase'),native.get('root_generation'),native.get('boot_generation'),
            native.get('root_masks'),native.get('startup_confirmed'),native.get('error'))
        if signature!=last_observation:
            record('observing-startup',last_observation=value);last_observation=signature
        message=progress_message(identity,native)
        if message!=last_message:progress(message);last_message=message
    def recovered(session,identity,live):
        if identity.get('build_id')!=recovery_build_id:
            raise ValueError('The recovery executable changed during native startup')
        if not live['root_selected']:
            return
        if (live['installation_id']!=installation_id or live['recovery_build_id']!=recovery_build_id or
                live['recovery_sha256']!=recovery_sha256):
            raise ValueError('The recovered Root differs from this native startup transaction')
        if live['unsafe'] or live['error']:
            diagnostics=recovery_media_failure_diagnostics(session, identity, live)
            if live['error']==44:
                from .nano4_link import recovery_namespace_state
                try:diagnostics['namespace']=recovery_namespace_state(session,identity)
                except (OSError,RuntimeError,ValueError) as error:
                    diagnostics['namespace_unavailable']=str(error)
            record('recovery-stopped',recovery=live,diagnostics=diagnostics)
            raise RuntimeError('Nano startup stopped while checking storage (error '+str(live['error'])+
                               '). Keep USB connected; diagnostics have been saved.')
        cold=(live['attempt_pending'] and live['boot_generation']==generation and live['source_epoch']==1)
        if cold:
            try:
                job=recovery_job_state(session,identity)
            except (AmbiguousCommand,OSError,TimeoutError) as error:
                # JOB is a read-only observation. End this campaign session
                # and reconnect under its original identity/deadline; never
                # resubmit selection, restart or accepted installation work.
                record('recovery-status-read-uncertain',detail=str(error))
                raise TimeoutError('Read-only Nano recovery status was interrupted; reconnect to inspect') from error
            if job['state']==0 and not journal.get('selection_attempted'):
                record('recovery-selection-attempted',selection_attempted=True,recovery=live)
                progress('The new OS did not start. Selecting native recovery automatically…')
                try:
                    select_recovery(session,identity)
                except AmbiguousCommand as error:
                    record('recovery-selection-ack-uncertain',detail=str(error))
                    raise
                record('recovery-selected')
            elif job['state'] not in (0,1):
                raise RuntimeError('Another native recovery operation owns the failed startup')
        if (live['boot_generation']==generation+1 and not live['attempt_pending'] and
                live['candidate_slot']==255 and live['phase']==7 and live['ownership']==3 and
                live['mirrors_pristine'] and live['native_recovered']):
            diagnostic=dict(format='linnet-n58-native-startup-recovered-v1',identity=identity,
                            recovery=live,fault=journal.get('fault'),physical_intervention=False)
            record('failed-startup-recovered',diagnostics=diagnostic)
            raise NativeStartupRecovered(diagnostic)
    progress('Waiting for your Nano to reconnect. Keep USB connected…')
    while time.monotonic()<deadline:
        try:
            result=campaign.wait_ready(port=port,expected=dict(expected,startup_diagnostics=True),generation=generation,
                timeout=min(600,deadline-time.monotonic()),cancelled=cancelled,
                progress=observed,native_recovery_handler=recovered)
        except NativeStartupFault as error:
            record('startup-fault-observed',fault=error.diagnostics)
            progress('Captured the new OS startup fault. Waiting for native recovery…')
            continue
        except AmbiguousCommand:
            if journal.get('phase')!='recovery-selection-ack-uncertain':
                raise
            # Reconnect to inspect the selected job; never repeat selection.
            continue
        except TimeoutError:
            if time.monotonic()<deadline:
                progress('Still checking the installed startup. The reboot has not been repeated.')
                continue
            raise
        native=result.get('native_storage',{})
        if (native.get('installation_id')!=installation_id or native.get('recovery_build')!=recovery_build_id or
                native.get('recovery_sha256')!=recovery_sha256 or native.get('root_masks')!=0x707 or
                native.get('attempt_pending') or not native.get('startup_confirmed') or
                not native.get('native_write_candidate_ready')):
            raise RuntimeError('Native startup lacks its exact confirmed installation and recovery')
        record('confirmed',identity=result['identity'],native_storage=native)
        return result
    raise TimeoutError('Native startup observation expired; inspect its saved transaction before another action')
