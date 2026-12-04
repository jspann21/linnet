"""Journal the initial Root publication at an independently verified RAM boundary.

This step cannot stage media, replace primary, confirm an OS or enable ordinary
installation. The complete saved proposal precedes the sole publication request.
"""
from pathlib import Path

from tools.studio import nano4_native_initial_cache as initial
from tools.studio import nano4_setup_cache as cache
from tools.studio import nano4_prebuilt as prebuilt
from tools.studio.installer import _save
from tools.link import nano4_initial_root as root

FORMAT='linnet-n58-native-initial-publication-v1'


def _binding(files):
    from tools.studio.nano4_initial_parameters import preparation_template, decode, SIZE
    image=files['preparation/initialize.LOS']
    at=preparation_template(image)['parameter_offset']
    return decode(image[at:at+SIZE],require_bound=True)


def publish_ready(device, preparation, *, output=None, progress=lambda state: None,
                  cancelled=lambda: False):
    """Publish once from the already executing initializer, with exact code proof.

    Device must be an exclusively retained Windows native USB connection. A
    fresh whole-code readback binds it to the saved, randomly bound package.
    No saved host plan supplies physical NAND addresses or a write grant.
    """
    import struct
    from tools.link.nano4_native_os import _read
    selected=initial.inputs(preparation)
    files=selected['files'];binding=_binding(files)
    metadata,payload,extent=initial._execution(files,'initialize')
    hello=device.control(0xc0,0xa0,length=64)
    if (len(hello)!=64 or hello[:8]!=b'LNN4OS01' or
            hello[8:40].hex()!=metadata['build_id'] or
            struct.unpack_from('<I',hello,60)[0]!=extent):
        raise ValueError('The connected Nano is not the selected native initializer')
    actual=b''.join(_read(device,0xa3,offset,min(64,extent-offset))
        for offset in range(0,extent,64))
    if actual!=payload[:extent]:
        raise ValueError('Complete executing initializer code differs from the bound package')
    prepared=root.read_ready(device,binding,files['os/OS0.LOS'])
    before=root.publication_status(device.control(0xc0,0xc5,length=64))
    if before['phase']!=0 or before['unsafe']:
        raise ValueError('Initial publication already started; inspect its saved transaction')
    directory=Path(output) if output is not None else initial._path(preparation).parent/'publication'
    cache._guard(directory);directory.mkdir(parents=True,exist_ok=False)
    journal=directory/'publication.json'
    for name,data in (('root.bin',prepared['root']),('evidence.bin',prepared['evidence']),
                      ('boot-hashes.bin',prepared['physical_hashes']),
                      *((f'member-{n}.bin',frame) for n,frame in enumerate(prepared['frames']))):
        cache._write_exact(directory/name,data)
    if 'quarantine_observation_wire' in prepared:
        cache._write_exact(directory/'quarantine.bin',prepared['quarantine_observation_wire'])
        _save(directory/'quarantine.json',prepared['quarantine_observation'],durable=True)
    if 'provisional_recovery_wire' in prepared:
        cache._write_exact(directory/'recovery-placement.bin',prepared['provisional_recovery_wire'])
        cache._write_exact(directory/'recovery-map.bin',prepared['provisional_recovery_map'])
        _save(directory/'recovery-placement.json',prepared['provisional_recovery'],durable=True)
    state=dict(format=FORMAT,preparation=str(preparation),package_sha256=selected['ready']['package_sha256'],
        installation_id=selected['ready']['installation_id'],phase='prepared',
        initializer_build_id=metadata['build_id'],proposal=prepared['proof'],
        preparation_state=prepared['state'],automatic_mutation_replay=False,
        installation_complete=False,publication_complete=False)
    def save(phase,**values):
        state.update(phase=phase,**values);_save(journal,state,durable=True)
    save('prepared')
    if cancelled():
        save('cancelled-before-publication')
        raise RuntimeError('Native installation stopped before Root publication')
    try:
        # All artifacts and the complete proposal are durable before submission.
        # The device independently gates its native-generated one-shot owner.
        save('publication-attempted')
        try:
            device.control(0x40,0xc5,value=0x4c4e)
        except OSError as error:
            save('publication-ack-uncertain',detail=str(error))
        result=root.wait_published(device,prepared,progress=progress)
        save('publication-verified',publication_complete=True,result=result)
        return dict(state,transaction=str(journal))
    except Exception as error:
        save('inspection-required',failed_phase=state['phase'],error=str(error))
        raise


def inspect_publication(device, transaction, *, progress=lambda state: None):
    """Resume observation only; never resubmit initialization or publication."""
    journal=Path(transaction);cache._guard(journal)
    if journal.name!='publication.json':
        raise ValueError('Select the saved native initial publication transaction')
    state=prebuilt._json(cache._read(journal,65536))
    if (not isinstance(state,dict) or state.get('format')!=FORMAT or
            state.get('automatic_mutation_replay') is not False or
            state.get('installation_complete') is not False or
            state.get('phase') not in ('publication-attempted','publication-ack-uncertain',
                'inspection-required','publication-verified')):
        raise ValueError('Saved initial publication cannot be resumed')
    selected=initial.inputs(state['preparation']);files=selected['files']
    if (selected['ready']['package_sha256']!=state['package_sha256'] or
            selected['ready']['installation_id']!=state['installation_id']):
        raise ValueError('Saved initial publication belongs to a different package')
    prepared=root.read_ready(device,_binding(files),files['os/OS0.LOS'])
    if prepared['proof']!=state['proposal'] or prepared['state']!=state['preparation_state']:
        raise ValueError('Native initializer lifetime or complete proposal changed')
    for name,data in (('root.bin',prepared['root']),('evidence.bin',prepared['evidence']),
                      ('boot-hashes.bin',prepared['physical_hashes']),
                      *((f'member-{n}.bin',frame) for n,frame in enumerate(prepared['frames']))):
        if cache._read(journal.parent/name,len(data))!=data:
            raise ValueError('Saved publication evidence differs from the current proposal')
    for key,name in (('provisional_recovery_wire','recovery-placement.bin'),('provisional_recovery_map','recovery-map.bin')):
        if key in prepared and cache._read(journal.parent/name,len(prepared[key]))!=prepared[key]:
            raise ValueError('Saved provisional recovery evidence differs from the current proposal')
    result=root.wait_published(device,prepared,progress=progress)
    state.update(phase='publication-verified',publication_complete=True,result=result)
    _save(journal,state,durable=True)
    return dict(state,transaction=str(journal))
