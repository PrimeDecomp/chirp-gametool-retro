"""Check the standard armature, inferred rest hierarchy and name-based skin on the public CLI."""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from PrimeProject import archive, character_set, word


def cinf(nodes):
    # Nodes are (segment, parent, rest X, name).
    ids = {i for i, _, _, _ in nodes}
    rows = []
    for i, parent, x, _ in sorted(nodes, key=lambda n: (n[0] == 3, n[0])):
        linked = [parent] + sorted(k for k, p, _, _ in nodes if p == i)
        rows.append(word(i, parent) + struct.pack('>3f', x, 0, 0) + word(len(linked), *linked))
    build = [3, *sorted(ids - {3}, reverse=True)]
    names = b''.join(name.encode() + b'\0' + word(i) for i, _, _, name in sorted(nodes, key=lambda n: n[3]))
    return word(len(rows)) + b''.join(rows) + word(len(build), *build, len(nodes)) + names


def check(tool, root):
    def run(*args):
        subprocess.run([tool, *map(str, args)], check=True)

    stored = [(3, 2, 0, 'root'), (4, 3, 1, 'Upper'), (6, 4, 5, 'Hand')]
    complete = [*stored[:2], (5, 4, 3, 'Forearm'), (6, 5, 5, 'Hand')]
    skin = word(1, 1, 6) + struct.pack('>f', 1) + word(3, 0, 0)
    native = cinf(stored)
    ancs = character_set(0xffffffff).replace(b'Test\0' + word(*([0xffffffff]*3)),
                                             b'Test\0' + word(0xffffffff, 23, 22), 1)
    pak = root / 'Rig.pak'
    archive(pak, [], [(('CINF', 22), native.ljust((len(native)+31)&~31, b'\xff'), False),
                      (('CINF', 20), cinf(complete), True), (('CSKR', 23), skin, True),
                      (('ANCS', 42), ancs, True)])
    project = root / 'project'
    run('uncook-asset', project, pak, 'CSKR', '00000017')
    arm = project / 'assets/CINF/00000016.chirm'
    weights = project / 'assets/CSKR/00000017.chirm'
    text = arm.read_text()
    assert text.startswith('chirp_armature') and 'nativeAlignment' not in text
    kept = text.split('bodyPartsToKeep =', 1)[1].split(')', 1)[0]
    assert re.findall(r'"([^"]+)"', kept) == ['root', 'Hand', 'Upper']
    joints = text.split('%joints%', 1)[1].split('%skin%', 1)[0]
    assert re.findall(r'%\{\s*"([^"]+)"', joints) == ['root', 'Upper', 'Forearm', 'Hand']
    assert re.search(r'"Hand",[^\n]*\n\s*2,', joints)
    assert '("bone", "Hand")' in weights.read_text()
    for endian in ('big', 'little'):
        for doc, kind, original in [(arm, 'CINF', native), (weights, 'CSKR', skin)]:
            file = root / (kind + endian + '.chirb')
            run('produce', doc, file, '--endian', endian, '--project-root', project)
            if kind == 'CINF':
                assert b'CJNT' in file.read_bytes() and b'CSKN' in file.read_bytes() and b'RCIN' not in file.read_bytes()
            restored = file.with_suffix('.chirm')
            run('consume', file, restored, '--endian', endian, '--project-root', project)
            out = file.with_suffix('.' + kind)
            run('cook', restored, out, '--project-root', project)
            assert out.read_bytes() == original
    edited = root / 'edit.chirm'
    edited.write_text(weights.read_text().replace('("bone", "Hand")', '("bone", "Forearm")'))
    run('cook', edited, root / 'edit.CSKR', '--project-root', project)
    assert (root / 'edit.CSKR').read_bytes() == skin[:8] + word(5) + skin[12:]
    edited.write_text(text.replace('bodyPartsToKeep = (','bodyPartsToKeep = (\n    "Forearm",',1))
    run('cook', edited, root / 'keep.CINF', '--project-root', project)
    assert (root / 'keep.CINF').read_bytes()[:4] == word(4)
    # Without a sibling rig the ID slot survives, while later indices stay stable.
    solo = root / 'Solo.pak'
    archive(solo, [], [(('CINF', 22), native, True)])
    run('uncook-asset', root / 'solo', solo, 'CINF', '00000016')
    assert '"Segment_5"' in (root / 'solo/assets/CINF/00000016.chirm').read_text()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as work:
        check(sys.argv[1], Path(work))
