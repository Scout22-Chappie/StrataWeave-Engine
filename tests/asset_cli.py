"""Headless import, texture decoding, schema, report and pixel checks, stdlib only."""
import base64
import json
from pathlib import Path
from struct import pack, unpack_from
import subprocess
import sys
import tempfile
import zlib


def exr(compression):
    def field(name, kind, data):
        return name + b'\0' + kind + b'\0' + pack('<I', len(data)) + data
    box = pack('<4i', 0, 0, 15, 0)
    channels = b''.join(bytes([c, 0]) + pack('<4I', 1, 0, 1, 1) for c in b'BGR') + b'\0'
    header = (pack('<II', 20000630, 2) + field(b'channels', b'chlist', channels)
              + field(b'compression', b'compression', bytes([compression]))
              + field(b'dataWindow', b'box2i', box) + field(b'displayWindow', b'box2i', box)
              + field(b'lineOrder', b'lineOrder', b'\0') + field(b'pixelAspectRatio', b'float', pack('<f', 1))
              + field(b'screenWindowCenter', b'v2f', bytes(8)) + field(b'screenWindowWidth', b'float', pack('<f', 1)) + b'\0')
    block = bytes(64) + pack('<e', 1) * 16
    if compression:
        split = block[::2] + block[1::2]
        block = zlib.compress(split[:1] + bytes((b - a + 128) % 256 for a, b in zip(split, split[1:])))
    return header + pack('<QiI', len(header) + 8, 0, len(block)) + block


def ktx(fmt, block):
    magic = b'\xabKTX 20\xbb\r\n\x1a\n'
    # Explicit VkFormat, 4x4, one level. The importer uses the format and level table.
    return magic + pack('<13I2Q', fmt, 1, 4, 4, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0) + pack('<3Q', 112, len(block), len(block)) + bytes(8) + block


def pixel(path):
    data = path.read_bytes()
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    chunks = bytearray()
    i = 8
    while i < len(data):
        n, = unpack_from('>I', data, i)
        if data[i+4:i+8] == b'IDAT':
            chunks += data[i+8:i+8+n]
        i += n + 12
    row = zlib.decompress(chunks)
    assert len(row) == 4
    return tuple(row[1:])  # First pixel has zero predictors for every PNG filter.


def main(exe, folder):
    def run(*args, error=False):
        proc = subprocess.run([exe, *args], capture_output=True, cwd=folder)
        assert proc.returncode == int(error), (proc.stdout, proc.stderr)
        return json.loads(proc.stdout)
    caps = run('capabilities', '--json')
    assert caps['schema_version'] == 'strataweave.asset.v1'
    asset = {'asset': {'version': '2.0'}, 'scene': 0, 'scenes': [{'nodes': [0, 1]}],
             'nodes': [{'mesh': 0}, {'camera': 0, 'translation': [0, 0, 2]}],
             'cameras': [{'type': 'orthographic', 'orthographic': {'xmag': 1, 'ymag': 1, 'znear': .1, 'zfar': 4}}],
             'meshes': [{'primitives': [{'attributes': {'POSITION': 0, 'TEXCOORD_0': 1}, 'material': 0}]}],
             'materials': [{'extensions': {'KHR_materials_unlit': {}}, 'pbrMetallicRoughness': {'baseColorTexture': {'index': 0}}}],
             'extensionsUsed': ['KHR_materials_unlit'], 'images': [{'uri': 'image.bin'}], 'textures': [{'source': 0}],
             'buffers': [{'uri': 'triangle.bin', 'byteLength': 60}], 'bufferViews': [{'buffer': 0, 'byteLength': 60}],
             'accessors': [{'bufferView': 0, 'componentType': 5126, 'count': 3, 'type': 'VEC3', 'min': [-1,-1,0], 'max': [1,1,0]},
                           {'bufferView': 0, 'byteOffset': 36, 'componentType': 5126, 'count': 3, 'type': 'VEC2'}]}
    (folder/'triangle.bin').write_bytes(pack('<9f', -1,-1,0, 1,-1,0, 0,1,0) + bytes(24))
    (folder/'asset.gltf').write_text(json.dumps(asset))
    red = pack('<HHI', 0xf800, 0, 0)
    for data in (b'#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n\x80\0\0\x81',
                 b'#?RGBE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8\n\2\2\0\10\x88\x80\x88\0\x88\0\x88\x81',
                 exr(0), exr(2), exr(3), ktx(37, b'\xff\0\0\xff'*16), ktx(131, red),
                 ktx(137, b'\xff' + bytes(7) + red), ktx(141, b'\xff' + bytes(15))):
        (folder/'image.bin').write_bytes(data)
        run('render', 'asset.gltf', '--output', 'preview.png', '--width', '1', '--height', '1')
        assert pixel(folder/'preview.png') == (255, 0, 0), data[:32]
        (folder/'image.bin').write_bytes(data[:-1])
        assert run('validate', 'asset.gltf', error=True)['valid'] is False
    jpeg = base64.b64decode('/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAEBAQEBAQEBAQEBAQECAgMCAgICAgQDAwIDBQQFBQUEBAQFBgcGBQUHBgQEBgkGBwgICAgIBQYJCgkICgcICAj/2wBDAQEBAQICAgQCAgQIBQQFCAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAj/wAARCAABAAEDASIAAhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAAAn/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFQEBAQAAAAAAAAAAAAAAAAAACQr/xAAUEQEAAAAAAAAAAAAAAAAAAAAA/9oADAMBAAIRAxEAPwCL4Ap1/D//2Q==')
    (folder/'image.bin').write_bytes(jpeg)
    if caps['textures']['JPEG']['import'] == 'supported':
        run('render', 'asset.gltf', '--output', 'preview.png', '--width', '1', '--height', '1')
        r, g, b = pixel(folder/'preview.png')
        assert r > 250 and max(g, b) < 5
    else:
        failure = run('validate', 'asset.gltf', error=True)
        assert any(row['status'] == 'not_decoded' for row in failure['compatibility'])
        run('render', 'asset.gltf', '--output', 'preview.png', error=True)
    (folder/'image.bin').write_bytes(ktx(131, red))
    info = run('inspect', 'asset.gltf', '--report')
    assert info == json.loads((folder/'asset.report.json').read_bytes())
    assert info['bounds']['minimum'] == [-1, -1, 0] and info['payload']['texture_bytes'] == 64
    sidecar = {'schema_version': 'strataweave.asset.v1', 'asset_id': 'robot', 'asset_type': 'machine', 'source': 'asset.gltf',
               'units': {'length': 'm', 'time': 's'}, 'coordinate_system': {'handedness': 'right', 'up': 'Y', 'quaternion': 'XYZW'}}
    (folder/'asset.swasset.json').write_text(json.dumps(sidecar))
    assert run('validate', 'asset.swasset.json')['counts']['triangles'] == 1
    assert run('benchmark', 'asset.gltf', '--iterations', '2')['instances'] == 1
    sidecar['required_features'] = ['unknown_engine_feature']
    (folder/'asset.swasset.json').write_text(json.dumps(sidecar))
    failure = run('validate', 'asset.swasset.json', '--report', error=True)
    assert failure['error']['code'] == 'asset_error' and failure == json.loads((folder/'asset.report.json').read_bytes())


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(sys.argv[1]).resolve(), Path(tmp))
