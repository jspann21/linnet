"""Saved secondary-only preparation of authenticated Apple prefixes for Root4."""
import hashlib
import json
from pathlib import Path
import struct
import time

from tools.link.nano4_boot_backup import _load_monitor,_block,_verify_live_block
from tools.link.nano4_boot_install import _write_fresh
from tools.link.nano4_monitor import _artifacts,_hardware_idle,connect,upload,_output
from tools.link.nano4_vfl import inspect
from tools.link.nano4_image import encode_boot_block
from tools.link.nano4_apple_image import authenticate
from tools.studio.installer import _save


def _sha(data):return hashlib.sha256(data).hexdigest()


def _payload(directory):
    from tools.link.nano4_dfu import _read
    directory=Path(directory);path=directory/'monitor.json'
    if path.is_symlink() or not 1<=path.stat().st_size<=65536:
        raise ValueError('Invalid secondary prefix maintenance manifest')
    report=json.loads(path.read_text(encoding='utf-8'))
    if (report.get('format')!='linnet-n58-boot-backup-v1' or
            report.get('target_id')!='nano4g-n58s' or report.get('entry_address')!=0x22000050 or
            report.get('boot_source_preflight') is not True or report.get('boot_prefix_prepare') is not True or
            report.get('persistent_write_commands') is not True or report.get('primary_bank_writes') is not False or
            report.get('physical_block')!=0 or report.get('Root_publication') is not False or
            report.get('ordinary_installation') is not False or report.get('boot_initial_cleanup') is not None or
            type(report.get('bytes')) is not int or not 32<=report['bytes']<=0xffb0 or
            len(bytes.fromhex(report.get('build_id','')))!=32):
        raise ValueError('Select the isolated secondary prefix maintenance role')
    return report,_read(directory/'monitor.bin',report['bytes'],report['sha256'])


def prepare(directory,payload_directory,apple_image,previous_image,output,*,reclaim_existing=False):
    """Inventory and back up each bank; no mutation or automatic replay."""
    if type(reclaim_existing) is not bool:raise ValueError('Prefix reclamation policy must be explicit')
    source,_=_artifacts(directory);payload,_=_payload(payload_directory)
    if (payload.get('boot_prefix_prepare') is not True or payload.get('primary_bank_writes') is not False or
            payload.get('Root_publication') is not False or payload.get('ordinary_installation') is not False):
        raise ValueError('A separately scoped secondary prefix maintenance payload is required')
    for path in (Path(apple_image),Path(previous_image)):
        if path.is_symlink() or not 1536<path.stat().st_size<=0x25200:raise ValueError('Invalid prefix image bounds')
    apple=Path(apple_image).read_bytes();previous=Path(previous_image).read_bytes();auth=authenticate(apple)
    if (not auth['apple_signature_verified'] or not auth['published_installer_hash_match'] or
            auth['sha256']!=payload['apple_image_sha256']):raise ValueError('Authentic Apple image differs from maintenance')
    root=_output(output);root.mkdir(exist_ok=False)
    scan=inspect(directory,root/'physical');banks=scan['banks']
    if [b['bank'] for b in banks]!=[0,1,2,3]:raise ValueError('All four NAND CEs must be freshly inventoried')
    geometry=banks[0]['geometry']
    if (geometry['id_prefix'] not in payload['candidate_chip_families'] or geometry['page_bytes']!=4096 or
            geometry['pages_per_block']!=128 or geometry['spare_bytes'] not in (128,218) or
            any(b['geometry']!=geometry or b['chip_id']!=banks[0]['chip_id'] or not b['independent_reads_match'] or
                b['latest_context']['ways']!=1 or not b['latest_context']['block_zero_listed_in_pool'] or
                b['latest_context']['block_zero_in_ring'] for b in banks)):
        raise ValueError('Secondary prefix ownership is outside the inspected NAND profile')
    stride=4096+geometry['spare_bytes'];rows=(len(apple)+1535)//1536
    canonical=encode_boot_block(apple,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)
    primary=encode_boot_block(previous,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)
    prefix=canonical[:rows*stride]+b'\xff'*((128-rows)*stride);empty=b'\xff'*(stride*128)
    blocks=[_block(root/'physical',n,geometry) for n in range(4)]
    if blocks[0]!=primary:raise ValueError('Current primary differs from the exact saved development image')
    classes=['primary']
    for n in (1,2,3):
        data=blocks[n]
        kind='prefix' if data==prefix else 'canonical' if data==canonical else 'empty' if data==empty else 'foreign'
        if kind=='foreign':raise ValueError('Preserve the unrecognized secondary boot namespace on bank '+str(n))
        classes.append(kind)
    if not any(kind in ('prefix','canonical') for kind in classes[1:]):
        raise ValueError('No complete authentic Apple recovery source remains')
    hashes=[_sha(data) for data in blocks]
    if any(hashes[b['bank']]!=b['boot_block_sha256'] for b in banks):raise ValueError('Independent complete boot-block hashes differ')
    for n,data in enumerate(blocks):_write_fresh(root/f'bank-{n}-before.raw',data)
    _write_fresh(root/'prefix-expected.raw',prefix)
    contexts=[b['latest_context']['block']*128+b['latest_context']['page'] for b in banks]
    # Fill erased targets first, retaining both existing Apple copies. A later
    # target always copies from a different independently read-back source.
    targets=sorted((n for n in (1,2,3) if reclaim_existing or classes[n]!='prefix'),key=lambda n:(classes[n]!='empty',n))
    plan=dict(format='linnet-n58-secondary-prefix-set-v1',phase='backups-verified',geometry=geometry,
        inspector_build=source['build_id'],maintenance_build=payload['build_id'],maintenance_sha256=payload['sha256'],
        before_sha256=hashes,current_sha256=list(hashes),classes=classes,contexts=contexts,targets=targets,
        rows=rows,prefix_sha256=_sha(prefix),transactions=[],primary_writes=False,Root_publication=False,
        ordinary_installation=False,automatic_mutation_replay=False,complete=False,
        reclaim_existing_prefixes=reclaim_existing)
    _save(root/'prefixes.json',plan,durable=True);return root,plan


