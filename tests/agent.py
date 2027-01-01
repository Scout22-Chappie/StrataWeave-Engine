"""Black-box stdio test; only Python's standard library and the built sw-agent."""
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def triangle(path):
    data = struct.pack('<26f', -1,-1,0, 1,-1,0, 0,1,0, 0,0,1, 0,0,1, 0,0,1, 0,1, 0,0,0, .4,0,0)
    doc = {
        'asset': {'version': '2.0'}, 'scene': 0, 'scenes': [{'nodes': [0]}],
        'nodes': [{'mesh': 0}], 'buffers': [{'byteLength': len(data)}],
        'bufferViews': [{'buffer': 0, 'byteOffset': start, 'byteLength': size}
                        for start, size in [(0,36), (36,36), (72,8), (80,24)]],
        'accessors': [
            {'bufferView': 0, 'componentType': 5126, 'count': 3, 'type': 'VEC3', 'min': [-1,-1,0], 'max': [1,1,0]},
            {'bufferView': 1, 'componentType': 5126, 'count': 3, 'type': 'VEC3'},
            {'bufferView': 2, 'componentType': 5126, 'count': 2, 'type': 'SCALAR', 'min': [0], 'max': [1]},
            {'bufferView': 3, 'componentType': 5126, 'count': 2, 'type': 'VEC3'}],
        'materials': [{'doubleSided': True}],
        'meshes': [{'primitives': [{'attributes': {'POSITION': 0, 'NORMAL': 1}, 'material': 0}]}],
        'animations': [{'name': 'slide', 'samplers': [{'input': 2, 'output': 3}],
                        'channels': [{'sampler': 0, 'target': {'node': 0, 'path': 'translation'}}]}]
    }
    encoded = json.dumps(doc).encode()
    encoded += b' ' * (-len(encoded) % 4)
    chunks = struct.pack('<I4s', len(encoded), b'JSON') + encoded + struct.pack('<I4s', len(data), b'BIN\0') + data
    path.write_bytes(struct.pack('<4sII', b'glTF', 2, 12 + len(chunks)) + chunks)


