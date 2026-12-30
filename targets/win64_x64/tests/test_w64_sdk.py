"""Exact service identities, source isolation and checkpointed SDK calls."""
from collections import Counter
from struct import pack_into

import pytest
from test_w64_port import build, fixture, gate, generate, OPT
from test_w64_optin import manifest, run_checkpoint, slot
from imports64 import resolve, entry
from sdk64 import EXTRA_GETTERS, SERVICES


def test_service_inventory():
    assert Counter(SERVICES.values()) == dict(eos_offline=399, modio_offline=122, stove_offline=108)
    assert Counter(dll for dll, _ in SERVICES) == {
        'eossdk-win64-shipping': 399, 'modio': 122, 'basesdk': 58,
        'gamesupportsdk': 40, 'iapsdk': 4, 'ownershipsdk': 3, 'pcbangsdk': 3}
    for symbol in EXTRA_GETTERS:
        assert resolve('EOSSDK-Win64-Shipping.dll', symbol) == 'eos_offline'
        with pytest.raises(ValueError):
            resolve('modio', symbol)
    for (dll, name), pack in SERVICES.items():
        item = slot(dll, name)
        assert item['pack'] == entry(item) == resolve(item['dll'], name) == pack
        for key, symbol in [(dll, name+'!'), ('other', name), (dll, 1)]:
            with pytest.raises(ValueError):
                resolve(key, symbol)


@pytest.mark.parametrize('dynamic', [False, True])
def test_service_plans(tmp_path, dynamic):
    owners = set(SERVICES.values())
    for pack in [None, *sorted(owners)]:
        imports = [slot(*k) for k, v in SERVICES.items() if v == pack]
        groups = manifest(tmp_path, imports, dynamic)
        selected = {pack} if pack else set()
        assert owners.intersection(groups) == selected
        assert ('/DW64_SDK' in build.extension_flags(groups)) == bool(pack)
        assert ('/DW64_OFFLINE_SDK' in build.extension_flags(groups)) == bool(pack)
        rsp = (tmp_path/'link.rsp').read_text()
        assert {p for p in owners if 'obj_'+p in rsp} == selected
        assert {src.parent.name for group in groups.values() for src in group} & owners == selected
    with pytest.raises(ValueError):
        manifest(tmp_path, [dict(dll='modio', name='modioProcess', pack='stove_offline')], dynamic)


@pytest.mark.parametrize('dll', sorted({d for d, _ in SERVICES}))
def test_service_iat(tmp_path, dll):
    name = max((n for d, n in SERVICES if d == dll), key=len)
    pack = SERVICES[dll, name]
    source = fixture()
    pack_into('<II', source, OPT+112, 0, 0)
    pack_into('<40s', source, 0x2180, (dll+'.dll').encode())
    pack_into('<QQ', source, 0x2140, 0x2600, 0)
    pack_into('<H256s', source, 0x2600, 0, name.encode())
    image = tmp_path/'sdk.exe'
    image.write_bytes(source)
    gen = tmp_path/'gen'
    info = generate(image, gen)
    assert not (info['unresolved'] or info['refused'] or info['hook_count'])
    assert [s.get('delay', False) for s in info['imports'] if s['pack'] == pack] == [False, True]
    text = ''.join(p.read_text() for p in gen.glob('iat_*.inc'))
    assert text.count(f'"{name}",w_{pack}') == 2
    assert set(build.groups(gen)) & set(SERVICES.values()) == {pack}


@pytest.fixture(scope='module')
def saved_sdk():
    return []


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_guest_sdk(tmp_path, compiler, saved_sdk):
    run_checkpoint(tmp_path, compiler, saved_sdk, SERVICES, 'w64_sdk.c')
