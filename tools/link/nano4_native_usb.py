"""Read-only identification of a native Nano RAM kernel on the Apple driver.

This is connection evidence for Media Manager, never installation authority.
It sends no DFU download, mode change, reset, or storage command. Keep it
independent of developer build tools so the packaged app needs no compiler.
"""
import struct
import zlib

from .apple_dfu import AppleDFU, interfaces

_RECOVERY_PHASES = (
    'waiting', 'finding-boot-records', 'checking-boot-blocks', 'checking-recovery-records',
    'recovering-native-storage', 'rebuilding-original-storage', 'checking-legacy-storage', 'ready',
    'failed', 'preparing-original-checkpoint', 'scanning-leases', 'checking-data-pool',
    'publishing-first-lease', 'checking-first-lease', 'first-lease-ready', 'auditing-rollback',
    'checking-rollback-filesystem', 'checking-rollback-image', 'rollback-audit-ready',
    'closed-repair-required', 'dissolving-initial-pool', 'checking-dissolved-pool',
    'publishing-closed', 'closed-verified', 'checking-repair-filesystem',
    'checking-repair-image', 'checking-repair-boot-blocks', 'repairing-closed-records',
    'verifying-closed-repair',
    'checking-repaired-installation-records',
    'checking-capture-filesystem','capturing-recovery-file','recovery-plan-captured',
    'verifying-captured-recovery-map',
    'publishing-native-open',
    'publishing-native-active',
    'publishing-media-lease','media-request-ready',
    'reclaiming-superseded-metadata','reclaiming-unused-data',
    'evacuating-fragmented-data',
    'publishing-update-root',
    'staging-os-update',
    'checking-system-files',
    'clearing-unconfirmed-boot-attempt',
    'checking-boot-slot-images',
    'publishing-boot-attempt',
    'checking-os-recovery-image',
    'confirming-running-native-os',
    'copying-storage-baseline',
    'publishing-storage-baseline',
    'publishing-boot-record-maintenance',
    'rebuilding-secondary-boot-block', 'checking-maintenance-control',
    'reading-apple-writeback-plan', 'writing-apple-storage-checkpoint',
    'building-apple-writeback-plan', 'saving-apple-writeback-plan',
)

def _audio_state(raw):
    if len(raw)!=64 or raw[:8]!=b'LNN4AUD1':
        raise ValueError('Invalid native audio status')
    v=struct.unpack_from('<14I',raw,8)
    rates=(0,8000,11025,12000,16000,22050,24000,32000,44100,48000)
    command_valid=v[1] in (*rates,1,2) or 0x1000<=v[1]<0x1009
    if (v[0]>4 or not command_valid or v[2]>1 or v[4] not in rates or
            any(v[n]>1 for n in (5,6,7,13)) or v[8]>6 or v[9]>65536 or
            (v[0]==3 and not v[2]) or (v[5] and not v[4])):
        raise ValueError('Invalid native audio fields')
    # Public hardware reports omit command history, playback and media rate.
    return dict(driver_candidate=True,hardware_qualified=False,initialized=bool(v[5]),
                fault=v[8],dma_unsettled=bool(v[13]))


def _recovery_state(raw, capabilities=b''):
    if len(raw) != 64 or raw[:8] != b'LNN4RC01':
        raise ValueError('Invalid native recovery status')
    values = struct.unpack_from('<14I', raw, 8)
    if (values[0] >= len(_RECOVERY_PHASES) or values[6] > 1 or values[10] > 4 or
            not 4096 <= values[13] <= 0x100000):
        raise ValueError('Invalid native recovery state')
    state = dict(phase=values[0], phase_name=_RECOVERY_PHASES[values[0]], error=values[1], unsafe=bool(values[6]),
                 ownership=values[10], native_mount_phase=values[11], native_mount_error=values[12],
                 write_authority=False)
    # A read-only probe never supplies installation authority. Candidate code
    # capabilities are separate evidence; old images correctly stall index1.
    if capabilities:
        if len(capabilities) != 64 or capabilities[:8] != b'LNN4RC02':
            raise ValueError('Invalid native recovery capabilities')
        caps = struct.unpack_from('<14I', capabilities, 8)
        if (caps[0] not in (1,2,3) or caps[1] & ~(511 if caps[0]==3 else 255 if caps[0]==2 else 63) or
                caps[2] & ~(1023 if caps[0]>=2 else 511) or not 0 < caps[3] < 0xffffffff or
                caps[4] > 6 or caps[6] > 3 or caps[7] & ~7 or caps[11] > 9 or
                caps[12] != values[13] or caps[13] or
                (caps[2] & 1 and not caps[1] & 1) or (caps[2] & 2 and not caps[1] & 2) or
                ((caps[2] & 28 or caps[4] or caps[6]) and not caps[1] & 4) or
                (caps[2] & 64 and not caps[1] & 8) or (caps[2] & 128 and not caps[1] & 16) or
                (caps[2] & 256 and not caps[1] & 32) or
                (caps[2] & 512 and not caps[1] & 64) or
                ((caps[2] & 32 or caps[7] or caps[8]) and not caps[1] & 24)):
            raise ValueError('Invalid native recovery capability fields')
        state.update(capabilities=dict(initial_lease_candidate=bool(caps[1] & 1),
            rollback_audit=bool(caps[1] & 2), native_close_candidate=bool(caps[1] & 4),
            cold_close_repair_candidate=bool(caps[1] & 8), initial_root_repair_candidate=bool(caps[1] & 16),
            recovery_capture_candidate=bool(caps[1] & 32)),
            first_lease_verified=bool(caps[2] & 1), close_verified=bool(caps[2] & 16),
            cold_repair_verified=bool(caps[2] & 64), initial_root_repair_verified=bool(caps[2] & 128),
            recovery_plan_captured=bool(caps[2] & 256),source_epoch=caps[3])
        if caps[0]>=2:
            state['capabilities']['native_media_request_candidate']=bool(caps[1]&64)
            state['capabilities']['native_media_rotation_candidate']=bool(caps[1]&128)
            state['media_request_owner_open']=bool(caps[2]&512)
        state['capabilities']['media_failure_diagnostics']=bool(caps[0]==3 and caps[1]&256)
    return state


