"""Build the retail Prime Samus cinematic project from its PAK and verified name map."""
import argparse
import itertools
import json
import re
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path


class Reader:

    def __init__(self, b):
        self.b = b
        self.n = 0

    def read(self, format_value):
        format_value = '>' + format_value
        a = struct.unpack_from(format_value, self.b, self.n)
        self.n += struct.calcsize(format_value)
        return a

    def word(self):
        return self.read('I')[0]

    def words(self):
        return self.read(str(self.word()) + 'I')


def model(b):
    r = Reader(b)
    header = r.read('III6fII')
    if header[:3] != (0xDEADBABE, 2, 5) or header[-1] != 1:
        raise ValueError('Expected the skinned Prime 1 CMDL layout')
    sizes = r.read(str(header[-2]) + 'I')
    r.n = r.n + 31 & ~31
    sections = []
    for n in sizes:
        sections.append(b[r.n:r.n + n])
        r.n += n
    assert len(b) == r.n
    material_data = Reader(sections[0])
    tex = material_data.words()
    ends = material_data.words()
    start = material_data.n
    materials = []
    for end in ends:
        material_data.word()  # Material flags
        material_data.words()  # Texture bindings
        materials.append(dict(attribute_flags=material_data.word()))
        material_data.n = start + end
    return (sections, tex, materials)


def skeleton_data(blob):
    r = Reader(blob)
    bones = {}
    for _ in range(r.word()):
        bone, parent = r.read('II')
        position = r.read('fff')
        r.words()  # Linked bone IDs
        bones[bone] = (parent, position)
    r.words()  # Native build order
    names = {}
    for _ in range(r.word()):
        end = blob.index(0, r.n)
        name = blob[r.n:end].decode('ascii')
        r.n = end + 1
        names[r.word()] = name
    sorted_bones = sorted(bones)
    index = {b: i for i, b in enumerate(sorted_bones)}
    rows = []
    matrices = []
    for b in sorted_bones:
        parent, position = bones[b]
        parentpos = bones[parent][1] if parent in index else (0.0, 0.0, 0.0)
        children = [index[k] for k in sorted_bones if bones[k][0] == b]
        rows.append([quote(names.get(b, f'Bone_{b}')), index.get(parent, 65535), children, 0, [a - c for a, c in zip(position, parentpos)], (0, 0, 0, 1), (1, 1, 1)])
        x, y, z = position
        matrices.append((1, 0, 0, -x, 0, 1, 0, -y, 0, 0, 1, -z))
    return (section('joints', rows), matrices, index)


def format_value(v):
    if isinstance(v, (list, tuple)):
        return '(' + ', '.join(map(format_value, v)) + ')'
    if isinstance(v, float):
        return format(v, '.9g')
    return str(v)


def quote(v):
    return json.dumps(v)


def crc(name):
    return zlib.crc32(name.lower().encode()) ^ 0xffffffff


def project_path(path):
    return root / path[2:]


def save(path, s):
    p = project_path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=p.parent) as tmp:
        raw = Path(tmp) / "input.chirm"
        raw.write_text(s)
        subprocess.run([args.tool, "format", raw, p], check=True)


def section(name, rows):
    return '%' + name + '%\ncount ' + str(len(rows)) + '\n' + ''.join(('%{\n' + ',\n'.join((format_value(x) for x in row)) + '\n}%\n' for row in rows))


def userdata(kind, **fields):
    return kind + '\n\n@retro\n{\n' + ''.join(('    ' + a + ' = ' + format_value(b) + '\n' for a, b in fields.items())) + '}\n'


def path(t, i):
    return names.get(i, f'$/assets/{t}/{i:08X}') + '.chirm'


attrs = ['Position', 'Normal', 'Color0', 'Color1'] + [f'TexCoord{i}' for i in range(8)]


def descriptors(attribute_flags):
    return [(name, ['None', 'Direct', 'Index8', 'Index16'][attribute_flags >> i * 2 & 3]) for i, name in enumerate(attrs) if attribute_flags >> i * 2 & 3]


def components(name):
    if name == 'Position':
        return ['PositionXyz', 'Float']
    if name == 'Normal':
        return ['NormalXyz', 'Float']
    if name.startswith('Color'):
        return ['ColorRgba', 'Rgba8']
    return ['TexCoordSt', 'Float']