def apply(root,plan,inspector_directory,payload_directory,*,progress=lambda message:None):
    """One native owner per target, full four-bank readback between owners."""
    if (plan.get('format')!='linnet-n58-secondary-prefix-set-v1' or plan.get('phase')!='backups-verified' or
            plan.get('transactions') or plan.get('automatic_mutation_replay') is not False):
        raise ValueError('Fresh exact prefix inventory is required; never replay an uncertain target')
    root=Path(root);inspector,inspector_code=_artifacts(inspector_directory);payload,code=_payload(payload_directory)
    if (inspector['build_id']!=plan['inspector_build'] or payload['build_id']!=plan['maintenance_build'] or
            payload['sha256']!=plan['maintenance_sha256']):raise ValueError('Prefix maintenance artifacts changed')
    stride=4096+plan['geometry']['spare_bytes']
    blocks=[(root/f'bank-{n}-before.raw').read_bytes() for n in range(4)];prefix=(root/'prefix-expected.raw').read_bytes()
    if [_sha(data) for data in blocks]!=plan['before_sha256'] or _sha(prefix)!=plan['prefix_sha256']:
        raise ValueError('Complete saved prefix preimages changed')
    journal=root/'prefixes.json'
    def save(phase):plan['phase']=phase;_save(journal,plan,durable=True)
    try:
        for target in plan['targets']:
            choices=[n for n in (1,2,3) if n!=target and plan['classes'][n] in ('prefix','canonical')]
            if not choices:raise RuntimeError('No unchanged authenticated Apple source remains')
            source=min(choices,key=lambda n:(plan['classes'][n]!='prefix',n));row=plan['contexts'][target]
            transaction=dict(source=source,target=target,preimage_sha256=_sha(blocks[target]),erase_attempted=False,completed_pages=[])
            plan['transactions'].append(transaction);save('loading-secondary-maintenance')
            progress('Preparing native recovery prefix on secondary bank '+str(target)+'...')
            _load_monitor(inspector['build_id'],payload,code)
            with connect(payload['build_id'])[0] as device:
                _hardware_idle(device,payload)
                for n in range(4):_verify_live_block(device,n,blocks[n],stride)
                raw=device.control(0xc0,0xbd,value=row&0xffff,index=target|(source<<2)|((row>>16)<<4),length=64,timeout_ms=10000)
                deadline=time.monotonic()+600;polls=0
                while len(raw)==64 and raw[:8]==b'LNN4SRC1' and struct.unpack_from('<I',raw,8)[0]==2:
                    if time.monotonic()>=deadline or polls>=512:raise TimeoutError('Native prefix admission did not finish')
                    raw=device.control(0xc0,0xbe,length=64,timeout_ms=10000);polls+=1
                if (len(raw)!=64 or raw[:8]!=b'LNN4SRC1' or struct.unpack_from('<6I',raw,8)!=(1,source,target,row,stride,128) or
                        raw[32:64].hex()!=transaction['preimage_sha256']):raise ValueError('Native source/target admission differs from the complete saved preimage')
                upload(device,bytes.fromhex(transaction['preimage_sha256']))
                transaction['erase_attempted']=True;save('secondary-erase-attempted')
                if int.from_bytes(device.control(0xc0,0xbf,length=4,timeout_ms=10000),'little')!=1:
                    raise RuntimeError('Native secondary erase refused/failed; inspect without replay')
                for page in range(plan['rows']):
                    transaction['requested_page']=page;save('secondary-prefix-page-attempted')
                    if int.from_bytes(device.control(0xc0,0xc0,value=page,length=4,timeout_ms=10000),'little')!=1:
                        raise RuntimeError('Native prefix page failed; inspect without replay')
                    transaction['completed_pages'].append(page)
                    if (page+1)%16==0:progress(f'Secondary bank {target}: {page+1}/{plan["rows"]} prefix pages')
                raw=device.control(0xc0,0xc1,length=64)
                if len(raw)!=64 or raw[:8]!=b'LNN4PFX1' or struct.unpack_from('<6I',raw,8)!=(3,1,source,target,plan['rows'],plan['rows']):
                    raise RuntimeError('Native prefix copy has not completed')
                save('independent-four-bank-readback')
                for n in range(4):
                    expected=prefix if n==target else blocks[n]
                    _verify_live_block(device,n,expected,stride)
                    _write_fresh(root/f'target-{target}-bank-{n}-after.raw',expected)
                transaction['full_readback']=True;blocks[target]=prefix;plan['current_sha256'][target]=_sha(prefix);plan['classes'][target]='prefix'
                save('secondary-prefix-verified')
            _load_monitor(payload['build_id'],inspector,inspector_code)
        plan['complete']=all(kind=='prefix' for kind in plan['classes'][1:]);save('all-secondary-prefixes-verified')
        return plan
    except Exception as error:
        plan.update(failed_phase=plan['phase'],error=str(error));save('inspection-required');raise
