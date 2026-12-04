"""Developer RAM entry of the real N58 Boot/OS through the Windows Apple driver.

Accept only explicit raw bring-up build reports. No NAND writes or ordinary
installer admission. Preserve and authenticate the resident SRAM return image.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import time
import zlib

from tools.link.apple_dfu import AppleDFU, interfaces
from tools.link.nano4_monitor import _artifacts, _hardware_idle, _output, connect, upload
from tools.link.nano4_monitor import hello as monitor_hello
from tools.studio.targets import ROOT
from tools.studio.build import run, toolchain
from tools.link.nano4_native_usb import _memory_policy


class NativeStartupFault(RuntimeError):
    def __init__(self,diagnostics):
        self.diagnostics=diagnostics
        super().__init__('Native Nano startup panic '+str(diagnostics['panic']['reason'])+
                         ', detail '+str(diagnostics['panic']['pc']))


def decode_update_fault(mailbox, *, expected_build, expected_generation=None, expected_update=None):
    """Decode the first inactive-slot failure, before its FAT context is abandoned."""
    if not isinstance(mailbox, bytes) or len(mailbox) != 4096:
        raise ValueError('Select one complete retained Nano mailbox')
    wire = mailbox[0xa40:0xbe0]
    if wire[:8] == b'LNN4UPF1' and struct.unpack_from('<2I',wire,8) == (2,416):
        return _decode_update_metadata_fault(wire,expected_build=expected_build,
            expected_generation=expected_generation,expected_update=expected_update)
    if (wire[:8] != b'LNN4UPF1' or struct.unpack_from('<2I',wire,8) != (1,416) or
            wire[16:48].hex() != expected_build or
            zlib.crc32(wire[:412]) != struct.unpack_from('<I',wire,412)[0]):
        raise ValueError('Retained Nano update failure is incomplete or belongs to another build')
    names = ('source_epoch','recovery_phase','recovery_error','unsafe','time_us','update_phase',
        'update_error','bytes','offset','chunk','slot','update_flags','FAT_result','FAT_transferred',
        'FAT_state','FAT_epoch','FAT_generation','FAT_mounted','adapter_flags','adapter_op',
        'adapter_sectors','adapter_completed','adapter_rotation_epoch','adapter_generation',
        'io_epoch','io_flags','io_op','io_completed','io_result_error','io_result_detail',
        'io_result_sectors','io_result_flags','mutation_phase','mutation_error','mutation_flags',
        'mutation_head_phase','mutation_member','mutation_unit','mutation_page','mutation_lpn',
        'mutation_generation','backend_operation','backend_ce','backend_row','backend_status',
        'publication_phase','publication_error','snapshot_parts','HEAD_generation','verified_leases',
        'publication_flags','metadata_phase','metadata_error','metadata_flags','native_phase',
        'native_error','committed_pages','baseline_logs','update_epoch','site','known_owners','update_generation',
        'adapter_root_matches')
    values = dict(zip(names,struct.unpack_from('<63I',wire,160)))
    generation = struct.unpack_from('<I',wire,156)[0]
    image = wire[112:144].hex()
    digest_available = any(wire[112:144])
    if (values['site'] not in (1,2,3) or
            expected_generation is not None and generation != expected_generation or
            not digest_available and values['site'] != 1):
        raise ValueError('Retained Nano update failure belongs to another attempt or has no target binding')
    if expected_update is not None:
        checks = dict(installation_id=wire[48:80].hex(),root_sha256=wire[80:112].hex(),
                      bytes=values['bytes'],slot=values['slot'])
        if digest_available: checks['image_sha256'] = image
        if any(expected_update.get(key) != value for key,value in checks.items()):
            raise ValueError('Retained Nano failure differs from the accepted update')
    if values['FAT_result'] & 0x80000000:values['FAT_result'] -= 1 << 32
    return dict(format='linnet-n58-retained-update-failure-v1',build_id=expected_build,
        site_name={1:'stage-admission-refused',2:'staging-failed-before-drain',3:'prepared-stage-retirement-refused'}[values['site']],
        installation_id=wire[48:80].hex(),root_sha256=wire[80:112].hex(),
        image_sha256=image if digest_available else None,target_digest_available=digest_available,
        observed_root_generation=struct.unpack_from('<Q',wire,144)[0],
        observed_boot_generation=struct.unpack_from('<I',wire,152)[0],running_generation=generation,
        sha256=hashlib.sha256(wire).hexdigest(),diagnostic_only=True,write_authority=False,**values)


def _decode_update_metadata_fault(wire,*,expected_build,expected_generation,expected_update):
    if (wire[16:48].hex()!=expected_build or
            zlib.crc32(wire[:412])!=struct.unpack_from('<I',wire,412)[0]):
        raise ValueError('Retained update metadata failure is corrupt or belongs to another build')
    names=('site','source_epoch','recovery_phase','recovery_error','publication_phase','publication_error',
        'failed_phase','member','index','snapshot_parts','lease_phase','physical_bytes','backend_operation',
        'backend_ce','backend_row','backend_status','stage','read_pass','first_pass','sample_mask',
        'first_difference','difference','bytes','slot','update_epoch','offset','chunk',
        'verified_base_0','verified_base_1','verified_base_2','verified_leases')
    values=dict(zip(names,struct.unpack_from('<31I',wire,160)))
    generation=struct.unpack_from('<I',wire,156)[0]
    if (not generation or expected_generation is not None and generation!=expected_generation or
            values['site']!=4 or values['recovery_error']!=46 or
            (values['publication_phase'],values['publication_error'],values['failed_phase'])!=(7,2,2) or
            values['member']>=3 or not 1<=values['snapshot_parts']<=64 or values['lease_phase']>1 or
            values['index']>=(1 if values['lease_phase'] else values['snapshot_parts']) or
            values['physical_bytes'] not in (4224,4314) or values['backend_operation']!=1 or
            values['backend_ce']>=4 or not 128<=values['backend_row']<8192*128 or values['backend_status']!=85 or
            values['backend_row']%128!=(values['snapshot_parts'] if values['lease_phase'] else values['index']) or
            values['slot']>=2 or not 128<=values['bytes']<=4*1024*1024 or
            values['offset']>values['bytes'] or values['chunk']>16384 or
            not values['source_epoch'] or not values['update_epoch'] or values['verified_leases']>7 or
            any(values['verified_base_'+str(n)]>values['snapshot_parts'] for n in range(3))):
        raise ValueError('Retained update metadata failure has inconsistent ownership or publication')
    for start in (16,48,80,112,284,316):
        if wire[start:start+32] in (bytes(32),b'\xff'*32):
            raise ValueError('Retained update metadata failure lacks a complete identity or digest')
    stage=values['stage'];read_pass=values['read_pass'];first=values['first_pass'];mask=values['sample_mask']
    if (stage not in (1,2,5,6) or mask&~255 or mask&15 & (mask>>4) or
            stage==1 and (read_pass or first or mask or any(wire[348:412])) or
            stage!=1 and not 1<=read_pass<=4 or not 0<=first<=read_pass or
            mask&~((1<<read_pass)-1|((1<<read_pass)-1)<<4) or
            bool(first)!=bool(mask&240) or
            first and (not mask&(1<<(first+3)) or not any(wire[380:412])) or
            not first and any(wire[380:412]) or
            stage==5 and (read_pass<2 or not mask&(1<<(read_pass+3)) or (mask>>4).bit_count()<2)):
        raise ValueError('Retained update metadata failure has inconsistent samples')
    def difference(value,present):
        if value==0xffffffff:return None
        if not present or value&0xffff>=values['physical_bytes'] or (value>>16)&255==value>>24:
            raise ValueError('Retained metadata difference is outside the sampled page')
        return dict(byte=value&0xffff,expected=(value>>16)&255,actual=value>>24)
    first_difference=difference(values.pop('first_difference'),bool(first))
    final_difference=difference(values.pop('difference'),bool(read_pass))
    if bool(first)!=bool(first_difference):
        raise ValueError('Retained metadata first sample lacks its difference')
    installation=wire[48:80].hex();root=wire[80:112].hex();image=wire[112:144].hex()
    if expected_update is not None and any(expected_update.get(k)!=v for k,v in
            dict(installation_id=installation,root_sha256=root,image_sha256=image,
                 bytes=values['bytes'],slot=values['slot']).items()):
        raise ValueError('Retained metadata failure differs from the accepted update')
    return dict(format='linnet-n58-retained-update-failure-v2',site_name='metadata-program-verification',
        build_id=expected_build,installation_id=installation,root_sha256=root,image_sha256=image,
        target_digest_available=True,observed_root_generation=struct.unpack_from('<Q',wire,144)[0],
        observed_boot_generation=struct.unpack_from('<I',wire,152)[0],running_generation=generation,
        stage_name={1:'source-before-program',2:'source-after-readback',5:'repeated-metadata-readback-mismatch',
                    6:'insufficient-pristine-metadata-samples'}[stage],
        expected_encoded_sha256=wire[284:316].hex(),source_sha256=wire[316:348].hex(),
        readback_sha256=wire[348:380].hex() if read_pass else None,
        first_readback_sha256=wire[380:412].hex() if first else None,
        first_difference=first_difference,rejecting_difference=final_difference,
        sha256=hashlib.sha256(wire).hexdigest(),diagnostic_only=True,write_authority=False,**values)


def decode_storage_fault(mailbox, *, expected_build, expected_generation=None):
    """Decode the first storage failure (op4 is C1); no replay authority."""
    if not isinstance(mailbox, bytes) or len(mailbox) != 4096:
        raise ValueError('Select one complete retained Nano mailbox')
    wire = mailbox[0xa40:0xbe0]
    version, size = struct.unpack_from('<2I', wire, 8)
    if (wire[:8] != b'LNN4SIO1' or version not in (1, 2, 3, 4, 5) or size != 416 or
            wire[16:48].hex() != expected_build or any(wire[120:128]) or
            version == 1 and any(wire[304:412]) or
            zlib.crc32(wire[:412]) != struct.unpack_from('<I', wire, 412)[0]):
        raise ValueError('Retained Nano storage failure is incomplete or belongs to another build')
    if version == 5:
        parent = decode_media_fault(mailbox, expected_build=expected_build, expected_generation=expected_generation)
        return _decode_storage_metadata_fault(wire, expected_build, expected_generation, parent)
    if version in (3, 4):
        return _decode_storage_metadata_fault(wire, expected_build, expected_generation)
    names = ('generation', 'time_us', 'ATA_status', 'callback_status', 'op', 'sectors',
             'source_epoch', 'phase', 'error', 'unsafe', 'source_active', 'source_unsafe',
             'io_opened', 'io_busy', 'io_pending', 'io_mutating', 'io_fenced', 'io_unsafe',
             'io_op', 'io_completed', 'io_result_error', 'io_result_detail', 'io_result_sectors',
             'io_result_fenced', 'io_result_unsafe', 'fat_bound', 'fat_pending', 'fat_issued',
             'fat_poisoned', 'fat_waiting_rotation', 'fat_completed', 'fat_rotation_epoch',
             'publication_phase', 'publication_error', 'snapshot_parts', 'HEAD_generation',
             'verified_leases', 'metadata_active', 'metadata_complete', 'metadata_paused',
             'metadata_verified', 'metadata_erased', 'mount_phase', 'mount_error')
    values = dict(zip(names, struct.unpack_from('<44I', wire, 128)))
    if (not values['generation'] or not values['ATA_status'] or
            expected_generation is not None and values['generation'] != expected_generation):
        raise ValueError('Retained Nano storage failure belongs to another attempt')
    if values['callback_status'] & 0x80000000: values['callback_status'] -= 1 << 32
    if version == 2:
        transaction_names = ('transaction_phase', 'transaction_error', 'transaction_active',
            'transaction_complete', 'transaction_unsafe', 'transaction_adopted', 'transaction_verified',
            'transaction_generation', 'transaction_member', 'transaction_head_phase', 'transaction_epoch',
            'transaction_lpn', 'transaction_sequence', 'transaction_unit', 'transaction_page',
            'io_slot', 'io_slice', 'io_stop', 'backend_operation', 'backend_ce', 'backend_row',
            'transaction_pending_owner', 'transaction_previous_owner', 'publication_head_failed',
            'backend_status', 'transaction_target_ce', 'transaction_target_row')
        values.update(zip(transaction_names, struct.unpack_from('<27I', wire, 304)))
    return dict(format=f'linnet-n58-retained-storage-failure-v{version}', build_id=expected_build,
                installation_id=wire[48:80].hex(), root_sha256=wire[80:112].hex(),
                root_generation=struct.unpack_from('<Q', wire, 112)[0], **values,
                diagnostic_only=True, write_authority=False)


def _decode_storage_metadata_fault(wire, build, generation, parent=None):
    version=struct.unpack_from('<I',wire,8)[0]
    names = ('generation','time_us','ATA_status','callback_status','op','sectors',
             'source_epoch','phase','error','unsafe')
    values = dict(zip(names, struct.unpack_from('<10I', wire, 128)))
    fields = ('backend_operation','backend_ce','backend_row','backend_status','physical_bytes',
              'stage','read_pass','first_pass','sample_mask','difference','first_difference')
    values.update(zip(fields,struct.unpack_from('<11I',wire,220)))
    if version == 5:
        fields = ('member','index','snapshot_parts','failed_phase','baseline_merged')
        values.update(zip(fields,struct.unpack_from('<5I',wire,200)))
        values['nonce'] = wire[168:200].hex()
        if (parent is None or values['error'] not in (46,64) or values['op'] != 4 or values['sectors'] or
                values['ATA_status'] != 2 or values['callback_status'] != (-values['error'] & 0xffffffff) or
                values['member'] >= 3 or not values['index'] < values['snapshot_parts'] <= 64 or
                values['failed_phase'] != 2 or values['baseline_merged'] != int(values['error'] == 64) or
                values['backend_row'] % 128 != values['index'] or parent['verified_leases'] or
                parent['publication_active'] or parent['publication_complete'] or not parent['job_started'] or
                (parent['publication_phase'],parent['publication_error']) != (7,2) or
                parent['installation_id'] != wire[48:80].hex() or parent['root_sha256'] != wire[80:112].hex() or
                parent['root_generation'] != struct.unpack_from('<Q',wire,112)[0] or
                any(parent[k] != values[k] for k in ('nonce','generation','source_epoch','phase','error','unsafe',
                    'backend_operation','backend_ce','backend_row','backend_status'))):
            raise ValueError('Retained BASE program differs from the terminal maintenance failure')
    else:
        fields = ('transaction_phase','transaction_error','transaction_flags','transaction_generation',
                  'transaction_member','transaction_head_phase','transaction_epoch','transaction_lpn',
                  'transaction_sequence','transaction_unit','transaction_page','io_slot','io_slice')
        values.update(zip(fields,struct.unpack_from('<13I',wire,168)))
        if (values['op'] != 2 or not 0 < values['sectors'] <= 256 or values['error'] != 47 or
                values['transaction_epoch'] != values['source_epoch'] or
                (values['transaction_phase'],values['transaction_error']) != (7,2) or values['transaction_flags'] or
                not 0 < values['transaction_generation'] < 128 or values['transaction_member'] >= 3 or
                values['transaction_head_phase'] != 1 or values['transaction_unit'] >= 80 or
                values['transaction_page'] >= 128 or values['io_slot'] >= 2 or values['io_slice'] > 256):
            raise ValueError('Retained storage metadata failure has inconsistent ownership')
    if (not values['generation'] or generation is not None and generation != values['generation'] or
            not values['ATA_status'] or values['phase'] != 8 or values['unsafe'] or not values['source_epoch'] or
            values['backend_operation'] != 1 or values['backend_ce'] >= 4 or
            not 128 <= values['backend_row'] < 8192*128 or values['backend_status'] != 85 or
            values['physical_bytes'] not in (4224,4314) or any(wire[402:404]) or any(wire[408:412]) or
            version==3 and any(wire[404:408]) or
            not struct.unpack_from('<Q',wire,112)[0] or
            any(wire[n:n+32] in (bytes(32),b'\xff'*32) for n in (16,48,80,264,296))):
        raise ValueError('Retained storage metadata failure has inconsistent ownership')
    stage=values['stage'];read_pass=values['read_pass'];first=values['first_pass'];mask=values['sample_mask']
    completion=struct.unpack_from('<I',wire,404)[0] if version>=4 else None
    if version>=4 and ((stage==1 and completion) or (stage!=1 and (not completion&64 or completion&1))):
        raise ValueError('Retained metadata program completion status is inconsistent')
    if (stage not in (1,2,5,6) or mask & ~255 or mask & 15 & (mask >> 4) or
            stage == 1 and (read_pass or first or mask or any(wire[328:402])) or
            stage != 1 and not 1 <= read_pass <= 4 or not 0 <= first <= read_pass or
            mask & ~((1 << read_pass)-1 | ((1 << read_pass)-1) << 4) or
            bool(first) != bool(mask & 240) or
            first and (not mask & (1 << (first+3)) or not any(wire[360:392])) or
            not first and any(wire[360:392]) or
            stage == 5 and (read_pass < 2 or not mask & (1 << (read_pass+3)) or (mask >> 4).bit_count() < 2)):
        raise ValueError('Retained storage metadata failure has inconsistent samples')
    def difference(value, present):
        if value == 0xffffffff:
            return None
        if not present or value & 0xffff >= values['physical_bytes'] or (value >> 16) & 255 == value >> 24:
            raise ValueError('Retained storage difference is outside the sampled page')
        return dict(byte=value & 0xffff,expected=(value >> 16) & 255,actual=value >> 24)
    first_difference=difference(values.pop('first_difference'),bool(first))
    final_difference=difference(values.pop('difference'),bool(read_pass))
    if bool(first) != bool(first_difference):
        raise ValueError('Retained storage first sample lacks its difference')
    if values['callback_status'] & 0x80000000:
        values['callback_status'] -= 1 << 32
    return dict(format=f'linnet-n58-retained-storage-failure-v{version}',build_id=build,
                installation_id=wire[48:80].hex(),root_sha256=wire[80:112].hex(),
                root_generation=struct.unpack_from('<Q',wire,112)[0],
                expected_encoded_sha256=wire[264:296].hex(),source_sha256=wire[296:328].hex(),
                readback_sha256=wire[328:360].hex() if read_pass else None,
                first_readback_sha256=wire[360:392].hex() if first else None,
                raw_metadata=wire[392:402].hex() if read_pass else None,
                first_difference=first_difference,rejecting_difference=final_difference,
                program_completion_status=completion,
                diagnostic_only=True,write_authority=False,**values)


def decode_media_fault(mailbox, *, expected_build, expected_generation=None):
    """Retained terminal C1 diagnostics; never a successful flush or resume grant."""
    if not isinstance(mailbox, bytes) or len(mailbox) != 4096:
        raise ValueError('Select one complete retained Nano mailbox')
    wire = mailbox[0xc00:0xd40]
    if (wire[:8] != b'LNN4MCF1' or struct.unpack_from('<2I', wire, 8) != (1, 320) or
            wire[16:48].hex() != expected_build or any(wire[312:316]) or
            zlib.crc32(wire[:316]) != struct.unpack_from('<I', wire, 316)[0]):
        raise ValueError('Retained Nano maintenance failure is incomplete or belongs to another build')
    generation, epoch = struct.unpack_from('<2I', wire, 120)
    names = ('phase', 'error', 'unsafe', 'goal', 'result', 'rounds', 'drain_remaining',
             'drain_merge_pending', 'source_active', 'source_unsafe', 'io_busy', 'io_pending',
             'io_mutating', 'io_fenced', 'io_unsafe', 'metadata_phase', 'metadata_error',
             'metadata_active', 'metadata_complete', 'metadata_erased', 'data_phase',
             'data_error', 'data_active', 'data_complete', 'data_erased', 'cleanup_round',
             'publication_phase', 'publication_error', 'publication_active',
             'publication_complete', 'verified_leases', 'backend_operation', 'backend_ce',
             'backend_row', 'backend_status', 'dma_idle', 'media_resume', 'job_started')
    values = dict(zip(names, struct.unpack_from('<38I', wire, 160)))
    if (not generation or not epoch or values['phase'] != 8 or not values['error'] or
            values['result'] != 4 or expected_generation is not None and generation != expected_generation):
        raise ValueError('Retained Nano maintenance failure belongs to another attempt')
    return dict(format='linnet-n58-retained-media-failure-v1', build_id=expected_build,
                installation_id=wire[48:80].hex(), root_sha256=wire[80:112].hex(),
                root_generation=struct.unpack_from('<Q', wire, 112)[0], generation=generation,
                source_epoch=epoch, nonce=wire[128:160].hex(), **values,
                diagnostic_only=True, write_authority=False)


def decode_merge_fault(mailbox, *, expected_build, expected_generation=None):
    """Decode the first failed merge sample, bound to its terminal C1 record."""
    parent = decode_media_fault(mailbox, expected_build=expected_build,
                                expected_generation=expected_generation)
    wire = mailbox[0xec0:0x1000]
    version, size = struct.unpack_from('<2I', wire, 8)
    if (parent['error'] != 64 or wire[:8] != b'LNN4MGF1' or
            version not in (1, 2) or size != 320 or
            wire[16:48].hex() != parent['build_id'] or
            wire[48:80].hex() != parent['root_sha256'] or wire[80:112].hex() != parent['nonce'] or
            wire[112:128] != mailbox[0xc70:0xc80] or
            wire[304:308] != mailbox[0xd3c:0xd40] or
            zlib.crc32(wire[:316]) != struct.unpack_from('<I', wire, 316)[0]):
        raise ValueError('Retained merge failure is incomplete or belongs to another maintenance attempt')
    names = ('event_prior', 'phase', 'error', 'detail', 'page', 'logical', 'target', 'merge_epoch',
             'flags', 'destination_0', 'destination_1', 'destination_2', 'destination_3',
             'physical_bytes', 'deadline_us', 'sample_time_us', 'difference')
    values = dict(zip(names, struct.unpack_from('<17I', wire, 128)))
    event_prior = values.pop('event_prior')
    event, prior = event_prior >> 16, event_prior & 0xffff
    if (not 1 <= event <= 7 or values['flags'] & 256 and values['physical_bytes'] not in (4224, 4314) or
            values['flags'] & 128 and values['page'] > 512):
        raise ValueError('Retained merge failure has an inconsistent geometry or boundary')
    destinations = [values.pop('destination_'+str(n)) for n in range(4)]
    difference = values.pop('difference')
    backend = None
    if version == 1:
        if values['flags'] & (8192 | 16384) or any(wire[206:208]):
            raise ValueError('Legacy merge failure contains unversioned backend evidence')
    else:
        stage, read_pass = wire[206:208]
        ce = values['page'] & 3
        if (event != 1 or prior != 3 or values['error'] != 2 or values['phase'] != 8 or
                values['flags'] & (128 | 256 | 4096 | 8192) != (128 | 256 | 4096 | 8192) or
                values['flags'] & (512 | 1024 | 2048) or values['page'] >= 512 or
                values['merge_epoch'] != parent['source_epoch'] or
                any(not 0 < block < 8192 for block in destinations) or
                (parent['backend_operation'], parent['backend_ce'], parent['backend_row'], parent['backend_status']) !=
                (1, ce, destinations[ce]*128+values['page']//4, 85) or
                not (stage == 1 and read_pass == 0 or 2 <= stage <= 4 and 1 <= read_pass <= 2)):
            raise ValueError('Retained backend verification failure has inconsistent ownership or stage')
        if not read_pass and (any(wire[196:206]) or any(wire[272:304]) or difference != 0xffffffff):
            raise ValueError('Pre-program failure cannot contain a destination readback')
        backend = dict(stage=stage, stage_name={1:'source-before-program', 2:'source-after-readback',
            3:'DATA-readback-verification', 4:'source-after-DATA-verification'}[stage],
            read_pass=read_pass, destination_readback_present=bool(read_pass),
            expected_sha256_matches_merge=bool(values['flags'] & 16384),
            independent_source_sha256=wire[240:272].hex(),
            unmodified_readback_sha256=wire[272:304].hex() if read_pass else None)
    first_difference = None
    if difference != 0xffffffff:
        offset = difference & 0xffff
        if not values['flags'] & (1024 | 2048 | 8192) or offset >= values['physical_bytes']:
            raise ValueError('Retained merge comparison is outside its sampled page')
        first_difference = dict(byte=offset, expected=(difference >> 16) & 255,
                                actual=difference >> 24)
    erased_sample = bool(event == 1 and prior == 2 and values['error'] == 7 and
                         values['flags'] & 1024 and first_difference is not None)
    only_difference_matches = False
    if erased_sample and first_difference['expected'] == 255:
        sample = bytearray(b'\xff' * values['physical_bytes'])
        sample[first_difference['byte']] = first_difference['actual']
        only_difference_matches = hashlib.sha256(sample).digest() == wire[272:304]
    return dict(format=f'linnet-n58-retained-merge-failure-v{version}', build_id=expected_build,
                installation_id=parent['installation_id'], root_sha256=parent['root_sha256'],
                root_generation=parent['root_generation'], generation=parent['generation'],
                nonce=parent['nonce'], source_epoch=parent['source_epoch'], event=event, prior_phase=prior, **values,
                destinations=destinations, first_difference=first_difference,
                erased_destination_sample=erased_sample,
                erased_page_with_only_reported_difference=only_difference_matches,
                encoded_sha256=wire[208:240].hex(), encoded_sample_sha256=wire[240:272].hex(),
                raw_sample_sha256=wire[272:304].hex() if backend is None or backend['read_pass'] else None,
                raw_metadata=wire[196:206].hex() if backend is None or backend['read_pass'] else None,
                **(dict(backend_verification=backend) if backend is not None else {}),
                sequence=struct.unpack_from('<I', wire, 308)[0],
                verified_leases=struct.unpack_from('<I', wire, 312)[0],
                diagnostic_only=True, write_authority=False)


def _fault_snapshot_records(mailbox,*,offset,magic,stage,previous_stage,expected_build,expected_generation):
    if not isinstance(mailbox,bytes) or len(mailbox)!=4096:
        raise ValueError('Select one complete retained Nano mailbox')
    wire=mailbox[offset:offset+288];header=wire[:32];pair=wire[32:]
    if (header[:8]!=magic or struct.unpack_from('<2I',header,8)!=(1,288) or
            zlib.crc32(header[:28])!=struct.unpack_from('<I',header,28)[0] or
            zlib.crc32(pair)!=struct.unpack_from('<I',header,16)[0] or header[24:28]!=bytes(4)):
        raise ValueError('Retained fatal snapshot is incomplete or corrupt')
    first,previous=pair[:128],pair[128:]
    for record,required_stage in ((first,stage),(previous,previous_stage)):
        if (record[:8]!=b'LNN4SUP1' or zlib.crc32(record[:124])!=struct.unpack_from('<I',record,124)[0] or
                record[8:40].hex()!=expected_build or
                required_stage is not None and struct.unpack_from('<I',record,40)[0]!=required_stage):
            raise ValueError('Retained fatal owner or boundary differs')
    generation=struct.unpack_from('<I',first,72)[0]
    if (generation!=struct.unpack_from('<I',previous,72)[0] or
            generation!=struct.unpack_from('<I',header,20)[0] or
            expected_generation is not None and generation!=expected_generation):
        raise ValueError('Retained fatal attempt differs')
    return wire,first,previous,generation


def decode_watchdog_snapshot(mailbox,*,expected_build,expected_generation=None):
    """Validate retained diagnostic evidence; this grants no device authority."""
    wire,first,previous,generation=_fault_snapshot_records(mailbox,offset=0x800,magic=b'LNN4FLT1',
        stage=254,previous_stage=255,expected_build=expected_build,expected_generation=expected_generation)
    pc,flags,elapsed=struct.unpack_from('<3I',first,44)
    executive,recovery,native=struct.unpack_from('<3I',previous,44)
    return dict(format='linnet-n58-retained-watchdog-v1',build_id=expected_build,generation=generation,
        interrupted_pc=pc,flags=flags,elapsed_us=elapsed,executive_boundary=executive,
        recovery_phase=recovery,native_phase=native,sha256=hashlib.sha256(wire).hexdigest(),
        persistent_write_authority=False)


def decode_panic_snapshot(mailbox,*,expected_build,expected_generation=None):
    """Read the independent panic snapshot even if its loop later watchdogs."""
    wire,first,previous,generation=_fault_snapshot_records(mailbox,offset=0x920,magic=b'LNN4PNC1',
        stage=250,previous_stage=None,expected_build=expected_build,expected_generation=expected_generation)
    reason,detail,status=struct.unpack_from('<3I',first,44)
    boundary=list(struct.unpack_from('<4I',previous,40))
    result=dict(format='linnet-n58-retained-panic-v1',build_id=expected_build,generation=generation,
        reason=reason,detail=detail,status=status,previous_boundary=boundary,
        sha256=hashlib.sha256(wire).hexdigest(),persistent_write_authority=False)
    if (reason,detail)==(33,9) and boundary[0]==249:
        result['native_storage_failure']=dict(phase=boundary[1],error=boundary[2],unsafe=bool(boundary[3]))
    return result


def read_retained_faults(session, identity, *, expected_update=None):
    """Match retained failures to the OS that owned the update."""
    device = getattr(session.transport, 'device', None)
    if device is None:
        return {}
    try:
        mailbox = b''.join(device.control(0xc0, 0xc6, value=offset, length=64, timeout_ms=500)
                           for offset in range(0, 4096, 64))
    except (OSError, RuntimeError, ValueError):
        return {}
    faults = {}
    if len(mailbox) == 4096:
        for name, decode in (('update', decode_update_fault),('panic', decode_panic_snapshot),
                             ('watchdog', decode_watchdog_snapshot),
                             ('storage', decode_storage_fault)):
            try:
                kwargs = dict(expected_build=identity['build_id'],expected_generation=identity['generation'])
                if name=='update':kwargs['expected_update']=expected_update
                faults[name] = decode(mailbox, **kwargs)
            except ValueError:
                continue
    return faults


def capture_startup_fault(port,expected):
    """Read the bounded panic window after Link closes; no mutation is sent."""
    if not port.startswith('apple:'):return None
    try:
        with AppleDFU(port[6:],pids=(0x1225,)) as device:
            descriptor=device.control(0x80,6,value=0x100,length=18,timeout_ms=500)
            if len(descriptor)!=18 or descriptor[8:14]!=bytes.fromhex('ac0525120313'):return None
            hello=device.control(0xc0,0xa0,length=64,timeout_ms=500)
            if len(hello)!=64 or hello[:8]!=b'LNN4OS01' or hello[8:40].hex()!=expected['build_id']:return None
            panic=device.control(0xc0,0xc6,value=0x134,length=12,timeout_ms=500)
            if len(panic)!=12:return None
            reason,pc,status=struct.unpack('<3I',panic)
            if not reason:return None
            def mailbox():
                return b''.join(device.control(0xc0,0xc6,value=at,length=64,timeout_ms=500)
                                for at in range(0,4096,64))
            first=mailbox();second=mailbox()
    except (OSError,ValueError,RuntimeError):return None
    if len(first)!=4096 or len(second)!=4096:return None
    wire=first[0x380:0x580]
    return dict(format='linnet-n58-live-startup-fault-v1',build_id=expected['build_id'],
        expected_image_sha256=expected['sha256'],hello=hello.hex(),
        panic=dict(reason=reason,pc=pc,status=status),mailbox=first.hex(),
        independent_reads_match=first==second,mailbox_sha256=hashlib.sha256(first).hexdigest(),
        handoff_crc_valid=wire[:8]==b'LNN4NBH1' and zlib.crc32(wire[:508])==struct.unpack_from('<I',wire,508)[0],
        handoff_image_matches=wire[112:144].hex()==expected['sha256'],persistent_writes=False)


class NativeImageReturned(RuntimeError):
    def __init__(self, diagnostics):
        self.diagnostics = diagnostics
        reason = diagnostics['retained_handoff'][13]
        detail = 'display service deadline/failure' if reason == 32 else f'panic reason {reason}'
        super().__init__(f'Native image returned to its verified SRAM monitor: {detail}')


def _returned_failure(device, report, monitor):
    """Inspect only an independently identified SRAM source; no mode-changing I/O."""
    if monitor is None:
        return None
    source, source_code = monitor
    identity = monitor_hello(device, source['build_id'])
    raw = _read(device, 0x78, 0x01fff100, 64) + _read(device, 0x78, 0x01fff140, 64)
    words = list(struct.unpack('<32I', raw))
    if (words[:4] != [0x31524e4c, 0x22000050, len(source_code), zlib.crc32(source_code)] or
            raw[16:48].hex() != source['build_id'] or words[12] != 1 or not words[13]):
        return None
    result = dict(source_identity=identity, retained_handoff=words)
    wire = _read(device, 0x78, 0x01fff200, 64) + _read(device, 0x78, 0x01fff240, 64)
    if (wire[:8] == b'LNN4DSP1' and wire[8:40].hex() == report['build_id'] and
            struct.unpack_from('<I', wire, 124)[0] == zlib.crc32(wire[:124])):
        result['display_failure'] = list(struct.unpack_from('<14I', wire, 40))
    return result


def _image(path, *, for_return=False):
    path = Path(path).resolve()
    if path.is_symlink() or path.stat().st_size > 4 * 1024 * 1024:
        raise ValueError('Invalid native build report')
    report = json.loads(path.read_text(encoding='utf-8'))
    if report.get('native_storage_candidate') is True and not for_return:
        raise ValueError('Native storage OS requires Root-selected boot, not a direct RAM launch')
    if report.get('format') == 'linnet-n58-prebuilt-observation-v1':
        from tools.studio.nano4_setup_cache import observation_inputs
        return observation_inputs(path)
    if report.get('format') == 'linnet-n58-native-initial-observation-v1':
        from tools.studio.nano4_native_initial_cache import observation_inputs
        return observation_inputs(path)
    image = report.get('image', {})
    if (report.get('bringup_only') is not True or report.get('target_id') != 'nano4g-n58s' or
            report.get('kind') not in ('os', 'boot') or report.get('profile') != 'release' or
            image.get('format') != 'native-bringup-raw' or image.get('load_address') != 0x08000000 or
            image.get('entry_address') != 0x08000000 or image.get('build_id') != report.get('build_id') or
            len(bytes.fromhex(report['build_id'])) != 32):
        raise ValueError('Expected an explicit native N58 bring-up image')
    artifact = (ROOT / report['artifacts']['raw']).resolve()
    if not artifact.is_relative_to((ROOT / 'out/bringup/nano4g-n58s').resolve()) or artifact.is_symlink():
        raise ValueError('Native image must be a local bring-up artifact')
    code = artifact.read_bytes()
    if (not 64 <= len(code) <= 0x00400000 or len(code) != image.get('payload_bytes') or
            hashlib.sha256(code).hexdigest() != image.get('sha256')):
        raise ValueError('Native image bounds/hash mismatch')
    text = next(s for s in report['memory']['regions'] if s['name'] == '.text')
    readonly_bytes = text['address'] + text['bytes'] - 0x08000000
    if not 64 <= readonly_bytes <= len(code):
        raise ValueError('Invalid native code extent')
    return report, code, readonly_bytes


def _entry(code, directory, source_code, *, bindable=False,maintenance_source_build=None):
    if not 32 <= len(source_code) <= 0xffb0:
        raise ValueError('Invalid authenticated SRAM return image')
    directory.mkdir(exist_ok=False)
    header = directory / 'os_entry_build.h'
    if type(bindable) is not bool:
        raise ValueError('Select an explicit native RAM admission role')
    parameters = ''
    if maintenance_source_build is not None:
        if bindable or not isinstance(maintenance_source_build,str) or len(bytes.fromhex(maintenance_source_build))!=32:
            raise ValueError('Select one exact guarded maintenance source build')
        record=struct.pack('<4I',0x31524e4c,0x22000050,len(source_code),zlib.crc32(source_code))
        record+=bytes.fromhex(maintenance_source_build)+bytes(80)
        parameters+='#define LINNET_NATIVE_RETURN_RECORD {'+','.join(str(n) for n in record)+'}\n'
    if bindable:
        from tools.studio.nano4_ram_entry import encode
        parameters = '#define LINNET_NATIVE_ENTRY_PARAMETERS {'+','.join(str(n) for n in encode(code))+'}\n'
    header.write_text(parameters+f'#define LINNET_NATIVE_IMAGE_BYTES {len(code)}u\n'
                      f'#define LINNET_NATIVE_IMAGE_CRC 0x{zlib.crc32(code):08x}u\n'
                      f'#define LINNET_NATIVE_RETURN_BYTES {len(source_code)}u\n'
                      f'#define LINNET_NATIVE_RETURN_CRC 0x{zlib.crc32(source_code):08x}u\n', encoding='ascii')
    sources = ['targets/nano4g-n58s/bootstrap/os_entry.S',
               'targets/nano4g-n58s/bootstrap/os_entry.c', 'hal/arm1176/state.c',
               'targets/nano4g-n58s/bootstrap/memory_probe.c', 'boot/src/linnet_boot.c']
    chain = toolchain()
    flags = ['--target=arm-none-eabi', '-mcpu=arm1176jzf-s', '-marm', '-ffreestanding',
             '-fno-builtin', '-fno-stack-protector', '-fno-unwind-tables',
             '-fno-asynchronous-unwind-tables', '-ffunction-sections', '-fdata-sections',
             '-Oz', '-Wall', '-Wextra', '-Werror', '-DLINNET_N58_SDRAM_RUNTIME',
             '-DLINNET_ARM1176_PHYSICAL_ONLY=1',
             '-I.', '-Iboot/include', '-I' + str(directory)]
    objects = []
    for number, source in enumerate(sources):
        obj = directory / f'{number}.o'
        run([chain['compiler']['path'], *flags, '-c', ROOT / source, '-o', obj])
        objects.append(obj)
    elf, binary = directory / 'entry.elf', directory / 'entry.bin'
    run([chain['linker']['path'], '-m', 'armelf', '--gc-sections', '-T',
         ROOT / 'targets/nano4g-n58s/bootstrap/os_entry.ld', '-o', elf, *objects])
    run([chain['objcopy']['path'], '-O', 'binary', elf, binary])
    payload = binary.read_bytes()
    if not 32 <= len(payload) <= 0x5000:
        raise RuntimeError('Native admission stub exceeds the verified SRAM window')
    return payload


def _copy(device, offset, payload):
    upload(device, payload)
    status, copied = struct.unpack('<II', device.control(0xc0, 0x79, value=offset & 0xffff,
        index=offset >> 16, length=8, timeout_ms=10000))
    if (status, copied) != (1, len(payload)):
        raise RuntimeError('Native SDRAM copy/readback failed')


def _read(device, request, offset, size):
    return device.control(0xc0, request, value=offset & 0xffff, index=offset >> 16, length=size)


def _observations(device, report):
    result = {hex(request): list(struct.unpack('<16I', raw)) if request == 0xa9 else
            list(struct.unpack_from('<14I', raw, 8))
            for request in (0xa1, 0xa4, 0xa6, 0xa7, 0xa8, 0xa9)
            for raw in [device.control(0xc0, request, length=64)]}
    if report.get('native_audio_candidate') is True:
        raw=device.control(0xc0,0xbf,length=64)
        if raw[:8]!=b'LNN4AUD1':raise RuntimeError('Native audio status response mismatch')
        result['audio']=list(struct.unpack_from('<14I',raw,8))
    if report.get('native_root_prepare_candidate') is not None:
        raw=device.control(0xc0,0xc3,length=64)
        if raw[:8]!=b'LNN4RTP1':raise RuntimeError('Native Root preparation response mismatch')
        result['root_preparation']=list(struct.unpack_from('<14I',raw,8))
    if report.get('native_boot_settings_candidate') is not None:
        raw = device.control(0xc0, 0xbc, length=64)
        if raw[:8] != b'LNN4BS01':
            raise RuntimeError('Native bounded settings status mismatch')
        result['boot_settings'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 2:
        result['storage'] = [word for index in range(2) for word in struct.unpack('<16I',
            device.control(0xc0, 0xab, index=index, length=64))]
    if report.get('native_usb_protocol', 0) >= 3:
        raw = device.control(0xc0, 0xac, length=64)
        if raw[:8] != b'LNN4MEM1':
            raise RuntimeError('Native memory policy response mismatch')
        result['memory_policy'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 4:
        raw = device.control(0xc0, 0xad, length=64)
        if raw[:8] != b'LNN4FTL1':
            raise RuntimeError('Native FTL control response mismatch')
        result['ftl_control'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 5:
        raw = device.control(0xc0, 0xad, index=1, length=64)
        result['ftl_tables'] = list(struct.unpack('<16I', raw))
    if report.get('native_usb_protocol', 0) >= 6:
        raw = device.control(0xc0, 0xae, length=64)
        if raw[:8] != b'LNN4ORI1':
            raise RuntimeError('Native orientation response mismatch')
        result['orientation'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 7:
        raw = device.control(0xc0, 0xaf, length=64)
        if raw[:8] != b'LNN4MOT2':
            raise RuntimeError('Native motion timing response mismatch')
        result['motion_timing'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 8:
        raw = device.control(0xc0, 0xb0, length=64)
        if raw[:8] != (b'LNN4RTC2' if report.get('native_usb_protocol', 0) >= 9 else b'LNN4RTC1'):
            raise RuntimeError('Native RTC response mismatch')
        result['rtc'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 10:
        raw = device.control(0xc0, 0xb1, length=64)
        if raw[:8] != b'LNN4PWR1':
            raise RuntimeError('Native PMU response mismatch')
        result['pmu'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 11:
        raw = device.control(0xc0, 0xb2, length=64)
        if raw[:8] != b'LNN4BAT1':
            raise RuntimeError('Native battery response mismatch')
        result['battery'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 13:
        raw = device.control(0xc0, 0xad, index=2, length=64)
        result['ftl_logs'] = list(struct.unpack('<16I', raw))
    if report.get('native_usb_protocol', 0) >= 14:
        raw = device.control(0xc0, 0xb3, length=64)
        if raw[:8] != b'LNN4DMA1':
            raise RuntimeError('Native DMA ownership response mismatch')
        result['dma_ownership'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 15:
        if 26 <= report.get('native_usb_protocol', 0) < 29:
            result['ftl_recovery_unavailable'] = 'Legacy append-space selector hides recovery status'
        else:
            raw = device.control(0xc0, 0xad, index=3, length=64)
            result['ftl_recovery'] = list(struct.unpack('<16I', raw))
    if report.get('native_usb_protocol', 0) >= 16:
        raw = device.control(0xc0, 0xb4, length=64)
        if raw[:8] != (b'LNN4ROT2' if report.get('native_usb_protocol', 0) >= 21 else b'LNN4ROT1'):
            raise RuntimeError('Native rotation presentation response mismatch')
        result['rotation_frame'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 17:
        result['factory_records'] = []
        for ce in range(4):
            raw = device.control(0xc0, 0xb5, index=ce, length=64)
            if raw[:8] != b'LNN4BBT1':
                raise RuntimeError('Native factory record response mismatch')
            result['factory_records'].append(list(struct.unpack_from('<14I', raw, 8)))
    if report.get('native_usb_protocol', 0) >= 18:
        raw = device.control(0xc0, 0xb6, length=64)
        if raw[:8] != b'LNN4CDC1':
            raise RuntimeError('Native candidate codec observation mismatch')
        result['codec_controls'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 19:
        result['vfl_replicas'] = []
        for ce in range(4):
            raw = device.control(0xc0, 0xb7, index=ce, length=64)
            if raw[:8] != b'LNN4VFL1':
                raise RuntimeError('Native VFL replica observation mismatch')
            result['vfl_replicas'].append(list(struct.unpack_from('<14I', raw, 8)))
    if report.get('native_usb_protocol', 0) >= 20:
        raw = device.control(0xc0, 0xb8, length=64)
        if raw[:8] != b'LNN4RTW1':
            raise RuntimeError('Native RTC transaction observation mismatch')
        result['rtc_transaction'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 22:
        result['clock_configuration'] = []
        for selector in range(2):
            raw = device.control(0xc0, 0xb9, index=selector, length=64)
            if raw[:8] != b'LNN4CLK1':
                raise RuntimeError('Native passive clock observation mismatch')
            result['clock_configuration'].append(list(struct.unpack_from('<14I', raw, 8)))
    if report.get('native_usb_protocol', 0) >= 23:
        raw = device.control(0xc0, 0xb9, index=2, length=64)
        if raw[:8] != b'LNN4CYC1':
            raise RuntimeError('Native startup cycle measurement response mismatch')
        result['clock_measurement'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 24:
        raw = device.control(0xc0, 0xb8, index=1, length=64)
        if raw[:8] != b'LNN4RTD1':
            raise RuntimeError('Native RTC transaction detail response mismatch')
        result['rtc_transaction_detail'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 25:
        result['free_block_audit'] = []
        for selector in range(3):
            raw = device.control(0xc0, 0xba, index=selector, length=64)
            if raw[:8] != b'LNN4FRE1':
                raise RuntimeError('Native free-block audit response mismatch')
            result['free_block_audit'].append(list(struct.unpack_from('<14I', raw, 8)))
    if report.get('native_usb_protocol', 0) >= 26:
        raw = device.control(0xc0, 0xad,
                             index=4 if report.get('native_usb_protocol', 0) >= 29 else 3,
                             length=64)
        if raw[:8] != b'LNN4APP1':
            raise RuntimeError('Native control append observation mismatch')
        result['control_append'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 27:
        raw = device.control(0xc0, 0xb9, index=3, length=64)
        if raw[:8] != b'LNN4CLP1':
            raise RuntimeError('Native fixed-clock policy response mismatch')
        result['clock_policy'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 28:
        raw = device.control(0xc0, 0xb8, index=2, length=64)
        if raw[:8] != b'LNN4RTG1':
            raise RuntimeError('Native RTC publication guard response mismatch')
        result['rtc_publication_guard'] = list(struct.unpack_from('<14I', raw, 8))
        raw = device.control(0xc0, 0xb8, index=3, length=64)
        if raw[:8] != b'LNN4RTO1':
            raise RuntimeError('Native RTC restoration observation response mismatch')
        result['rtc_restoration_observation'] = list(struct.unpack_from('<14I', raw, 8))
    if report.get('native_usb_protocol', 0) >= 30:
        result['factory_replica_audit'] = []
        for ce in range(4):
            raw = device.control(0xc0, 0xb5, index=4+ce, length=64)
            if raw[:8] != b'LNN4BBA1':
                raise RuntimeError('Native factory replica audit response mismatch')
            result['factory_replica_audit'].append(list(struct.unpack_from('<14I', raw, 8)))
    return result


def observe(report, code, readonly_bytes, progress=None, *, wait_seconds=45, expected_location=None,
            monitor=None):
    if type(wait_seconds) is not int or not 1 <= wait_seconds <= 300:
        raise ValueError('Native observation wait must be between one and 300 seconds')
    magic = b'LNN4OS01' if report['kind'] == 'os' else b'LNN4BT01'
    deadline = time.monotonic() + wait_seconds
    last = None
    while time.monotonic() < deadline:
        rows = interfaces(pids=(0x1225,))
        if len(rows) != 1:
            time.sleep(.2)
            continue
        try:
            if expected_location is not None:
                from tools.link.nano4_dfu import _location
                if _location(rows[0]['path']) != expected_location:
                    time.sleep(.2)
                    continue
            device = AppleDFU(rows[0]['path'], pids=(0x1225,))
            with device:
                descriptor = device.control(0x80, 6, value=0x100, length=18, timeout_ms=1000)
                if descriptor[8:14] == bytes.fromhex('ac0525120112') and not descriptor[16]:
                    returned = _returned_failure(device, report, monitor)
                    if returned is not None:
                        raise NativeImageReturned(returned)
                if len(descriptor)!=18 or descriptor[8:14] not in (bytes.fromhex('ac0525120113'),bytes.fromhex('ac0525120213'),bytes.fromhex('ac0525120313')) or descriptor[16]:
                    raise RuntimeError('Waiting for the native kernel USB interface')
                hello = device.control(0xc0, 0xa0, length=64)
                if hello[:8] != magic or hello[8:40].hex() != report['build_id']:
                    raise RuntimeError('Expected the real native kernel build handshake')
                pc, sp, control, first_frame, vectors, extent = struct.unpack_from('<6I', hello, 40)
                cached_instructions = report.get('instruction_cache_policy') == 'owned-physical-icache'
                cached_data = report.get('instruction_cache_policy') == 'owned-identity-mmu-dcache'
                forbidden = 0x32000080 if cached_data else (0x10000085 if cached_instructions else 0x10001085)
                if (not 0x08000000 <= pc < 0x08400000 or not 0x08000000 <= sp < 0x08400000 or
                        sp & 7 or control & forbidden or
                        (cached_instructions and not control & 0x1000) or
                        vectors != 0x08000000 or extent != readonly_bytes):
                    raise RuntimeError('Native entry/vector/stack/code envelope mismatch')
                if cached_instructions or cached_data:
                    certificate = _memory_policy(control, device.control(0xc0, 0xac, length=64))
                    expected_mode = 'identity-mmu-dcache' if cached_data else 'physical-icache'
                    if certificate is None or certificate['mode'] != expected_mode:
                        raise RuntimeError('Native owned memory policy certificate mismatch')
                samples = []
                started = time.monotonic()
                next_sample = started
                actual = bytearray()
                for offset in range(0, extent, 64):
                    if time.monotonic() >= next_sample:
                        samples.append(dict(elapsed_seconds=round(time.monotonic()-started, 3),
                                            readback_bytes=offset, snapshots=_observations(device, report)))
                        if progress:
                            progress(dict(phase='native-handshake-code-readback',
                                          readback_bytes=offset, native_observations=samples))
                        next_sample = time.monotonic() + 2
                    actual.extend(_read(device, 0xa3, offset, min(64, extent-offset)))
                if actual != code[:extent]:
                    raise RuntimeError('Complete native executing-code readback differs')
                state = device.control(0xc0, 0xa1, length=64)
                layout = device.control(0xc0, 0xa4, length=64)
                samples.append(dict(elapsed_seconds=round(time.monotonic()-started, 3),
                                    readback_bytes=extent, snapshots=_observations(device, report)))
                return dict(build_id=report['build_id'], pc=f'{pc:08x}', sp=f'{sp:08x}',
                    sctlr=f'{control:08x}', vectors=f'{vectors:08x}', first_frame=bool(first_frame),
                    readonly_code_bytes=extent, readonly_code_sha256=hashlib.sha256(actual).hexdigest(),
                    core_input=list(struct.unpack_from('<14I', state, 8)),
                    layout_display=list(struct.unpack_from('<14I', layout, 8)),
                    native_observations=samples)
        except NativeImageReturned:
            raise
        except (OSError, ValueError, RuntimeError) as error:
            last = error
            time.sleep(.2)
    raise TimeoutError(f'Native image did not verify its execution: {last}')


def launch(directory, build_report, output):
    source, source_code = _artifacts(directory)
    report, code, readonly_bytes = _image(build_report)
    if not {'verified-sdram-entry', 'verified-sdram-staging', 'read-sdram',
            'ram-apple-handoff-payload'} <= set(source.get('capabilities', [])):
        raise ValueError('The native image loader requires the qualified SRAM monitor')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new native image receipt')
    entry = _entry(code, destination.with_suffix('').with_name(destination.stem + '-entry'), source_code)
    return _launch_prepared(source, source_code, report, code, readonly_bytes, entry, destination,
                            build_report=str(Path(build_report)))


def _launch_prepared(source, source_code, report, code, readonly_bytes, entry, destination, *, build_report):
    """Shared RAM transfer/observation after separate exact artifact validation."""
    if (report.get('native_storage_candidate') is True or report.get('kind') not in ('os', 'boot') or
            not all(isinstance(data, bytes) for data in (source_code, code, entry)) or
            not 32 <= len(source_code) <= 0xffb0 or not 64 <= len(code) <= 0x400000 or
            not 32 <= len(entry) <= 0x5000 or not 64 <= readonly_bytes <= len(code) or
            not {'verified-sdram-entry', 'verified-sdram-staging', 'read-sdram',
                 'ram-apple-handoff-payload'} <= set(source.get('capabilities', []))):
        raise ValueError('Invalid prepared native RAM role or source monitor')
    destination = _output(destination)
    if destination.exists():
        raise ValueError('Choose a new native image receipt')
    result = dict(format='linnet-n58-native-kernel-ram-entry-v1', phase='selected',
        build_report=build_report, build_id=report['build_id'], kind=report['kind'],
        payload_bytes=len(code), persistent_writes=False, bringup_only=True,
        source_build_id=source['build_id'], native_admission_sha256=hashlib.sha256(entry).hexdigest())
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        device, result['source_identity'] = connect(source['build_id'])
        with device:
            _hardware_idle(device, source)
            memory = device.control(0xc0, 0x75, value=0x4c4e, length=64, timeout_ms=10000)
            if (memory[:8] != b'LNN4MEM1' or struct.unpack_from('<I', memory, 8)[0] != 1 or
                    struct.unpack_from('<I', memory, 32)[0] != 1 or
                    struct.unpack_from('<I', memory, 40)[0] != 0x09101030):
                raise RuntimeError('Native memory admission failed')
            # Keep the return record outside BSS, stacks and every driver workspace.
            saved = struct.pack('<4I', 0x31524e4c, 0x22000050, len(source_code), zlib.crc32(source_code))
            saved += bytes.fromhex(source['build_id']) + bytes(80)
            _copy(device, 0x01fff100, saved)
            padded = code + bytes(-len(code) % 4)
            for offset in range(0, len(padded), 0xffb0):
                _copy(device, offset, padded[offset:offset+0xffb0])
                result.update(phase='uploading-native-image', uploaded_bytes=min(offset+0xffb0, len(padded)))
                save()
            actual = b''.join(_read(device, 0x78, n, min(64, len(padded)-n))
                              for n in range(0, len(padded), 64))
            if actual != padded:
                raise RuntimeError('Independent complete native image readback differs')
            result.update(phase='native-image-readback-verified', image_sha256=hashlib.sha256(actual[:len(code)]).hexdigest())
            save()
            upload(device, entry)
            crc = zlib.crc32(entry)
            result['phase'] = 'native-entry-requested'
            save()
            # The verified upper-SRAM RAM slot preserves the source monitor.
            device.control(0x40, 0x60, value=crc & 0xffff, index=crc >> 16)
        def progress(update):
            result.update(update)
            save()
        result['execution'] = observe(report, code, readonly_bytes, progress, monitor=(source, source_code))
        result['phase'] = 'native-kernel-execution-verified'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        if isinstance(error, NativeImageReturned):
            result['returned_failure'] = error.diagnostics
        try:
            fallback, identity = connect(source['build_id'])
            with fallback:
                raw = _read(fallback, 0x78, 0x01fff100, 64) + _read(fallback, 0x78, 0x01fff140, 64)
            result.update(sram_return_identity=identity,
                          retained_handoff=list(struct.unpack('<32I', raw)))
        except (OSError, RuntimeError, ValueError):
            pass
        raise
    finally:
        save()


def return_to_monitor(directory, build_report, output):
    """Return one authenticated bring-up kernel to its preserved SRAM loader."""
    source, source_code = _artifacts(directory)
    report, _, _ = _image(build_report, for_return=True)
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new native return receipt')
    result = dict(format='linnet-n58-native-kernel-return-v1', phase='selected',
                  build_id=report['build_id'], source_build_id=source['build_id'],
                  persistent_writes=False)
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        rows = interfaces(pids=(0x1225,))
        if len(rows) != 1:
            raise RuntimeError('Expected exactly one native kernel')
        with AppleDFU(rows[0]['path'], pids=(0x1225,)) as device:
            descriptor = device.control(0x80, 6, value=0x100, length=18, timeout_ms=1000)
            allowed=(bytes.fromhex('ac0525120113'),bytes.fromhex('ac0525120213'),bytes.fromhex('ac0525120313'))
            if report.get('native_recovery_link_candidate') is True and report.get('kind')=='boot':
                allowed+= (bytes.fromhex('ac0525120413'),)
            if len(descriptor)!=18 or descriptor[8:14] not in allowed or descriptor[16]:
                raise RuntimeError('The iPod is not running the selected native kernel role; no return was requested')
            hello = device.control(0xc0, 0xa0, length=64)
            magic = b'LNN4OS01' if report['kind'] == 'os' else b'LNN4BT01'
            if hello[:8] != magic or hello[8:40].hex() != report['build_id']:
                raise RuntimeError('Native return build identity mismatch')
            control = struct.unpack_from('<I', hello, 48)[0]
            cached_data = report.get('instruction_cache_policy') == 'owned-identity-mmu-dcache'
            if cached_data:
                policy = _memory_policy(control, device.control(0xc0, 0xac, length=64))
                if policy is None or policy['mode'] != 'identity-mmu-dcache':
                    raise RuntimeError('Native return MMU policy certificate mismatch')
                expected_return_control = policy['baseline']
            elif report.get('instruction_cache_policy') == 'owned-physical-icache':
                if control & 0x10000085 or not control & 0x1000:
                    raise RuntimeError('Native return memory policy mismatch')
                expected_return_control = control & ~0x1000
            else:
                if control & 0x10001085:
                    raise RuntimeError('Native return physical memory policy mismatch')
                # Older traces did not publish SCTLR; current Boot/OS traces do.
                expected_return_control = control if report.get('native_usb_protocol', 0) >= 3 else 0
            raw = device.control(0xc0, 0xaa, length=64)
            certificate = list(struct.unpack_from('<14I', raw, 8))
            result['return_certificate'] = certificate
            expected = [0x31524e4c, 0x22000050, len(source_code),
                        zlib.crc32(source_code), zlib.crc32(source_code)]
            if certificate[:5] != expected or certificate[5:7] != [0, 0] or certificate[13]:
                raise RuntimeError('Preserved SRAM return image or initial trace mismatch')
            result.update(phase='return-requested', observations=_observations(device, report))
            save()
            device.control(0x40, 0xa5, value=0x4c4e)
        # Do not send a second SETUP while the status acknowledgement is being
        # consumed by the foreground executive. This is not a USB-mode guess:
        # the next step still requires the loader's nonce/build handshake.
        time.sleep(.3)
        deadline = time.monotonic() + 45
        last = None
        while time.monotonic() < deadline:
            try:
                device, identity = connect(source['build_id'])
                break
            except (OSError, ValueError, RuntimeError) as error:
                last = error
                # Give Apple's filter time to retire its previous interface.
                # Only observation is retried; the accepted return is never sent twice.
                time.sleep(1)
        else:
            raise TimeoutError('Windows could not reopen the Nano USB connection after its return request. '
                'Reconnect the Nano cable, then choose Resume Nano installation. '
                f'The return request has not been repeated. Last USB result: {last}')
        with device:
            raw = _read(device, 0x78, 0x01fff100, 64) + _read(device, 0x78, 0x01fff140, 64)
            if cached_data:
                memory = list(struct.unpack('<14I', _read(device, 0x78, 0x01fff180, 56)))
                result['returned_memory_policy'] = memory
                if (memory[:3] != [0, 0, expected_return_control] or
                        memory[4:7] != memory[10:13] or
                        memory[8:10] != [0x08700000, 16384]):
                    raise RuntimeError('Native MMU return controls were not restored')
        saved = list(struct.unpack('<32I', raw))
        result.update(source_identity=identity, retained_handoff=saved)
        if (saved[:4] != expected[:4] or saved[4:12] != list(struct.unpack('<8I', bytes.fromhex(source['build_id']))) or
                saved[12] != 1 or any(saved[13:16]) or saved[16:23] !=
                [0x32524e4c, 10, 0, expected[3], expected[3], 0, 0] or
                any(saved[23:29]) or saved[29:32] != [0x2f, expected_return_control, 1]):
            raise RuntimeError('Native return cleanup trace is incomplete or failed')
        if expected_return_control:
            result['returned_cache_control'] = f'{expected_return_control:08x}'
        result['phase'] = 'native-return-verified'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--build-report', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--return-to-monitor', action='store_true')
    args = parser.parse_args()
    operation = return_to_monitor if args.return_to_monitor else launch
    print(json.dumps(operation(args.directory, args.build_report, args.output), indent=2))


def decode_background_reclaim_fault(mailbox, *, expected_build, expected_generation=None):
    """Validate diagnostic-only metadata background failure evidence."""
    if not isinstance(mailbox, bytes) or len(mailbox) != 4096:
        raise ValueError('Select one complete retained Nano mailbox')
    wire = mailbox[0xd40:0xe40]
    if (wire[:8] != b'LNN4MBF1' or struct.unpack_from('<2I', wire, 8) != (1, 256) or
            wire[16:48].hex() != expected_build or
            zlib.crc32(wire[:252]) != struct.unpack_from('<I', wire, 252)[0]):
        raise ValueError('Retained metadata background failure is incomplete or belongs to another build')
    generation, epoch = struct.unpack_from('<2I', wire, 120)
    if not generation or not epoch or expected_generation is not None and generation != expected_generation:
        raise ValueError('Retained metadata background failure belongs to another boot')
    names = ('reclaim_epoch_before', 'phase_before', 'member_before', 'index_before',
             'victim_before', 'page_before', 'erased_before', 'verified_before',
             'phase_after', 'error_after', 'active_after', 'paused_after', 'unsafe_after',
             'writer_active_after', 'source_active_after', 'backend_operation', 'backend_ce',
             'backend_row', 'backend_status', 'dma_idle', 'publication_epoch', 'writer_epoch', 'complete_after')
    values = dict(zip(names, struct.unpack_from('<23I', wire, 160)))
    return dict(format='linnet-n58-background-reclaim-failure-v1', build_id=expected_build,
                installation_id=wire[48:80].hex(), root_sha256=wire[80:112].hex(),
                root_generation=struct.unpack_from('<Q', wire, 112)[0], generation=generation,
                source_epoch=epoch, nonce=wire[128:160].hex(), **values,
                diagnostic_only=True, write_authority=False)