def generate_models():
    charset = next(root.glob('components/ANCS/CharacterSet/*.chirm')).read_text()
    charset = re.sub(r'("(?:\\.|[^"\\])*")|#[^\n]*', lambda m: m.group(1) or "", charset)
    model_re = '\\(\\s*"name",\\s*"([^"]+)"\\s*\\),\\s*\\(\\s*"model",\\s*"([^"]+)"\\s*\\),\\s*\\(\\s*"skin",\\s*"([^"]+)"\\s*\\),\\s*\\(\\s*"skeleton",\\s*"([^"]+)"\\s*\\)'
    models = {}
    for character, document, skin_path, skeleton in re.findall(model_re, charset):
        cooked_path = document.removesuffix('.chirm')
        skin_path = skin_path.removesuffix('.chirm')
        joints, inverse_bind, index = skeleton_data(native('CINF', crc(skeleton.removesuffix('.chirm'))))
        sections, tex, materials = model(native('CMDL', crc(cooked_path)))
        skin = Reader(native('CSKR', crc(skin_path)))
        weights = []
        for _ in range(skin.word()):
            influences = [(index[b], w) for b, w in (skin.read('If') for i in range(skin.word()))]
            weights.extend([[influences]] * skin.word())
        n = len(weights)
        assert len(sections[1]) == n * 12 + 31 & ~31
        position = list(struct.iter_unpack('>fff', sections[1][:12 * n]))
        normals = list(struct.iter_unpack('>fff', sections[2][:12 * n]))
        colors = list(struct.iter_unpack('>BBBB', sections[3][:4 * n]))
        uvs = list(struct.iter_unpack('>ff', sections[4]))
        meshes = []
        triangle_count = 0
        highest = -1
        for idx, raw in enumerate(sections[7:]):
            r = Reader(raw)
            center = r.read('fff')
            material = r.word()
            mantissa, display_length = r.read('HH')
            parent, next_pointer, extra = r.read('III')
            assert not extra
            r.read('fff')
            r.n = r.n + 31 & ~31
            layout = descriptors(materials[material]['attribute_flags'])
            corner_format = ''.join(('H' if ty == 'Index16' else 'B' for _, ty in layout))
            primitives = []
            used = set()
            while r.n < len(raw) and raw[r.n] != 0:
                op, count = r.read('BH')
                corners = [r.read(corner_format) for _ in range(count)]
                used.update((c[0] for c in corners))
                uv_indices = [j for j, (at, ty) in enumerate(layout) if at.startswith('TexCoord')]
                if corners:
                    highest = max(highest, max((c[j] for c in corners for j in uv_indices)))
                order = op & 0xf8
                if order == 0x90:
                    draws = [corners[i:i + 3] for i in range(0, count, 3)]
                elif order == 0x98:
                    draws = [(corners[i - (1 if i % 2 else 2)], corners[i - (2 if i % 2 else 1)], corners[i]) for i in range(2, count)]
                elif order == 0xa0:
                    draws = [(corners[0], corners[i - 1], corners[i]) for i in range(2, count)]
                else:
                    raise ValueError((op, count, character))
                draws = [t for t in draws if len({v[0] for v in t}) == 3]
                triangle_count += len(draws)
                if draws:
                    primitives.append(list(itertools.chain.from_iterable(draws)))
            assert not any(raw[r.n:])
            bounds = [[op((position[i][dim] for i in used)) for dim in range(3)] for op in [min, max]]
            meshes.append([quote(f'Surface_{idx}'), quote(str(material)), *bounds, layout, primitives])
        last_uv = max((int(k.removeprefix('TexCoord')) for material_data in materials for k, _ in descriptors(material_data['attribute_flags']) if k.startswith('TexCoord')))
        assert highest < len(uvs)
        rows = [['Position', *components('Position'), 0, position], ['Normal', *components('Normal'), 0, normals], ['Color0', *components('Color0'), 0, colors]]
        for i in range(last_uv + 1):
            rows.append([f'TexCoord{i}', *components('TexCoord0'), 0, uvs[:highest + 1]])
        folder = document.removesuffix('.chirm') + '.materials'
        sets = folder + '/Default.chirm'
        if not project_path(sets).is_file():
            raise FileNotFoundError(sets)
        layout_path = cooked_path + '.layout.chirm'
        project_path(document).rename(project_path(layout_path))
        value = userdata('chirp_model', materialSets=[quote(sets)], nativeModel=quote(layout_path)) + section('vertex_attributes', rows) + section('meshes', meshes) + joints + '%skin%\ncount 1\n%{\n' + format_value(weights) + ',\n' + format_value(inverse_bind) + '\n}%\n'
        save(document, value)
        models[character] = [document, n, len(meshes), triangle_count, len(materials), len(tex)]
        print(character, models[character], flush=True)
    assert len(models) == 9
    return models


def mount(pak):
    entries = {}
    with pak.open('rb') as f:

        def word():
            return struct.unpack('>I', f.read(4))[0]
        if (word(), word()) != (0x00030005, 0):
            raise ValueError('Expected Prime 1 PAK')
        for _ in range(word()):
            f.read(8)
            length = word()
            f.seek(length, 1)
        for _ in range(word()):
            compressed, tag, asset, size, offset = struct.unpack('>I4sIII', f.read(20))
            entries.setdefault((tag.decode(), asset), (compressed, size, offset))

    def load(tag, asset):
        compressed, size, offset = entries[tag, asset]
        with pak.open('rb') as f:
            f.seek(offset)
            data = f.read(size)
        if compressed:
            expected = struct.unpack_from('>I', data)[0]
            data = zlib.decompress(data[4:])
            assert len(data) == expected
        return data
    return load
if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='Extract the nine skinned models in the Samus cinematic ANCS project.')
    parser.add_argument('pak', type=Path)
    parser.add_argument('name_map', type=Path)
    parser.add_argument('project', type=Path)
    parser.add_argument('--tool', default='retro-chirp')
    args = parser.parse_args()
    root = args.project
    names = {int(asset, 16): p for p, asset in json.loads(args.name_map.read_text()).items()}
    native = mount(args.pak)
    subprocess.run([args.tool, 'uncook-asset', root, args.pak, 'ANCS', '77289A4A', '--name-map', args.name_map], check=True)
    models = generate_models()
    (root / 'ModelIndex.json').write_text(json.dumps(models, indent=2) + '\n')