def center(path, depth=False):
    # Decode the sample, including PNG prediction; a header or constant image is insufficient.
    data = path.read_bytes()
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    w, h, bits, kind = struct.unpack_from('>IIBB', data, 16)
    assert (w, h) == (64, 64) and (bits, kind) == ((16, 0) if depth else (8, 2))
    pos, compressed = 8, bytearray()
    while pos < len(data):
        size, tag = struct.unpack_from('>I4s', data, pos)
        if tag == b'IDAT':
            compressed.extend(data[pos+8:pos+8+size])
        pos += size + 12
    raw = zlib.decompress(compressed)
    bpp = 2 if depth else 3
    stride = w * bpp
    prev = bytearray(stride)
    for y in range(h // 2 + 1):
        pos = y * (stride + 1)
        mode = raw[pos]
        row = bytearray(raw[pos+1:pos+1+stride])
        for i in range(stride):
            a = row[i-bpp] if i >= bpp else 0
            b, c = prev[i], prev[i-bpp] if i >= bpp else 0
            paeth = min((a, b, c), key=lambda v: abs(a+b-c-v))
            row[i] = (row[i] + (0, a, b, (a+b)//2, paeth)[mode]) & 255
        prev = row
    return prev[stride//2:stride//2+bpp]


def exercise(proc, root):
    def send(line):
        proc.stdin.write(line + '\n')
        proc.stdin.flush()
        return json.loads(proc.stdout.readline())

    seq = 0
    def call(method, error=None, **params):
        nonlocal seq
        seq += 1
        reply = send(json.dumps({'id': seq, 'method': method, 'params': params}))
        assert reply['id'] == seq and reply['ok'] == (error is None), (method, reply)
        if error is not None:
            assert reply['error']['code'] == error, reply
        else:
            assert reply['method'] == method
            return reply['result']

    assert send('{')['error']['code'] == 'invalid_json'
    assert send('x' * 70000)['error']['code'] == 'limit'
    call('execute', 'unknown_method', command='whoami')
    call('inspect_scene', 'no_scene')
    call('load_asset', 'path_denied', path='../outside.glb')
    call('load_asset', 'path_denied', path=str(root / 'slide.glb'))
    assert math.isclose(call('list_capabilities')['fixed_delta'], 1/60)
    asset = call('load_asset', path='slide.glb')
    assert asset['clips'] == [{'duration': 1, 'name': 'slide'}]
    call('create_scene', gravity=[0,-1,0])
    call('save_scene', 'path_denied', path='../outside.swscene.json')
    call('create_entity', 'invalid_params', bogus=42)
    call('capture_frame', 'conflict', path='empty.png')
    call('instantiate_prefab', 'not_found', asset='missing.glb')
    e = call('instantiate_prefab', asset=asset['asset'], name='slide')['entity']
    call('set_transform', 'invalid_params', entity=e, transform={'rotation': [0,0,0,0]})
    call('add_component', entity=e, component='rigid_body', data={'radius': .25})
    call('add_component', 'conflict', entity=e, component='rigid_body', data={'radius': 1})
    call('update_component', entity=e, component='rigid_body', data={'radius': .5})
    ray = dict(origin=[0,0,3], direction=[0,0,-2], max_distance=10)
    hit = call('raycast', **ray)
    assert hit['entity'] == e and math.isclose(hit['distance'], 2.5, abs_tol=1e-5)
    call('set_transform', entity=e, transform={'position': [2,0,0]})
    assert not call('raycast', **ray)['hit']
    call('set_transform', entity=e, transform={'position': [0,0,0]})
    temp = call('create_entity', name='wall', transform={'position': [0,0,1]})['entity']
    call('add_component', entity=temp, component='rigid_body', data={'motion':'fixed','half_extents':[1,1,.25]})
    assert call('raycast', **ray)['entity'] == temp
    call('destroy_entity', entity=temp)
    call('destroy_entity', 'not_found', entity=temp)
    assert call('raycast', **ray)['entity'] == e
    call('set_camera', position=[0,0,3], near=.1, far=10)
    call('create_light', light={'type':'directional','intensity':2})
    call('play_animation', 'not_found', entity=e, clip=1)
    call('play_animation', entity=e, clip=0)
    call('pause_simulation', paused=True)
    call('step_simulation', 'conflict')
    call('pause_simulation', paused=False)
    assert call('step_simulation', steps=30)['ticks'] == 30
    y = call('inspect_physics')['bodies'][0]['transform']['position'][1]
    assert -.15 < y < -.1
    instance, = call('validate_scene')['instances']
    x, actual_y, z = instance['origin']
    assert instance['entity'] == e and abs(x-.2) < 1e-5 and abs(y-actual_y) < 1e-5 and z == 0
    assert abs(instance['min'][0] + .8) < 1e-5
    for color, channel in [([1,0,0,1], 0), ([0,1,0,1], 1)]:
        call('set_material', entity=e, material={'base_color':color})
        call('capture_frame', path='frame.png', width=64, height=64)
        rgb = center(root / 'frame.png')
        assert rgb[channel] > rgb[1-channel] + 30, rgb
    for kind in ['depth', 'normal', 'object_id']:
        call('capture_' + kind, path=kind+'.png', width=64, height=64)
    assert int.from_bytes(center(root/'object_id.png'), 'little') == instance['object_id']
    assert center(root/'normal.png')[2] == 255
    depth = int.from_bytes(center(root/'depth.png', True), 'big')
    assert abs(depth - (1 + round(65534 * 7 / 9.9))) <= 1
    stats = call('query_performance')
    assert stats['steps'] == 30 and stats['captures'] == 5 and stats['capture_ms'] > 0 and stats['step_ms'] > 0
    before = call('inspect_scene')
    call('save_scene', path='check.swscene.json')
    call('create_scene')
    assert call('list_entities') == []
    assert call('load_scene', path='check.swscene.json') == before
    assert call('validate_scene')['instances'] == [instance]
    assert call('raycast', **ray)['entity'] == e
    before['entities'][0]['asset'] = '../outside.glb'
    (root/'bad.swscene.json').write_text(json.dumps(before), encoding='utf8')
    call('load_scene', 'path_denied', path='bad.swscene.json')
    assert call('validate_scene')['instances'] == [instance]


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp) / 'work'
    work.mkdir()
    triangle(work/'slide.glb')
    with subprocess.Popen([sys.argv[1], '--root', str(work)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, encoding='utf8') as agent:
        try:
            exercise(agent, work)
        finally:
            agent.stdin.close()
        assert agent.wait(timeout=5) == 0
    assert not (Path(tmp)/'outside.swscene.json').exists()