def _identity_table_crc32(*, codec_cached=False):
    """Independent checksum of the N58 ARM memory contract, not a NAND map."""
    entries = []
    for section in range(4096):
        address = section << 20
        if 0x08000000 <= address < 0x08400000:
            entry = address | 0x40e
        elif codec_cached and 0x09500000 <= address < 0x09800000:
            entry = address | 0x41e
        elif 0x08400000 <= address < 0x0a000000:
            entry = address | (0x9412 if address == 0x08700000 else 0x1412)
        elif address == 0x22000000:
            entry = address | 0x1402
        elif 0x38000000 <= address < 0x3e000000:
            entry = address | 0x412
        else:
            entry = 0
        entries.append(entry)
    return zlib.crc32(struct.pack('<4096I', *entries))


def _memory_policy(control, raw):
    """Validate the live policy certificate; connection evidence only."""
    if len(raw) != 64 or raw[:8] != b'LNN4MEM1':
        return None
    words = struct.unpack_from('<14I', raw, 8)
    if words[0] != control or words[2:4] != (1, 0):
        return None
    if words[4] == 2:
        baseline = words[10]
        if (baseline & 0x32001085 or control != baseline | 0x00801005 or
                words[5:8] != (0x08700000, 0, 1) or
                words[8] != words[9] or words[8] not in (_identity_table_crc32(),_identity_table_crc32(codec_cached=True)) or
                words[11:14] != (0x08700000, 16384, 1)):
            return None
        return dict(mode='identity-mmu-dcache', baseline=baseline)
    if words[4] == 0 and not control & 0x32000085 and control & 0x1000:
        return dict(mode='physical-icache', baseline=control & ~0x1000)
    return None


def probe():
    """Recognize one native RAM kernel; stock DFU or ambiguity returns None."""
    try:
        rows = interfaces(pids=(0x1225,))
        if len(rows) != 1:
            return None
        with AppleDFU(rows[0]['path'], pids=(0x1225,)) as device:
            descriptor = device.control(0x80, 6, value=0x100, length=18, timeout_ms=1000)
            if (len(descriptor)!=18 or descriptor[8:14] not in (bytes.fromhex('ac0525120113'),bytes.fromhex('ac0525120213'),bytes.fromhex('ac0525120313'),bytes.fromhex('ac0525120413')) or descriptor[16]):
                return None
            hello = device.control(0xc0, 0xa0, length=64, timeout_ms=1000)
            if hello[:8] not in (b'LNN4OS01', b'LNN4BT01'):
                return None
            if descriptor[12:14]==bytes.fromhex('0413') and hello[:8]!=b'LNN4BT01':
                return None
            pc, sp, control, frame, vectors, extent = struct.unpack_from('<6I', hello, 40)
            if (not 0x08000000 <= pc < 0x08400000 or not 0x08000000 <= sp < 0x08400000 or
                    sp & 7 or control & 0x32000080 or vectors != 0x08000000 or
                    not 64 <= extent <= 0x00400000 or not any(hello[8:40])):
                return None
            if control & 0x1005:
                raw = device.control(0xc0, 0xac, length=64, timeout_ms=1000)
                if _memory_policy(control, raw) is None:
                    return None
            def words(request):
                raw = device.control(0xc0, request, length=64, timeout_ms=1000)
                return struct.unpack_from('<14I', raw, 8)
            core, display, storage, motion = (words(request) for request in (0xa1, 0xa4, 0xa6, 0xa8))
            recovery = None
            audio = None
            if hello[:8] == b'LNN4OS01':
                try:
                    raw=device.control(0xc0,0xbf,length=64,timeout_ms=1000)
                except (OSError,RuntimeError,ValueError):
                    raw=b''
                if len(raw)==64 and raw[:8]==b'LNN4AUD1':audio=_audio_state(raw)
            if hello[:8] == b'LNN4BT01':
                try:
                    raw = device.control(0xc0, 0xbb, length=64, timeout_ms=1000)
                except (OSError, RuntimeError, ValueError):
                    raw = b''  # Earlier Boot candidates correctly stall it.
                if len(raw) == 64 and raw[:8] == b'LNN4RC01':
                    try:
                        capabilities = device.control(0xc0, 0xbb, index=1, length=64, timeout_ms=1000)
                    except (OSError, RuntimeError, ValueError):
                        capabilities = b''
                    recovery = _recovery_state(raw, capabilities)
    except (OSError, RuntimeError, ValueError, struct.error):
        # Stock BootROM correctly stalls this vendor request. A disappearing
        # or busy interface must not be reclassified as a verified RAM boot.
        return None
    return dict(target_id='nano4g-n58s', image_kind='os' if hello[:8] == b'LNN4OS01' else 'boot',
                execution_role='recovery-candidate' if recovery is not None else 'kernel',
                recovery=recovery,audio=audio,
                bringup_only=True, installation_qualified=False,
                first_frame=bool(frame), timer_valid=bool(core[6]), sdram_valid=bool(core[7]),
                unexpected_irqs=core[2], frames_completed=display[7], display_failures=display[8],
                mapper_ready=storage[9] == 5, block_ready=bool(storage[0]),
                storage_errors=storage[6], motion_valid=bool(motion[7]), motion_error=motion[1])
